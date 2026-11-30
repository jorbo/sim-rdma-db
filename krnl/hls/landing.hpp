#pragma once

// Size of the RDMA landing memory, shared by the kernel (rdma.hpp) and the
// host, which allocates it. No HLS headers here: the host includes this.

//! Landing slots, one node each, at byte offset slot * sizeof(Node). Every
//! lane of sm_search can have a read in flight, so at least SEARCH_WINDOW.
//! rocetest_krnl returns the landing address of each finished read as its
//! completion token (roce_completion_adapter.sv, which queues up to 128).
#define RDMA_LANDING_SLOTS 64
