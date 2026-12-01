#pragma once

#include <hls_stream.h>
#include <ap_int.h>
#include <ap_axi_sdata.h>
#include "landing.hpp"

//! Maximum number of remote nodes the HLS kernel can address via RDMA
#define MAX_KRNL_NODES 16u
//! One beat of the landing memory port: nodes are read from it by the word.
typedef ap_uint<512> landing_word_t;
#define SEARCH_WINDOW      64  // lanes of sm_search = most concurrent searches (paper clients); a power of two, the lane ring wraps on it
#ifndef SEARCH_NODE_CACHE
#define SEARCH_NODE_CACHE  0   // 1: cache remote inner nodes (paper appendix A.4); 0: pure fine-grained
#endif
#define NODE_CACHE_SIZE    64  // remote inner nodes kept by sm_search (power of two, see cache_idx_t)
#if SEARCH_WINDOW > RDMA_LANDING_SLOTS
#error "SEARCH_WINDOW must not exceed RDMA_LANDING_SLOTS: every search can have a read in flight"
#endif


typedef ap_axiu<512, 0, 0, 0> pkt512;
typedef ap_axiu<256, 0, 0, 0> pkt256;
typedef ap_axiu<128, 0, 0, 0> pkt128;
typedef ap_axiu<64, 0, 0, 0> pkt64;
typedef ap_axiu<32, 0, 0, 0> pkt32;
typedef ap_axiu<16, 0, 0, 0> pkt16;
typedef ap_axiu<8, 0, 0, 0> pkt8;

//! @brief One-sided RDMA read operation
void rdma_read(
	//! Local Queue Pair Number
	int s_axi_lqpn,
	//! Local address to write to
	ap_uint<64> s_axi_laddr,
	//! Remote address to read from
	ap_uint<64> s_axi_raddr,
	//! Length in bytes of the data to read
	int s_axi_len,
	//! Carries opcode for the network kernel
	hls::stream<pkt256> &m_axis_tx_meta);

//! @brief One-sided RDMA write operation
void rdma_write(
	//! Local Queue Pair Number
	int s_axi_lqpn,
	//! Local address to read from
	ap_uint<64> s_axi_laddr,
	//! Remote address to write to
	ap_uint<64> s_axi_raddr,
	//! Length in bytes of the data to write
	int s_axi_len,
	//! Value to write
	ap_uint<64> write_value,
	//! Opcode for the network kernel
	hls::stream<pkt256> &m_axis_tx_meta,
	//! Data stream for the network kernel
	hls::stream<pkt64> &m_axis_tx_data);

void rdma_write_through(
	//! Local Queue Pair Number
	int s_axi_lqpn,
	//! Local address to read from
	ap_uint<64> s_axi_laddr,
	//! Remote address to write to
	ap_uint<64> s_axi_raddr,
	//! Length in bytes of the data to read
	int s_axi_len,
	//! Value to write
	ap_uint<64> write_value,
	//! Opcode for the network kernel
	hls::stream<pkt256> &m_axis_tx_meta,
	//! Data stream for the network kernel
	hls::stream<pkt64> &m_axis_tx_data);

//! @brief Build the tx_meta beat for a one-sided RDMA read of a BRAM/HBM
//!        landing pad, without writing it to a stream.
//!
//! Exposed so a caller that must sequence the write against a blocking
//! read on another stream (see fetch_node in sm-search.cpp) can issue the
//! write itself inside a PROTOCOL region. rdma_bram_read() uses the same
//! builder, so the two paths cannot drift apart.
inline pkt256 rdma_bram_read_meta(
	int s_axi_lqpn,
	ap_uint<64> s_axi_laddr,
	ap_uint<64> s_axi_raddr,
	int s_axi_len)
{
#pragma HLS inline
	pkt256 tx_meta = {};
	tx_meta.keep = 0x000fffff;
	tx_meta.strb = 0x000fffff;
	tx_meta.last = 1;
	/*RDMA OP*/
	tx_meta.data.range(2, 0) = 0x00000000;
	/*lQPN*/
	tx_meta.data.range(26, 3) = s_axi_lqpn;
	/*lAddr*/
	tx_meta.data.range(74, 27) = s_axi_laddr;
	/*rAddr*/
	tx_meta.data.range(122, 75) = s_axi_raddr;
	/*len*/
	tx_meta.data.range(154, 123) = s_axi_len;
	return tx_meta;
}

void rdma_bram_read(
	//! Local Queue Pair Number
	int s_axi_lqpn,
	//! Local address to write to
	ap_uint<64> s_axi_laddr,
	//! Remote address to read from
	ap_uint<64> s_axi_raddr,
	//! Length in bytes of the data to read
	int s_axi_len,
	//! Opcode for the network kernel
	hls::stream<pkt256> &m_axis_tx_meta);

void rdma_bram_write(
	//! Local Queue Pair Number
	int s_axi_lqpn,
	//! Local address to read from
	ap_uint<64> s_axi_laddr,
	//! Remote address to write to
	ap_uint<64> s_axi_raddr,
	//! Length in bytes of the data to read
	int s_axi_len,
	//! Value to write
	ap_uint<64> write_value,
	//! Opcode for the network kernel
	hls::stream<pkt256> &m_axis_tx_meta,
	//! Data stream for the network kernel
	hls::stream<pkt64> &m_axis_tx_data);
