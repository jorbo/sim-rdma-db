#ifndef RUN_TREE_HPP
#define RUN_TREE_HPP


#include "alloc.hpp"
extern "C" {
#include "../krnl/core/operations.h"
};
#include <vector>


struct TreeInput {
	bptr_t root;
	std::vector<Request, aligned_allocator<Request> > requests;
	std::vector<Node, aligned_allocator<Node> > memory;
	//! @param nodes  size of the local tree memory. A node that holds no
	//!               part of the tree (a head) passes 1: its memory buffer
	//!               is still migrated on every kernel launch.
	explicit TreeInput(size_t nodes = MEM_SIZE);
};

struct TreeOutput {
	bptr_t root;
	std::vector<Response, aligned_allocator<Response> > responses;
	std::vector<Node, aligned_allocator<Node> > memory;
	explicit TreeOutput(size_t nodes = MEM_SIZE);
};


#endif
