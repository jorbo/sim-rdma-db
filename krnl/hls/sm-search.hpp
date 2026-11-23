#ifndef SM_SEARCH_HPP
#define SM_SEARCH_HPP


#include "../core/node.h"
#ifdef HLS
#include <hls_stream.h>
#include "rdma.hpp"
#include "ramstream.hpp"


//! One landed remote node: the landing slot it was read from and its content.
struct landed_t {
	ap_uint<4> slot;
	Node       node;
};


//! @brief Read landed remote nodes out of the landing memory.
//!
//! Runs as a DATAFLOW process next to sm_search. For every completion
//! token it reads the node from the token's landing slot in `resp_in` and
//! queues it on `landed`, in completion order. Reads overlap, so a landing
//! read never holds up the searches. Runs until sm_search writes `stop`.
void sm_land(
	hls::stream<pkt32>&    s_axis_completion,
	Node                  *resp_in,
	hls::stream<landed_t>& landed,
	hls::stream<bool>&     stop
);


//! @brief Search with SEARCH_WINDOW independent lookups in flight.
//!
//! Runs as a DATAFLOW process. Each lane holds one tagged input and walks
//! it down the tree one node at a time (local HBM read, or one RDMA read
//! into a landing slot, delivered by sm_land on `landed`), issuing the next
//! fetch as soon as a node lands;
//! lanes share nothing, like the clients of the paper's fine-grained
//! design. `clients` (1..SEARCH_WINDOW) caps how many lanes are used. With SEARCH_NODE_CACHE, remote inner nodes are cached for the
//! rest of the invocation. Outputs are emitted in input order so sm_encode
//! stays in lockstep with sm_insert. Stops after the input tagged `last`;
//! filler inputs produce filler outputs. Writes `land_stop` once on exit.
void sm_search(
	bptr_t         root,
	node_id_t      local_id,
	Node          *hbm,
	int            local_qpn,
	ap_uint<5>     clients,
	hls::stream<search_tagged_in_t>&  input,
	hls::stream<search_tagged_out_t>& output,
	hls::stream<pkt256>&              m_axis_tx_meta,
	hls::stream<landed_t>&            landed,
	hls::stream<bool>&                land_stop
);
#endif


#endif
