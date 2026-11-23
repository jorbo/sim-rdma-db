#include "sm-operations.hpp"
#include "sm-search.hpp"
#include "sm-insert.hpp"
#include "ramstream.hpp"
#include "krnl.hpp"


void krnl(
	bptr_t       *root,
	Node         *hbm,
	Request      *req_buffer,
	Response     *resp_buffer,
	int           loop_max,
	int           op_max,
	bool          reset,
	node_id_t     my_node_id,
	int           local_qpn,
	hls::stream<pkt256>& m_axis_tx_meta,
	hls::stream<pkt32>&  s_axis_completion,
	Node        *resp_in,
	int           clients
) {
	#pragma HLS INTERFACE m_axi port=root        bundle=gmem3 depth=1   offset=slave latency=40 num_read_outstanding=16 num_write_outstanding=16 max_read_burst_length=1  max_write_burst_length=1
	#pragma HLS INTERFACE m_axi port=hbm         bundle=gmem0 depth=40  offset=slave latency=40 num_read_outstanding=16 num_write_outstanding=16 max_read_burst_length=16 max_write_burst_length=16
	#pragma HLS INTERFACE m_axi port=req_buffer  bundle=gmem1 depth=256 offset=slave latency=40 num_read_outstanding=16 num_write_outstanding=16 max_read_burst_length=16 max_write_burst_length=16
	#pragma HLS INTERFACE m_axi port=resp_buffer bundle=gmem2 depth=256 offset=slave latency=40 num_read_outstanding=16 num_write_outstanding=16 max_read_burst_length=16 max_write_burst_length=16
	// No explicit bundle names: an explicit `bundle=control` clashes with the
	// default bundle the m_axi offset registers land in, making HLS emit a
	// second control interface (s_axi_control_r) that XRT rejects at load.
	#pragma HLS INTERFACE s_axilite port=return
	#pragma HLS INTERFACE s_axilite port=loop_max
	#pragma HLS INTERFACE s_axilite port=op_max
	#pragma HLS INTERFACE s_axilite port=reset
	#pragma HLS INTERFACE s_axilite port=my_node_id
	#pragma HLS INTERFACE s_axilite port=local_qpn
	#pragma HLS INTERFACE s_axilite port=clients
	#pragma HLS INTERFACE m_axi     port=resp_in   bundle=gmem5 depth=RDMA_LANDING_SLOTS  offset=slave latency=40 num_read_outstanding=16 num_write_outstanding=16 max_read_burst_length=16 max_write_burst_length=1
	#pragma HLS INTERFACE axis port=m_axis_tx_meta    depth=64
	#pragma HLS INTERFACE axis port=s_axis_completion depth=64

	// Snapshot of the persistent root across invocations. We keep a static
	// copy so subsequent non-reset calls see the updated tree, but we copy
	// into a local before the DATAFLOW region so the static does not leak
	// into the dataflow processes (which would break HLS DATAFLOW rules).
	static bptr_t persistent_root = bptr_make(0, 0);
	bptr_t invocation_root = persistent_root;
	if (reset) {
		invocation_root = *root;
	}
	persistent_root = invocation_root;
	// Bound the number of requests by the caller-supplied op_max (clamped to
	// NUM_REQUESTS). sm_ramstream_req stops early at the first NOP regardless.
	int num_requests = op_max;
	if (num_requests <= 0 || num_requests > (int)NUM_REQUESTS) {
		num_requests = (int)NUM_REQUESTS;
	}
	(void)loop_max; // No longer needed: DATAFLOW self-terminates on `last`.
	// Concurrent searches (the paper's client count): 0 or out of range
	// means all SEARCH_WINDOW lanes.
	ap_uint<5> search_clients = SEARCH_WINDOW;
	if (clients >= 1 && clients <= SEARCH_WINDOW) {
		search_clients = clients;
	}

	bptr_t root_for_search = invocation_root;
	bptr_t root_for_insert = invocation_root;

	// --- canonical DATAFLOW block ---
	{
		#pragma HLS DATAFLOW
		hls::stream<req_tagged_t>         requests;
		hls::stream<resp_tagged_t>        responses;
		hls::stream<search_tagged_in_t>   searchInput;
		hls::stream<insert_tagged_in_t>   insertInput;
		hls::stream<search_tagged_out_t>  searchOutput;
		hls::stream<insert_tagged_out_t>  insertOutput;
		#pragma HLS stream variable=requests     type=fifo depth=0x100
		#pragma HLS stream variable=responses    type=fifo depth=0x100
		#pragma HLS stream variable=searchInput  type=fifo depth=0x100
		#pragma HLS stream variable=insertInput  type=fifo depth=0x100
		#pragma HLS stream variable=searchOutput type=fifo depth=0x100
		#pragma HLS stream variable=insertOutput type=fifo depth=0x100
		// Landed remote nodes for sm_search, and its stop signal back to
		// sm_land (the one backward stream in this region).
		hls::stream<landed_t>             landed;
		hls::stream<bool>                 land_stop;
		#pragma HLS stream variable=landed    type=fifo depth=RDMA_LANDING_SLOTS
		#pragma HLS stream variable=land_stop type=fifo depth=2

		sm_ramstream_req(requests, req_buffer, num_requests);
		sm_decode(requests, searchInput, insertInput);
		sm_land(s_axis_completion, resp_in, landed, land_stop);
		sm_search(root_for_search, my_node_id, hbm, local_qpn, search_clients, searchInput, searchOutput, m_axis_tx_meta, landed, land_stop);
		sm_insert(root_for_insert, my_node_id, hbm, insertInput, insertOutput);
		sm_encode(responses, searchOutput, insertOutput);
		sm_ramstream_resp(responses, resp_buffer);
	}

	// Propagate any root change made by sm_insert back to the persistent
	// register and to the m_axi-backed scalar.
	persistent_root = root_for_insert;
	*root = persistent_root;
}
