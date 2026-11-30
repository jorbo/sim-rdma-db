#ifndef HOST_BULK_HPP
#define HOST_BULK_HPP


extern "C" {
#include "node.h"
};
#include "alloc.hpp"
#include <cstddef>
#include <vector>


//! @brief Build a fully packed tree over keys 1..n_keys (value -key) in
//!        `memory`, without the kernel.
//!
//! The paper's experiments search a pre-loaded index (Ziegler et al.,
//! SIGMOD'19, section 6: L = D/M leaves, every node full). Inserting that
//! many keys through the kernel would take hours and leave nodes half full.
//!
//! Leaves occupy local addresses 0.., as is_leaf() requires; inner levels
//! are packed one after another from MAX_LEAVES up. That is denser than the
//! one-row-per-level grid the insert code allocates from, so a bulk-loaded
//! tree is search-only.
//!
//! @param owner  node id written into every pointer
//! @return the root pointer, or INVALID if the tree does not fit `memory`
bptr_t bulk_load(std::vector<Node, aligned_allocator<Node> >& memory,
                 size_t n_keys, node_id_t owner);

//! @brief Look up `samples` keys spread over 1..n_keys by walking `memory`
//!        with the kernel's own find_next / find_value.
//! @return true if every lookup returned -key; prints the tree height
bool bulk_check(const std::vector<Node, aligned_allocator<Node> >& memory,
                bptr_t root, size_t n_keys, size_t samples);


#endif
