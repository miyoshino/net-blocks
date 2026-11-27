#include "modules/segmentation_module.h"
#include "modules/reliable_module.h"
#include "core/runtime.h"
#include <cassert>

namespace net_blocks {

segmentation_module segmentation_module::instance;

int segmentation_module::get_max_segment_payload(void) {
	// Header bytes on the wire = total layout size - headroom - the 1 byte
	// placeholder of the payload member (same formula payload_module uses)
	int header_size = net_packet.get_total_size() - get_headroom() - 1;
	int mss = (int)m_mtu - header_size;
	assert(mss > 0 && "Segmentation MTU is smaller than the NetBlocks header");
	return mss;
}

builder::dyn_var<int> segmentation_module::send_impl(builder::dyn_var<connection_t*> c,
	builder::dyn_var<char*> buff, builder::dyn_var<int> len) {

	if (!is_enabled)
		return framework::instance.run_send_path(c, buff, len);

	// Generation time constant
	int mss = get_max_segment_payload();

	builder::dyn_var<int> sent = 0;
	while (sent < len) {
		if (reliable_module::instance.isReliabilityEnabled()) {
			// The next segment will take sequence last_sent_sequence + 1 (see inorder_module).
			// If its redelivery slot is still occupied by an unacked packet, the window
			// is full: stop here instead of overwriting a packet waiting for retransmission.
			builder::dyn_var<unsigned int> next_seq = conn_layout.get(c, "last_sent_sequence") + 1;
			if (conn_layout.get(c, "redelivery_buffer")[next_seq % REDELIVERY_BUFFER_SIZE] != 0)
				break;
		}
		builder::dyn_var<int> chunk = len - sent;
		if (chunk > mss)
			chunk = mss;
		builder::dyn_var<int> r = framework::instance.run_send_path(c, buff + sent, chunk);
		if (r <= 0)
			break;
		sent = sent + r;
	}
	return sent;
}

}
