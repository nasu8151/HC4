# hc4emu / hc4xremu — Verilator 版 HC4 / HC4XR エミュレータ

CPU コアの Verilog を Verilator で C++ 化したものを使い、ROM・RAM・I/O を C++ 側で提供するエミュレータです。
Verilog 自体には手を加えていないので、Verilog を直せばそのまま反映されます。
ソースは共通の [`hc4emu.cpp`](hc4emu.cpp) で、ビルド時のマクロでモデルを切り替えます。

| 実行ファイル | モデル | CPU コア | ROM | RAM | スタック |
|---|---|---|---|---|---|
| `hc4emu` | HC4 | [`../hc4_onefile.v`](../hc4_onefile.v) | 4096 byte (PC 12bit) | 256 nibble | A/B/C |
| `hc4xremu` | HC4XR | [`../hc4xr.v`](../hc4xr.v) | 65536 byte (PC 16bit) | 4096 nibble | A/B/C/D |

## ビルド

Verilator 5.x と g++ が必要です。Git Bash などの bash から:

```sh
cd verilog/HC4/emu
./build.sh          # → hc4emu(.exe) と hc4xremu(.exe)
./build.sh hc4      # hc4emu だけ
./build.sh xr       # hc4xremu だけ
./build.sh clean
```

- Windows の MSYS2 版 Verilator は perl ラッパー (`verilator`) が Git Bash の perl では動かないため、
  `verilator_bin` を直接呼んでいます。場所が違う場合は `VERILATOR_BIN` / `VERILATOR_ROOT` を指定してください。
- Windows では PATH 上の別系統 `libstdc++-6.dll` との取り違えを避けるため静的リンクしています。

## 使い方

```sh
./hc4emu ../../../extra/lchika.hex             # I/O (0xF0-0xFF) への書き込みを表示
./hc4emu -t -c 50 ../../../extra/lchika.hex    # 1命令ずつトレース
./hc4emu -i F0=5 ../../../extra/inputtest.hex  # 0xF0 の読み出し値を 5 に固定
./hc4emu -w out.vcd -c 1000 prog.hex           # 波形を出力 (gtkwave で表示)
./hc4emu -d prog.hex                           # 逆アセンブル

./hc4xremu --io F-F -m ../xrtest.hex           # r15 への書き込みを表示し、終了時に RAM 全体を表示
./hc4xremu -t ../xrtest.hex                    # スタック A/B/C/D 付きでトレース
```

| オプション | 内容 |
|---|---|
| `-c N` | 最大サイクル数 (既定 1000000、`0` で無制限) |
| `-t` | 1命令ごとに PC・命令・スタック・フラグ・メモリアクセスを表示 |
| `-i A=V` | アドレス `A` の読み出し値を `V` に固定 (ボタン入力など、複数指定可) |
| `--io LO-HI` | 書き込みをログ表示するアドレス範囲 (既定 `F0-FF`) |
| `-m` | 終了時に 0 以外の値を含む RAM の行をすべて表示 |
| `-w FILE` | VCD 波形を出力 |
| `-q` | I/O 書き込みログを表示しない |
| `--no-halt` | 無限ループを検出しても止めない |
| `-d` | 実行せずに逆アセンブル (ファイルで指定されたアドレスのみ) |

入力ファイルは `$readmemh` 形式 (`extra/*.hex` と同じ 1行1バイト、`@addr` 可) と Intel HEX に対応しています。

停止条件はサイクル上限か「メモリが変化しないまま CPU 状態 (PC・スタック・フラグ) が再出現した」とき
(`JP` / `JS` で自分自身へ飛ぶ停止ループなど) です。終了時に r0–r15 と 0xF0–0xFF の内容を表示します。

HC4XR の I/O 配置は実装依存のため、`--io` で表示範囲を合わせてください (既定は HC4 と同じ 0xF0–0xFF)。
アドレスは 12bit で、`SM p` / `LM p` / `LMA p` は `{p, B, A}`、レジスタ `r` は `0x00r` になります。

## 仕組み

1 クロック = 1 命令で、Verilog のバスタイミングに合わせて次の順に評価します。

1. `clk=0` で評価 → `address_bus` / `rd_n` / `wr_n` / `data_bus__out` / `data_bus__en` が確定
2. `rd_n=0` なら RAM の値をバスに返し、`wr_n=0` なら RAM に書き込む
3. `clk=1` で評価 → 立ち上がりでスタック・PC・フラグが更新される

Verilator には次のオプションを付けています。

- `--pins-inout-enables`: inout の `data_bus` を入力 `data_bus` と出力 `data_bus__out` / `data_bus__en` に分離
  (付けないと非駆動時に 0 に潰れ、`LD` で外部の値が読めない)
- `--public-flat-rw`: C++ から `rom[]` へのプログラム書き込みと、`carry_flg` / `zero_flg` の参照に使用
- `-Wno-*`: Verilog 由来の既知の警告 (`hc4_onefile.v`: IMPLICIT / LATCH、`hc4xr.v`: WIDTH / LATCH)

Verilog の `initial $readmemh("./jmptest.hex" / "./xrtest.hex", rom)` は最初の `eval()` で実行されますが、
その後 C++ から ROM を上書きします (ファイルが無いときの警告は `VL_USER_WARN` で抑制)。

## 検証

- `hc4emu`: `jmptest.hex` で `hc4_tb.v` (Icarus Verilog) の 0xF2/0xF3 への書き込み 46 件と PC・データが一致
- `hc4xremu`: `xrtest.hex` で `hc4xr_tb.v` の r15 への書き込み 39 件と PC・出力値・スタック A/B/C/D が一致し、
  終了時の RAM (0x537, r0, r1, r13–r15) もテストベンチの期待値どおり
