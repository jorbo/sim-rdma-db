#include "bulk.hpp"
#include <cstring>
#include <iostream>


bptr_t bulk_load(std::vector<Node, aligned_allocator<Node> >& memory,
                 size_t n_keys, node_id_t owner) {
	const size_t n_leaves = (n_keys + TREE_ORDER - 1) / TREE_ORDER;
	if (n_keys == 0 || n_leaves > MAX_LEAVES || n_leaves > memory.size()) {
		std::cerr << "bulk_load: " << n_keys << " keys need " << n_leaves
		          << " leaves, MAX_LEAVES is " << MAX_LEAVES << std::endl;
		return INVALID;
	}
	// `memory` starts out blank (TreeInput): keys, values and sibling
	// pointers INVALID. Only the entries in use are written below.

	// Largest key under each node of the level being linked: the key its
	// parent stores for it (find_next descends into the first child whose
	// key is >= the search key).
	std::vector<bkey_t> high(n_leaves);
	for (size_t l = 0; l < n_leaves; ++l) {
		Node& n = memory[l];
		for (size_t i = 0; i < TREE_ORDER; ++i) {
			const size_t key = l * TREE_ORDER + i + 1;
			if (key > n_keys) break;
			n.keys[i]        = (bkey_t)key;
			n.values[i].data = -(bdata_t)key;
			high[l]          = (bkey_t)key;
		}
		if (l + 1 < n_leaves) n.next = bptr_make(owner, l + 1);
	}

	size_t first = 0;               // local address of the level's first node
	size_t count = n_leaves;        // nodes in the level
	size_t free_addr = MAX_LEAVES;  // next unused inner-node address
	while (count > 1) {
		const size_t parents = (count + TREE_ORDER - 1) / TREE_ORDER;
		if (free_addr + parents > memory.size()) {
			std::cerr << "bulk_load: inner nodes do not fit, memory holds "
			          << memory.size() << " nodes" << std::endl;
			return INVALID;
		}
		std::vector<bkey_t> parent_high(parents);
		for (size_t p = 0; p < parents; ++p) {
			Node& n = memory[free_addr + p];
			for (size_t i = 0; i < TREE_ORDER; ++i) {
				const size_t c = p * TREE_ORDER + i;
				if (c >= count) break;
				n.keys[i]       = high[c];
				n.values[i].ptr = bptr_make(owner, first + c);
				parent_high[p]  = high[c];
			}
			if (p + 1 < parents) n.next = bptr_make(owner, free_addr + p + 1);
		}
		first = free_addr;
		free_addr += parents;
		count = parents;
		high.swap(parent_high);
	}
	std::cout << "Bulk-loaded " << n_keys << " keys: " << n_leaves
	          << " leaves, " << free_addr - MAX_LEAVES << " inner nodes, "
	          << sizeof(Node) << "-byte nodes of " << TREE_ORDER << " keys"
	          << std::endl;
	return bptr_make(owner, first);
}


bool bulk_check(const std::vector<Node, aligned_allocator<Node> >& memory,
                bptr_t root, size_t n_keys, size_t samples) {
	if (samples > n_keys) samples = n_keys;
	size_t height = 0;
	for (size_t s = 0; s < samples; ++s) {
		const bkey_t key = samples > 1
			? (bkey_t)(1 + s * (n_keys - 1) / (samples - 1)) : 1;
		bptr_t ptr = root;
		size_t levels = 1;
		while (!is_leaf(ptr)) {
			const bstatusval_t r = find_next(&memory[bptr_local_addr(ptr)], key);
			if (r.status != SUCCESS || bptr_local_addr(r.value.ptr) >= memory.size()) {
				std::cerr << "bulk_check: key " << key << " lost at node 0x"
				          << std::hex << ptr << std::dec << std::endl;
				return false;
			}
			ptr = r.value.ptr;
			levels++;
		}
		const bstatusval_t r = find_value(&memory[bptr_local_addr(ptr)], key);
		if (r.status != SUCCESS || r.value.data != -(bdata_t)key) {
			std::cerr << "bulk_check: key " << key << " not found in leaf 0x"
			          << std::hex << ptr << std::dec << std::endl;
			return false;
		}
		height = levels;
	}
	std::cout << "Bulk tree check: " << samples << " lookups correct, "
	          << height << " node reads per lookup" << std::endl;
	return true;
}
