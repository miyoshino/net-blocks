#include "core/impls.h"
#include <cstring>

using namespace net_blocks;

// Generates a stack for single packet request/response RPC.
// The RPC module answers each request with a response that doubles as its ACK,
// so the reliable module is disabled and ordering across requests is not needed.
int main(int argc, char* argv[]) {
	if (argc < 3) {
		std::cerr << "Usage: " << argv[0] << ": <gen header file> <gen src file> [full|timeout|none]" << std::endl;
		return -1;
	}

	rpc_module::rpc_reliability_t reliability = rpc_module::rpc_full;
	if (argc >= 4) {
		if (strcmp(argv[3], "full") == 0)
			reliability = rpc_module::rpc_full;
		else if (strcmp(argv[3], "timeout") == 0)
			reliability = rpc_module::rpc_timeout_only;
		else if (strcmp(argv[3], "none") == 0)
			reliability = rpc_module::rpc_none;
		else {
			std::cerr << "Unknown RPC reliability mode: " << argv[3] << std::endl;
			return -1;
		}
	}

	interface_module::instance.init_module();

	identifier_module::instance.configFlowIdentifier(identifier_module::flow_identifier_t::src_dst_identifier);
	routing_module::instance.configEnableRouting();
	// The first RPC goes out without a handshake
	signaling_module::instance.configDisableSignaling();
	inorder_module::instance.configInorderStrategy(inorder_module::no_inorder);
	reliable_module::instance.configDisableReliability();
	checksum_module::instance.configEnableChecksum();
	checksum_module::instance.configChecksumType(checksum_module::checksum_type_t::full_packet);
	rpc_module::instance.configEnableRPC();
	rpc_module::instance.configReliability(reliability);

	payload_module::instance.init_module();
	rpc_module::instance.init_module();
	signaling_module::instance.init_module();
	inorder_module::instance.init_module();
	reliable_module::instance.init_module();
	identifier_module::instance.init_module();
	signaling_module_after::instance.init_module();
	routing_module::instance.init_module();
	checksum_module::instance.init_module();
	network_module::instance.init_module();

	net_packet.fix_layout();
	net_packet.print_layout(std::cerr);

	run_nb_pipeline(argv[1], argv[2]);

	return 0;
}
