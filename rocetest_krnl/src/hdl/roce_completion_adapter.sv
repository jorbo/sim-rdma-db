`timescale 1ns / 1ps
`default_nettype none

// One completion token per landed RDMA payload: the address the payload was
// written to.
//
// The DataMover reports each finished landing write with a status beat that
// identifies it only by a 4-bit tag. The kernel has to know which landing
// slot was filled, and it has more than 16 of them. The DataMover executes
// its write commands strictly in the order it receives them, so the address
// of each command is queued here as it is issued and paired with the
// status beat that follows.
//
// The command stream is only observed, never stalled: LOG2_DEPTH must cover
// every landing write that can be outstanding (the kernel's
// RDMA_LANDING_SLOTS, plus one host-issued operation).
module roce_completion_adapter #(
  parameter integer COMPLETION_WIDTH = 32,
  parameter integer LOG2_DEPTH = 7
) (
  input  wire                                clk,
  input  wire                                rst_n,
  // Landing write command accepted this cycle, and its address
  input  wire                                cmd_fire,
  input  wire [COMPLETION_WIDTH-1:0]         cmd_addr,
  // DataMover S2MM status: one beat per finished write command
  input  wire                                status_valid,
  output wire                                status_ready,
  output wire                                completion_valid,
  input  wire                                completion_ready,
  output wire [COMPLETION_WIDTH-1:0]         completion_data,
  output wire [(COMPLETION_WIDTH/8)-1:0]     completion_keep,
  output wire                                completion_last
);

reg [COMPLETION_WIDTH-1:0] addr_mem [0:(1<<LOG2_DEPTH)-1];
reg [LOG2_DEPTH:0]         wr_ptr;
reg [LOG2_DEPTH:0]         rd_ptr;

wire empty = (wr_ptr == rd_ptr);
wire pop   = status_valid & status_ready;

always @(posedge clk) begin
  if (~rst_n) begin
    wr_ptr <= '0;
    rd_ptr <= '0;
  end else begin
    if (cmd_fire) wr_ptr <= wr_ptr + 1'b1;
    if (pop)      rd_ptr <= rd_ptr + 1'b1;
  end
  if (cmd_fire) addr_mem[wr_ptr[LOG2_DEPTH-1:0]] <= cmd_addr;
end

// A status always follows its command, so `empty` only gates the reset state.
assign completion_valid = status_valid & ~empty;
assign status_ready     = completion_ready & ~empty;
assign completion_data  = addr_mem[rd_ptr[LOG2_DEPTH-1:0]];
assign completion_keep  = {(COMPLETION_WIDTH/8){1'b1}};
assign completion_last  = 1'b1;

endmodule

`default_nettype wire
