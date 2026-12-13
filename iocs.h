/* iocs.h -- ほびこん (Artix-7) IOCS (TRAPA #32) 呼び出し規約と機能番号
 *
 * ブート ROM (sdboot) が vector 0x20 (TRAPA #32) に dispatcher を持つ。
 * DDR3 側のプログラムは iocs_*() を呼ぶだけで R0/R4-R7 を用意して trapa する。
 *
 * 呼び出し規約:
 *   R0     = 機能番号 (戻り値もここに)
 *   R4-R7  = 引数
 *   RTE で復帰
 *
 * 機能番号の領土分け:
 *   0x00-0x0F: firmware 固定 ABI (画面・キー・時刻)
 *   0x10-0x1F: ファイルシステム (SD/FatFs、docs/iocs-fatfs.md)。
 *              OS の乗っ取りではなく、ブート ROM が全プログラムに提供する。
 *              OS は別 TRAPA 番号 (#33) を使うので #32 dispatcher は差し替えない。
 *
 * ===== 補足 =====
 *
 *   画面      40x30。rtl2/vid_text.v の ch_row = y[7:3] / ch_col = x[8:3] で
 *             word = row*40 + col。240/8 = 30 行しか表示されない。
 *   面        テキスト面 4 枚は 0x0A00_0000 + n*0x1_0000 (面 = ADR[17:16])、
 *             1 面 2,400 語。
 *   PSG       0x0300_0014 (オーディオブロック)。**2 バイト対で 1 ワード。**
 *   ms 計数   0x0200_0008 (systimer、50MHz 専用)。
 *   キー/パッド **PS/2 ハードは無い。** GETMOUSE (0x09) は KBD
 *             (rtl/kbd_wb.v) のマウスレジスタ、GETPAD (0x0A) は
 *             rtl/fc_pad.v で実装済み (番地は FCPAD0)。ハードは実機未確認。
 *             ポート1 は FCPAD1 直読み。
 *             **キーボードは GETKEY (0x08) と GETKEYEV (0x07)。**CH9350 の
 *             フレーム終端は rtl/kbd_wb.v (0x0200_00C0) が受ける。GETKEY は
 *             KEYMAP+STATUS を読んで HID ブートレポート風の 8 バイトを組む
 *             (今押されているキー)。GETKEYEV はイベント FIFO から 1 件取り出す
 *             (押した/離した。ポーリングの間が空いても 32 件まで落ちない)。
 *   表の大きさ 32 本。ブート ROM は
 *             16KB (sh2.ld)。0x00-0x0F の画面/キー/SPI + 0x10-0x1F の FS で足りる。
 *
 * 一覧は docs/iocs.md にまとめてある。
 */

#ifndef IOCS_H
#define IOCS_H

/* ===== 機能番号 (firmware 領分 0x00-0x0F) ===== */

#define IOCS_BEEP        0x00  /* PSG で短いビープ。引数なしで鳴る = 生存確認 primitive */
#define IOCS_CLS         0x01  /* 画面クリア + カーソル (0,0)。テキスト面 4 枚を 0 クリア */
#define IOCS_LOCATE      0x02  /* R4=x, R5=y: カーソル移動 */
#define IOCS_GETCUR      0x03  /* → R0=(y<<8)|x: カーソル取得 */
#define IOCS_PUTC        0x04  /* R4=char: 1バイト文字 (面 0 の CharMode) */
#define IOCS_PUTS        0x05  /* R4=string ptr: NUL終端文字列 */
/* 0x06 は欠番 (前は IOCS_KPUTC = 漢字キャラクタモードの出力。その前の zero では GETKEY_RAW)。
 * 0x07 は前は IOCS_KPUTS。**2026-11-02 に漢字 ROM と漢字モードを外した**
 * (hobicom-artix docs/kanji-removal.md)。0x06 を呼ぶと IOCS_UNKNOWN (0xFFFFFFFF) が返る。
 * IOCS が出せる文字は、ハードが表示できる 1 バイトのほびこんコードだけ。
 * 漢字は SDK でソフトで描く (フォントはファイルから読む。形は改めて考える)。
 * 0x06 は出力 (0x00-0x05) と入力 (0x07-0x0A) の境目として空けておく */
#define IOCS_GETKEYEV    0x07  /* キーイベント FIFO (rtl/kbd_wb.v、32 段) から 1 件取り出す。
                                * 2026-12-02 新設 (0x07 は前の KPUTS の欠番を使った)。
                                * R4=IOCS_KEYEV_POP (0): 1 件取り出す。非ブロッキング
                                *   → 0 = 無し / [7]=make(1)/break(0) [6:0]=keycode
                                *     [15:8]=そのイベントのフレームの生 modifier
                                *     (Shift+A を読む前に Shift を離しても Shift 付きで残る)
                                *   → IOCS_KEYEV_OVERFLOW = 溢れてイベントを失った。
                                *     残りの FIFO は捨てて overflow もクリア済み。
                                *     GETKEY で今の状態を読み直すこと
                                * R4=IOCS_KEYEV_FLUSH (1): FIFO を空にし overflow をクリア → 0。
                                *   使い始めに 1 回呼ぶ (GETKEY は FIFO に触らないので
                                *   古いイベントが残っている)
                                * FLUSH → GETKEY の間に届いたイベントは、GETKEY の結果にも
                                * FIFO にも入る。押されているキーの make が重なって来ることが
                                * あるので、受け取る側はそれを無視する。
                                * IOCS_UNKNOWN が返るなら古い ROM (GETKEY だけで回す) */
#define IOCS_KEYEV_POP       0u
#define IOCS_KEYEV_FLUSH     1u
#define IOCS_KEYEV_OVERFLOW  0x80000000u
#define IOCS_GETKEY      0x08  /* R4=8バイトバッファへのポインタ
                                * ([0]=modifier [1]=0 [2..7]=keycode0-5、USB HID boot report 風)。
                                * → R0=1 (前回から内容が変わった) / 0 (同じ)。
                                * KBD (rtl/kbd_wb.v、0x0200_00C0) の 128bit 押下ビットマップを
                                * keycode 昇順に走査して最大 6 個。**押されているキーの
                                * スナップショット** で、make/break 判定・HID→ASCII は呼び出し側。
                                * 取りこぼしても KEYMAP は絶対値なので状態は壊れない。
                                * **イベント FIFO には触らない** (2026-12-02 まで
                                * は毎回空にしていた。GETKEYEV と一緒に使えるように) */
#define IOCS_GETMOUSE    0x09  /* → R0 = KBD MOUSE 生値。[2:0]=ボタン(bit0 L / bit1 R / bit2 M)
                                * [15:8]=ΔX [23:16]=ΔY [31:24]=ホイール (signed 8bit)。
                                * ΔX/ΔY/ホイールは前回の GETMOUSE からの累積 (飽和)、
                                * **この読みでハードがクリアする。** CH9350 タッチパッド。 */
#define IOCS_GETPAD      0x0A  /* → R0 = FC パッド ポート0 の状態 (下位 8bit、1=押下):
                                * [7]=A [6]=B [5]=SELECT [4]=START [3]=U [2]=D [1]=L [0]=R。
                                * ポート1 は FCPAD1 (0x0200_0004) を直読み。
                                * ハード (rtl/fc_pad.v) は実機未確認。 */
#define IOCS_GETTICK     0x0B  /* → R0=1msフリーランカウンタ (32bit)。ハード自走 */
/* ===== SPI 汎用プリミティブ 0x0C-0x0F =====
 * **2ch**: 0 = SPI0 (SD、0x0200_0020) / 1 = SPI1 (W5500、0x0200_0030)。
 * HW: base = 0x0200_0020 + ch*0x10。+0 DATA[31:24] / +4 CS[0] / +8 STATUS[0]=busy /
 *     +C CTRL[15:8]=CLKDIV,[1:0]=MODE。上位プロトコル (SD コマンド列等) はソフト側。
 * FatFs は diskio→sdio.h で SPI0 を直叩きするので SD には不要。W5500 等 bare な
 * プログラムから触るとき用。 */
#define IOCS_SPI_SELECT     0x0C  /* R4=ch, R5=on: CS assert(1)/deassert(0) */
#define IOCS_SPI_SETUP      0x0D  /* R4=ch, R5=clkdiv(8bit), R6=mode(2bit CPOL,CPHA) */
#define IOCS_SPI_XFER       0x0E  /* R4=ch, R5=送信byte → R0=受信byte */
#define IOCS_SPI_XFER_BLOCK 0x0F  /* R4=ch, R5=txptr, R6=rxptr, R7=len → R0=0
                                   * tx==NULL:0xFF送(read) / rx==NULL:受信捨て(write) / 両方:全二重 */

/* ===== 機能番号 (ファイルシステム 0x10-0x1F、docs/iocs-fatfs.md) =====
 *
 * SD カード 1 ボリューム。ドライブ接頭辞なし、先頭 '/' の絶対パス、8.3 名。
 * ディレクトリを含むフルパスで呼べる (例 "/GAMES/FROG.SYS")。
 * 戻り値規約: 負値 = エラー / 0 = 単純成功 / 正値 = バイト数かサイズ。
 *   -1 不在 / -2 未マウント・カード無し (STAT ではディレクトリ) /
 *   -3 IO・パース失敗 / -4 ディスクフル / -5 パラメータ不正。 */
#define IOCS_FS_READ     0x10  /* R4=path R5=offset R6=size R7=dst → コピーバイト数 */
#define IOCS_FS_WRITE    0x11  /* R4=path R5=offset R6=size R7=src → 書込バイト数。
                                * src=NULL で zero-fill、size=0 で touch、
                                * offset=0xFFFFFFFF で atomic 末尾追記 */
#define IOCS_FS_LIST     0x12  /* R4=path(dir) R5=offset R6=buf R7=max → 埋めた件数。
                                * buf は struct iocs_file_info の配列 */
#define IOCS_FS_STAT     0x13  /* R4=path → サイズ (>=0) / -1 不在 / -2 ディレクトリ */
#define IOCS_FS_DELETE   0x14  /* R4=path → 0 */
#define IOCS_FS_RENAME   0x15  /* R4=old R5=new → 0 */
#define IOCS_FS_TRUNCATE 0x16  /* R4=path R5=newsize → 0。伸長は zero-fill */
#define IOCS_FS_MKDIR    0x17  /* R4=path → 0 */
#define IOCS_FS_MOUNT    0x18  /* R4=flags → 0。カード差し替え後の強制再マウント */
#define IOCS_FS_CACHE    0x19  /* R4=buf R5=nslots → 0。読み取り FIL キャッシュを
                                * 呼び出し側 RAM に登録。buf=NULL か nslots=0 で無効
                                * (既定)。1 スロット = IOCS_FS_SLOT_BYTES バイト。
                                * バッファ解放前に必ず iocs_fs_cache(NULL,0) を呼ぶ */
#define IOCS_FS_WORK     0x1A  /* R4=buf → 0。FatFs の作業領域 (セクタの窓を含む FATFS、
                                * IOCS_FS_WORK_BYTES バイト、4 バイト境界) を buf に移す。
                                * buf=NULL で既定 (ROM の RAM = DDR3) に戻す。切り替えると
                                * FIL キャッシュを捨て、次の FS コールでマウントし直す。
                                * 速いメモリ (CPU 専用メモリ 0x0100_1000〜 など) に置く用。
                                * FS コールは CPU0 だけ (SPI が CPU1 以降に見えない) なので
                                * CPU 専用メモリでよい。バッファを手放す前 (ほかのプログラムに
                                * 渡す前も) に必ず iocs_fs_work(NULL) を呼ぶ (2026-12-14) */
#define IOCS_SD_INFO     0x1B  /* → R0 = [7:0] SPI 転送分周 (0=23MHz 1=11.5 2=7.7 5=3.85)
                                *        [8] CCS (1=SDHC/SDXC) [9] FatFs マウント済み。
                                * 分周は sd_init の速度探索で確定 (docs/sd-boot.md)。 */
/* 0x1C-0x1F: FS 予約 */

/* ===== 機能番号 (CPU情報 0x20-0x23、2026-09-19 新設) =====
 * RTL側は 0x0201_0000。**このファイルはボードを問わず同一。**
 * CPUID/CPU_PRESENT が返す値、CACHE_CLEAR_SELF がどのキャッシュを
 * 叩くかは呼んだCPUのバスに応じてRTL側が決める。CPUが1個の構成では
 * 単に固定値になるだけで、ソース側で場合分けする理由はない。 */
#define IOCS_GETCPUID          0x20  /* → R0 = 自分のCPU番号 */
#define IOCS_GETCPUS           0x21  /* → R0 = 存在するCPUのビット列 (LSB=CPU0) */
#define IOCS_CACHE_CLEAR_ALL   0x22  /* 全CPUのキャッシュをinvalidate → R0=0 */
#define IOCS_CACHE_CLEAR_SELF  0x23  /* 呼んだCPU自身のキャッシュだけをinvalidate
                                       * → R0=0 */
/* 0x24-0x2F: CPU情報 予約 */

/* 0x30-0x3F: 予約 (未定) */

/* IOCS_FS_CACHE に渡すバッファの 1 スロットあたりバイト数。
 * 中身は {seq, FIL, パスキー}。sizeof(FIL) は FF_FS_TINY で ~48。
 * iocs.c の _Static_assert で sizeof を確認している。 */
#define IOCS_FS_SLOT_BYTES  128u

/* IOCS_FS_WORK に渡すバッファのバイト数。sizeof(FATFS) は FF_FS_TINY で 560。
 * iocs.c の _Static_assert で sizeof を確認している。 */
#define IOCS_FS_WORK_BYTES  576u

/* iocs_file_info.attr のビット */
#define IOCS_ATTR_DIR    0x01u

/* 表に載っていない機能番号を呼んだときの戻り値。
 * **0 ではない値にしてある。** 0 だと「無い」と「0 が返った」が区別できない。 */
#define IOCS_UNKNOWN     0xFFFFFFFFu

/* IOCS_FS_LIST が埋める 1 エントリ。8.3 名なので name は最大 12+NUL。 */
struct iocs_file_info {
    char         name[16];   /* "NAME.EXT" NUL 終端 */
    unsigned int size;       /* バイト数 */
    unsigned int attr;       /* IOCS_ATTR_DIR 等 */
};

/* 画面の形。呼び出し側が桁揃えに使う */
#define IOCS_COLS        40u
#define IOCS_ROWS        30u

#ifdef __sh__

/* **機能番号は asm の "+z" 制約で R0 に置く** (SH の z = R0 だけのレジスタの組)。2026-11-02 まで
 * `register unsigned int r0 __asm__("r0") = fn;` で先に R0 に置いてから引数を計算していたが、引数の
 * 計算が R0 を要る命令 (表引きの mov.l @(r0,rn) など) を使うと、-O2 で gcc が R0 を割り当てられずに
 * 落ちた (unable to find a register to spill in class R0_REGS。hobicom-artix firmware/rastest.c の
 * iocs_puts(names[mode]))。"+z" なら R0 に入れるのは trapa の直前だけになる。
 * 引数 (R4-R7) は今までどおり register 変数 (R0 と違って、ほかの命令が名指しで要ることはない) */

/* 引数 0 個 */
static inline unsigned int iocs_call(unsigned int fn)
{
    unsigned int r0 = fn;
    __asm__ volatile ("trapa #32" : "+z"(r0) : : "memory");
    return r0;
}

/* 引数 1 個 (R4) */
static inline unsigned int iocs_call1(unsigned int fn, unsigned int a)
{
    unsigned int r0 = fn;
    register unsigned int r4 __asm__("r4") = a;
    __asm__ volatile ("trapa #32" : "+z"(r0), "+r"(r4) : : "memory");
    return r0;
}

/* 引数 2 個 (R4, R5) */
static inline unsigned int iocs_call2(unsigned int fn, unsigned int a, unsigned int b)
{
    unsigned int r0 = fn;
    register unsigned int r4 __asm__("r4") = a;
    register unsigned int r5 __asm__("r5") = b;
    __asm__ volatile ("trapa #32" : "+z"(r0), "+r"(r4), "+r"(r5) : : "memory");
    return r0;
}

/* 引数 3 個 (R4, R5, R6) */
static inline unsigned int iocs_call3(unsigned int fn, unsigned int a, unsigned int b,
                                      unsigned int c)
{
    unsigned int r0 = fn;
    register unsigned int r4 __asm__("r4") = a;
    register unsigned int r5 __asm__("r5") = b;
    register unsigned int r6 __asm__("r6") = c;
    __asm__ volatile ("trapa #32"
        : "+z"(r0), "+r"(r4), "+r"(r5), "+r"(r6) : : "r7", "memory");
    return r0;
}

/* 引数 4 個 (R4, R5, R6, R7) */
static inline unsigned int iocs_call4(unsigned int fn, unsigned int a, unsigned int b,
                                      unsigned int c, unsigned int d)
{
    unsigned int r0 = fn;
    register unsigned int r4 __asm__("r4") = a;
    register unsigned int r5 __asm__("r5") = b;
    register unsigned int r6 __asm__("r6") = c;
    register unsigned int r7 __asm__("r7") = d;
    __asm__ volatile ("trapa #32"
        : "+z"(r0), "+r"(r4), "+r"(r5), "+r"(r6), "+r"(r7) : : "memory");
    return r0;
}

/* ===== 使いやすい wrapper (機能別に名前付き) ===== */

static inline void iocs_beep(void)                              { iocs_call(IOCS_BEEP); }
static inline void iocs_cls(void)                               { iocs_call(IOCS_CLS); }
static inline void iocs_locate(unsigned int x, unsigned int y)  { iocs_call2(IOCS_LOCATE, x, y); }
static inline unsigned int iocs_getcur(void)                    { return iocs_call(IOCS_GETCUR); }
static inline void iocs_putc(unsigned int ch)                   { iocs_call1(IOCS_PUTC, ch); }
static inline void iocs_puts(const char *s)                     { iocs_call1(IOCS_PUTS, (unsigned int)s); }
static inline unsigned int iocs_gettick(void)                   { return iocs_call(IOCS_GETTICK); }
static inline unsigned int iocs_getpad(void)                    { return iocs_call(IOCS_GETPAD); }
static inline unsigned int iocs_getmouse(void)                  { return iocs_call(IOCS_GETMOUSE); }
static inline unsigned int iocs_sd_info(void)                   { return iocs_call(IOCS_SD_INFO); }
static inline unsigned int iocs_getcpuid(void)                  { return iocs_call(IOCS_GETCPUID); }
static inline unsigned int iocs_getcpus(void)                   { return iocs_call(IOCS_GETCPUS); }
static inline void iocs_cache_clear_all(void)                   { iocs_call(IOCS_CACHE_CLEAR_ALL); }
static inline void iocs_cache_clear_self(void)                  { iocs_call(IOCS_CACHE_CLEAR_SELF); }
static inline unsigned int iocs_getkey(unsigned char buf8[8])
{ return iocs_call1(IOCS_GETKEY, (unsigned int)buf8); }
static inline unsigned int iocs_getkeyev(void)
{ return iocs_call1(IOCS_GETKEYEV, IOCS_KEYEV_POP); }
static inline void iocs_keyev_flush(void)
{ iocs_call1(IOCS_GETKEYEV, IOCS_KEYEV_FLUSH); }

static inline void iocs_spi_select(unsigned int ch, unsigned int on)
{ iocs_call2(IOCS_SPI_SELECT, ch, on); }
static inline void iocs_spi_setup(unsigned int ch, unsigned int clkdiv, unsigned int mode)
{ iocs_call3(IOCS_SPI_SETUP, ch, clkdiv, mode); }
static inline unsigned int iocs_spi_xfer(unsigned int ch, unsigned int out)
{ return iocs_call2(IOCS_SPI_XFER, ch, out); }
static inline void iocs_spi_xfer_block(unsigned int ch, const void *tx, void *rx, unsigned int len)
{ iocs_call4(IOCS_SPI_XFER_BLOCK, ch, (unsigned int)tx, (unsigned int)rx, len); }

/* ===== ファイルシステム wrapper (docs/iocs-fatfs.md) =====
 * 戻り値は int で受ける。負値がエラー。 */

static inline int iocs_fs_read(const char *path, int offset, int size, void *dst)
{ return (int)iocs_call4(IOCS_FS_READ, (unsigned int)path, (unsigned int)offset,
                         (unsigned int)size, (unsigned int)dst); }

static inline int iocs_fs_write(const char *path, int offset, int size, const void *src)
{ return (int)iocs_call4(IOCS_FS_WRITE, (unsigned int)path, (unsigned int)offset,
                         (unsigned int)size, (unsigned int)src); }

static inline int iocs_fs_list(const char *path, int offset,
                               struct iocs_file_info *buf, int max)
{ return (int)iocs_call4(IOCS_FS_LIST, (unsigned int)path, (unsigned int)offset,
                         (unsigned int)buf, (unsigned int)max); }

static inline int iocs_fs_stat(const char *path)
{ return (int)iocs_call1(IOCS_FS_STAT, (unsigned int)path); }

static inline int iocs_fs_delete(const char *path)
{ return (int)iocs_call1(IOCS_FS_DELETE, (unsigned int)path); }

static inline int iocs_fs_rename(const char *old_path, const char *new_path)
{ return (int)iocs_call2(IOCS_FS_RENAME, (unsigned int)old_path, (unsigned int)new_path); }

static inline int iocs_fs_truncate(const char *path, int newsize)
{ return (int)iocs_call2(IOCS_FS_TRUNCATE, (unsigned int)path, (unsigned int)newsize); }

static inline int iocs_fs_mkdir(const char *path)
{ return (int)iocs_call1(IOCS_FS_MKDIR, (unsigned int)path); }

static inline int iocs_fs_mount(unsigned int flags)
{ return (int)iocs_call1(IOCS_FS_MOUNT, flags); }

/* buf は nslots * IOCS_FS_SLOT_BYTES バイト。NULL / 0 で無効化。
 * バッファを解放する前に必ず iocs_fs_cache(0, 0) を呼ぶこと。 */
static inline int iocs_fs_cache(void *buf, int nslots)
{ return (int)iocs_call2(IOCS_FS_CACHE, (unsigned int)buf, (unsigned int)nslots); }

/* buf は IOCS_FS_WORK_BYTES バイト (4 バイト境界)。NULL で既定に戻す。
 * バッファを手放す前に必ず iocs_fs_work(0) を呼ぶこと。古い ROM は IOCS_UNKNOWN を返す。 */
static inline int iocs_fs_work(void *buf)
{ return (int)iocs_call1(IOCS_FS_WORK, (unsigned int)buf); }

/* atomic 末尾追記の offset sentinel */
#define IOCS_FS_APPEND   0xFFFFFFFF

/* ===== ヘッダ専用ユーティリティ (firmware スロットを消費しない) ===== */

/* iocs_sleep_ms: ms単位のビジーウェイト。GETTICK のループだけなので firmware に置かない。
 * 割込み禁止区間でも動く (カウンタは割込みと独立)。
 * オーバーフローしても signed 比較で正しい。 */
static inline void iocs_sleep_ms(unsigned int ms)
{
    unsigned int target = iocs_gettick() + ms;
    while ((int)(iocs_gettick() - target) < 0) { /* spin */ }
}

/* ===== VBR 引き継ぎ =====
 *
 * 自分の vector table に切り替える場合、そのテーブルの vector 0x20
 * (TRAPA #32 エントリ) をブート ROM の dispatcher 先に設定しないと
 * iocs_call が暴走する。
 *
 * 使い方 (VBR を切り替える前に呼ぶ):
 *   iocs_install_vbr(vbr_table);
 *   vbr_table[0x40] = my_vblank_isr;
 *   set_vbr((unsigned int)vbr_table);
 *
 * dispatcher の番地は ROM 0x0000_0080 (vector 0x20 の中身) にある。
 * **ブート ROM のビルドが変わっても同じ番地で引ける ABI 保証点。** */
static inline void iocs_install_vbr(volatile unsigned int *vbr_table)
{
    vbr_table[0x20] = *(volatile unsigned int *)0x00000080u;
}

#endif /* __sh__ */

#endif /* IOCS_H */
