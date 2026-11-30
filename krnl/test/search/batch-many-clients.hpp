#ifndef TEST__BATCH_MANY_CLIENTS_HPP
#define TEST__BATCH_MANY_CLIENTS_HPP

extern "C" {
#include "../../core/node.h"
#include "../../core/operations.h"
};
#include "../test-helpers.hpp"

//! Half of the lanes searching at once under a remote root: every lane
//! fetches the root and then its leaf itself, so the 2 * lanes reads go
//! through every landing slot once, the ones past the first 16 included.
bool batch_many_clients(KERNEL_ARG_DECS);

#endif
