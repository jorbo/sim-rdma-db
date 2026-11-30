#include "host.hpp"
#include <chrono>
#include <cstdlib>
#include <cstring>
#include "bootstrap.hpp"
#include "myopencl.hpp"
#include "device.hpp"
#include "../krnl/core/defs.h"
#include "../krnl/hls/landing.hpp"
extern "C"
{
#include "../krnl/core/node.h"
};
#if __has_include(<CL/cl_ext_xilinx.h>)
#include <CL/cl_ext_xilinx.h>
#define HAVE_XILINX_EXT 1
#endif

static void setup_ocl(
	std::string const &binaryFile,
	cl::Context &context,
	cl::Device &device_out,
	cl::Program &program_out,
	cl::Kernel &krnl1,
	cl::CommandQueue &q)
{
	cl_int err;

	auto devices = get_xil_devices();
	auto fileBuf = read_binary_file(binaryFile);
	cl::Program::Binaries bins{{fileBuf.data(), fileBuf.size()}};
	bool valid_device = false;

	for (size_t i = 0; i < devices.size(); i++)
	{
		auto device = devices[i];
		OCL_CHECK(err,
				  context = cl::Context(device, nullptr, nullptr, nullptr, &err));
		OCL_CHECK(err, q = cl::CommandQueue(context, device, 0, &err));

		std::cout << "Trying to program device[" << i << "]: "
				  << device.getInfo<CL_DEVICE_NAME>() << std::endl;
		cl::Program program(context, {device}, bins, nullptr, &err);

		if (err != CL_SUCCESS)
		{
			std::cerr << "Failed to program device[" << i << "]"
					  << " with xclbin file '" << binaryFile << "'!\n";
		}
		else
		{
			std::cout << "Device[" << i << "]: program successful!\n";
			std::cout << "Setting CU(s) up..." << std::endl;
			OCL_CHECK(err, krnl1 = cl::Kernel(program, "krnl", &err));
			device_out = device;
			program_out = program;
			valid_device = true;
			break;
		}
	}
	if (!valid_device)
	{
		std::cerr << "Failed to program any device found, exit!\n";
		exit(EXIT_FAILURE);
	}
}

//! Device-side address of a buffer (Xilinx extension). Peers RDMA-read the
//! tree memory directly, so its physical address is exchanged at bootstrap.
static uint64_t device_address(cl::Buffer &buf, cl::Device &device)
{
#ifdef HAVE_XILINX_EXT
	uint64_t addr = 0;
	cl_int err = xclGetMemObjDeviceAddress(
		buf(), device(), sizeof(addr), &addr);
	if (err != CL_SUCCESS)
	{
		printf("WARNING: xclGetMemObjDeviceAddress failed (%d); "
			   "advertising vAddr=0\n",
			   err);
		return 0;
	}
	return addr;
#else
	(void)buf;
	(void)device;
	printf("WARNING: CL/cl_ext_xilinx.h unavailable; advertising vAddr=0\n");
	return 0;
#endif
}

TreeDevice tree_device_setup(std::string const &binaryFile, TreeInput &input)
{
	TreeDevice dev;
	cl_int err;

	setup_ocl(binaryFile, dev.context, dev.device, dev.program, dev.krnl,
			  dev.q);
	dev.rdma_landing.resize(RDMA_LANDING_SLOTS);
	OCL_CHECK(err, dev.buffer_memory = cl::Buffer(
					   dev.context,
					   CL_MEM_USE_HOST_PTR | CL_MEM_READ_WRITE,
					   sizeof(Node) * input.memory.size(), input.memory.data(), &err));
	OCL_CHECK(err, dev.buffer_rdma = cl::Buffer(
					   dev.context,
					   CL_MEM_USE_HOST_PTR | CL_MEM_READ_WRITE,
					   sizeof(Node) * dev.rdma_landing.size(), dev.rdma_landing.data(), &err));
	// A buffer gets its memory-bank index from the kernel argument it is
	// bound to, and device residence is allocated lazily on first use.
	// Bind and migrate here so the buffer has a queryable device address
	// before the bootstrap; run_kernel re-binds the same arg later.
	OCL_CHECK(err, err = dev.krnl.setArg(1, dev.buffer_memory));
	OCL_CHECK(err, err = dev.krnl.setArg(11, dev.buffer_rdma));
	OCL_CHECK(err, err = dev.q.enqueueMigrateMemObjects(
					   {dev.buffer_memory, dev.buffer_rdma}, 0));
	dev.q.finish();
	dev.memory_vaddr = device_address(dev.buffer_memory, dev.device);
	return dev;
}

//! @param quiet  benchmark batches: no per-launch progress/timing prints and
//!               no LAUNCH_PROBE run (it would add an empty krnl_1 call per
//!               batch to the profile summary)
//! @return wall-clock enqueueTask-to-finish time of the run, in ms
static double run_kernel(
	cl::Context &context,
	cl::Kernel &krnl1,
	cl::CommandQueue &q,
	cl::Buffer &buffer_memory,
	cl::Buffer &buffer_resp_in,
	bptr_t &root,
	std::vector<Request, aligned_allocator<Request>> &requests,
	std::vector<Response, aligned_allocator<Response>> &responses,
	const RdmaConfig &rdma,
	bool quiet)
{
	constexpr int FROM_HOST_FLAGS = 0;
	cl_int err;
	// Wall-clock, not clock(): clock() is process CPU time, and how much of
	// that q.finish() burns depends on whether XRT busy-polls or sleeps on
	// the completion interrupt, not on how long the kernel ran.
	using wall = std::chrono::steady_clock;
	wall::time_point t0;
	double htod_ms, dtoh_ms, comp_ms;
	auto ms_since = [](wall::time_point t) {
		return std::chrono::duration<double, std::milli>(wall::now() - t).count();
	};

	// The kernel only needs this node's connection-table lookup key. Passing
	// it as a scalar avoids a separate AXI read before the first RDMA command.
	const int local_qpn = rdma.qpn_table[rdma.my_node_id];

	// BUFFERS (buffer_memory was created before bootstrap; see
	// tree_device_setup)
	OCL_CHECK(err, cl::Buffer buffer_root(
					   context,
					   CL_MEM_USE_HOST_PTR | CL_MEM_READ_WRITE,
					   sizeof(bptr_t), &root, &err));
	OCL_CHECK(err, cl::Buffer buffer_requests(
					   context,
					   CL_MEM_USE_HOST_PTR | CL_MEM_READ_ONLY,
					   sizeof(Request) * requests.size(), requests.data(), &err));
	OCL_CHECK(err, cl::Buffer buffer_responses(
					   context,
					   CL_MEM_USE_HOST_PTR | CL_MEM_READ_WRITE,
					   sizeof(Response) * responses.size(), responses.data(), &err));
	// KERNEL ARGS (must match krnl() parameter order)
	int loop_max = 6 * (int)requests.size();
	int op_max = static_cast<int>(requests.size());
	OCL_CHECK(err, err = krnl1.setArg(0, buffer_root));
	OCL_CHECK(err, err = krnl1.setArg(1, buffer_memory));
	OCL_CHECK(err, err = krnl1.setArg(2, buffer_requests));
	OCL_CHECK(err, err = krnl1.setArg(3, buffer_responses));
	OCL_CHECK(err, err = krnl1.setArg(4, loop_max));
	OCL_CHECK(err, err = krnl1.setArg(5, op_max));
	OCL_CHECK(err, err = krnl1.setArg(6, true));
	OCL_CHECK(err, err = krnl1.setArg(7, (uint8_t)rdma.my_node_id));
	OCL_CHECK(err, err = krnl1.setArg(8, local_qpn));
	// Args 9/10 are the AXIS streams (m_axis_tx_meta, s_axis_completion):
	// stream-connected in the xclbin, never set from the host.
	OCL_CHECK(err, err = krnl1.setArg(11, buffer_resp_in));
	// SEARCH_CLIENTS: concurrent searches (the paper's client count) for a
	// throughput-vs-clients sweep without rebuilding. Unset or 0 = all lanes;
	// the kernel clamps out-of-range values to its SEARCH_WINDOW.
	const char *clients_env = getenv("SEARCH_CLIENTS");
	const int clients = clients_env != nullptr ? std::atoi(clients_env) : 0;
	OCL_CHECK(err, err = krnl1.setArg(12, clients));
	if (!quiet)
		printf("Search clients : %d%s\n", clients, clients == 0 ? " (all lanes)" : "");

	// HOST -> DEVICE
	if (!quiet) std::cout << "HOST -> DEVICE" << std::endl;
	t0 = wall::now();
	OCL_CHECK(err, err = q.enqueueMigrateMemObjects(
					   {buffer_root, buffer_memory, buffer_requests},
					   FROM_HOST_FLAGS));
	q.finish();
	htod_ms = ms_since(t0);

	// Optional: measure XRT launch + completion overhead with an empty run.
	// A request buffer holding one NOP makes sm_ramstream_req stop at once
	// and the dataflow drains in a few hundred cycles, so this wall time is
	// almost entirely XRT. Subtract it from "Computation" for kernel time.
	const char *launch_probe = getenv("LAUNCH_PROBE");
	if (!quiet && launch_probe != nullptr && std::strcmp(launch_probe, "1") == 0) {
		std::vector<Request, aligned_allocator<Request>> nop(1);
		nop[0].opcode = NOP;
		OCL_CHECK(err, cl::Buffer buffer_nop(
					   context,
					   CL_MEM_USE_HOST_PTR | CL_MEM_READ_ONLY,
					   sizeof(Request), nop.data(), &err));
		OCL_CHECK(err, err = krnl1.setArg(2, buffer_nop));
		OCL_CHECK(err, err = krnl1.setArg(5, 1));
		OCL_CHECK(err, err = q.enqueueMigrateMemObjects({buffer_nop}, FROM_HOST_FLAGS));
		q.finish();
		t0 = wall::now();
		OCL_CHECK(err, err = q.enqueueTask(krnl1));
		q.finish();
		printf("Launch probe   : %lf ms (empty kernel run, XRT overhead)\n", ms_since(t0));
		OCL_CHECK(err, err = krnl1.setArg(2, buffer_requests));
		OCL_CHECK(err, err = krnl1.setArg(5, op_max));
	}

	// RUN
	if (!quiet) std::cout << "STARTING KERNEL(S)" << std::endl;
	t0 = wall::now();
	OCL_CHECK(err, err = q.enqueueTask(krnl1));
	q.finish();
	comp_ms = ms_since(t0);
	if (!quiet) std::cout << "KERNEL(S) FINISHED" << std::endl;

	// DEVICE -> HOST (root can be updated by the kernel on tree splits)
	if (!quiet) std::cout << "HOST <- DEVICE" << std::endl;
	t0 = wall::now();
	OCL_CHECK(err, err = q.enqueueMigrateMemObjects(
					   {buffer_root, buffer_memory, buffer_responses},
					   CL_MIGRATE_MEM_OBJECT_HOST));
	q.finish();
	dtoh_ms = ms_since(t0);

	if (!quiet) {
		printf("Host -> Device : %lf ms\n", htod_ms);
		printf("Device -> Host : %lf ms\n", dtoh_ms);
		printf("Computation    : %lf ms (wall clock, enqueueTask to finish)\n", comp_ms);
	}
	return comp_ms;
}

TreeOutput run_fpga_tree(TreeDevice &dev, TreeInput &input,
						 const RdmaConfig &rdma, bool quiet, double *comp_ms)
{
	TreeOutput output(input.memory.size());
	output.responses.resize(input.requests.size(), {.opcode = NOP});

	const double ms = run_kernel(
		dev.context, dev.krnl, dev.q, dev.buffer_memory,
		dev.buffer_rdma, input.root, input.requests, output.responses, rdma,
		quiet);
	if (comp_ms != nullptr) *comp_ms = ms;
	memcpy(output.memory.data(), input.memory.data(), input.memory.size() * sizeof(Node));
	output.root = input.root; // root may have been updated by splits

	return output;
}
