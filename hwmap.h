/* hwmap.h -- ほびこん ハードウェア番地の単一定義
 *
 * **ここが唯一の番地表。** 方針は docs/address-map.md。
 *   0x0/0x1 系 … I/O ブロック
 *   0x2/0x3 … DDR3 (窓は 512MB。実容量はボードで違う → hw_mem_size())
 *
 * ===== 番地の並び (2026-11-05 に書き直した) =====
 *   0x0000  起動 ROM 16KB          0x0100  CPU 専用メモリ 64KB (CPU ごと)
 *   0x0200  I/O ブロック (FC/タイマー/GPIO/vblank/SPI/FPU/CORDIC/RNG/UART/KBD/割り込み/温度)
 *   0x0201  CPU 情報エリア         0x0202  CPU 起動メールボックス   0x0203  共有 RAM 64KB
 *   0x03    オーディオ             0x0A    テキスト VRAM 4 面
 *   0x0B00  画面レジスタ (+0x300 は CPU ごとの DMA)  / 0x0B01  8bpp パレット
 *   0x2000_0000-  DDR3
 * BG (0x0B02/03) と漢字 ROM (0x0B04) は外した (読むと 0)。
 * SDK の lib/ や examples/ はこのヘッダを使う。全体の説明は docs/programming-reference.md。
 */
#ifndef HWMAP_H
#define HWMAP_H

#define MMIO32(a) (*(volatile unsigned int *)(unsigned long)(a))
#define MMIO_P(a) ((volatile unsigned int *)(unsigned long)(a))

/* ================= 0x0 系 — zero 互換 (移設済み) ================= */

/* I/O ブロック 0x0200_0000 (zero top.v:212-226 と同一デコード) */
#define IO_BASE          0x02000000u
#define FCPAD0           MMIO32(IO_BASE + 0x00u)   /* PAD0 (R) */
#define FCPAD1           MMIO32(IO_BASE + 0x04u)   /* PAD1 (R) */
#define TMR_MS           MMIO32(IO_BASE + 0x08u)   /* 1ms フリーラン (R) */
#define TMR_US           MMIO32(IO_BASE + 0x0Cu)   /* 1µs フリーラン (R) */
/* +0x10-0x18 GPIO / +0x1C vblank レベル は下に定義がある (GPIO_* / VBLANK_LEVEL) */
#define SPI0_BASE        (IO_BASE + 0x20u)         /* SD カード */
#define SPI1_BASE        (IO_BASE + 0x30u)         /* W5500 イーサネット */
#define FPU_BASE         (IO_BASE + 0x60u)         /* +0x60-0x7F */
#define CORDIC_BASE      (IO_BASE + 0x80u)         /* +0x80-0x8F */
#define RNG_RAW          MMIO32(IO_BASE + 0x90u)   /* ジッタ生エントロピー (シード専用) */
#define RNG_LFSR         MMIO32(IO_BASE + 0x94u)   /* R: 32step 進める / W: シード */
#define UART_DATA        MMIO32(IO_BASE + 0xA0u)   /* R: RX pop / W: TX */
#define UART_STATUS      MMIO32(IO_BASE + 0xA4u)   /* [0]tx_ready [1]rx_avail */
#define UART_BAUD        MMIO32(IO_BASE + 0xA8u)   /* 既定 399 */

/* UART2  I/O ブロック +0xB0 (旧・温度センサ。ほびこん BASIC のシリアルプリンタ用)
 *   J29 段-7: A19=TX / E22=RX (RX はプリンタの BUSY/フロー制御)。 */
#define UART2_DATA       MMIO32(IO_BASE + 0xB0u)   /* R: RX pop / W: TX */
#define UART2_STATUS     MMIO32(IO_BASE + 0xB4u)   /* [0]tx_ready [1]rx_avail */
#define UART2_BAUD       MMIO32(IO_BASE + 0xB8u)   /* 既定 2403 = 46.15MHz/19200 */

/* SPI レジスタ (zero spi_wb.v、4 バイトごと) */
#define SPI_DATA(base)   MMIO_P((base) + 0x0u)
#define SPI_CS(base)     MMIO_P((base) + 0x4u)
#define SPI_STATUS(base) MMIO_P((base) + 0x8u)
#define SPI_CTRL(base)   MMIO_P((base) + 0xCu)     /* [15:8]=CLKDIV [1:0]=MODE */

/* オーディオ 0x0300_0000 (zero sel_audio、audio_top.v:137-148) */
#define AUDIO_BASE       0x03000000u
#define AUD_DAC          MMIO32(AUDIO_BASE + 0x00u)   /* signed 16bit */
#define AUD_PCTL         MMIO32(AUDIO_BASE + 0x04u)   /* [0]play [1]loop [2]rate [3]bit16 / R[4]playing */
#define AUD_PSTA         MMIO32(AUDIO_BASE + 0x08u)   /* START (32bit 語) */
#define AUD_PEND         MMIO32(AUDIO_BASE + 0x0Cu)   /* END   (32bit 語) */
#define AUD_OPLL         MMIO32(AUDIO_BASE + 0x10u)
#define AUD_PSG          MMIO32(AUDIO_BASE + 0x14u)   /* 2 バイト対で 1 ワード */
#define AUD_PEAK         MMIO32(AUDIO_BASE + 0x18u)   /* 最終出力 */
#define AUD_PKVM         MMIO32(AUDIO_BASE + 0x1Cu)
#define AUD_PKPSG        MMIO32(AUDIO_BASE + 0x20u)
#define AUD_PKDAC        MMIO32(AUDIO_BASE + 0x24u)
#define AUD_PSTT         MMIO32(AUDIO_BASE + 0x28u)   /* [15:0]underrun [31:16]lat_max */
#define AUD_PPOS         MMIO32(AUDIO_BASE + 0x2Cu)   /* [26:0] 再生頭からの経過語数 (そのまま進捗)。ループで 0、停止中は最後の値 */
#define AUD_ACTRL        MMIO32(AUDIO_BASE + 0x40u)   /* ルーティング + biquad clear */
#define AUD_BIQUAD(i)    MMIO32(AUDIO_BASE + 0x44u + ((i) << 2))

/* ROM 0x0000_0000 16KB (zero と同じ ADR[31:14]==0)。純 ROM */

/* 温度 / CAL  I/O ブロック +0xF0 (旧 +0xB0。slot B は UART2 に譲った 2026-09-08) */
#define TEMP_RAW         MMIO32(IO_BASE + 0xF0u)   /* 生 12bit (1LSB=0.1230℃) */
#define TEMP_C           MMIO32(IO_BASE + 0xF4u)   /* 摂氏 (符号付き) */
#define TEMP_CAL         MMIO32(IO_BASE + 0xF8u)   /* [31:20]所要 10ms / [7:0]やり直し回数 */

/* 割り込み  I/O ブロック +0xE0 (1ms/µs カウンタは +0x08/+0x0C にある) */
#define IRQ_ENABLE       MMIO32(IO_BASE + 0xE0u)   /* [0]vblank [1]1ms [2]W5500 [3]EXT [4]ラスタ。CPU1 以降は [1] だけ (CPU ごとの 1ms) */
#define VBLANK_LATCH     MMIO32(IO_BASE + 0xE4u)   /* bit0 = 前回読んでから vblank。読むとクリア (取りこぼし検出) */
#define IRQ_DBG          MMIO32(IO_BASE + 0xE8u)   /* [15:0]vblank 回数 [19:16]要求レベル */
#define IRQ_PEND         MMIO32(IO_BASE + 0xECu)   /* 保留 [0]vblank [1]1ms [4]ラスタ。1 を書いて消す。ハンドラは入ってすぐ自分のビットを消す (2026-10-18〜) */

/* vblank レベル読み  +0x1C (zero 互換)。bit0 = いま帰線区間にいるか。ラッチしない。
 *   while (VBLANK_LEVEL & 1) ;      // 帰線が明けるのを待つ
 *   while (!(VBLANK_LEVEL & 1)) ;   // 次の帰線立ち上がりを待つ */
#define VBLANK_LEVEL     MMIO32(IO_BASE + 0x1Cu)

/* テキスト VRAM  0x0A00_0000 (面 = +0x1_0000。zero と同番地) */
#define TXT_PLANE_BASE   0x0A000000u
#define TXT_PLANE(n)     (TXT_PLANE_BASE + ((unsigned)(n) << 16))

/* 画面レジスタ  0x0B00_0000 (ADR[9:8] で 4 ページ。zero VCR と同 base) */
#define SCR_CTRL         0x0B000000u   /* +0x000 CTRL */
#define SCR_PAL          0x0B000100u   /* +0x100 テキストパレット 16 色 */
#define SCR_LAYER        0x0B000200u   /* +0x200 レイヤ 0-3 (+n*0x20) / 共通 +0x280 */
#define SCR_DMA          0x0B000300u   /* +0x300 DMA */

/* 8bpp  0x0B01 (pal8_mem.v)。**0x0B04 の漢字 ROM 窓は 2026-11-02 に外した** (hobicom-artix docs/kanji-removal.md。
 * 読むと 0)。漢字は SDK でソフトで描く
 * **BG (タイル) は 2026-11-01 に外した** (hobicom-artix docs/bg-removal.md)。BG_PALETTE (0x0B02) /
 * BG_PATTERN (0x0B03) は無くなった。読むと 0、書いても何も起きない。タイルはソフトで展開する */
#define PAL8_BASE        0x0B010000u   /* 8bpp パレット 1,024×RGB565 ({plane[1:0],idx[7:0]}) */

/* GPIO  I/O ブロック +0x10/14/18 (旧 PIO 0xABCD)
 *   [26-31] LED x6 (led[i]=GPIO[26+i]。DIR=1 で乗っ取り、DIR=0 は診断表示)
 *   [24]    IN: calib_complete (診断専用)
 *   [0-5]   未配線 (ただの R/W レジスタ) */
#define GPIO_DIR         MMIO32(IO_BASE + 0x10u)
#define GPIO_OUT         MMIO32(IO_BASE + 0x14u)
#define GPIO_IN          MMIO32(IO_BASE + 0x18u)
#define GPIO_LED(i)      (1u << (26 + (i)))       /* led[i] のビットマスク */
#define GPIO_CALIB       (1u << 24)

/* CPU 情報エリア 0x0201_0000 (docs/address-map.md「CPU 情報エリア」) */
#define CPUINFO_BASE     0x02010000u
#define CPUINFO_CPUID    MMIO32(CPUINFO_BASE + 0x00u)   /* R  自分の CPU 番号 */
#define CPUINFO_PRESENT  MMIO32(CPUINFO_BASE + 0x04u)   /* R  存在する CPU のビット列 */
#define CPUINFO_MEM_SIZE MMIO32(CPUINFO_BASE + 0x10u)   /* R  DDR3 の実容量 (バイト) */

/* DDR3 キャッシュ (CPU 情報エリア +0x20 の行、2026-11-23。hobicom-artix docs/writeback-cache-plan.md)。
 * どれも書いた CPU 自身のキャッシュ (CLEAR_ALL だけ全 CPU)。
 *
 * **電源投入時 (と CPU のリセット) はライトスルー。** ライトバックにすると書き込みがキャッシュの中で
 * 終わる (書きの多い処理で 1.6〜2.6 倍、2026-11-24 kintex)。そのかわり、DDR3 を直接読むもの
 * (映像・DMA・PCM・ほかの CPU) には **FLUSH するまで見えない**:
 *   - 画面 (DDR3 のフレームバッファ)・DMA の転送元・PCM のバッファは、使わせる前に FLUSH
 *   - DMA の書き先に汚れた行を残さない (DMA を始める前に FLUSH。残すと、あとの CLEAR や追い出しで
 *     DMA の結果を上書きする)
 *   - ほかの CPU へは「書く → FLUSH → 知らせる」。受ける側は「CLEAR_SELF → 読む」
 * 自分から書き出すことは無い (自動の書き出しは無い)。書き出すのは FLUSH・CLEAR・行の追い出しだけ。
 * ライトスルーに戻しても汚れた行は残る (自分から読む値は正しい。ほかへ見せるには FLUSH) */
#define CPUINFO_CACHE_MODE      MMIO32(CPUINFO_BASE + 0x20u)  /* R/W [0] 0=ライトスルー 1=ライトバック */
#define CPUINFO_CACHE_FLUSH     MMIO32(CPUINFO_BASE + 0x24u)  /* W 汚れた行を書き出す (終わるまで待たされる)。R 汚れた行の数 */
#define CPUINFO_CACHE_CLR_SELF  MMIO32(CPUINFO_BASE + 0x28u)  /* W 書き出してから自分のキャッシュを消す (終わるまで待たされる。汚れが無ければ 1 clk) */
#define CPUINFO_CACHE_CLR_ALL   MMIO32(CPUINFO_BASE + 0x2Cu)  /* W 全 CPU が書き出してから消す (書いた CPU は待たない)。R まだ終わっていない CPU のビット列 */
/* 旧番地: +0x08 は CLR_ALL、+0x0C は CLR_SELF と同じ (当面だぶって置く。新しく書くものは上を使う) */

/* CPU 起動メールボックス 0x0202_0000 + n*0x10 (n = CPU 番号。hobicom-artix rtl/cpu_mbox.v、
 * docs/multi-cpu-plan.md §5p)。CPU1 以降は起動 ROM の中で自分の START_GO が 0 でなくなるのを待つ。
 * KILL (2026-11-16〜): [0] に 1 を書くと CPU n に MRES (マニュアルリセット) を入れる。受け付けると 0 に戻る
 * (読むと要求中か分かる)。命令の切れ目で入るので、DDR3 / 共有 RAM の取引や CAS.L の途中でも安全。
 * 入ると SR.I = 15、VBR = 0、1ms の ENABLE / PEND = 0 で起動 ROM の待ちに戻る。その CPU の DMA は止まらない。
 * 手順: START_GO = 0 → KILL = 1 → KILL が 0 になるまで待つ → START_PC / START_GO。DMA は CPU ごとでほかから
 * 見えないので、起こされた側が最初に自分の DMA の busy が 0 になるのを待つ */
#define MBOX_BASE        0x02020000u
#define MBOX_START_PC(n) MMIO32(MBOX_BASE + (n) * 0x10u + 0x00u)  /* R/W 飛ぶ先の番地 */
#define MBOX_START_GO(n) MMIO32(MBOX_BASE + (n) * 0x10u + 0x04u)  /* R/W 0 以外で飛ぶ (リセットで 0) */
#define MBOX_RESET(n)    MMIO32(MBOX_BASE + (n) * 0x10u + 0x08u)  /* R/W [0]=1 の間 CPU n をリセットに保つ (CPU0 には無い。ROM の待ちにいる間だけ) */
#define MBOX_KILL(n)     MMIO32(MBOX_BASE + (n) * 0x10u + 0x0Cu)  /* R/W [0] 1 を書くと CPU n に MRES。受け付けると 0 (CPU0 には無い) */

/* CPU 専用 RAM 0x0100_0000 (64KB、2026-10-30 に 4KB から。CPU ごとに別の実体)。
 * 起動 ROM は先頭 4KB をスタックに使う (上端 0x0100_1000)。DDR3 で動くプログラムは自由に使ってよい */
#define IRAM_BASE        0x01000000u
#define IRAM_SIZE        0x00010000u

/* 共有 RAM 0x0203_0000 (64KB)。**CPU が 1 個でもある** (2026-11-02、hobicom-artix docs/multi-cpu-plan.md §5n。
 * 前は CPU が 1 個なら無かった、§5d)。hw_has_shram() は互換のために残してある (いつも 1) */
#define SHRAM_BASE       0x02030000u
#define SHRAM_SIZE       0x00010000u
static inline int hw_has_shram(void) { return 1; }

/* CPU ごとの矩形 DMA (2026-10-31 に 0x0204_0000 から今の DMA の番地 0x0B00_0300 へ一本化。hobicom-artix
 * rtl/dma_cpu.v、docs/multi-cpu-plan.md §5h)。各 CPU から同じ番地に自分の DMA。**中身は今の DMA と同じ**
 * (コマンド FIFO 16 段、mode 0 塗り / 1 バイトコピー / 2 ワードコピー、CTRL[3] で vblank 待ち)。
 * DST / SRC の上位 8bit が 0x01 なら CPU 専用 RAM、それ以外は DDR3 (どの組み合わせも可)。
 * STATUS の並びは今の DMA と同じ ([0] busy [1] vblank 待ちで停止中 …)。ELAPSED は clk_ddr の数。
 * DMA が DDR3 に書いた番地を読むなら CPUINFO_CACHE_CLR_SELF / CPUINFO_CACHE_CLR_ALL で捨てる。
 * ライトバックで使っているなら、DMA を始める前に CPUINFO_CACHE_FLUSH (転送元を見せ、書き先に汚れを残さない) */
#define CDMA_BASE        0x0B000300u
#define CDMA_DST         MMIO32(CDMA_BASE + 0x00u)   /* 転送先 (偶数) */
#define CDMA_SIZE        MMIO32(CDMA_BASE + 0x04u)   /* [15:0] 幅 (画素)  [31:16] 高さ (行) */
#define CDMA_STRIDE      MMIO32(CDMA_BASE + 0x08u)   /* 転送先の 1 行のバイト数 (偶数) */
#define CDMA_FILL        MMIO32(CDMA_BASE + 0x0Cu)   /* 塗る色 (RGB565) */
#define CDMA_CTRL        MMIO32(CDMA_BASE + 0x14u)   /* [0] commit  [2:1] 0=塗り 1=バイトコピー 2=コピー  [3] vblank 待ち */
#define CDMA_STATUS      MMIO32(CDMA_BASE + 0x18u)   /* [0] busy  [1] vblank 待ち  [8:4] 待ち件数 */
#define CDMA_ELAPSED     MMIO32(CDMA_BASE + 0x1Cu)   /* 最後の op の clk_ddr サイクル数 */
#define CDMA_SRC         MMIO32(CDMA_BASE + 0x20u)   /* 転送元 (偶数) */
#define CDMA_SSTRIDE     MMIO32(CDMA_BASE + 0x24u)   /* 転送元の 1 行のバイト数 (偶数) */
#define CDMA_KEYCOL      MMIO32(CDMA_BASE + 0x28u)   /* [15:0] 飛ばす色  [16] 色キーを使う */
#define CDMA_FILL_GO     0x1u
#define CDMA_COPY_GO     0x5u

/* ================= DDR3 の使える範囲 (2026-10-24) =================
 * DDR3 の窓は 0x2000_0000-0x3FFF_FFFF (512MB) だが、**実容量はボードで違う**:
 *   hobicom-artix  512MB (0x2000_0000-0x3FFF_FFFF)
 *   hobicom-kintex 256MB (0x2000_0000-0x2FFF_FFFF)。上半分は下と同じ実体 (折り返し)
 * **実容量の末尾 1MB は起動 ROM (IOCS) の RAM。** ROM は 0x3FF0_0000 に
 * .data/.bss/スタックを置く (sdk/firmware/sh2.ld)。256MB では折り返して
 * 0x2FF0_0000 になる。どちらの場合も「実容量の末尾 1MB」に当たる。
 *
 * **大きなバッファの終わりは hw_mem_user_end() で決める。** 番地を決め打ちすると、
 * 256MB の基板で IOCS の RAM やプログラム本体を上書きし、黙って止まる。
 *
 * MEM_SIZE を持たない古いビットストリームでは +0x10 が CPUID (0) に見えるので、
 * 0 なら 512MB とみなす (そのころは artix しか無かった)。 */
#define DDR3_BASE        0x20000000u
#define ROM_RAM_RESERVE  0x00100000u    /* 実容量の末尾 1MB */

static inline unsigned int hw_mem_size(void)
{
    unsigned int v = CPUINFO_MEM_SIZE;
    return v ? v : 0x20000000u;
}

/* アプリが使ってよい DDR3 の終わり (この番地は含まない) */
static inline unsigned int hw_mem_user_end(void)
{
    return DDR3_BASE + hw_mem_size() - ROM_RAM_RESERVE;
}

#endif /* HWMAP_H */
