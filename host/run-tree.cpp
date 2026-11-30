#include "run-tree.hpp"
#include <cstring>
extern "C" {
#include "../krnl/core/memory.h"
#include "../krnl/core/node.h"
};


// Blank nodes: all ones except the lock word (what mem_reset_all writes,
// for a memory of any size).
TreeInput::TreeInput(size_t nodes) : root(bptr_make(0, 0)) {
	memory.resize(nodes);
	memset(memory.data(), INVALID, nodes * sizeof(Node));
	for (size_t i = 0; i < nodes; ++i) memory[i].lock = LOCK_INIT;
}

TreeOutput::TreeOutput(size_t nodes) : root(bptr_make(0, 0)) {
	memory.resize(nodes);
}
