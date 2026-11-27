#ifndef NET_BLOCKS_SEGMENTATION_MODULE_H
#define NET_BLOCKS_SEGMENTATION_MODULE_H

#include "core/framework.h"

namespace net_blocks {

// Segmentation module turns nb__send into a TCP-like byte stream API.
//
// Send side: a buffer of arbitrary length is split into segments that fit
// into one transport MTU, and each segment runs through the normal send path
// (so every segment gets its own sequence number, checksum, retransmission
// timer, ...). When reliability is enabled, sending stops as soon as the
// redelivery window is full, and nb__send returns the number of bytes that
// were accepted (like a non-blocking send(2)). nb__send_all() in the runtime
// loops until everything is sent.
//
// Receive side: the generated header defines NB_STREAM_MODE=1, which makes
// nb__read() behave like recv(2) on a stream socket: it copies bytes across
// segment boundaries and keeps unread bytes for the next call.
//
// Like interface_module, this module does not hook any path; it wraps the
// send path instead, because one hook_send invocation only ever sees one
// packet.
class segmentation_module {
private:
	bool is_enabled = false;
	// Maximum number of bytes handed to nb__send_packet for one packet
	// (everything after the headroom: NetBlocks headers + payload)
	unsigned int m_mtu = 1024;

	segmentation_module() = default;
public:
	static segmentation_module instance;

	void configEnableSegmentation(unsigned int mtu = 1024) {
		is_enabled = true;
		m_mtu = mtu;
	}
	void configDisableSegmentation(void) {
		is_enabled = false;
	}
	bool isSegmentationEnabled(void) const {
		return is_enabled;
	}
	unsigned int get_mtu(void) const {
		return m_mtu;
	}

	// Largest payload that fits in one packet. Only valid after
	// net_packet.fix_layout()
	int get_max_segment_payload(void);

	builder::dyn_var<int> send_impl(builder::dyn_var<connection_t*>, builder::dyn_var<char*>, builder::dyn_var<int>);

	const char* get_module_name(void) { return "SegmentationModule"; }
};

}

#endif
