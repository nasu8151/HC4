module hc4xr (
    input wire clk,
    input wire rst_n,
    output wire [15:0]      pc_out,
    output wire [3:0]       stackA_out,
    output wire [3:0]       stackB_out,
    output wire [3:0]       stackC_out,
    output wire [3:0]       stackD_out,
    output wire [11:0]      address_bus,
    inout  wire [3:0]       data_bus,
    output wire             rd_n,
    output wire             wr_n

);
    // Internal signals
    reg [3:0] level_A; //stack level A
    reg [3:0] level_B; //stack level B
    reg [3:0] level_C; //stack level C
    reg [3:0] level_D; //stack level D
    reg [15:0] pc;

    reg [7:0] rom [0:65535];

    initial $readmemh("./xrtest.hex", rom);

    wire [7:0] instruction;

    wire [3:0] opcode;
    wire [3:0] oprand;

    reg [3:0] alu_result;
    reg  carry_out;
    reg  carry_flg;
    reg  zero_flg;

    assign instruction = rom[pc];
    assign pc_out = pc;

    assign opcode = instruction[7:4];
    assign oprand = instruction[3:0];

    assign stackA_out  = level_A;
    assign stackB_out  = level_B;
    assign stackC_out  = level_C;
    assign stackD_out  = level_D;
    assign address_bus = 
        (opcode == 4'b0000 || opcode == 4'b1000 || opcode == 4'b1001) ? {oprand, level_B, level_A} : {4'b0000, oprand};
    assign data_bus    = (opcode[3] == 1'b0) ? alu_result : 4'bz; //write to data bus for ALU output or immediate data

    assign wr_n = !(!opcode[3] & !clk);
    assign rd_n = !(opcode[3:2] == 2'b10 & !clk);

    wire inst_stack    = (opcode[3]   == 1'b0)    ? 1'b1 : 1'b0; //stack operation if opcode[3] is 0, else memory operation
    wire inst_ad_su    = (opcode[3:1] == 3'b001)  ? 1'b1 : 1'b0; //AD or SU if opcode == 0010 or 0011
    wire inst_lm_ld    = (opcode[3:2] == 2'b10)   ? 1'b1 : 1'b0; //LM or LD if opcode[3:2] is 10
    wire inst_li       = (opcode      == 4'b1101) ? 1'b1 : 1'b0; //LI if opcode is 1101
    wire inst_jp_js_np = (opcode[3:1] == 3'b111)  ? 1'b1 : 1'b0; //JP, JS or NP if opcode[3:1] is 111
    wire inst_rc       = (opcode      == 4'b1100) ? 1'b1 : 1'b0; //RC if opcode is 1100

    // ALU module
    always @(*) begin
        casez (opcode[2:0])
            3'b00?: begin alu_result = level_C; carry_out = 1'bx; end //SM, SC
            3'b010: {carry_out, alu_result} = {1'b0, level_A} + {1'b0, ~level_B} + carry_flg; //SU: 74HC283 で A+~B+1。C4 = 借りなしで 1
            3'b011: {carry_out, alu_result} = level_A + level_B + carry_flg; //AD
            3'b100: begin alu_result = level_A ^ level_B; carry_out = 1'bx; end //XR
            3'b101: begin alu_result = level_A | level_B; carry_out = 1'bx; end //OR
            3'b110: begin alu_result = level_A & level_B; carry_out = 1'bx; end //AN
            3'b111: begin alu_result = level_A; carry_out = 1'bx; end          //SA
            default: begin alu_result = 4'b0000; carry_out = 1'bx; end
        endcase
    end
    // Main sequential logic
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            pc <= 16'b0;
            // level_A <= 4'b0;
            // level_B <= 4'b0;
            // level_C <= 4'b0;
            carry_flg <= 1'b0;
            zero_flg <= 1'b0;
        end else begin
            // Execute instruction based on opcode
            if (inst_stack) begin
                zero_flg <= (data_bus == 4'b0000) ? 1'b1 : 1'b0;
                if (opcode == 4'b0010 || opcode == 4'b0011) begin
                    carry_flg <= carry_out;
                end
            end
            if (inst_lm_ld) begin
                level_A <= data_bus;
                if (opcode[0] == 1'b1) begin
                    level_B <= level_A;
                    level_C <= level_B;
                end
                level_D <= level_C;
            end
            if (inst_li) begin
                level_A <= oprand;
                level_B <= level_A;
                level_C <= level_B;
                level_D <= level_C;
            end
            if (inst_rc) begin
                level_A <= {carry_flg, level_A[3:1]};
                level_D <= level_C;
                carry_flg <= level_A[0];
            end
            if (inst_jp_js_np) begin //JP, JS, NP
                if (instruction[3] == 1'b0) begin //JP
                    case (instruction[2:0])
                        3'b000: pc <= {level_D, level_C, level_B, level_A};              // JP
                        3'b001: pc <= pc + 1;              // NP
                        3'b010: pc <= (carry_flg == 1) ? {level_D, level_C, level_B, level_A} : pc + 1; // JP C
                        3'b011: pc <= (carry_flg == 0) ? {level_D, level_C, level_B, level_A} : pc + 1; // JP NC
                        3'b100: pc <= (zero_flg == 1)  ? {level_D, level_C, level_B, level_A} : pc + 1;  // JP Z
                        3'b101: pc <= (zero_flg == 0)  ? {level_D, level_C, level_B, level_A} : pc + 1;  // JP NZ
                        default: pc <= pc + 1;
                    endcase
                end else begin
                    case (instruction[2:0]) // JS
                        3'b000: pc <= {pc[15:8], level_B, level_A};              // JP
                        3'b001: pc <= pc + 1;              // NP
                        3'b010: pc <= (carry_flg == 1) ? {pc[15:8], level_B, level_A} : pc + 1; // JP C
                        3'b011: pc <= (carry_flg == 0) ? {pc[15:8], level_B, level_A} : pc + 1; // JP NC
                        3'b100: pc <= (zero_flg == 1)  ? {pc[15:8], level_B, level_A} : pc + 1;  // JP Z
                        3'b101: pc <= (zero_flg == 0)  ? {pc[15:8], level_B, level_A} : pc + 1;  // JP NZ
                        default: pc <= pc + 1;
                    endcase
                end
            end else begin
                pc <= pc + 1;
            end
        end
    end
endmodule
