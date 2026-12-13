# ほびこん プログラミング・リファレンス (Claude 向け)

**このファイルと hobicom-sdk だけで、ほびこん (SH-2 互換 CPU「Aquarius」の FPGA ホビーコンピュータ) の
新しいプログラムを書いて組めるようにするための資料。** 人間向けの説明より、番地・ビット・決まり・罠を優先して並べる。

* 対象: hobicom-sdk `aa043da` 以降、ハードはタグ `hw-verified-20261103-kintex-ncpu8-cas-tsr`
  (hobicom-artix `9f5db8e` / hobicom-kintex `a6311cb`) の版。ほびこん zero (Cyclone V) は対象外
* **CPU の数は環境で違う** (artix 1 個、kintex 8 個、実験の版 13 個、QEMU 版は最大 32 個)。
  プログラムは `CPU_PRESENT` を読んで、1 個でも N 個でも動くように書く (§12)
* 正 (いちばん信じてよいもの): `sdk/hwmap.h`、`sdk/iocs.h`、`sdk/build.sh` と `sdk/lib/*.h`。食い違ったらそちらが正。
  ハードの RTL は hobicom-artix (`rtl/`、`rtl2/`、`parts/`)。設計の文書は hobicom-artix `docs/`
* 書いた日: 2026-11-05

---

## 0. 全体像 (1 段落)

CPU は SH-2 互換 (ビッグエンディアン、32bit、gcc `sh-elf-gcc -m2`)。プログラムは SD カードの `HOBICOM.SYS` を
起動 ROM が DDR3 の `0x2000_0000` へ読み込んで飛ぶ。画面は 320×240 RGB565 (59.5Hz)、グラフィックのレイヤ 4 枚
(16bpp か 8bpp) + テキストの面 4 枚。音は OPLL (YM2413 互換) + PSG (SN76489) + PCM + DAC。IOCS (`TRAPA #32`) が
画面の文字・キー・SD のファイルを提供する。CPU ごとに FPU・CORDIC・DMA・CPU 専用メモリ 64KB を持つ。
OS は無い。保護も無い (全部直接叩いてよい)。

---

## 1. ビルド

```
<SDK>/build.sh <出力名> <prog.c> [追加の .c / .S ...]
  → <出力名>.elf / <出力名>.dis (逆アセンブル) / <出力名>.map / <出力名を大文字>.SYS
```

* `.SYS` を SD カードのルートに **`HOBICOM.SYS`** という名前で置き、リセットすると起動する
* 組み方 (`build.sh`): `sh-elf-gcc -m2 -mb -O2 -nostdlib -ffreestanding -Wall -Wextra -I <SDK> -T <SDK>/ddr3.ld
  <SDK>/crt0_ddr3.S <SDK>/fpu_hw.S <SDK>/div_hw.S <追加> <prog.c> -lgcc`
  * **`fpu_hw.S` (浮動小数) と `div_hw.S` (整数の割り算) はいつもリンクされる。** libgcc の `__addsf3` / `__udivsi3`
    などを同じ名前で上書きして HW を使う。C で `float` や `/` を書けば HW が使われる
  * **libc は無い。** `memcpy` / `memset` / `strlen` などが要るなら `<SDK>/libc_min.c` を追加のソースに渡す
    (中身: memcpy memset memmove strlen strcmp strncmp strncpy strchr strrchr)。**gcc は大きな構造体の代入や
    配列の初期化子で、勝手に `memcpy` / `memset` を呼ぶ**ことがある。リンクで `undefined reference to memset`
    が出たら `libc_min.c` を足すか、初期化子をやめる
  * `printf` などの stdio は無い。画面に数字を出すのは自分で書く (§14 のひな形に `put_dec` がある)
* 環境変数:

| 変数 | 既定 | 意味 |
|---|---|---|
| `HOBICOM_OPT` | `-O2` | 最適化 (`-Os` など。`-D` も入れられる) |
| `HOBICOM_ISA` | `m2` | `m3` にすると SHAD / SHLD (量が変数のシフト) を使う。§1.1 |
| `HOBICOM_CHARSET` | (無し) | `shift_jis` にすると文字列リテラルを SJIS で埋め込む。**既定は UTF-8 のまま** |
| `HOBICOM_SOFTLIB` | 0 | 1 で `fpu_hw.S` / `div_hw.S` をリンクしない (libgcc のソフト版。比べる用) |
| `HOBICOM_ISA_CHECK` | (失敗) | `warn` で `check_isa` の異常を警告だけにする |

* **`check_isa`:** `build.sh` は `.SYS` を作る前に `tools/check_isa.sh` で、このコアで動かない命令
  (`pref`、SH-3 の制御レジスタの命令、RTE の遅延スロットの pop、正体不明の `.word`) が無いかを見る。
  異常があれば `.SYS` はできない。CAS.L (`.word 0x2543`) は通る
* 例: `cd myprog && <SDK>/build.sh myprog main.c sub.c <SDK>/lib/font.c` → `MYPROG.SYS`

### 1.1 `-m2` と `-m3`

* 既定は `-m2` (素の SH-2)。このコアは SH-3 の SHAD / SHLD (量が変数のシフト) だけを足してあり、`-m3` で使える
* `-m2` では `x >> n` (n が変数) が libgcc の関数呼び出しになり遅い。**内側のループでは量が変数のシフトを避ける**
  (1 ビットずつ送る、定数シフトにする)。それで `-m2` のままで `-m3` と同じ速さになる (fontdemo で確かめた)
* **`-m3` の罠:** このコアの RTE は素の SH-2 のまま (戻り先をスタックから pop する)。gcc は `-m3` だと RTE の
  遅延スロットに pop を詰めることがあり、割り込みの後に止まる。**割り込みのハンドラは pragma で挟む:**

```c
#pragma GCC optimize ("no-delayed-branch")
void __attribute__((interrupt_handler)) my_isr(void) { ... }
#pragma GCC reset_options
```

  `check_isa` が RTE の遅延スロットの pop を見つけたら `.SYS` を作らない
* `-m3` の `__builtin_prefetch` は `pref` (このコアでは暴走) になる。使わない (既定では出ない)

### 1.2 文字列リテラルの文字コード

* 既定では UTF-8 のまま (gcc の既定)。SDK の `font_*` (§5.2) は UTF-8 を読む
* IOCS の `iocs_puts` は 1 バイトの「ほびこんコード」(§5.1)。**ASCII 以外の日本語を `iocs_puts` に渡しても出ない**
* `HOBICOM_CHARSET=shift_jis` で組むときは、`font_*` に渡す日本語を `u8"..."` と書く (どちらでも UTF-8 になる)

---

## 2. 実行環境 (起動・メモリの配置)

* 起動 ROM (`0x0000_0000`、16KB) が SD の `HOBICOM.SYS` を `0x2000_0000` から読み込み、`0x2000_0000` へ `jmp`
* `crt0_ddr3.S` が `.bss` を 0 で埋め、SP = `_stack_top` にして `main()` を呼ぶ。**`main` は戻らない前提**
  (戻ったら無限ループ)。`.data` は `.SYS` にそのまま入っている (初期化子つきの static はそのまま使える)
* リンカ (`ddr3.ld`): `.text` `.rodata` `.data` `.bss` を `0x2000_0000` から順に、そのあとにスタック 32KB
  (`_stack_bottom` 〜 `_stack_top`、下へ伸びる。溢れると `.bss` を踏む)。**プログラムの終わりは `.map` の
  `_stack_top` で見る**
* **大きなバッファ (フレームバッファなど) の番地は自分で決める。** `_stack_top` より上、
  `hw_mem_user_end()` より下。DDR3 の実容量はボードで違う (artix 512MB、kintex 256MB)。**実容量の末尾 1MB は
  起動 ROM (IOCS) の RAM なので使わない。** `hw_mem_user_end()` (`hwmap.h`) = 使ってよい終わり (含まない)

```c
#include "hwmap.h"
uint32_t end = hw_mem_user_end();   /* artix 0x3FF0_0000、kintex 0x2FF0_0000 */
```

* よく使う置き方 (例): プログラム `0x2000_0000-` / フォント `0x2040_0000` / フレームバッファ `0x2060_0000-`。
  フレームバッファどうしは 1 面 (320×240×2 = 153,600 B) 以上あける
* **置いた番地が安全かの確かめ方:** 組んだあとの `<出力名>.map` で `_stack_top` を探し (`grep _stack_top x.map`)、
  自分で決めたバッファの先頭がそれより上にあるかを見る。プログラムが大きくなったら (大きい表や配列を足したら)
  見直す
* 起動時の状態: 割り込みは全部マスク (`SR.IMASK = 15`)、VBR = 0 (ROM のベクタ表)、レイヤは全部非表示、
  テキストの面は IOCS が文字の面 0 (ほびこんコード) + overlay にしてある (`TCTRL = 0x03`)
* CPU0 のスタックは DDR3 (キャッシュはライトスルーなので、スタックを多く使う処理は遅い)。CPU 専用メモリに
  移すと速くなる (§12.6 `call_on_stack`)

---

## 3. メモリマップ

| 番地 | 中身 | CPU1 以降から |
|---|---|---|
| `0x0000_0000` | 起動 ROM 16KB (読むだけ)。`0x80` に IOCS の入口 (ベクタ 0x20) | 見える (同じ中身) |
| `0x0100_0000` | **CPU 専用メモリ 64KB** (BRAM、CPU ごとに別の実体、速い、キャッシュ無し)。64KB で折り返す。電源投入時の中身は不定。起動 ROM と CPU1 以降はスタックに先頭 4KB (`0x0100_0000-0x0100_0FFF`、SP の初期値 `0x0100_1000`) を使う | 自分の分 |
| `0x0200_0000` | I/O ブロック (§3.1) | **FPU / CORDIC / vblank (+0x1C、+0xE4) / 1ms 割り込み (+0xE0、+0xEC の `[1]`) だけ** |
| `0x0201_0000` | CPU 情報エリア (§3.2) | 見える (CPUID は自分) |
| `0x0202_0000` | CPU 起動メールボックス (§12.2) | 見える |
| `0x0203_0000` | **共有 RAM 64KB** (全 CPU で 1 つ、キャッシュ無し、0-wait、CPU が 1 個でもある)。先頭 32 語 (`+0x00-0x7C`) は CAS.L 用スロットとして約束している (中身は同じ RAM)。電源投入時の中身は不定 | 見える |
| `0x0300_0000` | 音 (§11) | 見えない |
| `0x0A00_0000` | テキスト VRAM 4 面 (面 n = `+n*0x1_0000`、1 面 2,400 語) | 見えない |
| `0x0B00_0000` | 画面レジスタ (§4)。`+0x300-0x3FF` は CPU ごとの DMA (§10) | **DMA (`0x0B00_0300-03FF`) だけ** |
| `0x0B01_0000` | 8bpp パレット (1,024 語) | 見えない |
| `0x2000_0000-0x3FFF_FFFF` | DDR3 (キャッシュ経由。実容量より上は折り返し) | 見える (自分のキャッシュ経由) |

* **見えない番地を CPU1 以降が読むと 0、書きは無視** (ACK は返る)。**`TMR_US` / `TMR_MS` も CPU1 以降には見えない**
  (読むと 0)。時間を測るのは CPU0
* `0x0B04_0000` (前の漢字 ROM) / `0x0B02` / `0x0B03` (前の BG) は外した。読むと 0
* 0x0 系の割り当ての無い番地は、ROM の折り返しが読める (書いても何も起きない)。使わない

### 3.1 I/O ブロック `0x0200_0000` (`hwmap.h` に定義あり)

| オフセット | 名前 (`hwmap.h`) | 中身 |
|---|---|---|
| `+0x00` / `+0x04` | `FCPAD0` / `FCPAD1` | FC (ファミコン互換) パッド。押下 = 1。`[7]A [6]B [5]SELECT [4]START [3]上 [2]下 [1]左 [0]右` |
| `+0x08` | `TMR_MS` | 1ms のフリーランカウンタ (32bit、50MHz から作る、ボードによらない) |
| `+0x0C` | `TMR_US` | 1µs のフリーランカウンタ (32bit) |
| `+0x10/14/18` | `GPIO_DIR/OUT/IN` | `[26-31]` LED ×6 (`DIR` のビットを 1 にすると `OUT` で点灯)。`[24]` IN = DDR3 の校正済み |
| `+0x1C` | `VBLANK_LEVEL` | `[0]` = いま帰線中か (ラッチしない) |
| `+0x20-0x2F` | `SPI0_BASE` | SD カード (IOCS が使う。直接触らない) |
| `+0x30-0x3F` | `SPI1_BASE` | W5500 イーサネット |
| `+0x60-0x7F` | `FPU_BASE` | FPU (CPU ごと、§9.1) |
| `+0x80-0x8F` | `CORDIC_BASE` | CORDIC (CPU ごと、§9.2) |
| `+0x90` | `RNG_RAW` | ジッタの生のエントロピー (種にだけ使う) |
| `+0x94` | `RNG_LFSR` | 読む: 32 ステップ進めた値。書く: 種 |
| `+0xA0-0xA8` | `UART_DATA/STATUS/BAUD` | UART1 (キーボード変換機 CH9350 と共有の受信。普段は使わない) |
| `+0xB0-0xB8` | `UART2_*` | UART2 (シリアルプリンタ用) |
| `+0xC0-0xDF` | — | キーボード (CH9350)。**IOCS の `iocs_getkey` を使う** |
| `+0xE0` | `IRQ_ENABLE` | 割り込みの許可 `[0]` vblank `[1]` 1ms `[2]` W5500 `[3]` EXT `[4]` ラスタ。CPU1 以降は `[1]` だけ (CPU ごと、§8) |
| `+0xE4` | `VBLANK_LATCH` | `[0]` = 前回読んでから vblank があった。**読むと消える** (CPU ごと) |
| `+0xE8` | `IRQ_DBG` | `[15:0]` vblank の回数 `[19:16]` 要求レベル |
| `+0xEC` | `IRQ_PEND` | 割り込みの保留 `[0]` vblank `[1]` 1ms `[4]` ラスタ。**1 を書いて消す** (§8)。CPU1 以降は `[1]` だけ |
| `+0xF0/F4/F8` | `TEMP_RAW/TEMP_C/TEMP_CAL` | FPGA の温度 (`TEMP_C` = 摂氏、符号付き) |

### 3.2 CPU 情報エリア `0x0201_0000`

| オフセット | 名前 (`hwmap.h`) | R/W | 中身 |
|---|---|---|---|
| `+0x00` | `CPUINFO_CPUID` | R | 自分の CPU 番号 (0〜) |
| `+0x04` | `CPUINFO_PRESENT` | R | 存在する CPU のビット列 (bit n = CPU n。CPU0 は bit0) |
| `+0x10` | `CPUINFO_MEM_SIZE` | R | DDR3 の実容量 (バイト)。`hw_mem_size()` |
| `+0x20` | `CPUINFO_CACHE_MODE` | R/W | 自分のキャッシュ `[0]` 0 = ライトスルー (電源投入時) / 1 = ライトバック (§12.4) |
| `+0x24` | `CPUINFO_CACHE_FLUSH` | R/W | 書く: 自分の汚れた行を DDR3 に書き出す (終わるまで待たされる)。読む: 汚れた行の数 |
| `+0x28` | `CPUINFO_CACHE_CLR_SELF` | W | 自分のキャッシュを書き出してから捨てる (値は無視。終わるまで待たされる) |
| `+0x2C` | `CPUINFO_CACHE_CLR_ALL` | R/W | 書く: 全 CPU のキャッシュを書き出してから捨てる (書いた CPU は待たない)。読む: まだ終わっていない CPU のビット列 |

* `+0x08` / `+0x0C` は前の番地 (CLR_ALL / CLR_SELF と同じ動き)。当面残っているが、新しく書くものは `+0x28` / `+0x2C` を使う

---

## 4. 画面

### 4.1 重ね順と出力

```
最前: テキストの面 (不透明な点を出していれば必ず勝つ)
      グラフィックのレイヤ 3
      レイヤ 2
      レイヤ 1
      レイヤ 0
最背: BACKDROP の色 (全部透過のとき)
```

* 320×240、RGB565、59.5Hz (VGA には 640×480 で出る)。**解像度は固定**
* RGB565: `((r>>3)<<11) | ((g>>2)<<5) | (b>>3)` (r, g, b は 0-255)

### 4.2 グラフィックのレイヤ (`0x0B00_0200 + n*0x20`、n = 0-3)

| オフセット | 名前 | 中身 |
|---|---|---|
| `+0x00` | BASE | フレームバッファの先頭。**128bit 語 (16 バイト) の番号**: `(番地 - 0x2000_0000) >> 4` |
| `+0x04` | STRIDE | 1 行の長さ。**128bit 語の数**。16bpp の 320 画素 = 40、8bpp の 320 画素 = 20 |
| `+0x08` | VHEIGHT | 縦の折り返しの高さ (ライン)。**240 以上** |
| `+0x0C` | SCRX | 横スクロール (画素) |
| `+0x10` | SCRY | 縦スクロール (ライン) |
| `+0x14` | KEYCOL | 透過色 RGB565 (16bpp のときだけ) |

* スクロールは「加算 → 比較 → 引く」で 1 周ぶんだけ回る。横は `STRIDE × (16bpp なら 8、8bpp なら 16) 画素`、
  縦は `VHEIGHT` で折り返す。**SCRX / SCRY は折り返しの大きさ未満にする** (自分で畳む)
* 縦長のフレームバッファ (`VHEIGHT` を大きく、最大 4,095) を確保して `SCRY` を動かせば、絵を描き直さずに
  縦スクロールできる (輪のように使える)
* レジスタはラインごとに取り込まれる。フレームの途中で書くと、その次のラインから効く。**ちらつかせたくなければ
  vblank の間に書く** (ダブルバッファの BASE の差し替えも vblank で)。**帰線中に書いた値は、次のフレームのライン 0
  から効く** (ライン 0 の取り込みは帰線の最後)。描くのが 1 フレームに間に合わなければ、差し替えが次の vblank に
  延びるだけ (表示は前の面のまま)

### 4.3 共通 (`0x0B00_0280`)

| 番地 | 名前 | 中身 |
|---|---|---|
| `0x0B00_0280` | CTRL | `[3:0]` レイヤの表示 ON / `[7:4]` 透過を使う / `[15:8]` **モード欄** (レイヤ n は `[9+2n:8+2n]`、`00` = 16bpp / `01` = 8bpp / `10`・`11` は予約で書かない) |
| `0x0B00_0284` | BACKDROP | 全部透過のときの色 (RGB565) |
| `0x0B00_0288` | STATUS | 表示の読み出しが間に合わなかった数 (書くと消える) |
| `0x0B00_028C` | LINE | 表示中は `[7:0]` = 今のライン (0-239)、帰線中は `[15]` = 1 で `[7:0]` = 240 |
| `0x0B00_0290` | LINECMP | ライン一致割り込みの比較ライン (0-239。240 以上で起きない。リセット時 240) |

* 例: レイヤ 0 を 16bpp、レイヤ 1 を 8bpp で透過あり、両方表示 → `CTRL = 0x03 | (0x2 << 4) | (0x1 << 10)`
* `0x0B00_02A0-02FF` は診断用。**触らない** (リセット時の値で正しく動く)
* **CTRL に昔のプログラムの `(4u << 8)` を書かない** (レイヤ 1 が 8bpp になる)

### 4.4 16bpp と 8bpp のフレームバッファ

* **16bpp:** 1 画素 2 バイト、行は `STRIDE × 16` バイト。画素 (x, y) は `BASE番地 + y*STRIDE*16 + x*2` の
  `uint16_t` (ビッグエンディアン。32bit で 2 画素を書くなら上位 16bit が左の画素)。透過は「色 == KEYCOL」
  (CTRL `[4+n]` が 1 のとき)
* **8bpp:** 1 画素 1 バイト (パレットの番号)、行は `STRIDE × 16` バイト。CTRL `[4+n]` が 1 のとき **番号 0 が透過**
  (0 なら番号 0 も不透明)。パレットは `0x0B01_0000 + ((レイヤ番号 << 8) | 番号) * 4` の下位 16bit (RGB565)。
  レイヤごとに 256 色
* フレームバッファは DDR3 なので、CPU の書き込みはキャッシュ (ライトスルー) 経由でそのまま表示に届く。
  大きい塗りつぶしやコピーは DMA (§10) が速い

### 4.5 テキストの面 (`0x0A00_0000`)

* 4 面 (面 n は `0x0A00_0000 + n*0x1_0000`、`hwmap.h` の `TXT_PLANE(n)`)、1 面 2,400 語。どの面も
  「文字の面」か「ビットマップ」のどちらか
* テキストの CTRL (`0x0B00_0000`、`SCR_CTRL`): `[0]` overlay / `[1]` 文字の面を使う / `[3:2]` 文字の面にする面番号 /
  `[6:4]` 予約。**書くだけで読み戻せない。** 起動時は IOCS が `0x03` (面 0 が文字、overlay)
* **文字の面:** 40 列 × 30 行、1 語 1 文字 (下位 8bit = ほびこんコード、§5.1)。番地 = `面の先頭 + (row*40 + col)*4`。
  字は 8×8 (ハードのフォント ROM)。コード 0 は空 (透過)
* **ビットマップの面:** 1bpp、1 ライン 32bit × 10 語。点 (x, y) は語 `y*10 + (x>>5)` のビット `31 - (x & 31)`
  (**語の最上位ビットが左端**)
* 色: テキストのパレット (`0x0B00_0100 + i*4`、16 色、下位 16bit が RGB565)。
  * overlay = 1: 点の立っている一番小さい番号の面 n で `pal[1 << n]` (面 0 → pal[1]、面 1 → pal[2]、面 2 → pal[4]、面 3 → pal[8])
  * overlay = 0: 4 面のビット `{面3,面2,面1,面0}` を番号にして `pal[番号]` (番号 0 は透過)
* テキストの面は全部のグラフィックより前に出る。テキストを消すときは面を 0 で埋める (`iocs_cls()` は 4 面とも 0)

### 4.6 vblank を待つ

```c
while (VBLANK_LEVEL & 1) { }      /* 帰線が明けるのを待つ */
while (!(VBLANK_LEVEL & 1)) { }   /* 次の帰線の始まりを待つ */
```

または `VBLANK_LATCH` (`0x0200_00E4`、読むと消える) で「前回から vblank があったか」。割り込みは §8

---

## 5. 文字

### 5.1 IOCS の文字 (ほびこんコード)

* `iocs_locate(x, y)` (0-39, 0-29) / `iocs_putc(c)` / `iocs_puts(s)` / `iocs_cls()`。面 0 の文字の面に書く
* ほびこんコード (1 バイト): `20-7E` ASCII、`A1-DF` 半角カタカナ (JIS X 0201)、`86-9F` と `E0-FD` ひらがな、
  `80-83` ゐヰゑヱ。それ以外は空白。**UTF-8 でも SJIS でもない**
* 半角カナとひらがなを `iocs_puts` で出すには、バイトを `"\xB1\xB2"` のように直接書く
  (UTF-8 のソースに `"ｱｲ"` と書くと 3 バイトの UTF-8 になって化ける)
* 漢字は IOCS では出せない (§5.2)

### 5.2 SDK の `font_*` (UTF-8、ソフトで描く)

* `#include "lib/font.h"`、ソースに `<SDK>/lib/font.c` を足す。設計は `sdk/docs/text-draw.md`
* フォントは HFNT (`tools/bdf2hfnt.py` で BDF から作る)。美咲 8×8: `python3 <SDK>/tools/bdf2hfnt.py
  <SDK>/fonts/misaki_gothic.bdf MISAKI.HFN` (93KB)。M+ 10×11: `... fonts/mplus_j10r.bdf fonts/mplus_j10r-iso.bdf
  fonts/mplus_j10r-jisx0201.bdf MPLUS10.HFN` (194KB)。**SD に一緒に置いて** `font_load` で読む

```c
Font f; FontSurf s;
font_load(&f, "/MISAKI.HFN", 0x20400000u, 0x40000u);       /* SD から DDR3 へ。失敗 -1 */
font_surf_g16(&s, FB, 640, 320, 240);                        /* 16bpp: 先頭番地, 1 行のバイト数, 幅, 高さ */
int x = font_puts(&f, &s, 10, 20, "漢字も出る", 0xFFFF, FONT_NOBG);   /* 戻り値は次の x */
```

* **SD のマウントは要らない** (起動 ROM がマウント済み)。`font_load` は読めなければ -1 を返す (ファイルが無いなど)。
  そのときは `Font` を使わない (字は出ない)
* `font_surf_g16` / `font_surf_g8` の **stride は 1 行のバイト数** (16bpp 320 画素なら 640)。レイヤの `STRIDE`
  (128bit 語の数、40) とは単位が違う
* 描く先: `font_surf_tx1(&s, 面)` (テキストの面 1 面に 1bpp。fg/bg は 0/1)、`font_surf_tx16(&s)` (4 面で 16 色。
  fg/bg は 0-15。**先にテキストの CTRL を `[0]` = 0、`[1]` = 0 にしておく**)、`font_surf_g16` (RGB565)、
  `font_surf_g8` (パレットの番号)
* `bg` に `FONT_NOBG` で背景を塗らない。位置はピクセル単位。はみ出しは切る。改行・折り返しはしない
  (`font_fit(&f, s, 幅)` が収まるバイト数を返すので `font_putsn` で 1 行ずつ描く)。無い字は U+FFFD か空白
* 速さ: M+ 1 字 約 139µs (背景なし、16bpp)。1 秒に約 7,000 字
* 仮想テキスト VRAM (升目・改行・スクロール) の見本: `sdk/examples/textcon/`

---

## 6. IOCS (`TRAPA #32`、`#include "iocs.h"`)

R0 = 機能番号、R4-R7 = 引数、戻り値は R0。`iocs_*()` の inline 関数を呼ぶだけでよい。
**IOCS は CPU0 からだけ呼ぶ** (CPU1 以降は IOCS が使う I/O が見えない)。表に無い番号は `IOCS_UNKNOWN` (`0xFFFFFFFF`)。

| 関数 | 番号 | 中身 |
|---|---|---|
| `iocs_beep()` | 0x00 | 短いビープ |
| `iocs_cls()` | 0x01 | テキストの面 4 枚を 0 に、カーソル (0,0) |
| `iocs_locate(x, y)` | 0x02 | カーソル移動 |
| `iocs_getcur()` | 0x03 | `(y<<8)|x` |
| `iocs_putc(c)` / `iocs_puts(s)` | 0x04 / 0x05 | 面 0 にほびこんコードの文字 |
| (欠番) | 0x06 | 前の漢字。呼ぶと `IOCS_UNKNOWN` |
| `iocs_getkeyev()` / `iocs_keyev_flush()` | 0x07 | キーイベントを 1 件。§7 |
| `iocs_getkey(buf8)` | 0x08 | キーボード。§7 |
| `iocs_getmouse()` | 0x09 | `[2:0]` ボタン `[15:8]` ΔX `[23:16]` ΔY `[31:24]` ホイール (符号付き 8bit、前回からの累積、読むと消える) |
| `iocs_getpad()` | 0x0A | FC パッド ポート 0 (`FCPAD0` と同じビット) |
| `iocs_gettick()` | 0x0B | 1ms カウンタ (`TMR_MS`) |
| `iocs_spi_*` | 0x0C-0x0F | SPI (ch 0 = SD、1 = W5500) |
| `iocs_fs_read(path, ofs, size, dst)` | 0x10 | 読んだバイト数 |
| `iocs_fs_write(path, ofs, size, src)` | 0x11 | 書いたバイト数。`src = NULL` で 0 埋め、`ofs = 0xFFFFFFFF` で末尾に追記 |
| `iocs_fs_list(path, ofs, buf, max)` | 0x12 | `struct iocs_file_info { char name[16]; unsigned size; unsigned attr; }` を埋めた数 (`attr & IOCS_ATTR_DIR` でディレクトリ) |
| `iocs_fs_stat(path)` | 0x13 | サイズ / -1 無い / -2 ディレクトリ |
| `iocs_fs_delete` / `rename` / `truncate` / `mkdir` | 0x14-0x17 | 0 で成功 |
| `iocs_fs_mount(0)` | 0x18 | カードの入れ替えのあとに |
| `iocs_fs_cache(buf, n)` | 0x19 | 同じファイルを少しずつ読むときに速くする (1 スロット 128 バイト)。使い終わったら `iocs_fs_cache(0, 0)` |
| `iocs_fs_work(buf)` | 0x1A | FatFs の作業領域 (`IOCS_FS_WORK_BYTES` = 576 バイト) を速いメモリ (CPU 専用メモリの `0x0100_1000` より上など) に移す。`NULL` で元に戻す。使い終わったら (ほかのプログラムに渡す前も) `iocs_fs_work(0)` |
| `iocs_sd_info()` | 0x1B | SD の速さなど |
| `iocs_getcpuid()` / `iocs_getcpus()` | 0x20 / 0x21 | `CPUID` / `CPU_PRESENT` と同じ |
| `iocs_cache_clear_all()` / `_self()` | 0x22 / 0x23 | キャッシュを捨てる (§12.4) |
| `iocs_sleep_ms(ms)` | (inline) | 1ms カウンタで待つ |
| `iocs_install_vbr(tab)` | (inline) | 自前のベクタ表に IOCS の入口を写す (§8) |

* パス: 先頭 `/` の絶対パス、**8.3 の名前** (長い名前は無い)、大文字小文字は区別しない。例 `"/GAME/DATA.BIN"`
* 戻り値の負値: -1 無い / -2 マウントされていない・カードが無い / -3 読み書きの失敗 / -4 満杯 / -5 引数が変
* 大きいファイルは一度に読める (`iocs_fs_read` の size は大きくてよい。4MB ずつ程度に分けると安全)。
  SD は約 2.3MB/s
* ファイルを読み込む間 (`iocs_fs_read` の中) も、割り込み (1ms など) は入る

---

## 7. 入力

* **キーボード:** `unsigned char k[8]; iocs_getkey(k);` → `k[0]` = 修飾キー (USB HID の並び: bit0 左Ctrl
  bit1 左Shift bit2 左Alt bit3 左GUI bit4-7 右)、`k[2..7]` = 押されているキーの HID のキーコード (最大 6 個、0 は空き)。
  戻り値 1 = 前回から変わった。**戻り値によらず、毎回 8 バイト全部を書く** (`sdk/firmware/iocs.c` の `impl_getkey`)。
  **押されている状態のスナップショット**なので、押し始めは前回と比べて自分で出す (押しっぱなしの間は毎回
  「押されている」が返る。リピートの機能は無い)。毎フレーム呼んでよい
* **キーイベント:** `iocs_getkeyev()` → 0 = 無し、`[7]` = 押した 1 / 離した 0、`[6:0]` = キーコード、
  `[15:8]` = そのときの修飾キー (`k[0]` と同じ並び)。ハードが 32 件ため込むので、呼ぶ間が空いても落ちない
  (文字入力向き)。`IOCS_KEYEV_OVERFLOW` が返ったら溢れて失った → `iocs_getkey` で今の状態を読み直す。
  使い始めに `iocs_keyev_flush()` を 1 回 (古いイベントを捨てる)。`iocs_getkey` と一緒に使ってよい
  (`iocs_getkey` は FIFO に触らない)
* HID のキーコード (よく使うもの): A-Z = `0x04-0x1D`、1-9 = `0x1E-0x26`、0 = `0x27`、Enter `0x28`、Esc `0x29`、
  BackSpace `0x2A`、Tab `0x2B`、Space `0x2C`、F1-F12 `0x3A-0x45`、右 `0x4F`、左 `0x50`、下 `0x51`、上 `0x52`、
  PageUp `0x4B`、PageDown `0x4E`。HID から文字への変換は無い (自分で表を持つ)
* **FC パッド:** `FCPAD0` / `FCPAD1` を直接読む (押下 = 1、`[7]A [6]B [5]SELECT [4]START [3]上 [2]下 [1]左 [0]右`、
  2 つとも同じ並び)。パッドを繋いでいないときは 0 (どのボタンも押されていない)。DATA ピンをプルアップしていて、
  その値を反転して取り込むため (hobicom-artix `rtl/fc_pad.v`、`constrs/hobicom_top.xdc`、
  hobicom-kintex `constrs/kintex_top.xdc`)。読み取りは LATCH のあと CLK を 8 回打ってピンを読むだけで、
  通信の形は確かめない。ピンが Low なら押下になる
* **マウス:** `iocs_getmouse()`

```c
static int key_pressed(int code)        /* code の押し始め (前回は押されていなかった) */
{
    static unsigned char prev[8];
    unsigned char k[8]; int i, now = 0, was = 0;
    iocs_getkey(k);
    for (i = 2; i < 8; i++) { if (k[i] == code) now = 1; if (prev[i] == code) was = 1; }
    for (i = 0; i < 8; i++) prev[i] = k[i];
    return now && !was;
}
```

  (この形はキーを 1 種類だけ見るとき用。何種類も見るなら、1 回読んで全部を判定する)

---

## 8. 時間と割り込み

* 時間: `TMR_US` (1µs)、`TMR_MS` (1ms)。どちらも 32bit で回る。差は `(uint32_t)(now - t0)` で取る。**CPU0 だけ**
* 割り込みは CPU ごと。**CPU1 以降にあるのは 1ms (`[1]`) だけ** (CPU ごとに別の実体、番地・ビット・レベル・ベクタは
  CPU0 と同じで、同じハンドラがどの CPU でも動く)。vblank / ラスタ / W5500 / EXT は CPU0 だけ。
  CPU1 以降が時間を数えたいなら、`TMR_*` は見えないので自分の 1ms 割り込みで数える。使う手順は下と同じ
  (その CPU で自分の VBR → `IRQ_ENABLE = 0x02` → IMASK を下げる → ハンドラで `IRQ_PEND = 0x02`)

| 要因 | レベル | ベクタ | 許可 (`IRQ_ENABLE`) | 消す (`IRQ_PEND` に書く) |
|---|---|---|---|---|
| vblank | 15 | 0x40 | `[0]` | `0x01` |
| 1ms | 8 | 0x41 | `[1]` | `0x02` |
| ラスタ (ライン一致) | 14 | 0x43 | `[4]` | `0x10` |
| W5500 / EXT | 7 / 6 | 0x44 / 0x45 | `[2]` / `[3]` | (機器の側で消す) |

* **使う手順 (3 つとも要る):**
  1. 自前のベクタ表を作る (1024 バイト境界、256 語)。0x00-0x3F は ROM (番地 0) から写す (IOCS の入口 0x20 を含む)、
     要るベクタにハンドラを入れ、`ldc` で VBR に入れる
  2. `IRQ_ENABLE` を書く
  3. SR の IMASK を下げる (`IMASK` より高いレベルだけが入る)
* **ハンドラは入ってすぐ `IRQ_PEND` の自分のビットに 1 を書く。** 消さないと、戻った瞬間にまた割り込む
* ハンドラの中で `float` を使うなら、`fpu_hw.S` の既定 (FPU を使う間は割り込みを止める) のままにする。
  `-DFPU_NOLOCK` で組むならハンドラは整数だけにする
* ラスタ: ライン N の割り込みの中で書いたレイヤのレジスタは、ライン N から効く (割り込みから約 64µs の間に書けば)。
  ハンドラの中で `LINECMP` を書き直せば、同じフレームでもう一度起こせる

```c
#include "hwmap.h"                      /* IRQ_ENABLE / IRQ_PEND はここにある */
static volatile uint32_t g_ms;

#pragma GCC optimize ("no-delayed-branch")
void __attribute__((interrupt_handler)) tick_isr(void) { IRQ_PEND = 0x02u; g_ms++; }
void __attribute__((interrupt_handler)) stub_isr(void) { }
#pragma GCC reset_options

static uint32_t g_vectab[256] __attribute__((aligned(1024)));

static void irq_init(void)
{
    const volatile uint32_t *rom;
    uint32_t i, sr;
    __asm__ volatile ("mov #0, %0" : "=r"(rom));            /* 番地 0 (NULL の扱いを避ける) */
    for (i = 0; i < 0x40u; i++) g_vectab[i] = rom[i];         /* 0x20 = IOCS の入口も写る */
    for (i = 0x40u; i < 256u; i++) g_vectab[i] = (uint32_t)&stub_isr;
    g_vectab[0x41] = (uint32_t)&tick_isr;                     /* 1ms */
    __asm__ volatile ("ldc %0, vbr" : : "r"(g_vectab));
    IRQ_ENABLE = 0x02u;                                       /* 1ms だけ */
    __asm__ volatile ("stc sr, %0" : "=r"(sr));
    sr &= ~0xF0u;                                             /* IMASK = 0 */
    __asm__ volatile ("ldc %0, sr" : : "r"(sr));
}
```

* 割り込みを使わないプログラムは、起動時のまま (IMASK = 15) でよい。止めたいところは
  `__asm__ volatile ("stc sr,r0\n\tor #0xf0,r0\n\tldc r0,sr" : : : "r0");`

---

## 9. 計算の道具

### 9.1 FPU (`0x0200_0060`、CPU ごと)

* C で `float` を書けば `fpu_hw.S` 経由で使われる (`__addsf3` `__subsf3` `__mulsf3` `__divsf3`、比較、
  int ⇔ float、`sqrtf` `fmaf` `fminf` `fmaxf`)。`double` はソフト (遅い)。**float を使う**
* 直接叩くと 2 倍速い (`fpu_hw.S` の関数呼び出しと割り込みを止める手間が無い):

| 番地 | 名前 | 中身 |
|---|---|---|
| `+0x00` / `+0x04` / `+0x08` | OPA / OPB / OPC | オペランド (float のビット列) |
| `+0x0C` | CTL | 書く: `[3:0]` op `[6:4]` 丸め / 小さい op **書くと始まる**。op: 0 fadd 1 fsub 2 fmul 3 fdiv 4 fsqrt 5 fmadd (A*B+C) 6 fmsub 7 fnmadd 8 fnmsub 9 fsgnj 10 fcmp 11 fmax 13 int→float 14 float→int |
| `+0x10` | RESULT | 読む: 結果 (できるまで待たされる) |
| `+0x14` | STATUS | IEEE のフラグ |

```c
#define FPU_REG(o) (*(volatile uint32_t *)(0x02000060u + (o)))
static inline uint32_t fbits(float f) { union { float f; uint32_t u; } v; v.f = f; return v.u; }
static inline float    bitsf(uint32_t u) { union { float f; uint32_t u; } v; v.u = u; return v.f; }
static inline float f_op2(uint32_t op, float a, float b)
{ FPU_REG(0) = fbits(a); FPU_REG(4) = fbits(b); FPU_REG(0xC) = op; return bitsf(FPU_REG(0x10)); }
static inline float f_fma(float a, float b, float c)      /* a*b+c (2 FLOP) */
{ FPU_REG(0) = fbits(a); FPU_REG(4) = fbits(b); FPU_REG(8) = fbits(c); FPU_REG(0xC) = 5u; return bitsf(FPU_REG(0x10)); }
```

* **直接叩くときは、割り込みのハンドラでも FPU を使うなら割り込みを止める** (FPU のレジスタは 1 組)
* 速さ (kintex 50MHz、`docs/fpu.md`): C の float 1 演算 約 46 クロック (1.09 MFLOPS)、直接 fadd / fmul 約 23 クロック
  (2.20)、fmadd 約 26 クロック (3.82 MFLOPS、2 FLOP)、fdiv 約 44 クロック。**8 CPU で 8 倍** (fmadd で 30.6 MFLOPS)

### 9.2 CORDIC (`0x0200_0080`、CPU ごと)

| 番地 | 中身 |
|---|---|
| `+0x00` X / `+0x04` Y / `+0x08` Z | 書く: 入力、読む: 結果 |
| `+0x0C` CTRL | 書く: `[0]` 0 = 回転 / 1 = ベクタ。**書くと始まる**。読む: `[8]` 結果あり `[9]` 動作中 |

* 角度は brad (`2^32` = 360 度、90 度 = `0x40000000`)。結果は Q2.30 (`1.0 = 0x40000000`)
* sin / cos: 回転、`X = 1/gain = 0x26DD3B6A`、`Y = 0`、`Z = 角度` → X = cos、Y = sin。約 20 クロック、`CTRL[8]` を待つ
* **象限はソフトで畳む** (CORDIC が収束するのは ±99.7 度まで):

```c
#define COR(o) (*(volatile int32_t *)(0x02000080u + (o)))
static void sincos(uint32_t ang, int32_t *c, int32_t *s)     /* Q2.30 */
{
    uint32_t q = ang >> 30;
    int flip = (q == 1u || q == 2u);
    COR(0) = flip ? -0x26DD3B6A : 0x26DD3B6A;
    COR(4) = 0;
    COR(8) = (int32_t)(flip ? (ang ^ 0x80000000u) : ang);
    COR(0xC) = 0;                                            /* 回転、始まる */
    while (!(COR(0xC) & 0x100)) { }
    *c = COR(0); *s = COR(4);
}
```

### 9.3 整数の割り算・固定小数点

* `/` と `%` は `div_hw.S` が HW の割り算を使う (いつもリンクされる)
* ほびこんの数の基本は固定小数点 (Q16.16、Q2.14、Q2.30)。FPU は補助。速さが要るところは固定小数点も検討する
* 掛け算は 32×32 → 32 が速い (`mul.l`)。64bit (`uint64_t`) の割り算は libgcc のソフト (遅い)

---

## 10. DMA (`0x0B00_0300`、CPU ごと)

矩形の塗りつぶし・コピー。各 CPU が自分の DMA を持つ (同じ番地)。設定を書いて CTRL に積む。待ち行列 16 段。

| オフセット | 名前 (`hwmap.h`) | 中身 |
|---|---|---|
| `+0x00` | `CDMA_DST` | 転送先 (バイト番地、**偶数**) |
| `+0x04` | `CDMA_SIZE` | `[15:0]` 幅 (**16bit 単位**。16bpp なら画素数 (`hwmap.h` の「画素」はこの意味)、8bpp ならバイト数 ÷ 2) `[31:16]` 高さ (行) |
| `+0x08` | `CDMA_STRIDE` | 転送先の 1 行のバイト数 (偶数) |
| `+0x0C` | `CDMA_FILL` | 塗る色 (RGB565、モード 0) |
| `+0x14` | `CDMA_CTRL` | `[0]` 積む `[2:1]` モード (0 塗り / 1 バイトコピー / 2 ワードコピー) `[3]` vblank を待ってから実行 |
| `+0x18` | `CDMA_STATUS` | `[0]` 動いている (実行中か待ち行列に残りがある) `[1]` vblank 待ち `[8:4]` 待ち件数 |
| `+0x1C` | `CDMA_ELAPSED` | 最後の 1 件にかかった時間 (clk_ddr、約 100MHz のクロック数) |
| `+0x20` | `CDMA_SRC` | 転送元 (偶数、モード 1 / 2) |
| `+0x24` | `CDMA_SSTRIDE` | 転送元の 1 行のバイト数 (偶数) |
| `+0x28` | `CDMA_KEYCOL` | `[15:0]` 飛ばす色 `[16]` 色キーを使う (モード 2) |

* モード 1 (バイトコピー) は **転送元のバイトが 0 なら書かない** (8bpp の透過)。モード 2 は色キーで飛ばせる (16bpp の透過)
* `DST` / `SRC` の上位 8bit が `0x01` なら CPU 専用メモリ (自分の)、それ以外は DDR3。CPU 専用メモリで組み立てて
  DDR3 のフレームバッファへ送るのが速い
* 塗り: `CTRL = 1` (= `CDMA_FILL_GO`)、ワードコピー: `CTRL = 5` (= `CDMA_COPY_GO`)、バイトコピー: `CTRL = 3`。
  vblank を待つなら `| 8`
* 待ち行列が満杯のときに積むと、空くまで CPU が止まる (壊れはしない)
* **DMA は待ち行列で後から動く** (積んだ時点ではまだ終わっていない)。CPU の書き込みはキャッシュを通る別の道なので、
  **DMA と CPU が同じ所に書く順序は保証されない。** DMA で消した面に CPU で描くなら、描く前に `STATUS[0]` が 0 に
  なるのを待つ (`dma_wait()`)。待たないと、CPU の点が後から来た塗りで消えることがある
* **DMA が DDR3 に書いた所を CPU が読むなら、`STATUS[0]` が 0 になるのを待ってからキャッシュを捨てる** (§12.4)
* 1 件の時間は `CDMA_ELAPSED` (clk_ddr、約 100MHz のクロック数) で測れる。1 面の塗りの時間の記録は無いので、
  1 フレーム (約 16.8ms) に収まるかが気になるときは測る
* CPU で 1 語ずつ DDR3 に書くより、DMA の塗りのほうがずっと速い (1 面の消去で 1 CPU 約 11ms の差)

```c
static void dma_fill16(uint32_t dst, int w, int h, int stride, uint16_t col)
{
    CDMA_DST = dst; CDMA_SIZE = ((uint32_t)h << 16) | (uint32_t)w; CDMA_STRIDE = (uint32_t)stride;
    CDMA_FILL = col; CDMA_CTRL = CDMA_FILL_GO;
}
static void dma_wait(void) { while (CDMA_STATUS & 1u) { } }
```

---

## 11. 音 (`0x0300_0000`、CPU0 だけ)

| オフセット | 名前 (`hwmap.h`) | 中身 |
|---|---|---|
| `+0x00` | `AUD_DAC` | 直接の波形出力 (signed 16bit)。書いた値が次のサンプルから出る |
| `+0x04` | `AUD_PCTL` | PCM: `[0]` 再生 `[1]` ループ `[2]` 0 = 8kHz / 1 = 16kHz `[3]` 0 = 8bit / 1 = 16bit。読む: `[4]` 再生中 |
| `+0x08` / `+0x0C` | `AUD_PSTA` / `AUD_PEND` | PCM の先頭 (含む) / 末尾 (含まない)。**32bit 語の番号** (`(番地 - 0x2000_0000) >> 2`) |
| `+0x10` | `AUD_OPLL` | `(reg << 8) | data` で YM2413 のレジスタ 1 つ |
| `+0x14` | `AUD_PSG` | SN76489 に 2 バイト: `(1 バイト目 << 8) | 2 バイト目`。音量は同じバイトを 2 回 |
| `+0x18-0x28` | ピーク | 振幅のピーク (読むと消える) |
| `+0x2C` | `AUD_PPOS` | PCM の再生位置 (先頭からの語数) |
| `+0x40` | `AUD_ACTRL` | `[1:0]` biquad に通す群 (00 通さない) |
| `+0x44-0x68` | `AUD_BIQUAD(i)` | biquad の係数 (Q2.14) |

* PCM の形: 8bit は unsigned (`0x80` = 無音)、1 語に 4 個 `[31:24]` から。16bit は signed、1 語に 2 個 `[31:16]` が先。
  **ビッグエンディアン** (PC の WAV は LE なのでバイトを入れ替える)
* OPLL / PSG は 8 段の FIFO 越し。満杯なら書き込みが待つ

### 11.1 PSG (SN76489) のバイトの形

* クロック 3.579545MHz。トーンの周波数 `f = 3579545 / 32 / 周期` (周期は 10bit、1-1023)。例: 周期 112 ≒ 999Hz、254 ≒ 440Hz
* チャンネル ch: 0-2 がトーン、3 がノイズ
  * 周期: 1 バイト目 `0x80 | ch<<5 | (周期 & 0xF)`、2 バイト目 `(周期 >> 4) & 0x3F`
  * 音量: `0x90 | ch<<5 | 減衰` (減衰 0 = 最大、15 = 無音)。1 バイトのコマンドなので同じバイトを 2 回並べる
  * ノイズ: `0xE0 | fb<<2 | nf` (fb: 1 = ホワイトノイズ、0 = 周期ノイズ。nf: 0-2 = 速さ、3 = チャンネル 2 の周期に合わせる)。これも 2 回並べる
* **電源投入時の音量は不定。** 使う前に 4 チャンネルとも無音にする

```c
static void psg_cmd(uint8_t a, uint8_t b) { AUD_PSG = ((uint32_t)a << 8) | b; }
static void psg_tone(int ch, unsigned period, unsigned att)          /* att 0 = 最大、15 = 無音 */
{
    psg_cmd((uint8_t)(0x80u | (unsigned)ch << 5 | (period & 0xFu)), (uint8_t)((period >> 4) & 0x3Fu));
    psg_cmd((uint8_t)(0x90u | (unsigned)ch << 5 | att), (uint8_t)(0x90u | (unsigned)ch << 5 | att));
}
static void psg_silence(void) { int ch; for (ch = 0; ch < 4; ch++) psg_cmd((uint8_t)(0x9Fu | ch << 5), (uint8_t)(0x9Fu | ch << 5)); }
/* 起動時に psg_silence()。ビープ: psg_tone(0, 112, 0); iocs_sleep_ms(100); psg_tone(0, 112, 15); (iocs_beep と同じ音) */
```
* VGM の再生: `lib/vgm.c` (`vgm_load` → `vgm_start_mem` → `vgm_pump()` を 1ms の割り込みか待ちループから回す)。
  YM2612 の DAC を DAC ストリーム制御 (0x90-0x95) で鳴らす VGM (ほびこんトラッカーの PCM 入りの書き出し) は、
  データブロックをその場で PCM プレイヤに渡して鳴らす (8bit、8000 / 16000 Hz)。**その間 PCM プレイヤは VGM が使う**。
  トラッカーの曲をそのまま鳴らすための物で、**ゲームには向かない** (大きい。効果音で PCM プレイヤを横取りすると、
  曲の PCM はループで頭に戻るまで鳴らない)。ゲームで PCM の BGM と効果音を両方使うなら htrk (`docs/htrk.md`)

---

## 12. 複数の CPU

### 12.1 決まり

* CPU の数: `n = 0; while (n < 32 && (CPU_PRESENT >> n) & 1) n++;` (ビットは CPU0 から続いて立つ)
* CPU0 が `main()` を走らせる。CPU1 以降は起動 ROM の中で、自分のメールボックスの START_GO が 0 でなくなるのを
  待っている (§12.2)
* **CPU ごとに持つもの:** CPU 専用メモリ 64KB (`0x0100_0000`)、FPU、CORDIC、DMA、DDR3 のキャッシュ (16KB)、
  vblank のラッチ、1ms 割り込み。**全 CPU で 1 つのもの:** 共有 RAM、DDR3
* **CPU1 以降に見えないもの:** I/O の大部分 (タイマー、キー、パッド、SD、UART など)、音、テキスト VRAM、
  画面レジスタ (DMA 以外)、8bpp パレット。割り込みは 1ms だけある (§8)。**画面の設定・IOCS・時間の計測・入力は CPU0 がやる**
* CPU1 以降のスタックは自分の CPU 専用メモリの先頭 4KB (SP = `0x0100_1000` から下へ)。**大きいローカル変数は
  置けない** (4KB を越えると CPU 専用メモリの 4KB より上を壊す。そこを使っていなければ 64KB まで伸びる)
* CPU1 以降は CPU0 と同じプログラム (同じ `.text`、DDR3) の関数を走らせる。グローバル変数も同じ DDR3 だが、
  **キャッシュがそろわない** (§12.4)

### 12.2 CPU を起こす (メールボックス `0x0202_0000 + n*0x10`)

| オフセット | 名前 | 中身 |
|---|---|---|
| `+0x00` | START_PC | 飛ぶ先の番地 |
| `+0x04` | START_GO | 0 以外で飛ぶ (リセットで 0) |
| `+0x08` | RESET | `[0]` = 1 の間 CPU n をリセットに保つ (CPU0 には無い)。ROM の待ちループにいる間だけ使う |
| `+0x0C` | KILL | `[0]` に 1 を書くと CPU n に MRES (マニュアルリセット) を入れる。受け付けると 0 に戻る (読むと要求中か分かる)。CPU0 には無い |

```c
CPUINFO_CACHE_CLR_ALL = 0;           /* 起こす前に全部のキャッシュを捨てる */
for (c = 1; c < ncpu; c++) {
    MBOX_START_GO(c) = 0; MBOX_START_PC(c) = (uint32_t)worker_main; MBOX_START_GO(c) = 1;
}
/* そのあと、各 CPU が共有 RAM に「起きた」印を書くのを待つ (時間切れつき) */
```

* `worker_main` は戻らない関数にする (`__attribute__((noreturn))`、無限ループ)。最初に自分のキャッシュを捨てる
* `hwmap.h` に `MBOX_START_PC(n)` / `MBOX_START_GO(n)` / `MBOX_RESET(n)` / `MBOX_KILL(n)` がある
* **走っている CPU を止めて別の仕事をさせる (KILL):** `MBOX_START_GO(n) = 0` → `MBOX_KILL(n) = 1` →
  `MBOX_KILL(n)` が 0 になるまで待つ → `START_PC` / `START_GO` で起こし直す。KILL は命令の切れ目で入るので、
  RESET と違って DDR3 / 共有 RAM の取引や CAS.L の途中でも安全。入ると SR の I = 15、VBR = 0、1ms の
  ENABLE / PEND = 0 で ROM の起動待ちに戻る。**その CPU の DMA は止まらない** (積んだぶんを終えて止まる) ので、
  DMA の busy が 0 になるのを待ってから使う (DMA は CPU ごとでほかの CPU からは見えないので、起こされた側が最初に待つ)

### 12.3 共有 RAM と CAS.L

* CPU 間の合図 (フラグ・カウンタ・ロック・小さいキュー) は **共有 RAM (`0x0203_0000`) に置く** (キャッシュを通らない)。
  初期値は無いので CPU0 が使う前に書く
* **CAS.L (比べて入れ替える、アトミック):** アセンブラが知らない命令なので `.word` で書く。`cas.l Rm,Rn,@R0` は
  `0010nnnnmmmm0011`。`@R0 == Rm` なら `@R0 = Rn`、T = 1。**どちらでも Rn = 前の @R0 の値**。
  共有 RAM の上でだけ CPU 間でアトミック (DDR3 の上では CPU 間でアトミックではない)

```c
/* @adr == expect なら @adr = newv にして 1、違えば 0 (smptest / raytrace_fast / teapot_smp と同じ形) */
static int cas_l(volatile uint32_t *adr, uint32_t expect, uint32_t newv)
{
    register uint32_t r0 __asm__("r0") = (uint32_t)adr;
    register uint32_t r4 __asm__("r4") = expect;
    register uint32_t r5 __asm__("r5") = newv;
    register uint32_t r3 __asm__("r3");
    __asm__ volatile (".word 0x2543\n\tmovt r3"           /* cas.l r4,r5,@r0 */
                      : "+r"(r5), "=r"(r3) : "r"(r0), "r"(r4) : "t", "memory");
    return (int)r3;
}
/* カウンタ ctr から n 個ずつ仕事を取る。先頭の番号を返す。lim 以上なら終わり */
static uint32_t claim(volatile uint32_t *ctr, uint32_t n, uint32_t lim)
{
    for (;;) {
        uint32_t v = *ctr;
        if (v >= lim) return lim;
        if (cas_l(ctr, v, v + n)) return v;
    }
}
```

* TAS.B (`tas.b @Rn`) も共有 RAM の上で CPU 間でアトミック

### 12.4 キャッシュ

* DDR3 は CPU ごとのキャッシュ (16KB) を通る。電源投入時は **ライトスルー** (書けば DDR3 に届く) で、書くとその行は捨てられる
* **CPU 間でキャッシュはそろわない。** ほかの CPU (や DMA) が DDR3 に書いたものを読む前に、自分のキャッシュを捨てる:
  `CPUINFO_CACHE_CLR_SELF = 0;` (自分の全体) か `CPUINFO_CACHE_CLR_ALL = 0;` (全 CPU) (`hwmap.h`、§3.2)。
  **範囲を限った捨て方は無い** (命令も引き直しになるので、頻繁にはやらない)
* **ライトバック** (`CPUINFO_CACHE_MODE = 1`、CPU ごと) にすると書きがキャッシュの中で終わる (書きの多い処理で 1.6〜2.6 倍)。
  そのかわり DDR3 を直接読むもの (画面・DMA・PCM・ほかの CPU) には **`CPUINFO_CACHE_FLUSH` するまで見えない**。
  画面・DMA の転送元・PCM のバッファは使わせる前に FLUSH、DMA を始める前にも FLUSH (書き先に汚れを残さない)、
  ほかの CPU へは「書く → FLUSH → 知らせる」。決まりの全部は `hwmap.h` の CPUINFO_CACHE_* の前のコメント
* 結果を DDR3 に書いて CPU0 が集める形なら: 各 CPU が書き終えたことを共有 RAM で知らせる → CPU0 が CLEAR_SELF → 読む
* フレームバッファに描くだけなら (表示は DDR3 を直接読む) 捨てなくてよい

### 12.5 仕事の分け方 (実機で確かめた形)

* **band (帯):** 画面を CPU の数で横に分ける。簡単。仕事の重さが帯ごとに違うと遅い CPU を待つ
* **inter (交互):** 行を CPU の数おきに取る (CPU k は k, k+n, k+2n, …)。重さがならされる
* **claim (取りに行く):** 共有 RAM のカウンタから CAS.L で数個ずつ取る。CPU ごとに速さが違うとき・仕事の重さが
  ばらばらのときに一番効く。1 件が軽いなら 32 個ずつなどまとめて取る
* 待ち合わせ: CPU0 が共有 RAM の「回の番号」を進め、各 CPU は終わったら自分の欄に回の番号を書く。CPU0 は全員の
  欄がそろうのを待つ (§14.2)。**番号は CPU0 だけが書く**
* 実測: レイトレーシング 8 CPU で 8 倍、FLOPS 8 CPU で x7.99、ティーポットの claim で 8 CPU x7.28

### 12.6 CPU0 のスタックを CPU 専用メモリに

CPU0 のスタックは DDR3 (遅い)。重い処理は CPU 専用メモリのスタックで走らせると速い (レイトレで 1.17 倍、ティーポットで 1.49 倍):

```c
void call_on_stack(void (*fn)(void), uint32_t sp);          /* fn を SP = sp で呼ぶ */
__asm__ (
    "    .text\n    .align 2\n    .global _call_on_stack\n_call_on_stack:\n"
    "    mov     r15, r0\n    mov     r5, r15\n    mov.l   r0, @-r15\n    sts.l   pr, @-r15\n"
    "    jsr     @r4\n    nop\n    lds.l   @r15+, pr\n    mov.l   @r15+, r0\n    rts\n    mov     r0, r15\n");
/* main の中で: call_on_stack(main_loop, 0x01001000u); (CPU 専用メモリの先頭 4KB をスタックに) */
```

---

## 13. SDK のライブラリ (`<SDK>/lib/`、使うものをソースに足す)

| ファイル | 中身 |
|---|---|
| `font.c` / `font.h` | 文字をソフトで描く (§5.2) |
| `tga.c` / `tga.h` | TGA (16bpp、RLE) を RGB565 に: `tga_info`、`tga_decode(src, len, dst, stride, keycol)` |
| `lze.c` / `lze.h` | LZE の展開 (`"LZE\x1a"` で始まるもの): `lze_is_wrapped`、`lze_decode` |
| `inflate.c` / `inflate.h` | gzip の展開: `gzip_is`、`gzip_decode` (スタック約 7KB)、`gzip_decode_work` (表は呼ぶ側の `InflateWork`、スタック 1KB 未満。CPU1 以降から) |
| `vgm.c` / `vgm_file.c` / `vgm.h` | VGM (YM2413 + SN76489、YM2612 の DAC ストリームは PCM で) の再生: `vgm_load`、`vgm_start_mem`、`vgm_pump`、`vgm_stop` |
| `hbv.c` / `hbv_play.c` / `hbv.h` | HBV (ほびこんの動画) の再生 (`docs/hbv-format.md`) |
| `htrk.c` / `htrk_file.c` / `htrk_hw.c` / `htrk.h` ほか | ほびこんトラッカーの曲 (.HBT) の再生 (OPLL + PSG + PCM): `htrk_load_mem`、`htrk_play`、`htrk_tick_ms`、`htrk_stop`。効果音 `htrk_sfx_play` / `htrk_sfx_stop`。`docs/htrk.md` |

見本: `sdk/examples/` (`hello`、`fontdemo`、`textcon`、`hbvplay`、`hbtplay`、`sndtest`)。道具: `sdk/tools/` (`bdf2hfnt.py`、`hbv_encode.py`、`check_isa.sh`)。
画像を RGB565 の生のデータにする道具 (`img2rgb565.py`) や、`.SYS` の後ろにデータを継ぐ道具 (`append_bin.py`) は
hobicom-artix の `tools/` にある (起動 ROM はファイル全体を `0x2000_0000` から読むので、継いだデータは
`0x2000_0000 + ファイル内の位置` にある)

---

## 14. ひな形

### 14.1 1 CPU: 16bpp の絵と文字とキー

```c
/* main.c -- <SDK>/build.sh demo main.c → DEMO.SYS */
#include <stdint.h>
#include "iocs.h"
#include "hwmap.h"

#define FB       0x20400000u                     /* フレームバッファ (プログラムより十分後ろ) */
#define GLYR     ((volatile uint32_t *)0x0B000200u)
#define GCOM     ((volatile uint32_t *)0x0B000280u)
#define RGB(r, g, b) (uint16_t)((((r) >> 3) << 11) | (((g) >> 2) << 5) | ((b) >> 3))

static void put_dec(unsigned x, unsigned y, uint32_t v)    /* 10 桁、右詰め */
{
    char b[11]; int i;
    for (i = 9; i >= 0; i--) { b[i] = (char)('0' + v % 10u); v /= 10u; if (!v) { i--; break; } }
    for (; i >= 0; i--) b[i] = ' ';
    b[10] = 0;
    iocs_locate(x, y); iocs_puts(b);
}

int main(void)
{
    volatile uint16_t *fb = (volatile uint16_t *)FB;
    uint32_t x, y, frame = 0;
    unsigned char k[8];

    iocs_cls();
    for (y = 0; y < 240; y++)
        for (x = 0; x < 320; x++) fb[y * 320 + x] = RGB(x * 255 / 320, y * 255 / 240, 128);
    GLYR[0] = (FB - 0x20000000u) >> 4;   /* BASE (128bit 語の番号) */
    GLYR[1] = 40;                        /* STRIDE (16bpp 320 画素 = 40 語) */
    GLYR[2] = 240;                       /* VHEIGHT */
    GLYR[3] = 0; GLYR[4] = 0;            /* SCRX / SCRY */
    GCOM[1] = 0;                         /* BACKDROP */
    GCOM[0] = 0x01;                      /* レイヤ 0 を 16bpp で表示 */
    iocs_locate(1, 1); iocs_puts("HELLO HOBICOM  ESC=RESET VIEW");
    for (;;) {
        while (VBLANK_LEVEL & 1) { }
        while (!(VBLANK_LEVEL & 1)) { }
        GLYR[3] = frame % 320u;          /* 横スクロール (折り返しの幅 320 未満) */
        iocs_getkey(k);
        if (k[2] == 0x29) frame = 0;     /* Esc */
        put_dec(1, 3, frame++);
    }
    return 0;
}
```

### 14.2 N CPU: 共有 RAM で合図して、仕事を取る (CPU が 1 個でも動く)

```c
/* smp.c -- <SDK>/build.sh smp smp.c → SMP.SYS。各 CPU が claim で仕事を取り、結果を足す */
#include <stdint.h>
#include "iocs.h"
#include "hwmap.h"

typedef volatile uint32_t vu32;
#define MAXCPU    32
#define SHR(o)    (*(vu32 *)(0x02030000u + (o)))       /* 共有 RAM */
#define S_CTR     SHR(0x80)                            /* claim のカウンタ */
#define S_GO      SHR(0x84)                            /* CPU0 → 全員: 回の番号 (最後に書く) */
#define S_DONE(n) SHR(0x100 + (n) * 4)                 /* CPU n → CPU0: 終えた回の番号 */
#define S_SUM(n)  SHR(0x200 + (n) * 4)                 /* CPU n の結果 */
#define S_ALIVE(n) SHR(0x300 + (n) * 4)                /* CPU n が起きた印 */
#define MB_PC(n)  (*(vu32 *)(0x02020000u + (n) * 0x10u))
#define MB_GO(n)  (*(vu32 *)(0x02020004u + (n) * 0x10u))
#define CLR_SELF  CPUINFO_CACHE_CLR_SELF              /* hwmap.h */
#define CLR_ALL   CPUINFO_CACHE_CLR_ALL
#define NWORK     100000u                               /* 仕事の数 */
#define CHUNK     64u                                   /* 1 回に取る数 */

static int cas_l(vu32 *adr, uint32_t expect, uint32_t newv)
{
    register uint32_t r0 __asm__("r0") = (uint32_t)adr;
    register uint32_t r4 __asm__("r4") = expect;
    register uint32_t r5 __asm__("r5") = newv;
    register uint32_t r3 __asm__("r3");
    __asm__ volatile (".word 0x2543\n\tmovt r3" : "+r"(r5), "=r"(r3) : "r"(r0), "r"(r4) : "t", "memory");
    return (int)r3;
}

static uint32_t work(void)                             /* claim で取った分を計算して足す */
{
    uint32_t sum = 0, v, i;
    for (;;) {
        v = S_CTR;
        if (v >= NWORK) break;
        if (!cas_l(&S_CTR, v, v + CHUNK)) continue;
        for (i = v; i < v + CHUNK && i < NWORK; i++) sum += i * i;     /* 仕事の中身 */
    }
    return sum;
}

void worker_main(void) __attribute__((noreturn));
void worker_main(void)                                  /* CPU1 以降。I/O は見えない */
{
    uint32_t id = CPUINFO_CPUID, g, last;
    CLR_SELF = 0;
    last = S_GO;
    S_ALIVE(id) = 0xA11E0000u | id;
    for (;;) {
        while ((g = S_GO) == last) { }
        last = g;
        S_SUM(id) = work();
        S_DONE(id) = g;
    }
}

int main(void)
{
    uint32_t ncpu = 0, c, t0, alive, go = 0, total;
    while (ncpu < MAXCPU && ((CPUINFO_PRESENT >> ncpu) & 1u)) ncpu++;
    if (ncpu == 0) ncpu = 1;
    iocs_cls();

    S_GO = 0;
    for (c = 0; c < MAXCPU; c++) { S_DONE(c) = 0; S_ALIVE(c) = 0; }
    if (ncpu > 1) {
        CLR_ALL = 0;                                    /* 起こす前に全部のキャッシュを捨てる */
        for (c = 1; c < ncpu; c++) { MB_GO(c) = 0; MB_PC(c) = (uint32_t)worker_main; MB_GO(c) = 1; }
        t0 = TMR_MS;
        for (;;) {
            for (alive = 0, c = 1; c < ncpu; c++) if (S_ALIVE(c) == (0xA11E0000u | c)) alive++;
            if (alive == ncpu - 1u || TMR_MS - t0 > 1000u) break;
        }
        ncpu = 1u + alive;                              /* 起きなかった CPU は使わない */
    }
    for (;;) {
        S_CTR = 0;
        go++;
        t0 = TMR_US;
        S_GO = go;                                      /* 合図 (CPU0 だけが書く) */
        total = work();                                 /* CPU0 も働く */
        for (c = 1; c < ncpu; c++) { while (S_DONE(c) != go) { } total += S_SUM(c); }
        t0 = TMR_US - t0;
        iocs_locate(0, 0); iocs_puts("CPUS / SUM / US");
        {   /* 数字を出す (§14.1 の put_dec と同じ形) */
            char b[12]; uint32_t vals[3] = { ncpu, total, t0 }; int k, i;
            for (k = 0; k < 3; k++) {
                uint32_t v = vals[k];
                for (i = 10; i >= 0; i--) { b[i] = (char)('0' + v % 10u); v /= 10u; if (!v) { i--; break; } }
                for (; i >= 0; i--) b[i] = ' ';
                b[11] = 0;
                iocs_locate(0, (unsigned)(1 + k)); iocs_puts(b);
            }
        }
        iocs_sleep_ms(500);
    }
    return 0;
}
```

* 仕事の結果を DDR3 に書かせて CPU0 が読むなら、CPU0 は読む前に `CLR_SELF = 0;`
* CPU1 以降に渡す値は、共有 RAM に置くか、起こす前に DDR3 に書いておく (CPU1 以降は最初にキャッシュを捨てる)

---

## 15. 罠の一覧 (実際にはまったもの)

| 罠 | 症状 | どうする |
|---|---|---|
| 割り込みのハンドラで `IRQ_PEND` を消さない | 戻った瞬間にまた割り込み、メインが進まない | 入ってすぐ自分のビットに 1 を書く |
| 自前のベクタ表に 0x20 (IOCS) を写さない | IOCS を呼ぶと暴走 | ROM の 0x00-0x3F を写す (`iocs_install_vbr`) |
| `-m3` で割り込み | 起動直後などに止まる | ハンドラを `no-delayed-branch` の pragma で挟む |
| `register ... __asm__("r0")` と表引き | `-O2` で gcc が落ちる (R0_REGS の spill) | R0 を使う asm は、R0 に入れるのを asm の直前だけに (`"z"` 制約)。SDK の `iocs.h` は直してある |
| DMA / ほかの CPU が書いた DDR3 を読む | 古い値が読める | 書き終わりを待って `CLR_SELF` |
| CPU 間のロックを DDR3 に置く | 二重に取れる | 共有 RAM に置く |
| CPU1 以降で IOCS・タイマー・画面 | 何も起きない / 0 が読める | CPU0 がやる |
| CPU1 以降のスタック (4KB) を大きく使う | CPU 専用メモリの上を壊す | 大きい配列は static か DDR3 / 共有 RAM に |
| 大きいバッファを決め打ちの番地に | 256MB の基板で IOCS の RAM を壊して止まる | `hw_mem_user_end()` より下に |
| フレームバッファどうしの間隔が狭い | 絵が混ざる | 1 面 (153,600 B) 以上あける |
| CTRL のモード欄に `11`、昔の `(4u << 8)` | レイヤが 8bpp に化ける | §4.3 のとおりに書く |
| 8bpp で透過しない | 番号 0 も黒く出る | CTRL の `[4+n]` (透過を使う) を 1 に |
| SCRX / SCRY が折り返しの大きさ以上 | 表示が乱れる | 自分で畳む |
| `iocs_puts` に UTF-8 の日本語 | 化ける | ほびこんコードのバイトで書くか `font_*` |
| テキストの面に 16 色で `font_*` | 色が違う / 文字の面のコードを壊す | 先にテキストの CTRL `[0]` と `[1]` を 0 に |
| gcc が `memset` / `memcpy` を呼ぶ | リンクで undefined reference | `libc_min.c` を足すか、初期化子をやめる |
| 内側のループで `x >> n` (n が変数) | `-m2` で遅い (関数呼び出し) | 定数シフトにする、`-m3` |
| CORDIC の象限を畳まない | 右半分しか正しくない | §9.2 のとおり |
| `.asciz` のあと (アセンブラ) | 次の命令の位置がずれる | `.align 2` |
| `mov.l @(disp,PC)` (アセンブラ) | 届かない | 前方 1020 バイトまで |
| PCM を LE のまま置く | ノイズ | BE (上位バイトが先) に |
| FPU を割り込みの中と外で直接叩く | たまに計算が化ける | 叩く間は割り込みを止める (`fpu_hw.S` の既定) |
