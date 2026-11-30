`timescale 1ns / 1ps

module tb_roce_completion_adapter;

reg         clk = 1'b0;
reg         rst_n = 1'b0;
reg         cmd_fire = 1'b0;
reg  [31:0] cmd_addr = 32'h0;
reg         status_valid = 1'b0;
wire        status_ready;
wire        completion_valid;
reg         completion_ready = 1'b0;
wire [31:0] completion_data;
wire [3:0]  completion_keep;
wire        completion_last;

integer status_handshakes = 0;
integer completion_handshakes = 0;
integer i;

always #5 clk = ~clk;

always @(posedge clk) begin
  if (status_valid && status_ready)
    status_handshakes <= status_handshakes + 1;
  if (completion_valid && completion_ready)
    completion_handshakes <= completion_handshakes + 1;
end

roce_completion_adapter #(
  .COMPLETION_WIDTH(32),
  .LOG2_DEPTH(7)
) dut (
  .clk(clk),
  .rst_n(rst_n),
  .cmd_fire(cmd_fire),
  .cmd_addr(cmd_addr),
  .status_valid(status_valid),
  .status_ready(status_ready),
  .completion_valid(completion_valid),
  .completion_ready(completion_ready),
  .completion_data(completion_data),
  .completion_keep(completion_keep),
  .completion_last(completion_last)
);

task issue(input [31:0] addr);
  begin
    @(negedge clk);
    cmd_fire = 1'b1;
    cmd_addr = addr;
    @(negedge clk);
    cmd_fire = 1'b0;
  end
endtask

// Present one status beat and wait until it is taken; check the token.
task complete(input [31:0] expected);
  begin
    @(negedge clk);
    status_valid = 1'b1;
    #1;
    if (!completion_valid)
      $fatal(1, "no completion for a pending status");
    if (completion_data !== expected || completion_keep !== 4'hf || !completion_last)
      $fatal(1, "completion token %h, expected %h", completion_data, expected);
    @(negedge clk);
    status_valid = 1'b0;
  end
endtask

initial begin
  repeat (2) @(posedge clk);
  @(negedge clk);
  rst_n = 1'b1;

  // No command issued: a status must not produce a token.
  status_valid = 1'b1;
  completion_ready = 1'b1;
  #1;
  if (completion_valid || status_ready)
    $fatal(1, "completion produced with no command outstanding");
  status_valid = 1'b0;

  // Backpressure must hold the DataMover status without losing or accepting it.
  issue(32'h0000_0400);
  completion_ready = 1'b0;
  @(negedge clk);
  status_valid = 1'b1;
  @(posedge clk);
  #1;
  if (!completion_valid || status_ready)
    $fatal(1, "status was accepted while completion output was stalled");
  if (completion_data !== 32'h0000_0400)
    $fatal(1, "completion payload is not the command address");
  if (status_handshakes !== 0 || completion_handshakes !== 0)
    $fatal(1, "a handshake occurred under backpressure");

  // Releasing backpressure must produce exactly one input/output handshake.
  completion_ready = 1'b1;
  @(posedge clk);
  #1;
  status_valid = 1'b0;
  if (status_handshakes !== 1 || completion_handshakes !== 1)
    $fatal(1, "first completion did not handshake exactly once");

  // 64 commands outstanding at once (every landing slot of the kernel,
  // 1024 bytes apart) complete in issue order with their own addresses.
  for (i = 0; i < 64; i = i + 1) issue(i * 1024);
  for (i = 0; i < 64; i = i + 1) complete(i * 1024);

  // Issue and completion interleaved, a command arriving in the same cycle
  // as a completion leaves.
  issue(32'h0000_0040);
  @(negedge clk);
  status_valid = 1'b1;
  cmd_fire = 1'b1;
  cmd_addr = 32'h0000_0080;
  #1;
  if (completion_data !== 32'h0000_0040)
    $fatal(1, "simultaneous issue disturbed the completing token");
  @(negedge clk);
  cmd_fire = 1'b0;
  status_valid = 1'b0;
  complete(32'h0000_0080);

  @(posedge clk);
  #1;
  if (status_handshakes !== 67 || completion_handshakes !== 67)
    $fatal(1, "completion handshakes were not one-for-one: %0d / %0d",
           status_handshakes, completion_handshakes);

  $display("TEST PASSED: RoCE landing-address completion adapter");
  $finish;
end

endmodule
