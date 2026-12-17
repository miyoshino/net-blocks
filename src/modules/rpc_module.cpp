#include "modules/rpc_module.h"
#include "modules/payload_module.h"
#include "modules/inorder_module.h"
#include "modules/reliable_module.h"
#include "blocks/rce.h"
#include "blocks/c_code_generator.h"
#include "builder/builder_context.h"
#include <cassert>

namespace net_blocks {

rpc_module rpc_module::instance;

void rpc_module::init_module(void) {
	if (!is_enabled)
		return;

	// The RPC module delivers to the application itself and treats the response
	// as the ACK, so the modules below must not hold back or acknowledge packets:
	// hold_forever / drop_out_of_order deliver buffered packets that never pass
	// through this module, and reliable ACKs skip this module's send hook.
	// Configure these modules before calling init_module on this one.
	assert(inorder_module::instance.getInorderStrategy() == inorder_module::no_inorder
		&& "RPC module requires inorder strategy no_inorder");
	assert(!reliable_module::instance.isReliabilityEnabled()
		&& "RPC module requires the reliable module to be disabled");

	// Header fields. All of them are byte aligned full width integers:
	// sub-byte packing goes through set_bits_lower, which is not usable yet.
	// rpc_type 0 means a plain (non RPC) packet sent with nb__send
	net_packet.add_member("rpc_type", new generic_integer_member<unsigned char>((int)member_flags::aligned), 4);
	if (method_id_bits == 8)
		net_packet.add_member("rpc_method_id", new generic_integer_member<unsigned char>((int)member_flags::aligned), 4);
	else
		net_packet.add_member("rpc_method_id", new generic_integer_member<unsigned short>((int)member_flags::aligned), 4);
	// Low RPC_SLOT_BITS: slot, high bits: generation of that slot
	net_packet.add_member("rpc_req_id", new generic_integer_member<unsigned short>((int)member_flags::aligned), 4);

	// Values for the next packet on the send path, staged by the RPC API
	// before it runs the regular send path (the payload module sits before
	// this module, so the full path has to run to copy the payload)
	conn_layout.register_member<builder::dyn_var<unsigned int>>("rpc_tx_type");
	conn_layout.register_member<builder::dyn_var<unsigned int>>("rpc_tx_method_id");
	conn_layout.register_member<builder::dyn_var<unsigned int>>("rpc_tx_req_id");

	// Client side in-flight slots, indexed by req_id % RPC_NUM_SLOTS
	// A slot is in use while its continuation is non zero
	conn_layout.register_member<builder::dyn_var<unsigned int[RPC_NUM_SLOTS]>>("rpc_slot_gen");
	conn_layout.register_member<builder::dyn_var<void*[RPC_NUM_SLOTS]>>("rpc_slot_cont");
	conn_layout.register_member<builder::dyn_var<void*[RPC_NUM_SLOTS]>>("rpc_slot_user");
	if (reliability != rpc_none)
		conn_layout.register_member<builder::dyn_var<void*[RPC_NUM_SLOTS]>>("rpc_slot_timer");
	if (reliability == rpc_full) {
		// Retained request packet for retransmission
		conn_layout.register_member<builder::dyn_var<void*[RPC_NUM_SLOTS]>>("rpc_slot_pkt");
		conn_layout.register_member<builder::dyn_var<unsigned int[RPC_NUM_SLOTS]>>("rpc_slot_retries");
		// Server side response cache, replayed to duplicate requests
		conn_layout.register_member<builder::dyn_var<unsigned int[RPC_NUM_SLOTS]>>("rpc_cache_req_id");
		conn_layout.register_member<builder::dyn_var<void*[RPC_NUM_SLOTS]>>("rpc_cache_pkt");
	}

	// The method table lives in the runtime (nb__rpc_register / nb__rpc_dispatch)
	// and is shared by all connections, so accepted connections dispatch
	// without per-connection registration.

	m_establish_depends = {&payload_module::instance};
	m_destablish_depends = {&payload_module::instance};
	m_send_depends = {&payload_module::instance};
	m_ingress_depends = {&inorder_module::instance};
	framework::instance.register_module(this);
}

module::hook_status rpc_module::hook_establish(builder::dyn_var<connection_t*> c,
	builder::dyn_var<unsigned long long> remote_host, builder::dyn_var<unsigned int> remote_app,
	builder::dyn_var<unsigned int> local_app) {

	conn_layout.get(c, "rpc_tx_type") = 0;
	conn_layout.get(c, "rpc_tx_method_id") = 0;
	conn_layout.get(c, "rpc_tx_req_id") = 0;

	for (builder::dyn_var<int> i = 0; i < RPC_NUM_SLOTS; i = i + 1) {
		conn_layout.get(c, "rpc_slot_gen")[i] = 0;
		conn_layout.get(c, "rpc_slot_cont")[i] = 0;
		conn_layout.get(c, "rpc_slot_user")[i] = 0;
		if (reliability != rpc_none)
			conn_layout.get(c, "rpc_slot_timer")[i] = 0;
		if (reliability == rpc_full) {
			conn_layout.get(c, "rpc_slot_pkt")[i] = 0;
			conn_layout.get(c, "rpc_slot_retries")[i] = 0;
			// 0 never matches a live req_id: generations start at 1
			conn_layout.get(c, "rpc_cache_req_id")[i] = 0;
			conn_layout.get(c, "rpc_cache_pkt")[i] = 0;
		}
	}
	return module::hook_status::HOOK_CONTINUE;
}

module::hook_status rpc_module::hook_send(builder::dyn_var<connection_t*> c, packet_t p,
	builder::dyn_var<char*> buff, builder::dyn_var<unsigned int> len, builder::dyn_var<int*> ret_len) {

	net_packet["rpc_type"]->set_integer(p, conn_layout.get(c, "rpc_tx_type"));
	net_packet["rpc_method_id"]->set_integer(p, conn_layout.get(c, "rpc_tx_method_id"));
	net_packet["rpc_req_id"]->set_integer(p, conn_layout.get(c, "rpc_tx_req_id"));
	// Staged values apply to a single packet, plain nb__send goes out as type 0
	conn_layout.get(c, "rpc_tx_type") = 0;
	return module::hook_status::HOOK_CONTINUE;
}

// Runtime helpers (runtime/nb_runtime.c). Calls through function pointers
// stay in C, generated code only passes them around as void*.
// nb__rpc_dispatch returns 0 when no handler is registered for the method.
static builder::dyn_var<int(void*, unsigned int, unsigned int, char*, int)> rpc_dispatch = builder::as_global("nb__rpc_dispatch");
static builder::dyn_var<void(void*, void*, char*, int, int)> rpc_complete = builder::as_global("nb__rpc_complete");
static builder::dyn_var<int(void*, unsigned int, int)> rpc_respond_error_fn = builder::as_global("nb__rpc_respond_error");

static builder::dyn_var<int> payload_length(packet_t p) {
	return net_packet["computed_total_len"]->get_integer(p) - ((net_packet.get_total_size()) - 1 - get_headroom());
}

// Stage the RPC header values for the next packet and run the full send path
static builder::dyn_var<int> rpc_send(builder::dyn_var<connection_t*> c, builder::dyn_var<unsigned int> type,
	builder::dyn_var<unsigned int> method_id, builder::dyn_var<unsigned int> req_id,
	builder::dyn_var<char*> buf, builder::dyn_var<int> len) {
	conn_layout.get(c, "rpc_tx_type") = type;
	conn_layout.get(c, "rpc_tx_method_id") = method_id;
	conn_layout.get(c, "rpc_tx_req_id") = req_id;
	return framework::instance.run_send_path(c, buf, len);
}

// nb__rpc_call_raw: returns the req_id (> 0), or NB_RPC_BUSY when all slots are in flight
static builder::dyn_var<int> rpc_call_impl(builder::dyn_var<connection_t*> c, builder::dyn_var<unsigned int> method_id,
	builder::dyn_var<char*> buf, builder::dyn_var<int> len, builder::dyn_var<void*> cont, builder::dyn_var<void*> user) {

	// Pick a free slot (nested ifs: no short circuit in generated conditions)
	builder::dyn_var<int> slot = -1;
	for (builder::dyn_var<int> i = 0; i < RPC_NUM_SLOTS; i = i + 1) {
		if (slot == -1) {
			if (conn_layout.get(c, "rpc_slot_cont")[i] == 0)
				slot = i;
		}
	}
	if (slot == -1)
		return RPC_STATUS_BUSY;

	// Generation 0 is never used, so req_id is never 0
	builder::dyn_var<unsigned int> gen = conn_layout.get(c, "rpc_slot_gen")[slot] + 1;
	if (gen >= RPC_NUM_GENS)
		gen = 1;
	conn_layout.get(c, "rpc_slot_gen")[slot] = gen;
	conn_layout.get(c, "rpc_slot_cont")[slot] = cont;
	conn_layout.get(c, "rpc_slot_user")[slot] = user;

	builder::dyn_var<unsigned int> req_id = (gen << RPC_SLOT_BITS) | slot;
	rpc_send(c, rpc_module::RPC_REQ, method_id, req_id, buf, len);
	return req_id;
}

static builder::dyn_var<int> rpc_respond_impl(builder::dyn_var<connection_t*> c, builder::dyn_var<unsigned int> req_id,
	builder::dyn_var<char*> buf, builder::dyn_var<int> len) {
	return rpc_send(c, rpc_module::RPC_RESP, 0, req_id, buf, len);
}

// The status code travels in rpc_method_id: the client knows the method from its slot
static builder::dyn_var<int> rpc_respond_error_impl(builder::dyn_var<connection_t*> c, builder::dyn_var<unsigned int> req_id,
	builder::dyn_var<int> status) {
	builder::dyn_var<char[1]> empty = {0};
	return rpc_send(c, rpc_module::RPC_ERR, status, req_id, empty, 0);
}

template <typename F>
static void generate_function(std::ostream &oss, F f, std::string name, bool eliminate_vars = true) {
	auto ast = builder::builder_context().extract_function_ast(f, name);
	if (eliminate_vars)
		block::eliminate_redundant_vars(ast);
	block::c_code_generator::generate_code(ast, oss);
}

void rpc_module::gen_api(std::ostream &oss) {
	if (!is_enabled)
		return;
	// The send path keeps its byte count in a local that is only reached through
	// a pointer (int ret_len = 0; int* p = &ret_len). When the count is unused, as in
	// nb__rpc_call_raw, eliminate_redundant_vars replaces ret_len with the constant
	// and emits &(0), which does not compile. Skip the pass for that function.
	generate_function(oss, rpc_call_impl, "nb__rpc_call_raw", false);
	generate_function(oss, rpc_respond_impl, "nb__rpc_respond");
	generate_function(oss, rpc_respond_error_impl, "nb__rpc_respond_error");
}

module::hook_status rpc_module::hook_ingress(packet_t p) {
	builder::dyn_var<connection_t*> c = runtime::to_void_ptr(net_packet["flow_identifier"]->get_integer(p));
	builder::dyn_var<unsigned int> type = net_packet["rpc_type"]->get_integer(p);

	if (type == 0) {
		// Plain packet from nb__send: hand it to nb__read through the data queue,
		// which the inorder module leaves to this module when RPC is enabled
		builder::dyn_var<int> payload_len = payload_length(p);
		if (payload_len != 0)
			runtime::insert_data_queue(conn_layout.get(c, "input_queue"), net_packet["payload"]->get_addr(p), payload_len);
		return module::hook_status::HOOK_CONTINUE;
	}

	// REQ / RESP / ERR never go to the data queue
	builder::dyn_var<unsigned int> req_id = net_packet["rpc_req_id"]->get_integer(p);
	builder::dyn_var<unsigned int> method_id = net_packet["rpc_method_id"]->get_integer(p);

	if (type == RPC_REQ) {
		// The handler sees the payload in place, valid only until it returns
		builder::dyn_var<int> found = rpc_dispatch(c, req_id, method_id, net_packet["payload"]->get_addr(p), payload_length(p));
		if (found == 0)
			rpc_respond_error_fn(c, req_id, RPC_STATUS_NO_METHOD);
		return module::hook_status::HOOK_DROP;
	}

	// RESP / ERR: match the waiting call by slot, drop late or unknown responses
	builder::dyn_var<unsigned int> slot = req_id % RPC_NUM_SLOTS;
	builder::dyn_var<void*> cont = conn_layout.get(c, "rpc_slot_cont")[slot];
	if (cont != 0) {
		if (conn_layout.get(c, "rpc_slot_gen")[slot] == (req_id >> RPC_SLOT_BITS)) {
			builder::dyn_var<void*> user = conn_layout.get(c, "rpc_slot_user")[slot];
			// Free the slot first so the continuation can issue the next call
			conn_layout.get(c, "rpc_slot_cont")[slot] = 0;
			conn_layout.get(c, "rpc_slot_user")[slot] = 0;
			if (type == RPC_ERR) {
				rpc_complete(cont, user, 0, 0, method_id);
			} else {
				rpc_complete(cont, user, net_packet["payload"]->get_addr(p), payload_length(p), RPC_STATUS_OK);
			}
		}
	}
	return module::hook_status::HOOK_DROP;
}

}
