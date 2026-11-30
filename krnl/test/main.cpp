#include "tests.hpp"
extern "C" {
#include "../core/operations.h"
};
#include <iostream>


int main() {
	uint passed = 0, failed = 0;
	// Other geometries only run the tests whose nodes are remote, so the
	// local memory just has to cover the cosim depth of the hbm port.
	static Node hbm[TOY_TREE ? MEM_SIZE : 40];
	Request req_buffer[0x100];
	Response resp_buffer[0x100];
	bptr_t root = bptr_make(0, 0);
	int loop_max = 0x100;
	int op_max = 0x0c0;
	bool reset = true;

	std::cout << "\n\n=== Search Tests ===" << std::endl;
#if TOY_TREE
	std::cout << "--- Root is Leaf ---" << std::endl;
	if (root_is_leaf(&root, hbm, req_buffer, resp_buffer, loop_max, op_max, reset)) {
		std::cout << "\nPassed!\n" << std::endl;
		passed++;
	} else {
		std::cerr << "\nFailed!\n" << std::endl;
		failed++;
	}
#endif
#if TOY_TREE
	std::cout << "--- One Internal ---" << std::endl;
	if (one_internal(&root, hbm, req_buffer, resp_buffer, loop_max, op_max, reset)) {
		std::cout << "\nPassed!\n" << std::endl;
		passed++;
	} else {
		std::cerr << "\nFailed!\n" << std::endl;
		failed++;
	}
#endif
	std::cout << "--- Remote Root / Local Leaf ---" << std::endl;
	if (remote_root_local_leaf(&root, hbm, req_buffer, resp_buffer, loop_max, op_max, reset)) {
		std::cout << "\nPassed!\n" << std::endl;
		passed++;
	} else {
		std::cerr << "\nFailed!\n" << std::endl;
		failed++;
	}
	std::cout << "--- Remote Root / Remote Leaf ---" << std::endl;
	if (remote_root_remote_leaf(&root, hbm, req_buffer, resp_buffer, loop_max, op_max, reset)) {
		std::cout << "\nPassed!\n" << std::endl;
		passed++;
	} else {
		std::cerr << "\nFailed!\n" << std::endl;
		failed++;
	}

	std::cout << "--- Batch Independent ---" << std::endl;
	if (batch_independent(&root, hbm, req_buffer, resp_buffer, loop_max, op_max, reset)) {
		std::cout << "\nPassed!\n" << std::endl;
		passed++;
	} else {
		std::cerr << "\nFailed!\n" << std::endl;
		failed++;
	}
	std::cout << "--- Batch One Client ---" << std::endl;
	if (batch_one_client(&root, hbm, req_buffer, resp_buffer, loop_max, op_max, reset)) {
		std::cout << "\nPassed!\n" << std::endl;
		passed++;
	} else {
		std::cerr << "\nFailed!\n" << std::endl;
		failed++;
	}
	std::cout << "--- Batch Mixed Local/Remote ---" << std::endl;
	if (batch_mixed_local_remote(&root, hbm, req_buffer, resp_buffer, loop_max, op_max, reset)) {
		std::cout << "\nPassed!\n" << std::endl;
		passed++;
	} else {
		std::cerr << "\nFailed!\n" << std::endl;
		failed++;
	}
	std::cout << "--- Batch Many Clients ---" << std::endl;
	if (batch_many_clients(&root, hbm, req_buffer, resp_buffer, loop_max, op_max, reset)) {
		std::cout << "\nPassed!\n" << std::endl;
		passed++;
	} else {
		std::cerr << "\nFailed!\n" << std::endl;
		failed++;
	}
#if TOY_TREE
	std::cout << "--- Batch Cache Inner ---" << std::endl;
	if (batch_cache_inner(&root, hbm, req_buffer, resp_buffer, loop_max, op_max, reset)) {
		std::cout << "\nPassed!\n" << std::endl;
		passed++;
	} else {
		std::cerr << "\nFailed!\n" << std::endl;
		failed++;
	}
#endif

#if TOY_TREE
	std::cout << "--- Full Window (NUM_REQUESTS searches) ---" << std::endl;
	if (full_window(&root, hbm, req_buffer, resp_buffer, loop_max, op_max, reset)) {
		std::cout << "\nPassed!\n" << std::endl;
		passed++;
	} else {
		std::cerr << "\nFailed!\n" << std::endl;
		failed++;
	}
#endif

#if TOY_TREE
	std::cout << "\n\n=== Insert Tests ===" << std::endl;
	std::cout << "--- Leaf Node ---" << std::endl;
	if (leaf_node(&root, hbm, req_buffer, resp_buffer, loop_max, op_max, reset)) {
		std::cout << "\nPassed!\n" << std::endl;
		passed++;
	} else {
		std::cerr << "\nFailed!\n" << std::endl;
		failed++;
	}
	std::cout << "--- Split Root ---" << std::endl;
	if (split_root(&root, hbm, req_buffer, resp_buffer, loop_max, op_max, reset)) {
		std::cout << "\nPassed!\n" << std::endl;
		passed++;
	} else {
		std::cerr << "\nFailed!\n" << std::endl;
		failed++;
	}
	std::cout << "--- Insert Until It Breaks ---" << std::endl;
	if (until_it_breaks(&root, hbm, req_buffer, resp_buffer, loop_max, op_max, reset)) {
		std::cout << "\nPassed!\n" << std::endl;
		passed++;
	} else {
		std::cerr << "\nFailed!\n" << std::endl;
		failed++;
	}
#endif

	std::cout << "\n" << passed << " tests passed, "
		<< failed << " tests failed." << std::endl;

	return failed != 0;
}
