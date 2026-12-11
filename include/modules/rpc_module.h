#ifndef NET_BLOCKS_RPC_MODULE_H
#define NET_BLOCKS_RPC_MODULE_H

#include "core/framework.h"

// Number of in-flight RPC slots per connection (client side) and
// number of cached responses per connection (server side).
// Must be a power of two: the low RPC_SLOT_BITS of rpc_req_id select the slot,
// the remaining high bits are a per-slot generation number.
#define RPC_SLOT_BITS (5)
#define RPC_NUM_SLOTS (1 << RPC_SLOT_BITS)
#define RPC_TIMEOUT_MS (50)
#define RPC_MAX_RETRIES (5)

namespace net_blocks {

// Single packet request/response RPC with per-connection request matching
// and method dispatch. The response doubles as the ACK for the request,
// so no separate ACK packets are sent.
class rpc_module: public module {
public:
	enum rpc_type_t {
		RPC_REQ = 1,
		RPC_RESP = 2,
		RPC_ERR = 3,
	};

	// Generation-time choice of how lost packets are handled
	enum rpc_reliability_t {
		// Client retransmits with the same req_id, server caches responses
		// and replays them to duplicate requests (at-most-once)
		rpc_full,
		// No retransmission, the client reports a timeout to the application
		rpc_timeout_only,
		// No timers at all, for paths that do not lose packets
		rpc_none,
	};

private:
	bool is_enabled = false;
	rpc_reliability_t reliability = rpc_full;
	// Width of rpc_method_id in bits, 8 or 16
	int method_id_bits = 8;

public:
	void init_module(void);

	module::hook_status hook_establish(builder::dyn_var<connection_t*> c,
		builder::dyn_var<unsigned int> remote_host, builder::dyn_var<unsigned int> remote_app,
		builder::dyn_var<unsigned int> local_app);
	module::hook_status hook_send(builder::dyn_var<connection_t*> c, packet_t,
		builder::dyn_var<char*> buff, builder::dyn_var<unsigned int> len, builder::dyn_var<int*> ret_len);
	module::hook_status hook_ingress(packet_t);

	void configEnableRPC(void) {
		is_enabled = true;
	}
	void configDisableRPC(void) {
		is_enabled = false;
	}
	bool isRPCEnabled(void) const {
		return is_enabled;
	}
	void configReliability(rpc_reliability_t r) {
		reliability = r;
	}
	rpc_reliability_t getReliability(void) const {
		return reliability;
	}
	void configMethodIdBits(int bits) {
		assert((bits == 8 || bits == 16) && "rpc_method_id must be 8 or 16 bits");
		method_id_bits = bits;
	}

private:
	rpc_module() = default;
public:
	static rpc_module instance;
	const char* get_module_name(void) override { return "RPCModule"; }
};

}

#endif
