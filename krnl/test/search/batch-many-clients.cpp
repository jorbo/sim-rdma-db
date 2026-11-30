#include "batch-many-clients.hpp"
#include "../../hls/krnl.hpp"
#include "../../hls/ramstream.hpp"
#include <iostream>

bool batch_many_clients(KERNEL_ARG_DECS) {
#if SEARCH_NODE_CACHE
	std::cout << "SEARCH_NODE_CACHE is 1: skipped (fetch pattern is for pure fine-grained)" << std::endl;
	return true;
#else
	bool pass = true;
	const int       n_keys    = SEARCH_WINDOW / 2;   // 2 reads each: every slot once
	const node_id_t local_id  = 1;
	const node_id_t remote_id = 0;
	const bptr_t remote_root = bptr_make(remote_id, TEST_INNER_ADDR);
	const bptr_t leaf_a      = bptr_make(remote_id, 0x01);   // keys <= 10
	const bptr_t leaf_b      = bptr_make(remote_id, 0x02);   // 10 < keys <= 20
	const bkey_t keys[3]     = {5, 8, 15};                   // 5,8 -> leaf_a ; 15 -> leaf_b

	Node root_node; clear(&root_node);
	root_node.keys[0] = 10; root_node.values[0].ptr = leaf_a;
	root_node.keys[1] = 20; root_node.values[1].ptr = leaf_b;

	Node leaf_a_node; clear(&leaf_a_node);
	leaf_a_node.keys[0] = 5; leaf_a_node.values[0].data = -5;
	leaf_a_node.keys[1] = 8; leaf_a_node.values[1].data = -8;

	Node leaf_b_node; clear(&leaf_b_node);
	leaf_b_node.keys[0] = 15; leaf_b_node.values[0].data = -15;

	*root = remote_root;
	reset_ramstream_offsets();
	for (int i = 0; i < n_keys; i++) req_buffer[i] = encode_search_req(keys[i % 3]);
	req_buffer[n_keys].opcode = NOP;

	DECLARE_RDMA_ARGS
	my_node_id = local_id;
	local_qpn  = 0x101;
	// csim has every completion staged up front, so each read retires as
	// soon as it is issued and the work queue serves lanes round-robin:
	// every lane's root read first (slots 0..n-1), then every lane's leaf
	// (slots n..2n-1). No slot is used twice, so staging them all is sound.
	for (int i = 0; i < n_keys; i++) SIMULATE_REMOTE_FETCH(i, root_node);
	for (int i = 0; i < n_keys; i++) {
		if (keys[i % 3] <= 10) SIMULATE_REMOTE_FETCH(n_keys + i, leaf_a_node);
		else                   SIMULATE_REMOTE_FETCH(n_keys + i, leaf_b_node);
	}

	krnl(KERNEL_ARG_VARS);

	for (int i = 0; i < n_keys; i++) {
		const bkey_t key = keys[i % 3];
		search_out_t r = resp_buffer[i].search;
		if (r.status != SUCCESS || r.value.data != -(bdata_t)key) {
			std::cerr << "search " << i << " key " << key << ": status=" << (int)r.status
			          << " value=" << r.value.data << " expected " << -(bdata_t)key << std::endl;
			pass = false;
		}
	}

	const ap_uint<64> N = sizeof(Node);
	for (int i = 0; i < 2 * n_keys; i++) {
		if (m_axis_tx_meta.empty()) {
			std::cerr << "read " << i << ": no RDMA metadata emitted" << std::endl;
			return false;
		}
		pkt256 m = m_axis_tx_meta.read();
		const ap_uint<64> raddr = i < n_keys ? (ap_uint<64>)(TEST_INNER_ADDR * N)
			: (ap_uint<64>)((keys[(i - n_keys) % 3] <= 10 ? 0x01 : 0x02) * N);
		if (m.data.range(74, 27) != i * N || m.data.range(122, 75) != raddr) {
			std::cerr << "read " << i << ": lAddr 0x" << std::hex << m.data.range(74, 27)
			          << " rAddr 0x" << m.data.range(122, 75) << " expected lAddr 0x"
			          << (ap_uint<64>)(i * N) << " rAddr 0x" << raddr << std::dec << std::endl;
			pass = false;
		}
	}
	if (!m_axis_tx_meta.empty()) {
		std::cerr << "extra RDMA metadata: a node was fetched more than expected" << std::endl;
		pass = false;
	}
	if (!s_axis_completion.empty()) {
		std::cerr << "completion token left unconsumed" << std::endl;
		pass = false;
	}
	return pass;
#endif
}
