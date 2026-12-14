# hobicom-sdk

「ほびこん」（Artix-7 FPGA上のSH-2実装、`hobicom-artix`）向けに、DDR3常駐アプリ（`HOBICOM.SYS`形式、
SDカードに置いて起動するプログラム）をC言語でビルドするための最小開発環境。

RTL（ハードウェアそのもの、`hobicom-artix`）とは別リポジトリ。Betty・yay(jintori)など、ほびこん向けに
何か書きたいときはここに依存する形にして、各プロジェクト側にヘッダ類を重複させない。

**`iocs.h` (IOCS の契約) の正本はここ。** ブート ROM の `iocs.c` は契約を実装する側。
ABI を変えるときはここを先に直す。

## 前提: ツールチェーン

Ubuntu/Debianならaptで入る（SH-2向けのGCCクロスコンパイラ一式）:

```
sudo apt install gcc-sh-elf binutils-sh-elf
```

`sh-elf-gcc` / `sh-elf-objcopy` / `sh-elf-objdump` が使えればOK。

## ビルド方法

```
./build.sh <出力名> <prog.c> [追加ソース...]
```

例（`examples/hello/`）:

```
cd examples/hello
../../build.sh hello hello.c
```

### HW の算術ライブラリ（`fpu_hw.S` / `div_hw.S`）は既定でリンクする

`build.sh`は`fpu_hw.S`（浮動小数）と`div_hw.S`（整数の割り算）を**常に**`-lgcc`より前に
リンクする（2026-10-20）。libgcc の`__addsf3`や`__udivsi3`などを横取りして HW を使う形なので、
浮動小数や割り算を使わないプログラムは何も変わらない（合わせて約 0.5KB 増えるだけ）。
オブジェクトとして渡すので、libgcc の中からの呼び出し（`long long`の割り算の`__divdi3`→
`__udivsi3`など）も HW 版になる。何をリンクしたかは「経路:」の行に出る。

```
HOBICOM_SOFTLIB=1 ./build.sh …          # どちらもリンクしない（libgcc のソフト版。比べるとき）
./build.sh out prog.c my/fpu_hw.S       # 同じ名前の追加ソースは SDK の版の代わりに使う
```

名前の違うファイルで同じ関数を定義すると、二重定義でリンクが落ちる。

### ISA（`-m2`/`-m3`）

既定は`-m2`（素のSH-2）。実機CPU（`kinopochan/aquarius-dash`）はSHAD/SHLD（可変シフト・
ローテート、SH-3互換）を追加した独自コアなので、使いたい場合は環境変数で切り替える:

```
HOBICOM_ISA=m3 ./build.sh <出力名> <prog.c> [追加ソース...]
```

**注意（jintoriプロジェクトで実機確認済みの罠）**: このコアはSHAD/SHLDの経路だけSH-3互換で、
RTE（割込みからの復帰）の実装は素のSH-2のまま（戻り先PCをスタックからpopする方式）。
GCCは`-m3`だとRTEの遅延スロットに別のpop命令を押し込む最適化をすることがあり
（SH-3/SH-4ならRTEがスタックを使わないので安全だが、このコアはSH-2のRTEなので衝突する）、
割込みハンドラが絡むと起動直後にハングすることがある。`interrupt_handler`属性の関数がある
場合は、該当関数だけソース側で

```c
#pragma GCC optimize ("no-delayed-branch")
void my_isr(void) __attribute__((interrupt_handler)) { ... }
#pragma GCC reset_options
```

のように挟んで局所的に遅延スロット最適化を抑制すること。ビルドスクリプト側はISA切り替えの
みで、この対策はソース側の責務。割り込みハンドラを一切使わないプログラムなら`-m3`をそのまま
使って問題ない。

**もう 1 つの罠**: `-m3`では`__builtin_prefetch`（と`-fprefetch-loop-arrays`）が`pref @Rn`
（`0n83`）になる。このコアの`decode.v`は`0xx3`を bit5 だけ見て BSRF/BRAF として実行するので、
PR を壊して黙って暴走する（未定義命令の例外になるのは`FFxx`だけ）。どちらも既定では出ない
（2026-10-20、`-Os`/`-O2`/`-O3`で確認。`-m3`でリンクされる libgcc は`m2`のもので、pref を含まない）。

`-m2`/`-m3` での速さの例（hobicom-artix の`firmware/divdemo.c` + `div_hw.S`、60 フレーム）:
`-m2` 64,517 ms / `-m3` 58,059 ms。`-m2`では`>> 14`などのシフトが`__ashiftrt_r4_14`の呼び出しになる。

**量が変数のシフト（`v >> n`）が内側のループにあると、差が大きく出る。**`-m2`では1回ごとにlibgcc
（`__ashrsi3`など）を呼ぶ。例: `lib/font.c`の16bpp/8bppの描き方（`examples/fontdemo`の画面3、M+で24行848字）。
1点ごとに`b[c >> 3] >> (7 - (c & 7))`としていた版は`-m2` 321,616 µs / `-m3` 209,471 µs。
**1行を語にまとめて（定数シフト）、最上位ビットを見ては1ビット左へ送る**形に書き直したら
`-m2` 118,262 µs / `-m3` 117,581 µs で、`-m2`のままで同じ速さになった（2026-11-02、kintex）。
速さが要るところは、まず内側から量が変数のシフトを追い出す。それが難しいときに`-m3`。

### 命令の検査（`tools/check_isa.sh`）

`build.sh`は、`.SYS`を作る前に毎回（`-m2`でも）`tools/check_isa.sh`で、このコアで動かない命令が
入っていないかを見る。**異常があれば失敗し、`.SYS`はできない。**`HOBICOM_ISA_CHECK=warn`なら
報告だけして続ける。見るものは:

- SH-2 の全命令 + このコアの独自命令にない命令（`pref`などの`0xx3`、`clrs`・`ldtlb`など SH-3 のもの）
- objdump が知らない命令（`.word`）。独自命令の形（`3nm1`/`3nm9`/`4n34`/`4n35`/`2nm3`/`4nmC`/`4nmD`）だけを通す
- `ldc`/`stc`の相手が sr・gbr・vbr、`lds`/`sts`の相手が mach・macl・pr か（`ssr`・`rN_bank`は SH-3）
- RTE の遅延スロットのスタック push/pop（上の罠）

`ddr3.ld`は`.rodata`を`.text`の中に入れるので、リンク時のマップ（`<出力名>.map`）から`.text*`の
入力セクションの範囲だけを命令として見る。その中のリテラルプールと switch のジャンプ表も除く。
**手書きのアセンブリでデータを`.text`に置くと誤検出になる。データは`.section .rodata`に置く。**
自前のビルドスクリプトからは`-Wl,-Map=prog.map`を付けて`tools/check_isa.sh prog.elf`を呼ぶ。

検査自体の試験は`tools/check_isa_test.sh`（SH-2 の全命令が通ること、危ない命令 10 種が
その番地で捕まること）。2026-10-20 に、divdemo・raytrace・jintori・betty・hobicom_basic（BASIC と
Prolog）の`-m2`/`-m3`で異常 0 を確認。例外は betty の`-m3`で、`timer_isr`の RTE の遅延スロットに
`lds.l @r15+,mach`が入るのを正しく検出した（上の`#pragma`を入れると 0 になる）。

`HELLO.SYS`（SDカードに置くファイル）・`hello.elf`・`hello.dis`（逆アセンブル）・
`hello.map`（リンク時のマップ）が生成される。

### C++（軽い C++、2026-12-05）

`.cpp` / `.cc` / `.cxx` を渡すと C++ で組む（例外・RTTI・STL なし）。g++ は 1 度だけ`tools/build-gxx.sh`で作る
（`toolchain/install/`、git には入れない）。`main`は`extern "C"`にし、頭で`hb_run_ctors()`を呼ぶ。
`new`を使うなら`malloc` / `free`はプログラムが用意する。詳しくは`docs/cxx.md`。

```
tools/build-gxx.sh                                   # 1 度だけ（数分）
./build.sh prog prog.cpp extra.c libc_min.c
```

例外・RTTI・STL（`<string>` `<map>` `<sstream>` `<iostream>`など）が要るときは**ちゃんとした C++**。
libstdc++ と newlib を使う。`main`は`int main()`。newlib の`_sbrk` / `_write`などはプログラムが持つ
（`lib/newlib_min.c`が最小の物）。.X（リロケータブル）で例外を使う方法も`docs/cxx.md`。

```
tools/build-gxx.sh --full                            # 1 度だけ（15〜20 分）
HOBICOM_CXX=full ./build.sh prog prog.cpp lib/newlib_min.c
```

他プロジェクトから使う場合は、環境変数`HOBICOM_SDK`（使う側の既定はホームディレクトリ直下の`hobicom-sdk`）でこのディレクトリを
指すか、`-I`/`-T`にこのディレクトリのパスを直接渡す。betty / jintori / hobicom_basic の
ビルドは`HOBICOM_SDK`でこのやり方をしている（2026-10-18）。

## 中身

- `crt0_ddr3.S` -- 起動コード。`.bss`をゼロ埋め→スタックを張る→`main()`を呼ぶ（戻ってこない前提）
- `ddr3.ld` -- リンカスクリプト。DDR3先頭（`0x20000000`）から配置。C++ のコンストラクタの表（`.init_array` / `.ctors`）も置く
- `iocs.h` -- IOCS（ファイルI/O・テキスト表示・パッド入力等）のAPI宣言。**IOCS の契約の正本**
- `hwmap.h` -- レジスタマップ（グラフィック/DMA/音源等のハードウェアレジスタ定義）
- `fpu_hw.S` -- ハードウェアFPU利用（libgccのソフトフロート`__addsf3`等を横取りする形。
  `build.sh`は既定でリンクする。自前でリンクするときは`crt0_ddr3.S`より後、`prog.c`より前に置く）
  - **FPU を使っている間は割り込みを止める（2026-10-20）。** FPU のレジスタは 1 組なので、
    OPA を書いてから RESULT を読むまでに割り込まれ、ハンドラでも float を使うと結果が化ける。
    その間だけ SR.IMASK を 15 にして、終わったら SR ごと戻す（1 回あたり 5 命令増える）
  - 実機確認（hobicom-artix の`firmware/fpuirq.c`、メインで 3*5 と 3+5、1ms 割り込みで 7*11+7、
    10 秒、どちらも割り込み 10000 回）: 止めない前の版はメインの失敗が mul 402 / add 375 回
    （割り込みの約 7.8% がメインの FPU 操作の途中に当たった）。この版は 0。
    代わりにループ回数が 2,029,996 → 1,893,071（約 6.7% 減、FPU の呼び出し 1 回あたり約 8 サイクル増）。
    この試験はメインが float だけを回しているので、普通のプログラムへの影響はこれより小さい
  - `sqrtf` / `fmaf` / `fminf` / `fmaxf`は libm の名前なので`.weak`。自分で定義すればそちらが使われる
- `div_hw.S` -- ハードウェア整数除算利用（libgccの`__udivsi3` / `__sdivsi3`等を横取りして
  ほびこんCPUの独自命令 DIVU / DIVS（`3nm1` / `3nm9`）を使う形。リンク順は`fpu_hw.S`と同じ）。
  - **MACH/MACL を退避・復帰している。** gcc は`__udivsi3` / `__sdivsi3`を普通の関数ではなく
    sfunc として呼び、壊してよいレジスタを限っている（GCC 13.2.0 `gcc/config/sh/sh.md`の
    `udivsi3_i1`（2197行）: T, PR, R1, R4 / `divsi3_i1`（2339行）: T, PR, R1, R2, R3。どちらも
    戻り値は R0）。**MACH/MACL は入っていない**ので、DIVU/DIVS が書く MACH/MACL を戻さないと
    呼び出し側の MACL（`mul.l`の結果）が化けうる。退避にはこの一覧のレジスタだけを使う
  - `HOBICOM_ISA=m3`でも同じ関数名で呼ばれる（`gcc/config/sh/sh.cc` 863-872行で SH1〜SH3 は
    `SH_DIV_CALL_DIV1`。`-m2` / `-m3`で実際にコンパイルして確認）。`%`も`__sdivsi3` / `__udivsi3`
    と`mul.l`で計算されるので、`__modsi3`等は普通は呼ばれない
  - **0 除算の結果が libgcc と違う。** 符号付きで libgcc は`0`、HW は商`0xFFFFFFFF`（-1）。
    C では未定義なのでどちらも誤りではないが、うっかり 0 で割っているプログラムは挙動が変わる
  - 約束の試験（2026-10-20、hobicom-artix の`firmware/divmac_core.S`）: 18 件（除数 1〜0x80000000、
    符号の組み合わせ）× 2 通りの呼び方（`lds`で MACH/MACL を入れて呼ぶ / `jsr`の遅延スロットで
    `mul.l`）で、商・MACH・MACL・保存すべきレジスタを 234 件見る。シミュレーション
    （`rtl/tb_divmac.v`、実際の CPU コア、ACK の待ち有り/無し）と実機の両方で**失敗 0**。
    退避の無い前の版では MACH/MACL の失敗が 72 件出ることを、同じ試験で確認してある
  - 速さ（hobicom-artix の`firmware/divdemo.c`、320x240・1画素5除算・60フレーム）:
    SW 112,864 ms / この版 64,517 ms（退避の無い前の版は 61,455 ms。退避は 1 回約 6 サイクル）。
    フレーム 0 のチェックサムが全部`0FC3508E`（ホストの gcc で計算した期待値）で一致
  - 未確認: 0 除算と`INT_MIN / -1`（試験に入れていない）
- `libc_min.c` -- 最小 libc（memcpy / memset / memmove / strlen / strcmp / strncmp / strncpy /
  strchr / strrchr）。`-nostdlib` の C プログラムでリンクする。元は betty の`betty_libc_sh2.c`
- `lib/cxxrt.cpp` -- 軽い C++ の実行時に要る物（new / delete、`hb_run_ctors()`など）。C++ の経路で自動でリンクする（`docs/cxx.md`）
- `lib/newlib_min.c` -- newlib をほびこんにつなぐ最小の物（`_sbrk` / `_write`を UART1 へ など。どれも弱い定義）。ちゃんとした C++ の試験で使う
- `include/cxx/` -- 偽の C++ ヘッダ（`<cstring>`などは C のヘッダを読むだけ、`<new>`は placement new だけ）
- `tools/build-gxx.sh` -- sh-elf-g++（GCC 13.2.0）を作る。Ubuntu の`sh-elf-gcc`と版が違うと止まる。`--full`で libstdc++ まで作る（`toolchain/full/`）
- `build.sh` -- 上記一式を使った最小ビルドスクリプト（`fpu_hw.S` / `div_hw.S` を既定でリンクし、`tools/check_isa.sh` で命令を検査する）
- `tools/check_isa.sh` / `tools/check_isa_test.sh` -- このコアで動かない命令の検査と、その試験（上の「命令の検査」）
- `lib/` -- 形式のライブラリ。lze / inflate / tga はハードに依存しない (PC 版でも同じソース)。vgm は実機用の直叩き
  - `lze.c` / `lze.h` -- LZE の展開。`lze_decode()`、`"LZE\x1a"` の判定 `lze_is_wrapped()`。
    辞書 16KB は .bss (SH2 で .text 約 0.5KB)。**LZE には検査が無いので、壊れたデータも「成功」で返る**
  - `inflate.c` / `inflate.h` -- gzip (deflate) の展開。`gzip_decode()` (CPU1 以降からは表を外に置く `gzip_decode_work()`)、判定 `gzip_is()`。
    書き先がそのまま参照窓、ハフマン表はスタック (約 1.5KB)。CRC32 は見ず、末尾の ISIZE と長さを照合
    (SH2 で .text 約 2KB)
  - `tga.c` / `tga.h` -- TGA (16bpp ARGB1555、type 2 / 10) を RGB565 へ。`tga_info()` / `tga_decode()`
    (書き先の 1 行の画素数 stride を指定、透過は keycol へ)。ID 欄・カラーマップ・左下原点・α 0 ビット・
    行をまたぐ RLE も扱う。ファイルを読むのは呼び出し側 (LZE / gzip で包んだものは先に展開)
    書き出しは `tga_header()` と、ARGB1555 の 1 行を RLE にする `tga_rle_row()` (`tests/tga_test.sh`)
  - `vgm.c` / `vgm.h` -- VGM プレイヤー (YM2413 + SN76489)。**メモリ上の生の VGM だけ**を `vgm_start_mem()` で
    受け取り (コピーしない)、1ms 割り込みか待ちループから `vgm_pump()` を回す。`hwmap.h` の
    `AUD_OPLL` / `AUD_PSG` / `TMR_MS` を直叩き。表示用のレジスタのシャドウ (`vgm_shadow()`) あり。
    YM2612 の DAC を DAC ストリーム制御 (0x90-0x95) で鳴らす VGM (ほびこんトラッカーの PCM 入り) は PCM プレイヤで鳴らす
    (トラッカーの曲をそのまま鳴らすための物。PCM プレイヤを占有するのでゲームには向かない)
  - `vgm_file.c` -- おまけの `vgm_load()`。ファイルを読み、`.VGL` (LZE) / `.VGZ` (gzip) なら展開して生の VGM を返す
    (`iocs.h` と lze / inflate を使う)
  - `htrk.c` / `htrk.h` ほか -- ほびこんトラッカー (Protracker 方式の作曲ソフト) の曲 (.HBT) の再生ルーチン。OPLL + PSG +
    PCM (CPU で 8 本まで混ぜる) を 1ms 割り込みの `htrk_tick_ms()` から鳴らす。`htrk_file.c` が .HBT を読む / 書く、
    `htrk_hw.c` が音源への書き込みと PCM の輪のバッファ、`htrk_vgm.c` が曲を VGM にする (要る人だけ。`htrk_hcode.c` も要る)。
    ゲームの効果音 (符号付き 8bit のサンプル) も `htrk_sfx_play()` で曲の PCM に混ぜて鳴らせる (曲が無くても鳴る)。
    `htrk_hcode.c` は曲名のほびこんコード ⇄ Unicode。
    `htrk.c` / `htrk_file.c` / `htrk_vgm.c` / `htrk_hcode.c` はハードに依存しない (`-DHTRK_HOST`)。詳しくは `docs/htrk.md`。
    **元はトラッカー側** (試験を持っている)。直したらトラッカーの inbox に知らせる
  - `kbd.c` / `kbd.h` -- キー入力の共通部品。`kbd_poll()` で押したキーを文字 (ほびこんコード) か `KEY_*` で返す。
    GETKEYEV (古い ROM なら GETKEY の差分)、英語配列、F12 でかな (英 → カナ → かな)、F11 でローマ字 ⇔
    かな直接 (JIS かな配列)、キーリピート (`kbd_set_repeat()`、既定 400ms / 40ms、0 で止める)。
    `input_romaji.c` と一緒にリンクする
  - `input_romaji.c` / `input_romaji.h` -- ローマ字 → かなの変換 (hobicom_basic から)
  - `hbv.c` / `hbv.h` -- HBV 動画 (仕様 `docs/hbv-format.md`) のヘッダ解析と CPU でのフレーム展開 (ソフト版、ハード非依存)
  - `hbv_play.c` -- HBV の実機の再生 (直叩き)。`hbv_load()` で DDR3 へ読み、`hbv_play()` で DMA のコマンド FIFO と
    レイヤ 0 の BASE 差し替えと PCM で再生。ループ指定に従う (`HBV_PLAY_ONCE` で 1 回)。中断・シークは呼び出し側の
    入力関数 (`HBV_IN_*` を返す)。`hbv_play_stream()` は SD から読みながら再生する (rev7 の PCM 分散配置、尺の
    上限なし)。`hbv_set_stats()` で計測。本体は betty の `src/hbv.c` と同じ処理の二重持ち (betty 版は PC エミュ用)
- `tools/` -- PC 側の道具
  - `hbv_encode.py` -- 動画 → .hbv のエンコーダ (`avi2frames.py` と numpy、ffmpeg が要る)。`--verify` で往復確認。
    `--tol` (実写向け非可逆)、`--merge-skip` (既定 4)、`--stream` (分散配置と規定の検査)、`.hbv` 入力の打ち直し
- `NOTICE.md` -- 第三者の成果物の出どころとライセンス
- `examples/hello/` -- 動作確認用の最小サンプル（ASCII文字プレーン(面0)にテキストを表示するだけ）
- `examples/hbvplay/` -- `lib/hbv_play.c` の確認用プレイヤー。SD 直下の `MOVIE.HBV` を再生 (分散配置なら
  ストリーミング)、キーボードの ← → / PageUp・PageDown でシーク
- `examples/hbtplay/` -- `lib/htrk*.c` の見本。SD 直下の .HBT を選んで鳴らす (PCM も)。組み方は `hbtplay.c` の頭
- `examples/sndtest/` -- 音の lib をまとめて確かめる。SD 直下の .VGM / .HBT を選んで鳴らし、PCM のレジスタを出す。
  B で PCM の効果音の代わり (曲が PCM を使っていないときだけ)
- `firmware/` -- ブート ROM (sdboot / IOCS / FatFs)。`./build.sh --rom` で `sdboot.bin` を作る

### 文字の出し方

- 1バイトの文字（ほびこんコード）は`iocs_puts` / `iocs_putc`（面0）
- **IOCSが出せる文字は、ハードが表示できる1バイトのほびこんコードだけ。**
  漢字はSDKでソフトで描く（フォントはファイルから読む。形は改めて考える）。
  2026-11-02 にハードの漢字ROMと漢字モード、IOCSの`iocs_kputc` / `iocs_kputs`（0x06 / 0x07）を外した
  （hobicom-artix の docs/kanji-removal.md）

## ライセンス

SDK 本体は **0BSD** (`LICENSE`)。使用・改変・再配布は自由、著作権表示も不要。
SDK でビルドしたプログラムにも条件は付かない。

例外 (それぞれの元のライセンスのまま):

* `firmware/fatfs/` — ChaN 氏の FatFs (1 条項 BSD 相当)。ソースを再配布するときは著作権表示を残す
* `fonts/misaki_gothic.bdf` — 美咲フォント (自由に利用・再配布可)
* `fonts/mplus_j10r*.bdf` — M+ BITMAP FONTS (自由に利用・再配布可)

出どころの詳細は `NOTICE.md`。
