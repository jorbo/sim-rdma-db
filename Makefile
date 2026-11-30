#
# Copyright 2019-2021 Xilinx, Inc.
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#     http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
# makefile-generator v1.0.3
#

SHELL := /bin/bash

############################## Help Section ##############################
.PHONY: help

help::
	$(ECHO) "Makefile Usage:"
	$(ECHO) "  make all TARGET=<sw_emu/hw_emu/hw> PLATFORM=<FPGA platform> HOST_ARCH=<aarch32/aarch64/x86> EDGE_COMMON_SW=<rootfs and kernel image path>"
	$(ECHO) "      Command to generate the design for specified Target and Shell."
	$(ECHO) ""
	$(ECHO) "  make clean "
	$(ECHO) "      Command to remove the generated non-hardware files."
	$(ECHO) ""
	$(ECHO) "  make cleanall"
	$(ECHO) "      Command to remove all the generated files."
	$(ECHO) ""
	$(ECHO) "  make test PLATFORM=<FPGA platform>"
	$(ECHO) "      Command to run the application. This is same as 'run' target but does not have any makefile dependency."
	$(ECHO) ""
	$(ECHO) "  make sd_card TARGET=<sw_emu/hw_emu/hw> PLATFORM=<FPGA platform> HOST_ARCH=<aarch32/aarch64/x86> EDGE_COMMON_SW=<rootfs and kernel image path>"
	$(ECHO) "      Command to prepare sd_card files."
	$(ECHO) ""
	$(ECHO) "  make run TARGET=<sw_emu/hw_emu/hw> PLATFORM=<FPGA platform> HOST_ARCH=<aarch32/aarch64/x86> EDGE_COMMON_SW=<rootfs and kernel image path>"
	$(ECHO) "      Command to run application in emulation."
	$(ECHO) ""
	$(ECHO) "  make build TARGET=<sw_emu/hw_emu/hw> PLATFORM=<FPGA platform> HOST_ARCH=<aarch32/aarch64/x86> EDGE_COMMON_SW=<rootfs and kernel image path>"
	$(ECHO) "      Command to build xclbin application."
	$(ECHO) ""
	$(ECHO) "  make host HOST_ARCH=<aarch32/aarch64/x86> EDGE_COMMON_SW=<rootfs and kernel image path>"
	$(ECHO) "      Command to build host application."
	$(ECHO) "      By default, HOST_ARCH=x86. HOST_ARCH and EDGE_COMMON_SW are required for SoC shells. Please download and use the pre-built image from - "
	$(ECHO) "      https://www.xilinx.com/support/download/index.html/content/xilinx/en/downloadNav/embedded-platforms.html"
	$(ECHO) ""

############################## Setting up Project Variables ##############################
# Points to top directory of Git repository
MK_PATH := $(abspath $(lastword $(MAKEFILE_LIST)))
COMMON_REPO ?= $(shell bash -c 'export MK_PATH=$(MK_PATH); echo $${MK_PATH}')
PWD = $(shell readlink -f .)
XF_PROJ_ROOT = $(shell readlink -f $(COMMON_REPO))

TARGET := hw
HOST_ARCH := x86
SYSROOT :=

SERVER ?= 0
ifeq ($(filter $(SERVER),0 1),)
$(error SERVER must be 0 (table node) or 1 (head node), got '$(SERVER)')
endif
CONFIG_FILE := config.server$(SERVER).cfg
# Emulation defaults to the stub config (no rocetest/cmac — their sim models
# crash xsim at init). Set FULL_EMU=1 to emulate the full network stack.
ifneq ($(TARGET), hw)
ifneq ($(FULL_EMU), 1)
CONFIG_FILE := config.hwemu.cfg
endif
endif

include ./utils.mk

XSA :=
ifneq ($(PLATFORM), )
XSA := $(call device2xsa, $(PLATFORM))
endif
TEMP_DIR := ./_x.$(TARGET).$(XSA).server$(SERVER)
BUILD_DIR := ./build_dir.$(TARGET).$(XSA).server$(SERVER)
IP_REPO := $(abspath build/iprepo)
export IPREPO_DIR := $(IP_REPO)
# SoC variables
RUN_APP_SCRIPT = ./run_app.sh
PACKAGE_OUT = ./package.$(TARGET).server$(SERVER)

LAUNCH_EMULATOR = $(PACKAGE_OUT)/launch_$(TARGET).sh
RESULT_STRING = TEST PASSED

VPP := v++
VPP_PFLAGS :=
CMD_ARGS = $(BUILD_DIR)/krnl.xclbin
SDCARD := sd_card

include ./opencl.mk
# Tree geometry, compiled into the host, the HLS kernel and its testbench
# alike. Default: the toy tree (4 keys per 64-byte node, 22 keys, built by
# kernel inserts) that the HLS tests are written for.
#   PAPER=1  index of Ziegler et al. (SIGMOD'19, table 1): 1024-byte nodes
#            with fanout 42, bulk-loaded on the host (host/bulk.cpp) with
#            10M keys = 5 node reads per lookup, as for the paper's 100M.
#            The tree (250000 nodes) fills one 256 MB HBM bank. Search-only
#            kernel; HLS runs the remote-search tests only.
# Both servers and both hosts must be built with the same setting.
PAPER ?= 0
ifeq ($(PAPER), 1)
TREE_DEFS := -DTREE_ORDER=42 -DNODE_SIZE=1024 -DMAX_NODES_PER_LEVEL=240000 \
	-DMEM_SIZE=250000 -DBULK_KEYS=10000000 -DSEARCH_ONLY
endif
# Rewritten only when TREE_DEFS changes: host objects and krnl.xo depend on
# it, so switching PAPER rebuilds them instead of mixing node sizes.
TREE_STAMP := build/.tree-defs
.PHONY: FORCE
$(TREE_STAMP): FORCE
	@mkdir -p $(dir $@)
	@echo '$(TREE_DEFS)' | cmp -s - $@ || echo '$(TREE_DEFS)' > $@
HLS_CMAKE_ARGS = -DIPREPO_DIR=$(IP_REPO) -DDATA_WIDTH=64 -DDEFS="-DHLS $(TREE_DEFS)"

CFLAGS += $(opencl_CFLAGS) -Wall -O0 -g -DFPGA $(TREE_DEFS)
CXXFLAGS += $(opencl_CXXFLAGS) -Wall -O0 -g -std=c++1y -DFPGA $(TREE_DEFS)
LDFLAGS += $(opencl_LDFLAGS)

INCLUDES = ./include

########################## Checking if PLATFORM in whitelist #######################
PLATFORM_BLOCKLIST += nodma
############################## Setting up Host Variables ##############################
#Include Required Host Source Files
HOST_SRCS_CPP += $(wildcard host/*.cpp)
HOST_SRCS_C += $(wildcard host/*.c)
HOST_OBJS += $(subst .cpp,.o,$(HOST_SRCS_CPP)) $(subst .c,.o,$(HOST_SRCS_C))
# Host compiler global settings
CXXFLAGS += -fmessage-length=0 -I$(INCLUDES)
LDFLAGS += -lrt -lstdc++

ifneq ($(HOST_ARCH), x86)
	LDFLAGS += --sysroot=$(SYSROOT)
endif

############################## Setting up Kernel Variables ##############################
# Kernel compiler global settings
VPP_FLAGS += -t $(TARGET) --platform $(PLATFORM) --save-temps -I$(INCLUDES) --config $(CONFIG_FILE) -DHLS
ifneq ($(TARGET), hw)
	VPP_FLAGS += -g
endif

# Optional link-time instrumentation, hardware builds only. Both default off
# so the plain build is the performance build; the config.server*.cfg files
# carry no [profile] or [debug] section.
#   PROFILE=1  XRT profile monitors on every compute unit (needed for the
#              "Compute Unit Utilization" table in summary.csv)
#   ILA=1      System ILA on each interface in ILA_PROBES (space separated
#              <cu>:<interface> list)
# Make does not relink when these change; use scripts/rebuild-hw.sh, which
# forces a relink, e.g. `scripts/rebuild-hw.sh --server 1 -- PROFILE=1`.
PROFILE ?= 0
ILA ?= 0
ILA_PROBES ?= krnl_1:M_AXIS_TX_META
ifeq ($(TARGET), hw)
ifeq ($(PROFILE), 1)
VPP_LDFLAGS += --profile.exec all:all
endif
ifeq ($(ILA), 1)
VPP_LDFLAGS += $(foreach p,$(ILA_PROBES),--debug.chipscope $(p))
endif
endif
# Name of kernel function
KRNL := krnl


EXECUTABLE = ./host_exe
EMCONFIG_DIR = $(TEMP_DIR)
EMU_DIR = $(SDCARD)/data/emulation

############################## Declaring Binary Containers ##############################
BINARY_CONTAINERS += $(BUILD_DIR)/krnl.xclbin
#BINARY_CONTAINER_krnl_OBJS += $(TEMP_DIR)/krnl.xo

############################## Setting Targets ##############################
CP = cp -rf

.PHONY: all clean cleanall docs emconfig
all: check-platform check-device check-vitis $(EXECUTABLE) $(BINARY_CONTAINERS) emconfig sd_card

.PHONY: host
host: $(EXECUTABLE)

.PHONY: build
build: check-vitis check-device $(IP_REPO)/krnl.xo $(BINARY_CONTAINERS)

.PHONY: xclbin
xclbin: build

############################## installip — package all .xo into $(IP_REPO) ##############################
.PHONY: installip installip-hls installip-rocetest installip-cmac
installip: installip-hls installip-rocetest installip-cmac

# 1) HLS IPs: krnl + fpga-network-stack submodules (arp, toe, udp, rocev2, hash_table, ...)
installip-hls:
	mkdir -p build $(IP_REPO)
	cd build && cmake .. $(HLS_CMAKE_ARGS)
	$(MAKE) -C build installip

############################## HLS cosim — run RTL co-sim against the krnl HLS testbench ##############################
# Requires a prior `make installip-hls` (or any csynth) so the RTL is present
# in the krnl HLS project. Fails fast if the TB writes "Error:" to stdout, so
# tests should print "Status: ..." messages instead.
.PHONY: cosim cosim-krnl csim-krnl test-roce-setup test-roce-completion test-roce-hostop test-roce-rdma
cosim cosim-krnl:
	mkdir -p build
	cd build && cmake .. $(HLS_CMAKE_ARGS)
	$(MAKE) -C build cosim.krnl

csim-krnl:
	mkdir -p build
	cd build && cmake .. $(HLS_CMAKE_ARGS)
	$(MAKE) -C build csim.krnl

test-roce-setup:
	mkdir -p build
	iverilog -g2012 -s tb_roce_setup_control \
		-o build/tb_roce_setup_control \
		rocetest_krnl/src/hdl/roce_setup_control.sv \
		rocetest_krnl/test/tb_roce_setup_control.sv
	vvp build/tb_roce_setup_control

test-roce-hostop:
	mkdir -p build
	iverilog -g2012 -s tb_roce_host_op \
		-o build/tb_roce_host_op \
		rocetest_krnl/src/hdl/roce_host_op.sv \
		rocetest_krnl/test/tb_roce_host_op.sv
	vvp build/tb_roce_host_op

test-roce-completion:
	mkdir -p build
	iverilog -g2012 -s tb_roce_completion_adapter \
		-o build/tb_roce_completion_adapter \
		rocetest_krnl/src/hdl/roce_completion_adapter.sv \
		rocetest_krnl/test/tb_roce_completion_adapter.sv
	vvp build/tb_roce_completion_adapter

# Full source-controlled HLS regression: APP_READ -> network response ->
# external DMA landing write and responder DMA. Run test-roce-completion
# separately on machines with Icarus Verilog installed.
# Requires Vitis/Vivado HLS and therefore runs on Wolverine, not this dev shell.
test-roce-rdma:
	mkdir -p build
	cd build && cmake .. $(HLS_CMAKE_ARGS)
	$(MAKE) -C build csim.rocev2

# 2) rocetest_krnl RTL kernel — packaged via Vivado Tcl
installip-rocetest:
	mkdir -p $(IP_REPO)
	IPREPOPATH=$(IP_REPO) vivado -mode batch \
		-source rocetest_krnl/package_rocetest_krnl.tcl \
		-tclargs rocetest_krnl xcu280-fsvh2892-2L-e
	cp rocetest_krnl.xo $(IP_REPO)/ 2>/dev/null || cp packaged_kernel_rocetest_krnl/*.xo $(IP_REPO)/rocetest_krnl.xo

# 3) cmac_krnl RTL kernel — packaged via Vivado Tcl
installip-cmac:
	mkdir -p $(IP_REPO)
	IPREPOPATH=$(IP_REPO) vivado -mode batch \
		-source cmac_krnl/package_cmac_krnl.tcl \
		-tclargs cmac_krnl xcu280-fsvh2892-2L-e
	cp cmac_krnl.xo $(IP_REPO)/ 2>/dev/null || cp packaged_kernel_cmac_krnl/*.xo $(IP_REPO)/cmac_krnl.xo

# Rebuild each .xo when its sources change, not only when it is missing.
# Without source deps a stale .xo in iprepo gets linked silently.
NETWORK_HLS_SRCS := $(shell find fpga-network-stack/hls -type f \
		\( -name '*.cpp' -o -name '*.hpp' -o -name 'CMakeLists.txt' \
		-o -name 'make.tcl.in' -o -name '*_config.hpp.in' \))

$(IP_REPO)/krnl.xo: $(wildcard krnl/hls/*.cpp) $(wildcard krnl/hls/*.hpp) \
		$(wildcard krnl/core/*.c) $(wildcard krnl/core/*.h) \
		$(NETWORK_HLS_SRCS) CMakeLists.txt fpga-network-stack/CMakeLists.txt \
		$(TREE_STAMP)
	$(MAKE) installip-hls

$(IP_REPO)/rocetest_krnl.xo: $(IP_REPO)/krnl.xo \
		$(wildcard rocetest_krnl/src/hdl/*) \
		rocetest_krnl/package_rocetest_krnl.tcl rocetest_krnl/rocetest_krnl.xml
	$(MAKE) installip-rocetest

$(IP_REPO)/cmac_krnl.xo: $(wildcard cmac_krnl/src/hdl/*) \
		cmac_krnl/package_cmac_krnl.tcl cmac_krnl/cmac_krnl.xml
	$(MAKE) installip-cmac

############################## Setting Rules for Binary Containers (Building Kernels) ##############################
# All .xo's come from $(IP_REPO), staged by `make installip`.
# Emulation stub builds swap rocetest/cmac for roce_stub (compiled directly
# by v++ — no installip step needed for it).
ifeq ($(CONFIG_FILE), config.hwemu.cfg)
BINARY_CONTAINER_krnl_OBJS := \
	$(IP_REPO)/krnl.xo \
	$(TEMP_DIR)/roce_stub.xo
else
BINARY_CONTAINER_krnl_OBJS := \
	$(IP_REPO)/krnl.xo \
	$(IP_REPO)/rocetest_krnl.xo \
	$(IP_REPO)/cmac_krnl.xo
endif

$(TEMP_DIR)/roce_stub.xo: krnl/hls/roce-stub.cpp krnl/hls/rdma.hpp
	mkdir -p $(TEMP_DIR)
	$(VPP) $(VPP_FLAGS) -c -k roce_stub --temp_dir $(TEMP_DIR) -o'$@' $<

$(BUILD_DIR)/krnl.xclbin: $(BINARY_CONTAINER_krnl_OBJS)
	mkdir -p $(BUILD_DIR)
ifeq ($(HOST_ARCH), x86)
	$(VPP) $(VPP_FLAGS) -l $(VPP_LDFLAGS) --user_ip_repo_paths $(IP_REPO) --temp_dir $(TEMP_DIR) -o'$(BUILD_DIR)/krnl.link.xclbin' $(+)
	$(VPP) -p $(BUILD_DIR)/krnl.link.xclbin -t $(TARGET) --platform $(PLATFORM) --package.out_dir $(PACKAGE_OUT) -o $(BUILD_DIR)/krnl.xclbin
else
	$(VPP) $(VPP_FLAGS) -l $(VPP_LDFLAGS) --user_ip_repo_paths $(IP_REPO) --temp_dir $(TEMP_DIR) -o'$(BUILD_DIR)/krnl.xclbin' $(+)
endif

############################## Setting Rules for Host (Building Host Executable) ##############################
%.o: %.c
	$(CC) -c $(CFLAGS) -MMD -MP -o $@ $<
%.o: %.cpp
	$(CXX) -c $(CXXFLAGS) -MMD -MP -o $@ $<
# Header deps: a stale object with the old sizeof(Node) corrupts the heap.
-include $(HOST_OBJS:.o=.d)
$(HOST_OBJS): $(TREE_STAMP)
$(EXECUTABLE): $(HOST_OBJS) | check-xrt
	$(CXX) -o $@ $^ $(CXXFLAGS) $(LDFLAGS)

emconfig:$(EMCONFIG_DIR)/emconfig.json
$(EMCONFIG_DIR)/emconfig.json:
	emconfigutil --platform $(PLATFORM) --od $(EMCONFIG_DIR)

############################## Setting Essential Checks and Running Rules ##############################
run: all
ifeq ($(TARGET),$(filter $(TARGET),sw_emu hw_emu))
ifeq ($(HOST_ARCH), x86)
	$(CP) $(EMCONFIG_DIR)/emconfig.json .
	XCL_EMULATION_MODE=$(TARGET) $(EXECUTABLE) $(CMD_ARGS)
else
	$(LAUNCH_EMULATOR) -run-app $(RUN_APP_SCRIPT) | tee run_app.log; exit $${PIPESTATUS[0]}
endif
else
ifeq ($(HOST_ARCH), x86)
	$(EXECUTABLE) $(CMD_ARGS)
endif
endif


.PHONY: test
test: $(EXECUTABLE)
ifeq ($(TARGET),$(filter $(TARGET),sw_emu hw_emu))
ifeq ($(HOST_ARCH), x86)
	XCL_EMULATION_MODE=$(TARGET) $(EXECUTABLE) $(CMD_ARGS)
else
	$(LAUNCH_EMULATOR) -run-app $(RUN_APP_SCRIPT) | tee run_app.log; exit $${PIPESTATUS[0]}
endif
else
ifeq ($(HOST_ARCH), x86)
	$(EXECUTABLE) $(CMD_ARGS)
else
	$(ECHO) "Please copy the content of sd_card folder and data to an SD Card and run on the board"
endif
endif


############################## Preparing sdcard ##############################
sd_card: $(BINARY_CONTAINERS) $(EXECUTABLE) gen_run_app
ifneq ($(HOST_ARCH), x86)
	$(VPP) $(VPP_PFLAGS) -p $(BUILD_DIR)/krnl_vadd.xclbin -t $(TARGET) --platform $(PLATFORM) --package.out_dir $(PACKAGE_OUT) --package.rootfs $(EDGE_COMMON_SW)/rootfs.ext4 --package.sd_file $(SD_IMAGE_FILE) --package.sd_file xrt.ini --package.sd_file $(RUN_APP_SCRIPT) --package.sd_file $(EXECUTABLE) -o krnl_vadd.xclbin
endif

############################## Cleaning Rules ##############################
# Cleaning stuff
clean:
	-$(RMDIR) $(EXECUTABLE) $(XCLBIN)/{*sw_emu*,*hw_emu*}
	-$(RMDIR) profile_* TempConfig system_estimate.xtxt *.rpt *.csv
	-$(RMDIR) krnl/*.ll *v++* .Xil emconfig.json dltmp* xmltmp* *.log *.jou *.wcfg *.wdb
	-$(RMDIR) $(HOST_OBJS) $(HOST_OBJS:.o=.d)

cleanall: clean
	-$(RMDIR) build_dir* sd_card*
	-$(RMDIR) package.*
	-$(RMDIR) _x* *xclbin.run_summary qemu-memory-_* emulation _vimage pl* start_simulation.sh *.xclbin
	-$(RMDIR) build/iprepo build/CMakeFiles build/CMakeCache.txt build/Makefile build/cmake_install.cmake
	-$(RMDIR) rocetest_krnl/tmp_kernel_pack_* rocetest_krnl/*.xo rocetest_krnl/*.log rocetest_krnl/*.jou
	-$(RMDIR) cmac_krnl/tmp_kernel_pack_* cmac_krnl/*.xo cmac_krnl/*.log cmac_krnl/*.jou
