`timescale 1ns / 1ns

// hc4xr.v 用セルフチェック付きテストベンチ
//
//   cd verilog/HC4
//   iverilog -o hc4xr_tb.out -s hc4xr_tb -g 2005-sv ./hc4xr.v ./hc4xr_tb.v
//   vvp ./hc4xr_tb.out            # +trace を付けると1命令ごとのトレースを表示
//   gtkwave ./hc4xr_tb.vcd
//
// ROM は hc4xr.v 内で ./xrtest.hex から読み込まれる。
// プログラムが r15 (アドレス 0x00F) に書き込むたびに、
// {PC, 出力値, A, B, C, D} を期待値テーブルと照合する。
// プログラムが自分自身へのジャンプで停止したら、RAM の内容を確認して結果を表示する。

// 4bit x 4K ニブル RAM (hc4xr のアドレスバスは 12bit)
module memory_4bit_4k (
    input  wire [11:0] address,
    inout  wire [3:0]  data_bus,
    input  wire        nwrite_enable,
    input  wire        nread_enable
);
    reg [3:0] memory [0:4095];
    integer i;
    initial for (i = 0; i < 4096; i = i + 1) memory[i] = 4'h0;

    assign data_bus = (!nread_enable && nwrite_enable) ? memory[address] : 4'bz;

    always @(*) begin
        if (!nwrite_enable && nread_enable) memory[address] = data_bus;
    end
endmodule

module hc4xr_tb;

    reg clk;
    reg rst_n;
    wire [15:0] pc_out;
    wire [3:0]  level_A, level_B, level_C, level_D;
    wire [11:0] address_bus;
    wire [3:0]  data_bus;
    wire rd_n;
    wire wr_n;

    memory_4bit_4k ram (
        .address(address_bus),
        .data_bus(data_bus),
        .nwrite_enable(wr_n),
        .nread_enable(rd_n)
    );

    hc4xr uut (
        .clk(clk),
        .rst_n(rst_n),
        .pc_out(pc_out),
        .stackA_out(level_A),
        .stackB_out(level_B),
        .stackC_out(level_C),
        .stackD_out(level_D),
        .address_bus(address_bus),
        .data_bus(data_bus),
        .rd_n(rd_n),
        .wr_n(wr_n)
    );

    // ---------------------------------------------------------------
    // 期待値テーブル: {PC[15:0], 出力値, A, B, C, D}  (xrtest.hex のコメント参照)
    // ---------------------------------------------------------------
    localparam N_EXP = 39;
    reg [35:0] expected [0:N_EXP-1];
    initial begin
        expected[ 0] = 36'h0004_4_4321; // SA      LI
        expected[ 1] = 36'h0005_2_4321; // SC
        expected[ 2] = 36'h0006_7_4321; // AD (4+3+Cf=0)
        expected[ 3] = 36'h0007_0_4321; // SU (4-3-1, Cf=0 なので借り込み)
        expected[ 4] = 36'h000A_6_AC43; // XR
        expected[ 5] = 36'h000B_E_AC43; // OR
        expected[ 6] = 36'h000C_8_AC43; // AN
        expected[ 7] = 36'h000D_E_AC43; // SU (借り)
        expected[ 8] = 36'h000E_6_AC43; // AD (桁上がり)
        expected[ 9] = 36'h0013_A_A4AC; // LD r (push)
        expected[10] = 36'h0015_4_44AA; // LDA r (A置換, D<-C)
        expected[11] = 36'h0018_B_B444; // RC (Cf=1 -> A[3])
        expected[12] = 36'h001A_5_5444; // RC (Cf=0 -> A[3])
        expected[13] = 36'h0020_9_9739; // SM / LM
        expected[14] = 36'h0024_9_9399; // LMA (A置換, D<-C)
        expected[15] = 36'h0028_0_0739; // LM 別ページ
        expected[16] = 36'h0031_5_5030; // JS Z 分岐
        expected[17] = 36'h0035_8_8350; // JS Z 非分岐
        expected[18] = 36'h0039_6_6835; // JS NZ 分岐
        expected[19] = 36'h003D_6_0468; // JS NC 非分岐
        expected[20] = 36'h0041_1_1046; // JS C 分岐
        expected[21] = 36'h0046_1_9410; // JS C 非分岐
        expected[22] = 36'h004A_2_2941; // JS NC 分岐
        expected[23] = 36'h004D_4_2941; // NP
        expected[24] = 36'hA5C3_3_3C5A; // JP 16bit
        expected[25] = 36'hA5E0_3_0E3C; // JS ページ内
        expected[26] = 36'hA5E6_6_0600; // JP Z 非分岐
        expected[27] = 36'h0061_7_7060; // JP NZ 分岐
        expected[28] = 36'h0067_7_0700; // JP C 非分岐
        expected[29] = 36'h0072_0_F107; // JP NC 分岐, AD 0xF+1
        expected[30] = 36'h0088_8_8853; // SU 5-3 -> Cf=1 (JS C 分岐)
        expected[31] = 36'h0090_0_0935; // SU 3-5 -> Cf=0 (JS NC 分岐)
        expected[32] = 36'h0095_3_A900; // ADC 下位 A+9+0 -> Cf=1
        expected[33] = 36'h0098_6_32A9; // ADC 上位 3+2+1 (0x3A+0x29=0x63)
        expected[34] = 36'h009D_B_2703; // SBC 下位 2-7 (Cf=1) -> Cf=0
        expected[35] = 36'h00A0_1_5327; // SBC 上位 5-3-1 (0x52-0x37=0x1B) -> Cf=1
        expected[36] = 36'h00A1_6_5327; // XR (Cf=1 でも 5^3=6)
        expected[37] = 36'h00A6_6_6A53; // JS C 分岐 (Cf=1 保持)
        expected[38] = 36'h00A8_F_F6A5; // 最終マーカー
    end

    integer exp_idx = 0;
    integer errors  = 0;
    reg     trace;

    task check_mem(input [11:0] addr, input [3:0] value);
        begin
            if (ram.memory[addr] !== value) begin
                $display("NG  RAM[0x%03h] = %h (期待値 %h)", addr, ram.memory[addr], value);
                errors = errors + 1;
            end else begin
                $display("OK  RAM[0x%03h] = %h", addr, value);
            end
        end
    endtask

    // クロック生成 (周期 10ns)
    always #5 clk = ~clk;

    initial begin
        $dumpfile("hc4xr_tb.vcd");
        $dumpvars(0, hc4xr_tb);
        trace = $test$plusargs("trace");

        clk   = 0;
        rst_n = 0;
        #12 rst_n = 1;

        // タイムアウト
        #100000;
        $display("NG  タイムアウト (PC=%h)", pc_out);
        errors = errors + 1;
        finish_test;
    end

    // r15 への書き込みをチェック (書き込みは clk=L の間なので negedge の少し後で見る)
    always @(negedge clk) begin
        #1;
        if (rst_n && !wr_n && address_bus == 12'h00F) begin
            if (exp_idx >= N_EXP) begin
                $display("NG  想定外の出力 PC=%h out=%h | A=%h B=%h C=%h D=%h",
                         pc_out, data_bus, level_A, level_B, level_C, level_D);
                errors = errors + 1;
            end else if ({pc_out, data_bus, level_A, level_B, level_C, level_D} !== expected[exp_idx]) begin
                $display("NG  #%0d PC=%h out=%h | A=%h B=%h C=%h D=%h  (期待値 PC=%h out=%h | A=%h B=%h C=%h D=%h)",
                         exp_idx, pc_out, data_bus, level_A, level_B, level_C, level_D,
                         expected[exp_idx][35:20], expected[exp_idx][19:16], expected[exp_idx][15:12],
                         expected[exp_idx][11:8], expected[exp_idx][7:4], expected[exp_idx][3:0]);
                errors = errors + 1;
            end else begin
                $display("OK  #%0d PC=%h out=%h | A=%h B=%h C=%h D=%h",
                         exp_idx, pc_out, data_bus, level_A, level_B, level_C, level_D);
            end
            exp_idx = exp_idx + 1;
        end
    end

    // 1命令ごとのトレース (+trace)
    always @(negedge clk) begin
        if (trace && rst_n)
            $display("T=%0t PC=%h IR=%h | A=%h B=%h C=%h D=%h | Cf=%b Z=%b | ADDR=%h DATA=%h rd_n=%b wr_n=%b",
                     $time, pc_out, uut.instruction, level_A, level_B, level_C, level_D,
                     uut.carry_flg, uut.zero_flg, address_bus, data_bus, rd_n, wr_n);
    end

    // 停止検出: PC が 3 クロック変化しなければ終了
    reg [15:0] prev_pc;
    integer    stall = 0;
    always @(posedge clk) begin
        if (rst_n) begin
            if (pc_out === prev_pc) stall = stall + 1;
            else                    stall = 0;
            prev_pc = pc_out;
            if (stall >= 3) finish_test;
        end
    end

    task finish_test;
        begin
            $display("---- 停止 PC=%h ----", pc_out);
            check_mem(12'h537, 4'h9); // SM r5
            check_mem(12'h637, 4'h0); // 別ページには書かれていない
            check_mem(12'h000, 4'hA); // SA r0
            check_mem(12'h001, 4'h4); // SC r1
            check_mem(12'h00E, 4'h2); // AD r14 (1+0+Cf=1)
            check_mem(12'h00D, 4'hE); // SU r13 (3-5)
            check_mem(12'h00F, 4'hF); // 最終マーカー
            if (exp_idx != N_EXP) begin
                $display("NG  r15 への出力が %0d 回 (期待値 %0d 回)", exp_idx, N_EXP);
                errors = errors + 1;
            end
            if (errors == 0) $display("==== PASS ====");
            else             $display("==== FAIL (%0d errors) ====", errors);
            $finish;
        end
    endtask

endmodule
