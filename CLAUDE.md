# CLAUDE.md

このファイルは、このリポジトリのコードを扱う際に Claude Code (claude.ai/code) が参照するガイドです。

## ルール

- 返答は必ず日本語で行うこと。

## このリポジトリについて

HC4 は 74 シリーズロジック IC で構成された自作の教育用 CPU ファミリーで、KiCad によるハードウェア、Verilog モデル、AVR ベースの ROM/RAM エミュレータ、ユーザーズマニュアルを含みます。文章・コメント・コミットメッセージの大半は日本語です。モデル一覧:

| モデル | スタック | PC | データバス | アドレスバス | 備考 |
|---|---|---|---|---|---|
| HC4 | 3 段 (A/B/C) | 12 bit | 4 bit | 8 bit | 基本モデル。派生: `HC4_KiCad/`(オリジナル)、`HC4_KiCad_XR/`(現在作業中、ブランチ `hc4xr`) |
| HC4<sub>E</sub> | 2 段 (A/B) | 8 bit | 4 bit | 4 bit | 軽量な「教育用」モデル、`HC4_KiCad_EE/` |
| HC8 | 3 段 | 実装依存 | 8 bit | 8 bit | 拡張 ISA (LS, JL, LP)。Verilog のみ |

## アーキテクチャの要点(複数ファイルにまたがる事項)

- **ハーバード型・スタックベース。** 命令は 8 bit で、上位ニブル = オペコード、下位ニブル = レジスタ番号 `r0`–`r15` / 即値。ロード命令 (`LD`, `LI`) はプッシュ動作: A ← 新しい値、B ← 旧 A、C ← 旧 B。ALU 命令は A と B を入力とし、結果をメモリ/レジスタに書き込む。
- **オペコードマップ** (HC4): `0000 SC [AB]`, `0001 SC r`, `0010 SU`, `0011 AD`, `0100 XR`, `0101 OR`, `0110 AN`, `0111 SA`, `1000 LD [AB]`, `1001 LD r`, `101x LI #i`, `110x` 予約, `111x JP [ABC]`(下位 3 bit で JP/NP/JC/JNC/JZ/JNZ を選択)。オペコード → 制御信号の真理値表(KiCad の命令デコーダが実装している内容)は [extra/instruction.md](extra/instruction.md)(および `extra/instruction_HC4e.md`)。
- **ジャンプ** の飛び先は `{C,B,A}` (HC4) なので、事前に `LI` で飛び先をプッシュしておく必要がある。`[AB]` 間接アドレッシングでは B が上位ニブル。
- **メモリマップ:** RAM 0x00–0x0F はレジスタ領域 `r0`–`r15`(1 命令でアクセス可能)。リファレンスデザインでは 0xF0–0xFF が I/O(メモリマップド I/O)。HC4<sub>E</sub> は r14/r15 を I/O として使う。
- **フラグ:** C は `SU`/`AD` でのみ更新される。Z はストア系(オペコード `0xxx`)命令すべてで更新される。
- ハードウェアのリビジョンには既知のエラッタがある(例: HC4 Rev2 では `SU`/`XR` が壊れており Rev3 で修正)。ハードウェアの不具合を仕様の動作だと判断する前に、[UsersManual_Software_JP.md](UsersManual_Software_JP.md) の「既知のエラッタ」を確認すること。

ISA の動作を変更する際は、Verilog モデル、KiCad の命令デコーダ、`extra/instruction*.md`、マニュアルの整合性を保つこと。

## Verilog シミュレーション (Icarus Verilog)

各 CPU は `verilog/<model>/` にある。ROM は相対パスの `$readmemh` で読み込まれる(HC4: `./jmptest.hex`、HC8: `./test.hex`)ため、そのディレクトリ内で実行すること。

```sh
cd verilog/HC4
iverilog -o hc4_tb.out -s hc4_tb -g 2005-sv ./hc4_onefile.v ./hc4_tb.v
vvp ./hc4_tb.out          # I/O 0xF2/0xF3 への書き込みを表示し、hc4_tb.vcd をダンプ
gtkwave ./hc4_tb.vcd
```

- 各モデルには 2 つの実装がある: モジュール分割版の `hc4.v`(``` `include "alu.v" ```)と、単一ファイル完結版の `hc4_onefile.v`。両者は **ポート名が異なる**: `hc4.v` は `nReset`/`nRAM_RD`/`nRAM_WR`、`hc4_onefile.v` は `rst_n`/`rd_n`/`wr_n`。現在の `hc4_tb.v` は `hc4_onefile.v` とのみコンパイルできる(`verilog/verilog.md` にある `hc4.v` を使うコマンドは失敗する)。
- `verilog/HC4e/hc4e_tb.v` は現在 `hc4e.v` に対してエラボレーションに失敗する(`clk` ポートがない)。同期が取れていない状態。
- 単体テストベンチ(`alu_tb.v`, `ram_tb.v`, `rom_tb.v`, `address_mux_tb.v`, HC8 の `bus_ctrl_tb.v`)も同様に、`-s <tb モジュール名>` とテスト対象モジュールを指定して実行する。テストベンチ内で `` `include "ram.v" `` しているので、コマンドラインに `ram.v` を重ねて渡さないこと。
- 命名規則(`Verilog.md`): 負論理の信号は `n` で始める(新しいコードでは `_n` サフィックスも使用)。識別子は小文字で始める。
- `*.out` と `*.vcd` は gitignore 済み。

## プログラムとアセンブラ

- サンプルプログラム(`.asm` / `.hex`)は `extra/` にある。アセンブルには外部アセンブラ [hcxasm](https://github.com/nasu8151/hcxasm) を使う。`hc4_asm/`(Rust)は **非推奨**。
- アセンブリ構文: `;` でコメント、`r0`–`r15`、即値は `#0000`–`#1111`、間接指定は `[AB]` / `[ABC]`。

## HC4eROMandRAM (PlatformIO ファームウェア)

HC4<sub>E</sub> 用に ROM と RAM をエミュレートする AVR(ATmega4809 / AVR16EA48 / ATmega1609、Arduino フレームワーク)ファームウェア。ソースは `HC4eROMandRAM/src/`(`main.cpp`、Intel HEX 読み込みの `hex.cpp`、逆アセンブラの `disasm.cpp`)。ビルド/書き込みは PlatformIO で、`platformio.ini` から env を選んで行う。例: `pio run -e ATmega4809_upload_serialupdi -t upload`。AVR16EA48 の env はフォークしたプラットフォーム(`nasu8151/platform-atmelmegaavr`)を使用する。

## ハードウェア (KiCad)

- 回路図は階層構造: トップの `HC4_KiCad.kicad_sch` の下にシート `alu`, `stackunit`, `programcounter`, `instructiondecode`, `addressbus`, `databus`, `clockandreset`。プロジェクトローカルのシンボルライブラリは `74xx_2.kicad_sym`, `Device2.kicad_sym`、フットプリントは `Library.pretty/`。
- `HC4_KiCad_tb.*` は SPICE テストベンチ用プロジェクト。LTspice モデルは `sim/` にある(事前に ltwiki から `74hc.lib`/`74hc_full.lib` をダウンロードする必要あり)。
- `production/` と `*_gbr/` の zip は製造用出力(JLCPCB fabrication-toolkit)。`temp-freerouting.dsn` は Freerouting の中間ファイル。KiCad ツール/MCP の操作で可能な場合は、`.kicad_pcb`/`.kicad_sch` の S 式を手で編集しないこと。
- `.history/` ディレクトリはエディタのローカル履歴によるノイズで、プロジェクトのファイルではない。

## ドキュメント

- `README.md`(英語)、`UsersManual_Hardware.md`(日本語)、`UsersManual_Software.md`(英語)、`UsersManual_Software_JP.md`(日本語、最新 — ISA リファレンス、チュートリアル、エラッタ)。日本語版マニュアルが正であり、英語版は更新が遅れている。
- 日本語ソフトウェアマニュアルの PDF はリポジトリのルートでビルドする(pandoc 3.x と、LuaTeX-ja/bxjscls および游フォントを備えた TeX Live LuaLaTeX が必要):
  ```sh
  pandoc UsersManual_Software_JP.md -d docs/pandoc/pdf.yaml -o UsersManual_Software_JP.pdf
  ```
  `docs/pandoc/fixups.lua` が Markdown 中の生 HTML `<br>`/`<sub>` を LaTeX 用に変換するので、マニュアル内でこれらのタグを使って問題ない。
