#include "modules/rpc_module.h"
#include "modules/payload_module.h"
#include "modules/inorder_module.h"
#include "modules/reliable_module.h"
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

	// Method table shared by all connections, so accepted connections
	// dispatch without per-connection registration
	if (method_id_bits == 8)
		net_state.register_member<builder::dyn_var<void*[1 << 8]>>("rpc_handlers");
	else
		net_state.register_member<builder::dyn_var<void*[1 << 16]>>("rpc_handlers");

	m_establish_depends = {&payload_module::instance};
	m_destablish_depends = {&payload_module::instance};
	m_send_depends = {&payload_module::instance};
	m_ingress_depends = {&inorder_module::instance};
	framework::instance.register_module(this);
}

module::hook_status rpc_module::hook_establish(builder::dyn_var<connection_t*> c,
	builder::dyn_var<unsigned int> remote_host, builder::dyn_var<unsigned int> remote_app,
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

module::hook_status rpc_module::hook_ingress(packet_t p) {
	builder::dyn_var<connection_t*> c = runtime::to_void_ptr(net_packet["flow_identifier"]->get_integer(p));
	builder::dyn_var<unsigned int> type = net_packet["rpc_type"]->get_integer(p);

	if (type == 0) {
		// Plain packet from nb__send: hand it to nb__read through the data queue,
		// which the inorder module leaves to this module when RPC is enabled
		builder::dyn_var<int> payload_len = net_packet["computed_total_len"]->get_integer(p) - ((net_packet.get_total_size()) - 1 - get_headroom());
		if (payload_len != 0)
			runtime::insert_data_queue(conn_layout.get(c, "input_queue"), net_packet["payload"]->get_addr(p), payload_len);
		return module::hook_status::HOOK_CONTINUE;
	}

	// RPC_REQ / RPC_RESP / RPC_ERR never go to the data queue.
	// Dispatch and response matching are added in the next step.
	return module::hook_status::HOOK_DROP;
}

}
