/* sdio.h -- テキスト表示 + SPI + SD カードの共通部分
 *
 * sdboot.c と、それ以降のものが使う。**二重に持つとずれる。**
 * sdtest.c だけはこれより前に書いたので独自に持っている。
 * **疎通確認の記録として凍結してある。**直すならこちらへ寄せること。
 * ヘッダに static で置いてあるのは、build.sh が .c を 1 つしか
 * コンパイルしないため (crt0.S + <name>.c)。
 */
#ifndef SDIO_H
#define SDIO_H

/* ---- テキストプレーン ------------------------------------------- */
#ifdef SDIO_DEBUG
static volatile unsigned int *const TP0   = (unsigned int *)0x0A000000;
#endif
static volatile unsigned int *const TCTRL = (unsigned int *)0x0B000000;
static volatile unsigned int *const TPAL  = (unsigned int *)0x0B000100;

/* TCTRL: [0]overlay [1]ascii_en [3:2]ascii_plane。[6:4] は予約 (書いても無視)
 *   **2026-11-02 に漢字 ROM と漢字モード ([4]kanji_en [6:5]kanji_plane) を外した**
 *   (hobicom-artix docs/kanji-removal.md)。ASCII に選ばれていない面はビットマップ。
 * 起動既定: ASCII を面0、**overlay=1**。overlay=1 だと合成は優先度 (面0 の画素→pal[1]、
 *   無ければ面1→pal[2]…) で、ほかの面にビットマップを描いても文字が黒に落ちない。
 *   overlay=0 だと 4 面のビットが 4bit パレット索引になる。
 *   (前は漢字を面1 にして 0x33 だった) */
#define TCTRL_OVERLAY         0x01u
#define TCTRL_ASCII_P0        0x02u
#define TCTRL_DEFAULT         (TCTRL_OVERLAY | TCTRL_ASCII_P0)  /* = 0x03 */

/* ---- SPI 0x0200_0020 (I/O ブロック +0x20、zero と同一) ----------- */
static volatile unsigned int *const SPI_DATA   = (unsigned int *)0x02000020;
static volatile unsigned int *const SPI_CS     = (unsigned int *)0x02000024;
/* +0x4 は書き = CS 制御、読み = RX FIFO から 4 バイトまとめて pop
 * (rx<4 なら 4 溜まるまで WB wait、~600clk でタイムアウト→0xFF パディング +
 *  STATUS[13] q_short)。先に受けたバイトが [31:24]。 */
static volatile unsigned int *const SPI_QUAD   = (unsigned int *)0x02000024;
static volatile unsigned int *const SPI_STATUS = (unsigned int *)0x02000028;
static volatile unsigned int *const SPI_CTRL   = (unsigned int *)0x0200002C;

/* GPIO。**画面と独立した観測経路。** 旧 PIO (0xABCD_0000) から移設。
 * led[i] = GPIO[26+i]。DIR=1 で乗っ取り、DIR=0 は診断表示。 */
#define GPIO_DIR (*(volatile unsigned int *)0x02000010u)
#define GPIO_OUT (*(volatile unsigned int *)0x02000014u)
#define GPIO_IN  (*(volatile unsigned int *)0x02000018u)
#define PIO_LED(v)  do { GPIO_DIR = 0xFC000000u; \
                         GPIO_OUT = (((unsigned)(v)) & 0x3Fu) << 26; } while (0)

/* SCK = clk_cpu / (2 * (CLKDIV + 1))
 * **CLKDIV のリセット値は 0 = clk_cpu/2。必ず設定する。**
 *
 * **clk_cpu はボードで違う** (2026-10-24): artix 46.15MHz、kintex 50MHz。
 * ROM は 1 つなので、速いほうでも規定に収まる値にする。
 *   CLKDIV_SLOW  65: 46.15MHz → 350kHz / 50MHz → 379kHz (SD の規定は 400kHz 以下)
 *   CLKDIV_FLOOR  6: 46.15MHz → 3.30MHz / 50MHz → 3.57MHz
 * 以前は 57 / 5 (46.15MHz で 398kHz / 3.85MHz) で、kintex の 50MHz では
 * 431kHz / 4.17MHz になって MOUNT NG だった。 */
#define CLKDIV_SLOW  65   /* 初期化 */
#define CLKDIV_FLOOR  6   /* 探索が全滅したときの最終手段 */

/* 転送用クロックの候補。**速い順。** 46.15MHz で 0=23M 1=11.5M 2=7.7M 5=3.85M
 * (50MHz なら 25M / 12.5M / 8.3M / 4.2M)。
 * sd_init() が上から試し、CMD9+CRC16 が通る一番速い分周で確定する。
 * ジャンパ配線だと 23M は際どい (spi_core が MISO を往復補償なしでサンプル)、
 * 11.5M はたぶん通る。docs/sd-boot.md。 */
static const unsigned char sd_div_ladder[4] = { 0, 1, 2, 5 };

/* 探索で確定した転送分周と CCS。**diskio.c の TU だけが実体を持つ**
 * (SDIO_OWNER)。iocs.c 等は extern で参照する。 */
#ifdef SDIO_OWNER
unsigned char sd_speed_div = CLKDIV_FLOOR;
int           sd_ccs;
#else
extern unsigned char sd_speed_div;
extern int           sd_ccs;
#endif

/* ---- SD の診断の記録 (2026-10-30)。起動 ROM の MOUNT NG の画面 (sdboot.c の halt_mount) が出す ----
 * **CPU0 の IRAM の下の方 (0x0100_0800〜)。** IRAM は CPU ごとに別の実体で、ほかの CPU からも
 * DMA からも見えない。IOCS の変数 (DDR3 の上) が上書きされても、こちらは残る。
 * スタックは IRAM の上端 (0x0100_1000) から下へ 600 バイトほどなので重ならない。
 *   +0x00       応答待ちで読んだバイトの記録数 (0〜16)
 *   +0x01-0x10  sd_init の最初から、応答待ち (sd_r1) で読んだバイトを 16 個まで
 *   +0x11       CLKDIV_SLOW を書いた直後の SPI_CTRL の [15:8] (読み戻し。65 = 0x41 のはず)
 *   +0x12       コマンドの記録数 (0〜12)
 *   +0x13-0x2A  コマンドごとの {番号, R1} を 12 個まで
 * docs: hobicom-artix/docs/multi-cpu-plan.md (NCPU=4 で SD から起動できない件) */
#define SD_DIAG      ((volatile unsigned char *)0x01000800u)
#define SD_DIAG_LEN  0x2B

/* テキスト面0 への進捗表示。**既定では無効。** `-DSDIO_DEBUG` で有効化する。
 *
 * sdio.h はブート ROM (sdboot + iocs.c + FatFs) に焼かれ、DDR3 側プログラムが
 * iocs_fs_read / iocs_fs_stat を呼ぶたびに beat() が走る。既定で有効だと
 * SD アクセスのたびに面0 の row 11/12 col 8.. が 8 桁 hex で汚れる。
 * beat() の LED 点滅 (PIO_LED) は画面に出ないので常に残す。 */
#ifdef SDIO_DEBUG
static void putc_at(int row, int col, char c)
{
    TP0[row * 40 + col] = (unsigned char)c;
}

static void puts_at(int row, int col, const char *s)
{
    while (*s) putc_at(row, col++, *s++);
}

static void puth(int row, int col, unsigned int v, int digits)
{
    int i;
    for (i = digits - 1; i >= 0; i--) {
        unsigned int n = (v >> (i * 4)) & 0xF;
        putc_at(row, col++, (char)(n < 10 ? '0' + n : 'A' + n - 10));
    }
}

static int beat_row = 12;
static int stat_row = 11;
#endif

/* 進捗。**止まっているのか遅いだけなのかを区別するためだけにある。**
 * 16 バイトごとに LED を動かす (SDIO_DEBUG なら画面も)。 */
static unsigned int beat_cnt;

static void beat(void)
{
    if ((++beat_cnt & 0x0F) == 0) {
#ifdef SDIO_DEBUG
        puth(beat_row, 8, beat_cnt >> 4, 8);
#endif
        PIO_LED((beat_cnt & 0x100) ? 0x20u : 0u);   /* bit5 → led[5] */
    }
}

static void step(int n)
{
#ifdef SDIO_DEBUG
    puth(stat_row, 8, (unsigned int)n, 2);
#else
    (void)n;
#endif
}

/* ---- SPI ---------------------------------------------------------- */
static unsigned char spi_xfer(unsigned char b)
{
    int guard = 0;
    beat();
    *SPI_DATA = ((unsigned int)b) << 24;
    while ((*SPI_STATUS & 1) && ++guard < 100000)
        ;
    return (unsigned char)(*SPI_DATA >> 24);
}

static void cs(int on) { *SPI_CS = on ? 1u : 0u; }

/* R1 が返るまで 0xFF を送る。返らなければ 0xFF */
static unsigned char sd_r1(void)
{
    int i;
    for (i = 0; i < 16; i++) {
        unsigned char r = spi_xfer(0xFF);
        if (SD_DIAG[0] < 16) { SD_DIAG[1 + SD_DIAG[0]] = r; SD_DIAG[0]++; }
        if (!(r & 0x80)) return r;
    }
    return 0xFF;
}

static unsigned char sd_cmd(unsigned char idx, unsigned int arg, unsigned char crc)
{
    spi_xfer(0xFF);
    spi_xfer((unsigned char)(0x40 | idx));
    spi_xfer((unsigned char)(arg >> 24));
    spi_xfer((unsigned char)(arg >> 16));
    spi_xfer((unsigned char)(arg >> 8));
    spi_xfer((unsigned char)arg);
    spi_xfer(crc);
    if (idx == 12) spi_xfer(0xFF);
    {
        unsigned char r = sd_r1();
        unsigned char n = SD_DIAG[0x12];
        if (n < 12) { SD_DIAG[0x13 + 2 * n] = idx; SD_DIAG[0x14 + 2 * n] = r; SD_DIAG[0x12] = n + 1; }
        return r;
    }
}

static unsigned int sd_r32(void)
{
    unsigned int v = 0;
    int i;
    for (i = 0; i < 4; i++) v = (v << 8) | spi_xfer(0xFF);
    return v;
}

/* CCS (sd_ccs) と sd_speed_div の実体は上の SDIO_OWNER ブロック。
 * 1 ならブロック番地、0 ならバイト番地。 */

/* CRC16-CCITT (poly 0x1021、init 0)。SD のデータブロックの CRC。 */
static unsigned int sd_crc16(const unsigned char *p, int n)
{
    unsigned int crc = 0;
    int i, b;
    for (i = 0; i < n; i++) {
        crc ^= (unsigned int)p[i] << 8;
        for (b = 0; b < 8; b++)
            crc = (crc & 0x8000u) ? ((crc << 1) ^ 0x1021u) : (crc << 1);
    }
    return crc & 0xFFFFu;
}

/* CMD9 (SEND_CSD) で CSD 16 バイト + CRC16 を読み、CRC が合うか見る。
 * いまの SPI クロックでデータも CRC も化けずに往復できたか = リンク健全性。
 * 0 = OK、負 = NG。SPI モードは CRC OFF 既定だが**データブロックには
 * 常に CRC16 が付く**ので照合できる。 */
static unsigned int sd_read_block_fifo(unsigned char *buf);

/* この転送分周で読めるかを確かめる。0 = 通った。
 *   1. CMD9 (CSD 16 バイト) を 1 バイトずつ読んで CRC16 を照合
 *   2. **セクタ 0 を本番と同じ FIFO の連続読み (sd_read_block_fifo) で読み、
 *      データの CRC16 を照合** (2026-10-24 追加)
 * 1 だけだと、1 バイトずつなら通るが 512 バイト連続では化ける速さを選んで
 * しまい、FatFs がブートセクタを読み損ねて MOUNT NG になった (kintex、
 * clk_cpu 50MHz で SCK 25MHz、ジャンプワイヤ配線)。 */
static int sd_probe(void)
{
    static unsigned char blk[512];     /* .bss (ROM の RAM)。スタックは 4KB しか無い */
    unsigned char csd[16];
    unsigned int rx_crc;
    int i;

    if (sd_cmd(9, 0, 0xFF) != 0x00) return -1;
    for (i = 0; i < 20000; i++) {
        unsigned char t = spi_xfer(0xFF);
        if (t == 0xFE) break;
        if (t != 0xFF) return -2;
    }
    if (i >= 20000) return -3;
    for (i = 0; i < 16; i++) csd[i] = spi_xfer(0xFF);
    rx_crc = ((unsigned int)spi_xfer(0xFF) << 8);
    rx_crc |= spi_xfer(0xFF);
    spi_xfer(0xFF);                    /* 後ろに 8 クロック */
    if (rx_crc != sd_crc16(csd, 16)) return -4;

    /* セクタ 0 (CCS に関わらず番地 0) */
    if (sd_cmd(17, 0, 0xFF) != 0x00) return -5;
    for (i = 0; i < 20000; i++) {
        unsigned char t = spi_xfer(0xFF);
        if (t == 0xFE) break;
        if (t != 0xFF) return -6;
    }
    if (i >= 20000) return -7;
    rx_crc = sd_read_block_fifo(blk);
    return (rx_crc == sd_crc16(blk, 512)) ? 0 : -8;
}

/* SD の初期化。0 = 成功、負なら失敗した段 */
static int sd_init(void)
{
    unsigned char r1;
    unsigned int  ocr = 0;
    int i, tries;

    for (i = 0; i < SD_DIAG_LEN; i++) SD_DIAG[i] = 0;
    *SPI_CTRL = ((unsigned int)CLKDIV_SLOW << 8) | 0u;
    SD_DIAG[0x11] = (unsigned char)(*SPI_CTRL >> 8);
    cs(0);
    for (i = 0; i < 10; i++) spi_xfer(0xFF);   /* 80 クロック以上 */
    cs(1);

    for (tries = 0; tries < 16; tries++) {
        r1 = sd_cmd(0, 0, 0x95);
        if (r1 == 0x01) break;
    }
    if (r1 != 0x01) return -1;

    r1 = sd_cmd(8, 0x000001AA, 0x87);
    if (r1 <= 1) (void)sd_r32();

    for (tries = 0; tries < 20000; tries++) {
        sd_cmd(55, 0, 0x65);
        r1 = sd_cmd(41, 0x40000000, 0x77);
        if (r1 == 0x00) break;
    }
    if (r1 != 0x00) return -2;

    if (sd_cmd(58, 0, 0xFD) == 0x00) ocr = sd_r32();
    sd_ccs = (int)((ocr >> 30) & 1);
    if (!sd_ccs) sd_cmd(16, 512, 0xFF);

    /* 転送クロックを速い順に試し、CMD9+CRC16 が通る一番速い分周で確定 */
    {
        int li;
        for (li = 0; li < 4; li++) {
            *SPI_CTRL = ((unsigned int)sd_div_ladder[li] << 8) | 0u;
            if (sd_probe() == 0) { sd_speed_div = sd_div_ladder[li]; return 0; }
            /* **失敗したら、カードの送りかけを吐き出させてから次の速さへ (2026-10-30)。**
             * sd_probe はトークン待ちで予想外のバイトを見るとすぐ返るので、カードは CSD
             * (16 + CRC 2) やセクタ (512 + 2) を送っている途中のことがある。そのまま次の
             * CMD9 を出すと、R1 に送りかけのデータが混ざり、遅い速さでも全部失敗した
             * (kintex NCPU=4 の実機: CMD9 の R1 が 60 / 77 / 77。hobicom-artix の
             * docs/multi-cpu-plan.md)。514 バイトより多く 0xFF を送れば必ず抜ける */
            for (i = 0; i < 600; i++) spi_xfer(0xFF);
        }
        *SPI_CTRL     = ((unsigned int)CLKDIV_FLOOR << 8) | 0u;
        sd_speed_div  = CLKDIV_FLOOR;
    }
    return 0;
}

/* データブロック (512B) + CRC 2B を spi_wb のリピートカウントで一気に読む。
 * *SPI_DATA に「0xFF を 514 回」を書き、RX FIFO を drain するだけ。
 * CPU が次を書く待ちが消え、CPU オーバヘッドが SCK 時間に隠れる。 */
/* 戻り値: ブロックに付いてきた CRC16 (sd_probe が照合する。sd_read は捨てる) */
static unsigned int sd_read_block_fifo(unsigned char *buf)
{
    int i;
    /* 512 + CRC2 + 端数 2 = 516 (4 の倍数)。SPI_QUAD が 4 バイト溜まるまで
     * WB wait するので STATUS ポールは不要。 */
    *SPI_DATA = ((unsigned int)0xFFu << 24) | 516u;
    for (i = 0; i < 512; i += 4) {
        unsigned int q = *SPI_QUAD;
        buf[i]     = (unsigned char)(q >> 24);
        buf[i + 1] = (unsigned char)(q >> 16);
        buf[i + 2] = (unsigned char)(q >> 8);
        buf[i + 3] = (unsigned char)q;
    }
    return *SPI_QUAD >> 16;                      /* 残り 4 = CRC2 + 端数2 */
}

/* 1 セクタ (512 バイト) 読む。0 = 成功 */
static int sd_read(unsigned int lba, unsigned char *buf)
{
    unsigned char tok;
    int i;
    /* **CCS=0 はバイト番地。** doremi の 6809 版と同じ前提 */
    unsigned int arg = sd_ccs ? lba : (lba << 9);

    if (sd_cmd(17, arg, 0xFF) != 0x00) return -1;
    tok = 0xFF;
    for (i = 0; i < 20000; i++) {
        tok = spi_xfer(0xFF);
        if (tok != 0xFF) break;
    }
    if (tok != 0xFE) return -2;
    sd_read_block_fifo(buf);                  /* 512 + CRC2 をリピートカウントで */
    return 0;
}

/* count セクタを CMD18 (READ_MULTIPLE_BLOCK) で連続読み。0 = 成功。
 * CMD17 の往復 (7cmd + R1 + Nac 待ち) を count 回 → 1 回に。
 * 実機では薄いが QEMU で効く。 */
static int sd_read_multi(unsigned int lba, unsigned char *buf, unsigned int count)
{
    unsigned char tok;
    unsigned int  s, i;
    unsigned int  arg = sd_ccs ? lba : (lba << 9);

    if (sd_cmd(18, arg, 0xFF) != 0x00) return -1;
    for (s = 0; s < count; s++) {
        tok = 0xFF;
        for (i = 0; i < 20000; i++) { tok = spi_xfer(0xFF); if (tok != 0xFF) break; }
        if (tok != 0xFE) { sd_cmd(12, 0, 0xFF); return -2; }
        sd_read_block_fifo(buf + s * 512u);
    }
    sd_cmd(12, 0, 0xFF);                         /* STOP_TRANSMISSION (stuff byte は sd_cmd が処理) */
    for (i = 0; i < 200000; i++) if (spi_xfer(0xFF) != 0x00) break;  /* busy 抜け */
    return 0;
}

/* busy 抜け待ち。0x00 = カードが書き込み中、それ以外 = 解放。0 = 成功、-3 = タイムアウト */
static int sd_wait_busy(void)
{
    int i;
    for (i = 0; i < 200000; i++) {
        if (spi_xfer(0xFF) != 0x00) return 0;
    }
    return -3;
}

/* データブロックを 1 つ送る (token 0xFE = CMD24、0xFC = CMD25 の 1 ブロック)。0 = 成功
 *   -2  データ応答トークンが 0x05 (ACCEPTED) でなかった
 *   -3  busy 抜け待ちタイムアウト (カードがずっと 0x00)
 * SPI モードは CMD25 でもブロックごとに応答トークンと busy が来る。 */
static int sd_send_block(const unsigned char *buf, unsigned char token)
{
    unsigned char r;
    int i;

    spi_xfer(0xFF);                  /* pre-token gap */
    spi_xfer(token);

    /* 512 データ + ダミー CRC 2B を TX FIFO へ流し込む。RX は捨てるが、
     * 溜めるとエンジンがバックプレッシャで止まるので毎回 1 個引く。 */
    for (i = 0; i < 514; i++) {
        unsigned int b = (i < 512) ? ((unsigned int)buf[i] << 24) : 0xFF000000u;
        while (!(*SPI_STATUS & (1u << 1))) { }        /* tx_space */
        *SPI_DATA = b;
        if (*SPI_STATUS & (1u << 2)) (void)*SPI_DATA; /* RX を溜めない */
    }
    while (*SPI_STATUS & 1u) { }                       /* 全部シフトし終わるまで */
    *SPI_CTRL = (1u << 16) | ((unsigned int)sd_speed_div << 8);  /* 残り RX を flush (CLKDIV 維持、MODE 0) */

    r = spi_xfer(0xFF);              /* データ応答トークン */
    if ((r & 0x1F) != 0x05) return -2;
    return sd_wait_busy();
}

/* count セクタ (512 バイトずつ) 書く。0 = 成功、負なら失敗した段
 *   -1  CMD24 / CMD25 が R1=0 を返さなかった
 *   -2 / -3  sd_send_block と同じ (CMD25 なら Stop Tran を送ってから返す)
 * count == 1 は CMD24、2 以上は CMD25 (WRITE_MULTIPLE_BLOCK)。コマンドの往復が 1 回になり、
 * カードもまとめて書ける。CS は sd_init が assert したまま (sd_read と同じ前提)。
 * 参考: hobicom-os の sd.h の sd_write_block。 */
static int sd_write_multi(unsigned int lba, const unsigned char *buf, unsigned int count)
{
    unsigned int arg = sd_ccs ? lba : (lba << 9);
    int multi = count > 1u, r = 0;

    if (sd_cmd(multi ? 25 : 24, arg, 0xFF) != 0x00) return -1;
    while (count--) {
        r = sd_send_block(buf, multi ? 0xFC : 0xFE);
        if (r) break;
        buf += 512;
    }
    if (multi) {
        spi_xfer(0xFD);              /* Stop Tran token */
        spi_xfer(0xFF);              /* busy が出るまで 1 バイト */
        if (sd_wait_busy() && !r) r = -3;
    }
    spi_xfer(0xFF);                  /* 後ろに 8 クロック */
    return r;
}

/* リトルエンディアンの取り出し。**SH-2 はビッグエンディアン。**
 * そのまま 16/32bit で読むと逆になる。 */
static unsigned int le16(const unsigned char *p)
{
    return (unsigned int)p[0] | ((unsigned int)p[1] << 8);
}

static unsigned int le32(const unsigned char *p)
{
    return (unsigned int)p[0]        | ((unsigned int)p[1] << 8)
         | ((unsigned int)p[2] << 16) | ((unsigned int)p[3] << 24);
}

#endif
