#include "sm-search.hpp"
#include "../core/node.h"

// Lane and landing-slot indices, and a count of lanes (0..SEARCH_WINDOW).
typedef ap_uint<6> lane_t;
typedef ap_uint<6> slot_t;
typedef ap_uint<7> lane_count_t;
static_assert(SEARCH_WINDOW == 64 && RDMA_LANDING_SLOTS == 64,
              "lane_t, slot_t and lane_count_t are sized for 64 lanes and slots");

// Independent per-request traversal.
//
// Each of the SEARCH_WINDOW lanes holds one search and walks it down the
// tree on its own: one node fetch at a time (local HBM read or one RDMA
// read into a landing slot), the next one issued as soon as the previous
// node lands. This is the client model of Ziegler et al. (SIGMOD'19,
// fine-grained design): a lane is a client with one request outstanding,
// no fetch is shared between lanes, and `clients` (at most SEARCH_WINDOW)
// is the client count.
// Lanes form a ring: a lane is refilled from the input once its result has
// been emitted, so results leave in input order and sm_encode stays in
// lockstep with sm_insert.

// The lanes share one event loop, so anything that loop waits for stalls
// every client. The landing-slot read is therefore not done here: sm_land
// reads each landed node out of the landing memory as its completion
// arrives and hands it over on `landed`, with several reads overlapping.
// The loop only pops a node that is already in hand.

// One RDMA read in flight: which lane, which landing slot.
struct pending_t {
	lane_t lane;
	slot_t slot;
};

// Remote inner-node cache (SEARCH_NODE_CACHE, off by default).
//
// The paper's fine-grained design fetches every level over the wire; its
// caching experiment (appendix A.4) keeps upper levels on the compute
// side. With the cache on, inner nodes fetched over RDMA are kept in a
// small direct-mapped on-chip cache and later lookups apply them without a
// round trip. Leaves are never cached (their values are what the search
// returns) and neither are local nodes (an HBM read is cheap, and
// sm_insert modifies them concurrently).
//
// A cached inner node can go stale if its owner splits it. Searches stay
// correct the B-link way: find_next follows `next` when the key is past
// the node's last key, so a stale parent at worst costs extra right-link
// hops on the level below. The cache lives for one kernel invocation:
// the host reloads the tree between runs (reset=true), which a persistent
// cache would need an explicit flush for.
#if SEARCH_NODE_CACHE
typedef ap_uint<6> cache_idx_t;   // log2(NODE_CACHE_SIZE)

static cache_idx_t cache_index(bptr_t p) {
	#pragma HLS inline
	return (bptr_local_addr(p) ^ ((bptr_t)bptr_node_id(p) << 3)) & (NODE_CACHE_SIZE - 1);
}
#endif

// Node `n`, fetched from `node_ptr`, has landed for one lane's search.
// Leaves and failed lookups finish the lane; otherwise `ptr` becomes the
// child (or right sibling) and the lane needs another fetch (returns true).
static bool descend(
	const Node   &n,
	bptr_t        node_ptr,
	bkey_t        key,
	bptr_t       &ptr,
	bool         &done,
	search_out_t &out)
{
	#pragma HLS inline
	if (is_leaf(node_ptr)) {
		out  = find_value(&n, key);
		done = true;
		return false;
	}
	bstatusval_t r = find_next(&n, key);
	if (r.status == SUCCESS) {
		ptr = r.value.ptr;
		return true;
	}
	out  = r;
	done = true;
	return false;
}

// One landed remote node: the landing slot it was read from and the part
// of its content a search uses. The lock word and the padding stay behind:
// with 1024-byte nodes they are most of the node, and a whole node would
// not fit the 8192 bits Vitis HLS can aggregate into one stream element.
struct landed_t {
	slot_t     slot;
	bkey_t     keys[TREE_ORDER];
	bval_t     values[TREE_ORDER];
	bptr_t     next;
};

// 512-bit words of the landing memory per node, and how many of them hold
// the content a search uses (the rest of a 1024-byte node is padding).
#define NODE_WORDS         (sizeof(Node) / sizeof(landing_word_t))
#define NODE_CONTENT_WORDS ((offsetof(Node, next) + sizeof(bptr_t) + sizeof(landing_word_t) - 1) / sizeof(landing_word_t))
static_assert(sizeof(landing_word_t) == 64 && sizeof(Node) % 64 == 0
              && sizeof(bkey_t) == 4 && sizeof(bval_t) == 4 && sizeof(bptr_t) == 4
              && offsetof(Node, keys) % 4 == 0 && offsetof(Node, values) % 4 == 0
              && offsetof(Node, next) % 4 == 0,
              "field32 needs 4-byte fields that never straddle a 64-byte word");

// The 4-byte field at byte `off` of a node read as words `w`.
static ap_uint<32> field32(landing_word_t w[NODE_CONTENT_WORDS], unsigned off) {
	#pragma HLS inline
	return w[off / 64].range((off % 64) * 8 + 31, (off % 64) * 8);
}

// Read a node's content from landing slot `slot`, a word at a time. Read as
// a Node, HLS fetches each of its fields with a bus request of its own.
static landed_t read_landed(slot_t slot, landing_word_t *resp_in) {
	#pragma HLS inline
	landing_word_t w[NODE_CONTENT_WORDS];
	for (unsigned b = 0; b < NODE_CONTENT_WORDS; b++) {
		#pragma HLS unroll
		w[b] = resp_in[slot * NODE_WORDS + b];
	}
	landed_t l;
	l.slot = slot;
	for (unsigned i = 0; i < TREE_ORDER; i++) {
		#pragma HLS unroll
		l.keys[i]       = (bkey_t)field32(w, offsetof(Node, keys)   + 4 * i);
		l.values[i].ptr = (bptr_t)field32(w, offsetof(Node, values) + 4 * i);
	}
	l.next = (bptr_t)field32(w, offsetof(Node, next));
	return l;
}

static Node from_landed(const landed_t &l) {
	#pragma HLS inline
	Node n;
	n.lock = LOCK_INIT;
	for (int i = 0; i < TREE_ORDER; i++) {
		#pragma HLS unroll
		n.keys[i]   = l.keys[i];
		n.values[i] = l.values[i];
	}
	n.next = l.next;
	return n;
}

// Read landed remote nodes out of the landing memory: for every completion
// token, read the node from the token's landing slot and queue it on
// `landed`, in completion order. Reads overlap. Runs until `stop` arrives.
static void sm_land(
	hls::stream<pkt32>&    s_axis_completion,
	landing_word_t        *resp_in,
	hls::stream<landed_t>& landed,
	hls::stream<bool>&     stop
) {
	#pragma HLS inline off
	land_loop: for (;;) {
		#pragma HLS pipeline II=1
		#pragma HLS loop_tripcount max=NUM_REQUESTS*MAX_LEVELS
		if (!stop.empty()) {
			(void)stop.read();
			break;
		}
		pkt32 tok;
		if (s_axis_completion.read_nb(tok)) {
			// The token is the landing address of the read that finished
			// (roce_completion_adapter.sv): slot * sizeof(Node).
			const slot_t slot = (ap_uint<32>)tok.data / sizeof(Node);
			landed.write(read_landed(slot, resp_in));
		}
#ifndef __SYNTHESIS__
		// C simulation runs the dataflow processes one after another, so
		// this runs to the end before sm_search starts and `stop` never
		// arrives: every completion the test staged is already queued, and
		// an empty queue is the end.
		else break;
#endif
	}
}

// The lanes: admit, issue, retire, emit. Writes `land_stop` once on exit.
static void search_lanes(
	bptr_t         root,
	node_id_t      local_id,
	Node          *hbm,
	int            local_qpn,
	lane_count_t   clients,
	hls::stream<search_tagged_in_t>&  input,
	hls::stream<search_tagged_out_t>& output,
	hls::stream<pkt256>&              m_axis_tx_meta,
	hls::stream<landed_t>&            landed,
	hls::stream<bool>&                land_stop
) {
	#pragma HLS inline off
	hls::stream<lane_t>     work("work");           // lanes waiting to fetch lane_ptr
	hls::stream<pending_t>   pending("pending");
	hls::stream<slot_t>      free_slots("free_slots");
	#pragma HLS stream variable=work       type=fifo depth=SEARCH_WINDOW
	#pragma HLS stream variable=pending    type=fifo depth=RDMA_LANDING_SLOTS
	#pragma HLS stream variable=free_slots type=fifo depth=RDMA_LANDING_SLOTS

	search_tagged_in_t lane_in  [SEARCH_WINDOW];
	search_out_t       lane_out [SEARCH_WINDOW];
	bptr_t             lane_ptr [SEARCH_WINDOW];
	bool               lane_done[SEARCH_WINDOW];
	#pragma HLS array_partition variable=lane_in   complete
	#pragma HLS array_partition variable=lane_out  complete
	#pragma HLS array_partition variable=lane_ptr  complete
	#pragma HLS array_partition variable=lane_done complete

	// Lane indices wrap with the ring; `busy` runs 0..SEARCH_WINDOW and
	// needs the extra bit or `busy < clients` can never be false.
	lane_t       head = 0;           // oldest lane, next to emit
	lane_t       tail = 0;           // next lane to fill
	lane_count_t busy = 0;           // lanes in [head, tail)
	bool saw_last     = false;
	bool tag_mismatch = false;       // sticky: a landed slot disagreed with its pending slot

#if SEARCH_NODE_CACHE
	Node   cache_node [NODE_CACHE_SIZE];
	bptr_t cache_tag  [NODE_CACHE_SIZE];
	bool   cache_valid[NODE_CACHE_SIZE];
	#pragma HLS array_partition variable=cache_valid complete

	cache_clear: for (ap_uint<7> c = 0; c < NODE_CACHE_SIZE; c++) {
		#pragma HLS unroll
		cache_valid[c] = false;
	}
#endif

	prefill_slots: for (lane_count_t s = 0; s < RDMA_LANDING_SLOTS; s++) {
		free_slots.write(s);
	}

	// One action per iteration: emit > admit > retire > issue. A lane has
	// at most one fetch in flight, so SEARCH_WINDOW <= RDMA_LANDING_SLOTS
	// means a waiting lane never runs out of landing slots.
	event_loop: for (;;) {
		#pragma HLS pipeline off
		#pragma HLS loop_tripcount max=NUM_REQUESTS*(MAX_LEVELS+3)
		const bool can_emit   = busy != 0 && lane_done[head];
		const bool can_admit  = !saw_last && busy < clients && !input.empty();
		const bool can_retire = !landed.empty() && !pending.empty();
		const bool can_issue  = !work.empty() && !free_slots.empty();

		if (can_emit) {
			search_tagged_out_t out;
			out.last        = lane_in[head].last;
			out.has_payload = lane_in[head].has_payload;
			out.val         = lane_out[head];
			if (tag_mismatch && out.has_payload) out.val.status = RESTART;
			output.write(out);
			head++;
			busy--;
			if (out.last) break;       // nothing is admitted after `last`
		}
		else if (can_admit) {
			search_tagged_in_t in = input.read();
			lane_in  [tail] = in;
			lane_ptr [tail] = root;
			lane_done[tail] = !in.has_payload;     // fillers are finished on arrival
			if (in.has_payload) work.write(tail);
			else                lane_out[tail] = search_out_t();
			saw_last = in.last;
			tail++;
			busy++;
		}
		else if (can_retire) {
			landed_t  l = landed.read();
			pending_t p = pending.read();
			const slot_t slot = l.slot;
			if (slot != p.slot) tag_mismatch = true;
			const Node n = from_landed(l);
			free_slots.write(slot);                      // sm_land has read it: reusable
			const bptr_t fetched = lane_ptr[p.lane];
#if SEARCH_NODE_CACHE
			if (slot == p.slot && !is_leaf(fetched)) { // never cache a node from a mismatched slot
				cache_idx_t c  = cache_index(fetched);
				cache_node [c] = n;
				cache_tag  [c] = fetched;
				cache_valid[c] = true;
			}
#endif
			if (descend(n, fetched, lane_in[p.lane].key, lane_ptr[p.lane], lane_done[p.lane], lane_out[p.lane]))
				work.write(p.lane);
		}
		else if (can_issue) {
			const lane_t     lane = work.read();
			const bptr_t     ptr  = lane_ptr[lane];
#if SEARCH_NODE_CACHE
			const cache_idx_t c   = cache_index(ptr);
			const bool        hit = cache_valid[c] && cache_tag[c] == ptr;
#endif
			if (bptr_node_id(ptr) == local_id) {
				Node n = hbm[bptr_local_addr(ptr)];        // local: no RDMA, no slot
				if (descend(n, ptr, lane_in[lane].key, lane_ptr[lane], lane_done[lane], lane_out[lane]))
					work.write(lane);
			}
#if SEARCH_NODE_CACHE
			else if (hit) {
				Node n = cache_node[c];                    // cached remote inner node: no round trip
				if (descend(n, ptr, lane_in[lane].key, lane_ptr[lane], lane_done[lane], lane_out[lane]))
					work.write(lane);
			}
#endif
			else {
				slot_t      slot  = free_slots.read();
				ap_uint<64> raddr = (ap_uint<64>)bptr_local_addr(ptr) * sizeof(Node);
				// Non-blocking issue; the completion is consumed by sm_land and
				// the node by the retire branch above, never waited for here
				// (see the PROTOCOL-region history in git for why that order
				// was once a hang).
				m_axis_tx_meta.write(rdma_bram_read_meta(
					(ap_uint<24>)local_qpn, (ap_uint<64>)slot * sizeof(Node), raddr, sizeof(Node)));
				pending_t p; p.lane = lane; p.slot = slot;
				pending.write(p);
			}
		}
	}

	drain_slots: for (lane_count_t s = 0; s < RDMA_LANDING_SLOTS; s++) {
		free_slots.read();
	}

	// Every fetch has been retired by now (a lane is done only after its
	// last node landed), so sm_land is idle and can stop.
#ifdef __SYNTHESIS__
	land_stop.write(true);
#endif
}

// sm_land and search_lanes must run at the same time, so they form a
// dataflow region of their own. The DATAFLOW pragma has to sit at function
// scope for that, and the function must not be inlined into its caller.
void sm_search(
	bptr_t         root,
	node_id_t      local_id,
	Node          *hbm,
	int            local_qpn,
	lane_count_t   clients,
	hls::stream<search_tagged_in_t>&  input,
	hls::stream<search_tagged_out_t>& output,
	hls::stream<pkt256>&              m_axis_tx_meta,
	hls::stream<pkt32>&               s_axis_completion,
	landing_word_t                   *resp_in
) {
	#pragma HLS inline off
	#pragma HLS DATAFLOW
	// landed: forward. land_stop: the one backward stream, search_lanes
	// telling sm_land to finish.
	hls::stream<landed_t> landed("landed");
	hls::stream<bool>     land_stop("land_stop");
	#pragma HLS stream variable=landed    type=fifo depth=RDMA_LANDING_SLOTS
	#pragma HLS stream variable=land_stop type=fifo depth=2

	sm_land(s_axis_completion, resp_in, landed, land_stop);
	search_lanes(root, local_id, hbm, local_qpn, clients, input, output, m_axis_tx_meta, landed, land_stop);
}
