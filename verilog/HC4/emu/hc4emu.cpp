// HC4 / HC4XR emulator: Verilator でビルドした CPU コア (hc4_onefile.v / hc4xr.v) を使い、
// ROM / RAM / I/O を C++ 側で提供する。
//
//   hc4emu   [options] program.hex     (HC4   : -DHC4_MODEL_HC4, hc4_onefile.v)
//   hc4xremu [options] program.hex     (HC4XR : -DHC4_MODEL_XR,  hc4xr.v)
//
// バスサイクル (どちらの Verilog も同じ):
//   clk=L : address_bus / rd_n / wr_n / data_bus__out が確定。
//           rd_n=L なら RAM の値を data_bus に返し、wr_n=L なら RAM に書き込む。
//   clk=H : 立ち上がりでスタック・PC・フラグが更新される。

#if defined(HC4_MODEL_XR)
#include "Vhc4xr.h"
#include "Vhc4xr___024root.h"
using Vcpu = Vhc4xr;
#define CPU_SIG(root, name) ((root)->hc4xr__DOT__##name)
#else
#ifndef HC4_MODEL_HC4
#define HC4_MODEL_HC4
#endif
#include "Vhc4.h"
#include "Vhc4___024root.h"
using Vcpu = Vhc4;
#define CPU_SIG(root, name) ((root)->hc4__DOT__##name)
#endif

#include "verilated.h"
#include "verilated_vcd_c.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <unordered_set>
#include <vector>

// Verilog 側の `initial $readmemh("./jmptest.hex" / "./xrtest.hex", rom)` は、ROM を C++ 側から
// ロードするこのエミュレータでは不要。カレントディレクトリにファイルが無いときの
// "$readmem file not found" 警告だけを握りつぶす (verilated.cpp を -DVL_USER_WARN で
// ビルドしてこの関数に差し替えている)。
void vl_warn(const char* filename, int linenum, const char* hier, const char* msg) {
    (void)hier;
    if (std::strstr(msg, "$readmem file not found")) return;
    std::fprintf(stderr, "%%Warning: %s:%d: %s\n", filename, linenum, msg);
}

// verilated.cpp が参照するレガシー時刻関数。Linux/macOS では弱シンボルで省略できるが
// MinGW ではリンクエラーになるので定義しておく ($time は使っていない)。
double sc_time_stamp() { return 0; }

namespace {

// ---------------------------------------------------------------------------
// モデルごとの定数

#if defined(HC4_MODEL_XR)
constexpr const char* kModel = "HC4XR";
constexpr const char* kTopName = "hc4xr";
constexpr int kRomSize = 65536;  // PC 16bit
constexpr int kRamSize = 4096;   // アドレスバス 12bit
constexpr int kStackDepth = 4;   // A/B/C/D
constexpr int kPcDigits = 4;
constexpr int kAddrDigits = 3;
#else
constexpr const char* kModel = "HC4";
constexpr const char* kTopName = "hc4";
constexpr int kRomSize = 4096;   // PC 12bit
constexpr int kRamSize = 256;    // アドレスバス 8bit
constexpr int kStackDepth = 3;   // A/B/C
constexpr int kPcDigits = 3;
constexpr int kAddrDigits = 2;
#endif

// ---------------------------------------------------------------------------
// 逆アセンブラ

#if defined(HC4_MODEL_XR)
std::string disasm(uint8_t inst) {
    const unsigned op = inst >> 4;
    const unsigned n = inst & 0xF;
    char buf[32];
    static const char* const alu[] = {"SM", "SC", "SU", "AD", "XR", "OR", "AN", "SA"};
    static const char* const cc[] = {"", " NP", " C", " NC", " Z", " NZ", " ?6", " ?7"};
    switch (op) {
    case 0x0: std::snprintf(buf, sizeof buf, "SM %X", n); return buf;   // [n,B,A] <- C
    case 0x8: std::snprintf(buf, sizeof buf, "LMA %X", n); return buf;  // A <- [n,B,A], D <- C
    case 0x9: std::snprintf(buf, sizeof buf, "LM %X", n); return buf;   // push [n,B,A]
    case 0xA: std::snprintf(buf, sizeof buf, "LDA r%u", n); return buf; // A <- r, D <- C
    case 0xB: std::snprintf(buf, sizeof buf, "LD r%u", n); return buf;  // push r
    case 0xC: return "RC";
    case 0xD: std::snprintf(buf, sizeof buf, "LI #%X", n); return buf;
    case 0xE:
    case 0xF:  // 0xF は (Reserved) だが hc4xr.v では 0xE と同じ動作
        std::snprintf(buf, sizeof buf, "%s%s", (n & 8) ? "JS" : "JP", cc[n & 7]);
        return buf;
    default: std::snprintf(buf, sizeof buf, "%s r%u", alu[op], n); return buf;
    }
}
#else
std::string disasm(uint8_t inst) {
    const unsigned op = inst >> 4;
    const unsigned n = inst & 0xF;
    char buf[32];
    static const char* const alu[] = {"SC", "SC", "SU", "AD", "XR", "OR", "AN", "SA"};
    static const char* const jmp[] = {"JP", "NP", "JP C", "JP NC", "JP Z", "JP NZ", "JP ?6", "JP ?7"};
    switch (op) {
    case 0x0: return "SC [AB]";
    case 0x8: return "LD [AB]";
    case 0x9: std::snprintf(buf, sizeof buf, "LD r%u", n); return buf;
    case 0xA:
    case 0xB: std::snprintf(buf, sizeof buf, "LI #%X", n); return buf;
    case 0xC:
    case 0xD: return "(reserved)";
    case 0xE:
    case 0xF: return jmp[n & 7];
    default: std::snprintf(buf, sizeof buf, "%s r%u", alu[op], n); return buf;
    }
}
#endif

// ---------------------------------------------------------------------------
// プログラムローダ
//   - $readmemh 形式 (空白区切りの16進, // と /* */ コメント, @addr)
//   - Intel HEX (先頭が ':' の行)

struct Program {
    std::vector<uint8_t> bytes = std::vector<uint8_t>(kRomSize, 0);
    std::vector<bool> used = std::vector<bool>(kRomSize, false);  // ファイルで指定されたアドレス

    void set(uint32_t addr, uint8_t v) {
        bytes[addr] = v;
        used[addr] = true;
    }
};

const std::string kRomOverflow = "ROM サイズ (" + std::to_string(kRomSize) + " byte) を超えるアドレスがあります";

bool loadIntelHex(std::istream& in, Program& prog, std::string& err) {
    std::string line;
    uint32_t base = 0;
    int lineno = 0;
    while (std::getline(in, line)) {
        ++lineno;
        while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back()))) line.pop_back();
        if (line.empty()) continue;
        if (line[0] != ':' || line.size() < 11) {
            err = "Intel HEX の書式が不正です (line " + std::to_string(lineno) + ")";
            return false;
        }
        auto byteAt = [&](size_t i) {
            return static_cast<uint8_t>(std::stoul(line.substr(1 + i * 2, 2), nullptr, 16));
        };
        const uint8_t len = byteAt(0);
        const uint16_t addr = static_cast<uint16_t>(byteAt(1) << 8 | byteAt(2));
        const uint8_t type = byteAt(3);
        if (line.size() < 11u + len * 2u) {
            err = "Intel HEX のレコード長が不正です (line " + std::to_string(lineno) + ")";
            return false;
        }
        if (type == 0x00) {
            for (unsigned i = 0; i < len; ++i) {
                const uint32_t a = base + addr + i;
                if (a >= static_cast<uint32_t>(kRomSize)) {
                    err = kRomOverflow + " (line " + std::to_string(lineno) + ")";
                    return false;
                }
                prog.set(a, byteAt(4 + i));
            }
        } else if (type == 0x01) {
            break;
        } else if (type == 0x02) {
            base = static_cast<uint32_t>(byteAt(4) << 8 | byteAt(5)) << 4;
        } else if (type == 0x04) {
            base = static_cast<uint32_t>(byteAt(4) << 8 | byteAt(5)) << 16;
        }
    }
    return true;
}

bool loadReadmemh(std::istream& in, Program& prog, std::string& err) {
    std::stringstream ss;
    ss << in.rdbuf();
    const std::string s = ss.str();
    uint32_t addr = 0;
    size_t i = 0;
    while (i < s.size()) {
        const char c = s[i];
        if (std::isspace(static_cast<unsigned char>(c))) { ++i; continue; }
        if (s.compare(i, 2, "//") == 0) {
            while (i < s.size() && s[i] != '\n') ++i;
            continue;
        }
        if (s.compare(i, 2, "/*") == 0) {
            const size_t e = s.find("*/", i + 2);
            i = (e == std::string::npos) ? s.size() : e + 2;
            continue;
        }
        const bool isAddr = (c == '@');
        if (isAddr) ++i;
        const size_t start = i;
        while (i < s.size() && (std::isxdigit(static_cast<unsigned char>(s[i])) || s[i] == '_')) ++i;
        std::string tok = s.substr(start, i - start);
        tok.erase(std::remove(tok.begin(), tok.end(), '_'), tok.end());
        if (tok.empty()) {
            err = std::string("hex ファイルに解釈できない文字があります: '") + s[i] + "'";
            return false;
        }
        const unsigned long v = std::stoul(tok, nullptr, 16);
        if (isAddr) {
            addr = static_cast<uint32_t>(v);
            continue;
        }
        if (addr >= static_cast<uint32_t>(kRomSize)) {
            err = kRomOverflow;
            return false;
        }
        prog.set(addr++, static_cast<uint8_t>(v));
    }
    return true;
}

bool loadProgram(const std::string& path, Program& prog, std::string& err) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        err = "ファイルを開けません: " + path;
        return false;
    }
    int c;
    while ((c = f.peek()) != EOF && std::isspace(c)) f.get();
    if (c == ':') return loadIntelHex(f, prog, err);
    return loadReadmemh(f, prog, err);
}

// ---------------------------------------------------------------------------
// オプション

struct Options {
    std::string program;
    uint64_t maxCycles = 1000000;
    bool trace = false;
    bool quiet = false;
    bool haltOnLoop = true;
    bool disasmOnly = false;
    bool dumpMem = false;
    unsigned ioLo = 0xF0, ioHi = 0xFF;  // 書き込みをログ表示する範囲
    std::string vcd;
    std::vector<int> input = std::vector<int>(kRamSize, -1);  // -1: RAM の値を返す, 0..15: 固定入力
};

void usage(const char* argv0) {
    std::fprintf(stderr,
        "%s emulator (Verilator)\n"
        "usage: %s [options] program.hex\n"
        "\n"
        "  -c, --cycles N      最大実行サイクル数 (default 1000000, 0 = 無制限)\n"
        "  -t, --trace         1命令ごとに PC / 命令 / スタック / フラグを表示\n"
        "  -i, --input A=V     アドレス A (16進) の読み出し値を V (16進1桁) に固定\n"
        "                      例: -i F0=3   (ボタン入力など。複数指定可)\n"
        "      --io LO-HI      書き込みを表示するアドレス範囲 (16進, default F0-FF)\n"
        "                      例: --io F-F  (r15 への書き込みを表示)\n"
        "  -m, --mem           終了時に 0 以外の値を含む RAM 全体を表示\n"
        "  -w, --vcd FILE      波形を VCD で出力\n"
        "  -q, --quiet         I/O 領域への書き込みログを表示しない\n"
        "      --no-halt       無限ループ (状態が変化しないループ) を検出しても止まらない\n"
        "  -d, --disasm        実行せずに ROM の逆アセンブルを表示\n"
        "  -h, --help          このヘルプ\n",
        kModel, argv0);
}

bool parseHex(const std::string& s, unsigned long& out) {
    if (s.empty()) return false;
    char* end = nullptr;
    out = std::strtoul(s.c_str(), &end, 16);
    return *end == '\0';
}

bool parseArgs(int argc, char** argv, Options& o) {
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> const char* {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "%s には引数が必要です\n", a.c_str());
                std::exit(2);
            }
            return argv[++i];
        };
        if (a == "-h" || a == "--help") {
            usage(argv[0]);
            std::exit(0);
        } else if (a == "-c" || a == "--cycles") {
            o.maxCycles = std::strtoull(next(), nullptr, 0);
        } else if (a == "-t" || a == "--trace") {
            o.trace = true;
        } else if (a == "-q" || a == "--quiet") {
            o.quiet = true;
        } else if (a == "-m" || a == "--mem") {
            o.dumpMem = true;
        } else if (a == "--no-halt") {
            o.haltOnLoop = false;
        } else if (a == "-d" || a == "--disasm") {
            o.disasmOnly = true;
        } else if (a == "-w" || a == "--vcd") {
            o.vcd = next();
        } else if (a == "-i" || a == "--input") {
            const std::string spec = next();
            const size_t eq = spec.find('=');
            unsigned long addr, val;
            if (eq == std::string::npos || !parseHex(spec.substr(0, eq), addr) ||
                !parseHex(spec.substr(eq + 1), val) || addr >= static_cast<unsigned long>(kRamSize) ||
                val > 0xF) {
                std::fprintf(stderr, "--input の書式は A=V (例: F0=3, A < %X) です: %s\n", kRamSize,
                             spec.c_str());
                return false;
            }
            o.input[addr] = static_cast<int>(val);
        } else if (a == "--io") {
            const std::string spec = next();
            const size_t dash = spec.find('-');
            unsigned long lo, hi;
            if (dash == std::string::npos || !parseHex(spec.substr(0, dash), lo) ||
                !parseHex(spec.substr(dash + 1), hi) || lo > hi ||
                hi >= static_cast<unsigned long>(kRamSize)) {
                std::fprintf(stderr, "--io の書式は LO-HI (例: F0-FF, HI < %X) です: %s\n", kRamSize,
                             spec.c_str());
                return false;
            }
            o.ioLo = static_cast<unsigned>(lo);
            o.ioHi = static_cast<unsigned>(hi);
        } else if (!a.empty() && a[0] == '-') {
            std::fprintf(stderr, "不明なオプション: %s\n", a.c_str());
            return false;
        } else if (o.program.empty()) {
            o.program = a;
        } else {
            std::fprintf(stderr, "プログラムファイルは1つだけ指定してください\n");
            return false;
        }
    }
    if (o.program.empty()) {
        usage(argv[0]);
        return false;
    }
    return true;
}

std::string addrName(unsigned a) {
    char buf[8];
    if (a < 0x10) std::snprintf(buf, sizeof buf, "r%u", a);
    else std::snprintf(buf, sizeof buf, "%0*X", kAddrDigits, a);
    return buf;
}

// ---------------------------------------------------------------------------
// エミュレータ本体

class Emulator {
public:
    explicit Emulator(const Options& opt) : opt_(opt), ctx_(new VerilatedContext) {
        ctx_->traceEverOn(!opt.vcd.empty());
        top_.reset(new Vcpu{ctx_.get(), kTopName});
        if (!opt.vcd.empty()) {
            vcd_.reset(new VerilatedVcdC);
            top_->trace(vcd_.get(), 99);
            vcd_->open(opt.vcd.c_str());
        }
        std::fill(std::begin(ram_), std::end(ram_), 0);
    }

    ~Emulator() {
        if (vcd_) vcd_->close();
        top_->final();
    }

    void loadRom(const std::vector<uint8_t>& rom) {
        // 最初の eval で initial ブロック ($readmemh) が走るので、その後で上書きする
        top_->clk = 0;
        top_->rst_n = 0;
        top_->data_bus = 0;
        top_->eval();
        auto& r = CPU_SIG(top_->rootp, rom);
        for (int i = 0; i < kRomSize; ++i) r[i] = rom[i];
        top_->eval();
    }

    void reset() {
        top_->rst_n = 0;
        for (int i = 0; i < 2; ++i) {
            top_->clk = 0; step();
            top_->clk = 1; step();
        }
        top_->rst_n = 1;
    }

    // 1命令 (= 1クロック) 実行
    void cycle() {
        auto* root = top_->rootp;
        const unsigned pc = top_->pc_out;
        const uint8_t inst = CPU_SIG(root, rom)[pc];

        // --- clk = L: バス解決とメモリアクセス
        top_->clk = 0;
        top_->data_bus = 0;
        top_->eval();
        const unsigned addr = top_->address_bus;
        uint8_t ext = 0;
        if (!top_->rd_n) ext = memRead(addr);
        const uint8_t en = top_->data_bus__en;
        const uint8_t bus = ((top_->data_bus__out & en) | (ext & ~en)) & 0xF;
        top_->data_bus = bus;
        step();

        std::string effect;
        if (!top_->wr_n) {
            memWrite(addr, bus);
            if (opt_.trace) effect = "[" + addrName(addr) + "]<-" + hex1(bus);
            if (addr >= opt_.ioLo && addr <= opt_.ioHi && !opt_.quiet && !opt_.trace) {
                std::printf("[%10llu] PC=%0*X  OUT %0*X <- %X (%c%c%c%c)\n",
                            static_cast<unsigned long long>(cycles_ + 1), kPcDigits, pc, kAddrDigits,
                            addr, bus, bus & 8 ? '1' : '0', bus & 4 ? '1' : '0', bus & 2 ? '1' : '0',
                            bus & 1 ? '1' : '0');
            }
        } else if (!top_->rd_n && opt_.trace) {
            effect = "A<-[" + addrName(addr) + "]=" + hex1(bus);
        }

        // --- clk = H: 立ち上がりで実行
        top_->clk = 1;
        step();
        ++cycles_;

        if (opt_.trace) {
            std::printf("%10llu  %0*X  %02X  %-10s %s  Cf=%d Z=%d  %s\n",
                        static_cast<unsigned long long>(cycles_), kPcDigits, pc, inst,
                        disasm(inst).c_str(), stackStr().c_str(), CPU_SIG(root, carry_flg),
                        CPU_SIG(root, zero_flg), effect.c_str());
        }
    }

    static void printTraceHeader() {
        std::printf("%10s  %-*s  op  %-10s %-*s  flags\n", "cycle", kPcDigits, "PC", "instr",
                    kStackDepth * 4 - 1, "stack");
    }

    // 状態 (PC, スタック, フラグ) がメモリ変化なしに再出現したら無限ループ
    bool inDeadLoop() {
        if (memChanged_) {
            seen_.clear();
            memChanged_ = false;
        }
        if (seen_.size() > 65536) seen_.clear();
        auto* root = top_->rootp;
        const uint64_t key = static_cast<uint64_t>(top_->pc_out) |
                             static_cast<uint64_t>(stackBits()) << 16 |
                             static_cast<uint64_t>(CPU_SIG(root, carry_flg)) << 32 |
                             static_cast<uint64_t>(CPU_SIG(root, zero_flg)) << 33;
        return !seen_.insert(key).second;
    }

    void dumpState() const {
        auto* root = top_->rootp;
        std::printf("PC=%0*X  %s  carry=%d zero=%d  (%llu cycles)\n", kPcDigits, top_->pc_out,
                    stackStr().c_str(), CPU_SIG(root, carry_flg), CPU_SIG(root, zero_flg),
                    static_cast<unsigned long long>(cycles_));
        std::printf("      r0 r1 r2 r3 r4 r5 r6 r7 r8 r9 rA rB rC rD rE rF\n");
        std::printf("reg :");
        for (int i = 0x00; i < 0x10; ++i) std::printf("  %X", ram_[i]);
        std::printf("\n      F0 F1 F2 F3 F4 F5 F6 F7 F8 F9 FA FB FC FD FE FF\n");
        std::printf("I/O :");
        for (int i = 0xF0; i < 0x100; ++i) std::printf("  %X", ram_[i]);
        std::printf("\n");
        if (opt_.dumpMem) {
            std::printf("\nRAM (0 以外を含む行のみ)\n%*s", kAddrDigits + 2, "");
            for (int i = 0; i < 0x10; ++i) std::printf("  %X", i);
            std::printf("\n");
            for (int row = 0; row < kRamSize; row += 0x10) {
                if (std::all_of(ram_ + row, ram_ + row + 0x10, [](uint8_t v) { return v == 0; }))
                    continue;
                std::printf("%0*X :", kAddrDigits, row);
                for (int i = 0; i < 0x10; ++i) std::printf("  %X", ram_[row + i]);
                std::printf("\n");
            }
        }
    }

    uint64_t cycles() const { return cycles_; }

private:
    static std::string hex1(unsigned v) {
        const char s[2] = {"0123456789ABCDEF"[v & 0xF], 0};
        return s;
    }

    // スタックを A が最下位ニブルになるように詰めた値
    uint32_t stackBits() const {
        uint32_t v = top_->stackA_out | top_->stackB_out << 4 | top_->stackC_out << 8;
#if defined(HC4_MODEL_XR)
        v |= static_cast<uint32_t>(top_->stackD_out) << 12;
#endif
        return v;
    }

    std::string stackStr() const {
        const uint32_t v = stackBits();
        std::string s;
        for (int i = 0; i < kStackDepth; ++i) {
            if (i) s += ' ';
            s += static_cast<char>('A' + i);
            s += '=';
            s += hex1(v >> (i * 4));
        }
        return s;
    }

    uint8_t memRead(unsigned addr) const {
        if (opt_.input[addr] >= 0) return static_cast<uint8_t>(opt_.input[addr]);
        return ram_[addr];
    }

    void memWrite(unsigned addr, uint8_t v) {
        if (ram_[addr] != v) memChanged_ = true;
        ram_[addr] = v;
    }

    void step() {
        top_->eval();
        if (vcd_) vcd_->dump(time_);
        time_ += 5;  // テストベンチと同じ 10ns 周期
    }

    const Options& opt_;
    std::unique_ptr<VerilatedContext> ctx_;
    std::unique_ptr<Vcpu> top_;
    std::unique_ptr<VerilatedVcdC> vcd_;
    uint8_t ram_[kRamSize];
    uint64_t cycles_ = 0;
    uint64_t time_ = 0;
    bool memChanged_ = true;
    std::unordered_set<uint64_t> seen_;
};

void printDisasm(const Program& prog) {
    int prev = -1;
    for (int a = 0; a < kRomSize; ++a) {
        if (!prog.used[a]) continue;
        if (prev >= 0 && a != prev + 1) std::printf("%*s\n", kPcDigits, "...");
        std::printf("%0*X  %02X  %s\n", kPcDigits, a, prog.bytes[a], disasm(prog.bytes[a]).c_str());
        prev = a;
    }
}

}  // namespace

int main(int argc, char** argv) {
    Options opt;
    if (!parseArgs(argc, argv, opt)) return 2;

    Program prog;
    std::string err;
    if (!loadProgram(opt.program, prog, err)) {
        std::fprintf(stderr, "error: %s\n", err.c_str());
        return 1;
    }

    if (opt.disasmOnly) {
        printDisasm(prog);
        return 0;
    }

    Emulator emu(opt);
    emu.loadRom(prog.bytes);
    emu.reset();

    if (opt.trace) Emulator::printTraceHeader();

    const char* reason = "サイクル上限に到達";
    while (opt.maxCycles == 0 || emu.cycles() < opt.maxCycles) {
        emu.cycle();
        if (opt.haltOnLoop && emu.inDeadLoop()) {
            reason = "無限ループを検出 (状態が変化しないループ)";
            break;
        }
    }

    std::printf("--- 停止: %s ---\n", reason);
    emu.dumpState();
    return 0;
}
