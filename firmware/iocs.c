/* iocs.c -- IOCS ハンドラ本体と dispatch table (ほびこん Artix-7)
 *
 * **ほびこん zero の firmware/iocs.c の移植。**
 * 実装の中身は zero のものをそのまま使い、番地と画面の形だけ変えた。
 * 変更点の一覧は iocs.h の「zero との違い」にある。
 *
 * crt0.S の _iocs_entry が TRAPA #32 を受けて R0 を読み、
 * iocs_table[R0] を呼ぶ。R4-R7 は SH ABI で引数として渡る。
 *
 * 内部関数は impl_ プレフィックス (iocs.h の inline wrapper と名前が衝突する)。
 */

#include "iocs.h"
#include "fatfs/ff.h"

/* ===== ハードウェア定義 =====
 * 番地の根拠:
 *   PSG      rtl/hobicom_top.v の sel_aud (0x0300_0000) + 0x14
 *            (rtl/audio_top.v:88 の sel_psg = adr[7:2] == 6'd5)
 *   テキスト 0x0A000000 + n*0x10000 (面 n、zero と同番地)
 *   CTRL     0x0B000000  bit0=overlay bit1=char_mode bit[3:2]=char_plane
 *   MSCNT    I/O ブロック 0x0200_0008 (systimer の 1ms カウンタ、zero と同一)
 */
#define PSG_REG  (*(volatile unsigned int *)0x03000014u)
#define TP0      ((volatile unsigned int *)0x0A000000u)
#define TP1      ((volatile unsigned int *)0x0A010000u)
#define TP2      ((volatile unsigned int *)0x0A020000u)
#define TP3      ((volatile unsigned int *)0x0A030000u)
#define MS_TIMER (*(volatile unsigned int *)0x02000008u)
#define FCPAD0   (*(volatile unsigned int *)0x02000000u)   /* FC パッド ポート0 (R)。rtl/fc_pad.v */

/* CPU情報エリア 0x0201_0000 (2026-09-19 新設)。
 * **このファイルはボードを問わず同一。** CPUID/CPU_PRESENT が返す値、
 * CACHE_CLEAR_SELF がどのキャッシュを叩くかは、読み書きしたCPUのバスに
 * 応じてRTL側 (hobicom_top.v の cpuinfo_dat_o 系) が決める。CPUが1個の
 * 構成では単に固定値になるだけで、ソース側で場合分けする理由はない。 */
#define CPU_ID           (*(volatile unsigned int *)0x02010000u)   /* R: 自分のCPU番号 */
#define CPU_PRESENT      (*(volatile unsigned int *)0x02010004u)   /* R: 存在するCPUのビット列 (LSB=CPU0) */
#define CPU_CACHE_CLR_ALL  (*(volatile unsigned int *)0x02010008u) /* W: 全キャッシュをinvalidate */
#define CPU_CACHE_CLR_SELF (*(volatile unsigned int *)0x0201000Cu) /* W: 自分のキャッシュをinvalidate */

/* KBD (rtl/kbd_wb.v、CH9350 のハードウェアパーサ。docs/kbd-ch9350.md)
 * UART1 (0x0200_00A0) の生バイトパースはやめて、これを読む。 */
#define KBD_DATA    (*(volatile unsigned int *)0x020000C0u)   /* R: kbd イベント pop */
#define KBD_STATUS  (*(volatile unsigned int *)0x020000C4u)   /* [0]非空 [1]ovf [15:8]生mod [28]MM非空 */
#define KBD_CONTROL (*(volatile unsigned int *)0x020000C8u)   /* W: [0]ソフトリセット [1]overflow クリア (kbd+MM、W1C) */
#define KBD_INDEX   (*(volatile unsigned int *)0x020000CCu)   /* W: KEYMAP ページ 0..3 */
#define KBD_KEYMAP  (*(volatile unsigned int *)0x020000D0u)   /* R: INDEX のページ 32bit */
#define KBD_MOUSE   (*(volatile unsigned int *)0x020000D4u)   /* R: [2:0]btn [15:8]ΔX [23:16]ΔY [31:24]wheel、読むとクリア */

/* 1 面の語数。**ビットマップは 240 x 10 = 2,400 語をちょうど使い切る**
 * (rtl2/vid_text.v:63 の bmp_adr = y*10 + x[8:5])。
 * キャラクタモードは 30 x 40 = 1,200 語しか使わないが、CLS は
 * ビットマップの残骸も消すので全域を 0 にする。 */
#define TPLANE_N      2400u

#define SCREEN_COLS   IOCS_COLS   /* 40。ch_col = x[8:3] */
#define SCREEN_ROWS   IOCS_ROWS   /* 30。ch_row = y[7:3]。31 行目以降は
                                   * 書けてしまうが表示されない */
#define TRAM_STRIDE   40u         /* word = row*40 + col */

/* ===== 状態 ===== */
static unsigned int cursor_x = 0u;
static unsigned int cursor_y = 0u;

/* ===== 補助 ===== */
static void cursor_advance(void)
{
    cursor_x++;
    if (cursor_x >= SCREEN_COLS) {
        cursor_x = 0;
        cursor_y++;
        if (cursor_y >= SCREEN_ROWS) cursor_y = 0;  /* wrap */
    }
}

/* ===== IOCS 実装本体 ===== */

/* IOCS_BEEP: PSG Tone A で「ぴ」
 * **psg_if は 1 ワードを 2 バイトのコマンド対として送る** (firmware/audtest.S:106)。
 * 上位 8bit が第 1 バイト、下位 8bit が第 2 バイト。
 * 単バイトのコマンドは同じ値を 2 つ並べて潰す (0x90 を 2 回)。
 * PSG のクロックは 3.579545MHz (rtl/audio_top.v:25) なので zero と同じ。
 * period 112 → 3,579,545 / 32 / 112 ≒ 999Hz。 */
static unsigned int impl_beep(void)
{
    unsigned int period = 112u;  /* ~1 kHz */
    unsigned int target;

    PSG_REG = ((0x80u | (period & 0x0Fu)) << 8) | ((period >> 4) & 0x3Fu);
    PSG_REG = (0x90u << 8) | 0x90u;   /* 音量 max */

    /* **zero の空ループ (dt) ではなく ms 計数で待つ。** CPU の周波数が
     * 変わっても長さが変わらない。カウンタはハード自走で割込みと独立。 */
    target = MS_TIMER + 100u;
    while ((int)(MS_TIMER - target) < 0) { /* spin */ }

    PSG_REG = (0x9Fu << 8) | 0x9Fu;   /* 音量 off */
    return 0;
}

/* IOCS_CLS: テキスト面 4 枚を 0 クリア、カーソル (0,0)
 * キャラクタモードで使うのは面 0 の 1,200 語だけだが、ビットマップで
 * 書いた残骸が残らないよう 4 面とも 2,400 語を丸ごと消す。 */
static unsigned int impl_cls(void)
{
    unsigned int i;
    for (i = 0; i < TPLANE_N; i++) {
        TP0[i] = 0;
        TP1[i] = 0;
        TP2[i] = 0;
        TP3[i] = 0;
    }
    cursor_x = 0;
    cursor_y = 0;
    return 0;
}

/* IOCS_LOCATE: R4=x, R5=y */
static unsigned int impl_locate(unsigned int x, unsigned int y)
{
    if (x < SCREEN_COLS && y < SCREEN_ROWS) {
        cursor_x = x;
        cursor_y = y;
    }
    return 0;
}

/* IOCS_GETCUR: → R0 = (y << 8) | x */
static unsigned int impl_getcur(void)
{
    return (cursor_y << 8) | cursor_x;
}

/* IOCS_PUTC: R4=char (1 バイトコード、制御文字込み) */
static unsigned int impl_putc(unsigned int ch)
{
    ch &= 0xFFu;
    if (ch == 0x0Au) {            /* '\n' */
        cursor_x = 0;
        cursor_y++;
        if (cursor_y >= SCREEN_ROWS) cursor_y = 0;
    } else if (ch == 0x0Du) {     /* '\r' */
        cursor_x = 0;
    } else if (ch == 0x08u) {     /* '\b' */
        if (cursor_x > 0) cursor_x--;
    } else {
        TP0[cursor_y * TRAM_STRIDE + cursor_x] = ch;
        cursor_advance();
    }
    return 0;
}

/* IOCS_PUTS: R4=string ptr (NUL終端) */
static unsigned int impl_puts(const char *s)
{
    while (*s) {
        impl_putc((unsigned char)*s++);
    }
    return 0;
}

/* ===== SPI 汎用プリミティブ 0x0C-0x0F =====
 * 2ch: 0 = SPI0 (SD、0x0200_0020) / 1 = SPI1 (W5500、0x0200_0030)。
 * レジスタ形式・CS 規約・STATUS busy ビットは sdio.h の spi_xfer と一致。 */
#define SPI_BASE(ch)   (0x02000020u + ((ch) & 1u) * 0x10u)
#define SPI_DAT(ch)    (*(volatile unsigned int *)(SPI_BASE(ch) + 0x0u))
#define SPI_CSR(ch)    (*(volatile unsigned int *)(SPI_BASE(ch) + 0x4u))
#define SPI_STA(ch)    (*(volatile unsigned int *)(SPI_BASE(ch) + 0x8u))
#define SPI_CTL(ch)    (*(volatile unsigned int *)(SPI_BASE(ch) + 0xCu))

static void spi_wait(unsigned int ch)
{
    unsigned int to = 1000000u;
    while (to--) { if (!(SPI_STA(ch) & 1u)) return; }
}

static unsigned int impl_spi_select(unsigned int ch, unsigned int on)
{
    SPI_CSR(ch) = on ? 1u : 0u;
    return 0;
}

static unsigned int impl_spi_setup(unsigned int ch, unsigned int clkdiv, unsigned int mode)
{
    SPI_CTL(ch) = ((clkdiv & 0xFFu) << 8) | (mode & 0x3u);
    return 0;
}

static unsigned int impl_spi_xfer(unsigned int ch, unsigned int out)
{
    SPI_DAT(ch) = (out & 0xFFu) << 24;
    spi_wait(ch);
    return (SPI_DAT(ch) >> 24) & 0xFFu;
}

/* spi_wb (2026-09-11 の FIFO 版) を使う。
 *   tx==NULL (純リード) → リピートカウントで 0xFF を発行、SPI_CSR で 4 バイトずつ pop
 *   rx==NULL (純ライト) → TX FIFO へ流し込み、RX は捨てつつ最後に flush
 *   両方 (フルデュプレクス) → TX FIFO push と RX FIFO pop を 1 対 1 で
 * STATUS: [0]busy [1]tx_space [2]rx_avail。
 * len が 65535 を超えたらリピートは 32768 ずつに分ける (16bit フィールド)。*/
static unsigned int impl_spi_xfer_block(unsigned int ch, const unsigned char *tx,
                                        unsigned char *rx, unsigned int len)
{
    unsigned int i;

    if (!tx && rx) {                         /* 純リード: SPI_CSR = 4 バイトパック読み */
        i = 0;
        while (i < len) {
            unsigned int n  = (len - i) > 32768u ? 32768u : (len - i);
            unsigned int nq = (n + 3u) & ~3u;   /* 端数を 4 の倍数へ切り上げて発行 */
            unsigned int j;
            SPI_DAT(ch) = (0xFFu << 24) | nq;
            for (j = 0; j < nq; j += 4) {
                unsigned int q = SPI_CSR(ch);   /* 4 個溜まるまで WB wait */
                unsigned int b;
                for (b = 0; b < 4u; b++) {
                    if (j + b < n)
                        rx[i + j + b] = (unsigned char)((q >> (24 - 8 * b)) & 0xFFu);
                }
            }
            i += n;
        }
    } else if (tx && !rx) {                  /* 純ライト */
        for (i = 0; i < len; i++) {
            while (!(SPI_STA(ch) & (1u << 1))) { }
            SPI_DAT(ch) = (unsigned int)tx[i] << 24;
            if (SPI_STA(ch) & (1u << 2)) (void)SPI_DAT(ch);
        }
        while (SPI_STA(ch) & 1u) { }
        SPI_CTL(ch) = (1u << 16) | (SPI_CTL(ch) & 0xFFFFu);   /* flush、CLKDIV/MODE 維持 */
    } else {                                 /* フルデュプレクス or 両 NULL */
        for (i = 0; i < len; i++) {
            unsigned int out = tx ? (unsigned int)tx[i] : 0xFFu;
            while (!(SPI_STA(ch) & (1u << 1))) { }
            SPI_DAT(ch) = out << 24;
            while (!(SPI_STA(ch) & (1u << 2))) { }
            { unsigned int v = SPI_DAT(ch); if (rx) rx[i] = (unsigned char)((v >> 24) & 0xFFu); }
        }
    }
    return 0;
}

/* (IOCS_KPUTC / IOCS_KPUTS = 漢字キャラクタモードの出力は 2026-11-02 に外した。番号 0x06 / 0x07 は欠番。
 *  hobicom-artix docs/kanji-removal.md。漢字は SDK でソフトで描く) */

/* IOCS_GETTICK: 1ms フリーランカウンタを返すだけ。
 * ハード自走なので ms 割込みが vblank で遅れていても影響を受けない時刻源 */
static unsigned int impl_gettick(void)
{
    return MS_TIMER;
}

/* ===== CPU情報エリア (0x20-0x23、2026-09-19 新設) =====
 * 今のほびこんは1CPU固定なので、値もクリアの効果も単純。
 * 複数CPU版でも同じIOCS番号のまま、ハード側の値が変わるだけで動く前提。 */
static unsigned int impl_getcpuid(void)
{
    return CPU_ID;
}

static unsigned int impl_getcpus(void)
{
    return CPU_PRESENT;
}

static unsigned int impl_cache_clear_all(void)
{
    CPU_CACHE_CLR_ALL = 1;
    return 0;
}

static unsigned int impl_cache_clear_self(void)
{
    CPU_CACHE_CLR_SELF = 1;
    return 0;
}

/* IOCS_GETPAD: FC パッド ポート0 の状態。生レジスタの下位 8bit。1=押下 / 0=離放。
 * bit7=A bit6=B bit5=SELECT bit4=START bit3=U bit2=D bit1=L bit0=R。
 * FCPAD0 (0x0200_0000) を直読み。
 * ポート1 は FCPAD1 (0x0200_0004) を直読み (hwmap.h)。
 * ハード (rtl/fc_pad.v) は実機未確認。 */
static unsigned int impl_getpad(void)
{
    return FCPAD0 & 0xFFu;
}

/* ===== IOCS_GETKEY: KBD (rtl/kbd_wb.v) から HID ブートレポート風の 8 バイトを組む =====
 *
 * 旧 GETKEY_HID は UART1 の生バイトをこの中でソフトパースしていた。CH9350 の
 * フレーム終端が rtl/kbd_wb.v へ移ったので、ここは KBD レジスタを読むだけ。
 *
 * R4 = 8 バイトバッファ ([0]=modifier [1]=0 [2..7]=keycode0-5)。
 * 押されているキーは KBD の 128bit 押下ビットマップ (KEYMAP) を昇順に走査して
 * 最大 6 個。旧実装は USB レポート順だったが、こちらは keycode 昇順で決定的。
 * → R0 = 1 (前回から内容が変わった) / 0 (同じ)。
 *
 * KBD は絶対値 (KEYMAP) なので取りこぼしても状態が壊れない。
 *
 * **イベント FIFO には触らない (2026-12-02)。** 前は「放置すると overflow
 * フラグが立つので」毎回空にしていたが、それだと GETKEYEV (0x07) で FIFO を
 * 読んでいる側 (OS のキーボードドライバ) のイベントを、GETKEY を呼んだだけの
 * 別のプログラムが消してしまう。FIFO が溢れても KEYMAP は正しいまま
 * (kbd_wb.v の km_we は FIFO の満杯を見ない) なので、ここには影響しない。 */
static unsigned char last_report[8];   /* [0]=modifier [1]=0 [2..7]=keycode0-5 */

static unsigned int impl_getkey(unsigned int ptr)
{
    unsigned char *buf = (unsigned char *)ptr;
    unsigned char rep[8];
    unsigned int page, bit, n = 0, i, changed = 0;

    rep[0] = (unsigned char)(KBD_STATUS >> 8);   /* 生 modifier 8bit */
    for (i = 1; i < 8u; i++) rep[i] = 0;

    for (page = 0; page < 4u && n < 6u; page++) {
        unsigned int m;
        KBD_INDEX = page;
        m = KBD_KEYMAP;
        for (bit = 0; bit < 32u && n < 6u; bit++)
            if (m & (1u << bit))
                rep[2u + n++] = (unsigned char)(page * 32u + bit);
    }

    for (i = 0; i < 8u; i++) {
        if (rep[i] != last_report[i]) changed = 1u;
        last_report[i] = rep[i];
        buf[i] = rep[i];
    }
    return changed;
}

/* ===== IOCS_GETKEYEV (0x07): キーイベント FIFO から 1 件取り出す (2026-12-02) =====
 *
 * R4 = 0 (IOCS_KEYEV_POP): 1 件取り出す。非ブロッキング。
 *      → 0 = イベント無し
 *        [7]=make(1)/break(0) [6:0]=keycode (0x04-0x67)
 *        [15:8]=そのイベントを出したフレームの生 modifier (kbd_wb.v DATA そのまま)
 *        IOCS_KEYEV_OVERFLOW (0x80000000) = FIFO が溢れてイベントを失った。
 *          このとき残りの FIFO (失ったものより古いイベント) は捨て、overflow も
 *          クリアしてある。受け取った側は GETKEY で今の状態を読み直す
 * R4 = 1 (IOCS_KEYEV_FLUSH): FIFO を空にして overflow をクリアする → 0。
 *      使い始めに 1 回呼ぶ (GETKEY は FIFO を空にしないので古いイベントが残っている)
 *
 * 空にしてから overflow をクリアする順にする。逆だと、その間に届いた
 * イベントを黙って捨てることになる。overflow クリアは MM の overflow も
 * 一緒に消す (kbd_wb.v の CONTROL[1] が両方を消す作り。MM はまだ IOCS から使っていない)。 */
static void keyev_drain(void)
{
    while (KBD_STATUS & 1u) (void)KBD_DATA;
    KBD_CONTROL = 2u;
}

static unsigned int impl_getkeyev(unsigned int op)
{
    unsigned int st;

    if (op == IOCS_KEYEV_FLUSH) {
        keyev_drain();
        return 0;
    }
    st = KBD_STATUS;
    if (st & 2u) {
        keyev_drain();
        return IOCS_KEYEV_OVERFLOW;
    }
    if (!(st & 1u)) return 0;
    return KBD_DATA & 0xFFFFu;
}

/* ===== IOCS_GETMOUSE: KBD のマウスレジスタを 1 回読むだけ =====
 *
 * → R0 = KBD MOUSE 生値。[2:0]=ボタン(bit0 L / bit1 R / bit2 M)
 *        [15:8]=ΔX [23:16]=ΔY [31:24]=ホイール (いずれも signed 8bit)。
 * ΔX/ΔY/ホイールは前回の GETMOUSE 呼び出しからの累積 (飽和)。
 * **この読みでハードがデルタを 0 クリアする。** 呼び出し側は u32 で受けて
 * バイト単位にシフト + 符号拡張する。PS/2 はハードが無いので、0x09 は
 * マウスに使う。 */
static unsigned int impl_getmouse(void)
{
    return KBD_MOUSE;
}

/* ===== ファイルシステム (0x10-0x1F、docs/iocs-fatfs.md) =====
 *
 * SD 1 ボリューム。FatFs は sdboot が既にリンクしている (ff.c/diskio.c)。
 * FATFS 本体は下の static (~560B、DDR3 の .bss)。読み取り FIL キャッシュは
 * 呼び出し側 RAM に置く方式で、既定は無効 (完全ステートレス)。
 *
 * zero の HOS (main.c の impl_hos_*) から "1:" ドライブの枝だけを持ってきた。
 * 落としたもの: "0:" HBFS RAMDISK、entry_hos_* の trust check、
 * fs_lock (IOCS は run-to-completion の単スレッド)。 */

static FATFS        g_fs;                 /* 既定の作業領域 (DDR3) */
static FATFS       *g_fsp = &g_fs;         /* 使っている作業領域。IOCS_FS_WORK で変わる */
static int          g_fs_mounted = 0;
typedef char fs_work_fits[(sizeof(FATFS) <= IOCS_FS_WORK_BYTES) ? 1 : -1];

static const unsigned char g_zero64[64] = { 0 };

/* キャッシュ 1 スロット。IOCS_FS_SLOT_BYTES に収まることを下で確認。 */
struct fs_cache_slot {
    unsigned int seq;                 /* 0 = 空。LRU カウンタ */
    unsigned int _pad;
    FIL          fp;
    char         path[IOCS_FS_SLOT_BYTES - 8 - sizeof(FIL)];
};
typedef char fs_slot_fits[(sizeof(struct fs_cache_slot) <= IOCS_FS_SLOT_BYTES) ? 1 : -1];

static unsigned char *g_cache_base = 0;   /* 呼び出し側 RAM。0 = 無効 */
static unsigned int   g_cache_n    = 0;
static unsigned int   g_cache_seq  = 0;

static int str_eq(const char *a, const char *b)
{
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

static void str_copy(char *dst, const char *src, unsigned int cap)
{
    unsigned int i = 0;
    for (; i + 1u < cap && src[i]; i++) dst[i] = src[i];
    dst[i] = 0;
}

static int fs_mount(void)
{
    if (g_fs_mounted) return 0;
    if (f_mount(g_fsp, "", 1) != FR_OK) return -2;
    g_fs_mounted = 1;
    return 0;
}

static struct fs_cache_slot *cache_slot(unsigned int i)
{
    return (struct fs_cache_slot *)(g_cache_base + i * IOCS_FS_SLOT_BYTES);
}

static void cache_invalidate_all(void)
{
    unsigned int i;
    if (!g_cache_base) return;
    for (i = 0; i < g_cache_n; i++) {
        struct fs_cache_slot *s = cache_slot(i);
        if (s->seq) { f_close(&s->fp); s->seq = 0; }
    }
}

/* path を FA_READ で開いた FIL を返す。開けなければ 0。キャッシュ有効時のみ。 */
static FIL *cache_get_read(const char *path)
{
    unsigned int i, victim = 0, lo = 0xFFFFFFFFu;
    struct fs_cache_slot *s;

    for (i = 0; i < g_cache_n; i++) {
        s = cache_slot(i);
        if (s->seq && str_eq(s->path, path)) {
            s->seq = ++g_cache_seq;
            return &s->fp;
        }
        if (s->seq < lo) { lo = s->seq; victim = i; }
    }
    s = cache_slot(victim);
    if (s->seq) { f_close(&s->fp); s->seq = 0; }
    if (f_open(&s->fp, path, FA_READ) != FR_OK) return 0;
    str_copy(s->path, path, sizeof(s->path));
    s->seq = ++g_cache_seq;
    return &s->fp;
}

static void cache_drop_fp(FIL *fp)
{
    unsigned int i;
    if (!g_cache_base) return;
    for (i = 0; i < g_cache_n; i++) {
        struct fs_cache_slot *s = cache_slot(i);
        if (&s->fp == fp && s->seq) { f_close(fp); s->seq = 0; return; }
    }
}

/* cur から target まで 0 で埋める (FF_USE_EXPAND=0 なので手動)。 */
static FRESULT extend_zero(FIL *fp, DWORD cur, DWORD target)
{
    DWORD gap = target - cur;
    if (f_lseek(fp, cur) != FR_OK) return FR_DISK_ERR;
    while (gap) {
        UINT chunk = gap > sizeof(g_zero64) ? (UINT)sizeof(g_zero64) : (UINT)gap;
        UINT bw = 0;
        if (f_write(fp, g_zero64, chunk, &bw) != FR_OK || bw < chunk) return FR_DISK_ERR;
        gap -= chunk;
    }
    return FR_OK;
}

static unsigned int impl_fs_read(const char *path, unsigned int offset,
                                 unsigned int size, void *dst)
{
    FIL local, *fp;
    int owned = 0;
    UINT br = 0;
    FRESULT rc;

    if (fs_mount() < 0) return (unsigned int)-2;

    if (g_cache_base) {
        fp = cache_get_read(path);
        if (!fp) return (unsigned int)-1;
    } else {
        if (f_open(&local, path, FA_READ) != FR_OK) return (unsigned int)-1;
        fp = &local; owned = 1;
    }

    rc = f_lseek(fp, offset);
    if (rc == FR_OK) rc = f_read(fp, dst, size, &br);

    if (owned) f_close(&local);
    else if (rc != FR_OK) cache_drop_fp(fp);

    return (rc == FR_OK) ? (unsigned int)br : (unsigned int)-3;
}

static unsigned int impl_fs_write(const char *path, unsigned int offset,
                                  unsigned int size, const void *src)
{
    FIL fp;
    DWORD cur, off;
    UINT total = 0;

    if (fs_mount() < 0) return (unsigned int)-2;
    cache_invalidate_all();

    if (f_open(&fp, path, FA_WRITE | FA_OPEN_ALWAYS) != FR_OK) return (unsigned int)-1;

    if (size == 0) { f_close(&fp); return 0; }   /* touch */

    cur = f_size(&fp);
    off = (offset == 0xFFFFFFFFu) ? cur : offset;

    if (off > cur) {
        if (extend_zero(&fp, cur, off) != FR_OK) { f_close(&fp); return (unsigned int)-4; }
    } else if (f_lseek(&fp, off) != FR_OK) {
        f_close(&fp); return (unsigned int)-3;
    }

    if (src == 0) {
        UINT rem = size;
        while (rem) {
            UINT chunk = rem > sizeof(g_zero64) ? (UINT)sizeof(g_zero64) : rem;
            UINT bw = 0;
            if (f_write(&fp, g_zero64, chunk, &bw) != FR_OK) { f_close(&fp); return (unsigned int)-3; }
            total += bw;
            if (bw < chunk) break;   /* ディスクフル */
            rem -= chunk;
        }
    } else {
        UINT bw = 0;
        if (f_write(&fp, src, size, &bw) != FR_OK) { f_close(&fp); return (unsigned int)-3; }
        total = bw;
    }

    f_close(&fp);
    return (unsigned int)total;
}

static unsigned int impl_fs_list(const char *path, unsigned int offset,
                                 void *buf, unsigned int max)
{
    struct iocs_file_info *out = (struct iocs_file_info *)buf;
    DIR dir;
    FILINFO fno;
    unsigned int skipped = 0, filled = 0;

    if (fs_mount() < 0) return (unsigned int)-2;
    if (f_opendir(&dir, path) != FR_OK) return (unsigned int)-1;

    while (filled < max) {
        int p = 0;
        if (f_readdir(&dir, &fno) != FR_OK) break;
        if (fno.fname[0] == 0) break;          /* 終端 */
        if (skipped < offset) { skipped++; continue; }
        while (fno.fname[p] && p < 15) { out[filled].name[p] = fno.fname[p]; p++; }
        out[filled].name[p] = 0;
        out[filled].size = (unsigned int)fno.fsize;
        out[filled].attr = (fno.fattrib & AM_DIR) ? IOCS_ATTR_DIR : 0u;
        filled++;
    }
    f_closedir(&dir);
    return filled;
}

static unsigned int impl_fs_stat(const char *path)
{
    FILINFO fno;
    if (fs_mount() < 0) return (unsigned int)-2;
    if (f_stat(path, &fno) != FR_OK) return (unsigned int)-1;
    if (fno.fattrib & AM_DIR) return (unsigned int)-2;
    return (unsigned int)fno.fsize;
}

static unsigned int impl_fs_delete(const char *path)
{
    if (fs_mount() < 0) return (unsigned int)-2;
    cache_invalidate_all();
    return (f_unlink(path) == FR_OK) ? 0u : (unsigned int)-1;
}

static unsigned int impl_fs_rename(const char *old_path, const char *new_path)
{
    if (fs_mount() < 0) return (unsigned int)-2;
    cache_invalidate_all();
    return (f_rename(old_path, new_path) == FR_OK) ? 0u : (unsigned int)-1;
}

static unsigned int impl_fs_truncate(const char *path, unsigned int newsize)
{
    FIL fp;
    DWORD cur;

    if (fs_mount() < 0) return (unsigned int)-2;
    cache_invalidate_all();
    if (f_open(&fp, path, FA_WRITE | FA_OPEN_EXISTING) != FR_OK) return (unsigned int)-1;

    cur = f_size(&fp);
    if (newsize < cur) {
        if (f_lseek(&fp, newsize) != FR_OK || f_truncate(&fp) != FR_OK) {
            f_close(&fp); return (unsigned int)-3;
        }
    } else if (newsize > cur) {
        if (extend_zero(&fp, cur, newsize) != FR_OK) { f_close(&fp); return (unsigned int)-4; }
    }
    f_close(&fp);
    return 0u;
}

static unsigned int impl_fs_mkdir(const char *path)
{
    if (fs_mount() < 0) return (unsigned int)-2;
    return (f_mkdir(path) == FR_OK) ? 0u : (unsigned int)-1;
}

static unsigned int impl_fs_mount(unsigned int flags)
{
    (void)flags;
    cache_invalidate_all();
    g_fs_mounted = 0;
    return (fs_mount() < 0) ? (unsigned int)-2 : 0u;
}

/* ===== IOCS_FS_WORK: FatFs の作業領域 (FATFS) の置き場所 =====
 * FATFS のセクタの窓 (512B) はディレクトリをなめるたびに 1 バイトずつ読まれる。
 * DDR3 (ライトスルー) より CPU 専用メモリのほうが速いはず (実機の -wtest で比べる)。
 * 移した先はマウントし直す (中身は写さない。ブートセクタを 1 回読み直すだけ)。 */
static unsigned int impl_fs_work(void *buf)
{
    if ((unsigned int)buf & 3u) return (unsigned int)-5;
    cache_invalidate_all();
    g_fsp = buf ? (FATFS *)buf : &g_fs;
    g_fs_mounted = 0;                      /* 次の FS コールで g_fsp を f_mount */
    return 0u;
}

static unsigned int impl_fs_cache(void *buf, unsigned int nslots)
{
    cache_invalidate_all();
    if (!buf || nslots == 0) {
        g_cache_base = 0;
        g_cache_n = 0;
        return 0u;
    }
    g_cache_base = (unsigned char *)buf;
    g_cache_n = nslots;
    for (unsigned int i = 0; i < nslots; i++) cache_slot(i)->seq = 0;   /* 空印 */
    return 0u;
}

/* ===== IOCS_SD_INFO: SD の状態を 1 コールで =====
 *
 * → R0 = [7:0]  SPI 転送分周 (sd_speed_div。0=23MHz 1=11.5 2=7.7 5=3.85。
 *               sd_init の探索で確定。FS 未使用なら CLKDIV_FLOOR (sdio.h) の初期値)
 *        [8]    CCS (1=SDHC/SDXC=ブロック番地 / 0=SDSC=バイト番地)
 *        [9]    FatFs マウント済み
 *        [31:10] 予約
 * 実体は diskio.c の TU (sdio.h SDIO_OWNER)。ここは extern で参照する。 */
extern unsigned char sd_speed_div;
extern int           sd_ccs;

static unsigned int impl_sd_info(void)
{
    return (unsigned int)sd_speed_div
         | (sd_ccs        ? 0x100u : 0u)
         | (g_fs_mounted  ? 0x200u : 0u);
}

/* ===== Dispatch table =====
 * **64 本 (2026-09-19、32→64に倍増)。** 0x00-0x0F が画面/キー/時刻、
 * 0x10-0x1F がファイルシステム、0x20-0x23 がCPU情報 (複数CPU化を見据えた
 * 予約エリア、今は1CPU固定の値を返すだけ)。0x24-0x2F・0x30-0x3F は空き。
 * 空きスロットは NULL のまま。crt0.S が IOCS_UNKNOWN を返す。
 *
 * GETPAD (0x0A) は rtl/fc_pad.v ができたので載せた (ハードは実機未確認)。
 * キーボードは GETKEY (0x08、押されているキー) と GETKEYEV (0x07、イベント FIFO)。
 * KBD = rtl/kbd_wb.v。
 * PS/2 はハードが無いので、0x09 は GETMOUSE に使う。 */
typedef unsigned int (*iocs_fn_t)(void);  /* 代表型。実際の引数は関数ごとに違う */

/* 引数の数が違う関数を 1 つの表に入れるので、型の不一致は承知の上。
 * **SH ABI では R4-R7 が引数なので、受け取らない関数は無視するだけ**で正しい。
 * zero も同じ形。警告だけ黙らせる。 */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wcast-function-type"

const iocs_fn_t iocs_table[64] = {
    [IOCS_BEEP]        = (iocs_fn_t)impl_beep,
    [IOCS_CLS]         = (iocs_fn_t)impl_cls,
    [IOCS_LOCATE]      = (iocs_fn_t)impl_locate,
    [IOCS_GETCUR]      = (iocs_fn_t)impl_getcur,
    [IOCS_PUTC]        = (iocs_fn_t)impl_putc,
    [IOCS_PUTS]        = (iocs_fn_t)impl_puts,
    [IOCS_GETKEYEV]    = (iocs_fn_t)impl_getkeyev,
    [IOCS_GETMOUSE]    = (iocs_fn_t)impl_getmouse,
    [IOCS_GETPAD]      = (iocs_fn_t)impl_getpad,
    [IOCS_GETTICK]     = (iocs_fn_t)impl_gettick,
    [IOCS_SPI_SELECT]     = (iocs_fn_t)impl_spi_select,
    [IOCS_SPI_SETUP]      = (iocs_fn_t)impl_spi_setup,
    [IOCS_SPI_XFER]       = (iocs_fn_t)impl_spi_xfer,
    [IOCS_SPI_XFER_BLOCK] = (iocs_fn_t)impl_spi_xfer_block,
    [IOCS_GETKEY]      = (iocs_fn_t)impl_getkey,

    [IOCS_FS_READ]     = (iocs_fn_t)impl_fs_read,
    [IOCS_FS_WRITE]    = (iocs_fn_t)impl_fs_write,
    [IOCS_FS_LIST]     = (iocs_fn_t)impl_fs_list,
    [IOCS_FS_STAT]     = (iocs_fn_t)impl_fs_stat,
    [IOCS_FS_DELETE]   = (iocs_fn_t)impl_fs_delete,
    [IOCS_FS_RENAME]   = (iocs_fn_t)impl_fs_rename,
    [IOCS_FS_TRUNCATE] = (iocs_fn_t)impl_fs_truncate,
    [IOCS_FS_MKDIR]    = (iocs_fn_t)impl_fs_mkdir,
    [IOCS_FS_MOUNT]    = (iocs_fn_t)impl_fs_mount,
    [IOCS_FS_CACHE]    = (iocs_fn_t)impl_fs_cache,
    [IOCS_FS_WORK]     = (iocs_fn_t)impl_fs_work,
    [IOCS_SD_INFO]     = (iocs_fn_t)impl_sd_info,

    [IOCS_GETCPUID]    = (iocs_fn_t)impl_getcpuid,
    [IOCS_GETCPUS]     = (iocs_fn_t)impl_getcpus,
    [IOCS_CACHE_CLEAR_ALL]  = (iocs_fn_t)impl_cache_clear_all,
    [IOCS_CACHE_CLEAR_SELF] = (iocs_fn_t)impl_cache_clear_self,
};

#pragma GCC diagnostic pop

const unsigned int iocs_table_size = 64;
