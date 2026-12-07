/* vgm.c -- vgm.h 参照。betty の src/vgm.c から、ファイル読み・展開・HAL を外したもの。
 *
 * betty 版 (hobicom-os の vgmplay.c の移植) からの変更点:
 *   - vgm_start(path) → vgm_start_mem(buf, len)。読み込みと展開は vgm_file.c の vgm_load() へ
 *   - VGM 本体は呼び出し側のバッファをそのまま読む (betty は固定番地 0x2C000000 へコピーしていた)
 *   - HW_W32 / HW_R32 (betty の HAL) → hwmap.h の AUD_OPLL / AUD_PSG / TMR_MS を直叩き
 * コマンドの解釈・冪等ダブリング (psg の (b<<8)|b)・時間の進め方・シャドウは betty 版のまま。
 *
 * 足したもの: DAC ストリーム制御 (VGM 1.60、0x90-0x95) で YM2612 の DAC を鳴らす物を、PCM プレイヤで鳴らす
 * (ほびこんトラッカーの書き出す VGM)。8bit unsigned、8000 / 16000 Hz、1 バイトずつ進む物だけ。
 * データブロック (0x67 型 0x00) は写さずにその場で鳴らす。PSTA / PEND は 32bit 語の番号なので、データの頭が
 * 4 バイト境界になければ語の番号を切り上げる (頭の 0-3 サンプルを飛ばす。バイトの並びはそのまま)。
 */
#include "vgm.h"
#include "hwmap.h"
#include <stdint.h>

/* 1ms フリーランカウンタ TMR_MS (hwmap.h) を直読みする (iocs_gettick = TRAPA を使わない。
   vgm_pump はタイマ割込みハンドラから呼ばれるため、ネスト TRAPA を避ける)。 */


/* 表示用シャドウ（vgm.h）。PSG の電源投入時減衰は不定なので無音で始める。 */
static VgmShadow g_sh = { .psg_att = { 15, 15, 15, 15 } };
static uint8_t g_psg_latch;            /* 最後のラッチ: [2:1]ch [0]=1 音量 */

static void opll_write(uint8_t a, uint8_t d)
{
    if (a < 0x40) {
        uint8_t old = g_sh.opll[a];
        if (a >= 0x20 && a <= 0x28 && (d & 0x10u) && !(old & 0x10u)) g_sh.opll_kon[a - 0x20]++;
        if (a == 0x0E) {
            uint8_t rise = (uint8_t)(d & ~old);
            for (int i = 0; i < 5; i++)                  /* bit4 BD, 3 SD, 2 TOM, 1 CYM, 0 HH */
                if (rise & (0x10u >> i)) g_sh.rhy_kon[i]++;
        }
        g_sh.opll[a] = d;
    }
    AUD_OPLL = ((uint32_t)a << 8) | d;
}

static void psg_shadow(uint8_t b)
{
    if (b & 0x80u) g_psg_latch = (uint8_t)((b >> 4) & 7u);
    unsigned ch = g_psg_latch >> 1;
    if (g_psg_latch & 1u)  g_sh.psg_att[ch] = b & 0x0Fu;
    else if (ch == 3)      g_sh.psg_noise = b & 0x07u;
    else if (b & 0x80u)    g_sh.psg_tone[ch] = (uint16_t)((g_sh.psg_tone[ch] & 0x3F0u) | (b & 0x0Fu));
    else                   g_sh.psg_tone[ch] = (uint16_t)((g_sh.psg_tone[ch] & 0x00Fu) | ((b & 0x3Fu) << 4));
}

static void psg_byte(uint8_t b)
{
    psg_shadow(b);
    AUD_PSG = ((uint32_t)b << 8) | b;
}

static const uint8_t *g_buf;           /* 呼び出し側のバッファ (コピーしない) */
static uint32_t g_len;                 /* 実バイト数 */
static uint32_t g_pos;                 /* 次に読むオフセット */

/* --- DAC ストリーム (0x90-0x95) → PCM プレイヤ --- */
static uint32_t g_pcm_addr;            /* データブロック (型 0x00) の中身の番地。0 = まだ無い */
static uint32_t g_pcm_len;             /* そのバイト数 */
static uint8_t  g_st_id = 0xFF;        /* 0x90 で YM2612 の DAC に結ばれたストリーム。0xFF = 無い */
static uint8_t  g_st_fmt_ok;           /* 0x91: 型 0x00、1 バイトずつ */
static uint32_t g_st_rate;             /* 0x92 のレート (Hz) */

static uint8_t  g_pcm_on;              /* VGM が PCM プレイヤを鳴らした (鳴らしていない VGM はゲームの PCM に触らない) */

static void pcm_off(void)
{
    if (g_pcm_on) { AUD_PCTL = 0; g_pcm_on = 0; }
}

static void stream_reset(void)
{
    pcm_off();
    g_pcm_addr = 0;
    g_pcm_len = 0;
    g_st_id = 0xFF;
    g_st_fmt_ok = 0;
    g_st_rate = 0;
}

/* データの pos バイト目から len バイト (len = 0 ならデータの終わりまで) を鳴らす。loop は PCM のループ。 */
static void stream_play(uint32_t pos, uint32_t len, int loop)
{
    pcm_off();
    if (!g_pcm_addr || !g_st_fmt_ok || pos >= g_pcm_len) return;
    if (g_st_rate != 8000u && g_st_rate != 16000u) return;
    if (len == 0 || len > g_pcm_len - pos) len = g_pcm_len - pos;
    uint32_t a = g_pcm_addr + pos - 0x20000000u;
    uint32_t sta = (a + 3u) >> 2;               /* 切り上げ: 頭の 0-3 サンプルを飛ばす */
    uint32_t end = (a + len) >> 2;              /* 切り捨て: 末尾の 0-3 サンプルを落とす */
    if (end <= sta) return;
    AUD_PSTA = sta;
    AUD_PEND = end;
    AUD_PCTL = 1u | (loop ? 2u : 0u) | (g_st_rate == 16000u ? 4u : 0u);
    g_pcm_on = 1;
}

static uint32_t rd32(uint32_t off)
{
    return (uint32_t)g_buf[off] | ((uint32_t)g_buf[off + 1] << 8)
         | ((uint32_t)g_buf[off + 2] << 16) | ((uint32_t)g_buf[off + 3] << 24);
}

/* 後ろに n バイトあれば g_pos を n 進めてその頭を返す。足りなければ -1 */
static int32_t take(uint32_t n)
{
    if (g_len - g_pos < n) return -1;
    uint32_t p = g_pos;
    g_pos += n;
    return (int32_t)p;
}

static void opll_silence(void)
{
    for (uint8_t a = 0x20; a <= 0x28; a++) opll_write(a, 0x00);
    opll_write(0x0E, 0x00);
}
static void psg_silence(void)
{
    for (uint8_t ch = 0; ch < 4; ch++)
        psg_byte((uint8_t)(0x90u | (ch << 5) | 0x0Fu));
}

static uint32_t g_data_start, g_loop_start;
static uint32_t g_due;                 /* 絶対 ms 目標 */
static uint32_t g_samp_rem;            /* 端数（sample*1000、< 44100） */
static uint32_t g_total_samples, g_loop_samples, g_played, g_loops;
static int g_active;
static volatile int g_lock;            /* 状態変更中は割込み側の pump を止める */

static int fget(void)
{
    if (g_pos >= g_len) return -1;
    return g_buf[g_pos++];
}

#define hu32 rd32

void vgm_stop(void)
{
    g_lock = 1;
    if (g_active) {
        opll_silence();
        psg_silence();
        pcm_off();
        g_active = 0;
    }
    g_lock = 0;
}

int vgm_start_mem(const uint8_t *buf, uint32_t len)
{
    g_lock = 1;
    g_active = 0;               /* 準備中に割込み pump が走らないように */
    opll_silence();
    psg_silence();
    stream_reset();

    if (buf == 0 || len < 0x40) { g_lock = 0; return 0; }
    g_buf = buf;
    g_len = len;

    if (!(g_buf[0] == 'V' && g_buf[1] == 'g' && g_buf[2] == 'm' && g_buf[3] == ' ')) {
        g_lock = 0;
        return 0;
    }

    uint32_t version = hu32(0x08);
    uint32_t ym2413  = hu32(0x10);
    uint32_t sn76489 = hu32(0x0C) & 0x3FFFFFFFu;
    if (ym2413 == 0 && sn76489 == 0) { g_lock = 0; return 0; }

    uint32_t data_rel = hu32(0x34);
    g_data_start = (version >= 0x150 && data_rel != 0) ? (0x34u + data_rel) : 0x40u;
    uint32_t loop_rel = hu32(0x1C);
    g_loop_start = (loop_rel != 0) ? (0x1Cu + loop_rel) : g_data_start;

    g_total_samples = hu32(0x18);
    g_loop_samples  = (loop_rel != 0) ? hu32(0x20) : 0;
    g_played = 0;
    g_loops = 0;

    /* PCM プレイヤは DDR3 を直接読む。ライトバックで置いた VGM も見えるように書き出しておく */
    CPUINFO_CACHE_FLUSH = 0;

    g_pos = g_data_start;
    g_due = TMR_MS;
    g_samp_rem = 0;
    g_active = 1;
    g_lock = 0;
    return 1;
}

void vgm_resync(void)
{
    if (!g_active) return;
    g_due = TMR_MS;
    g_samp_rem = 0;
}

/* samples ぶん期限を先送り。 */
static void add_wait(uint32_t samples)
{
    g_played += samples;
    g_samp_rem += samples * 1000u;
    uint32_t ms = g_samp_rem / 44100u;
    g_samp_rem -= ms * 44100u;
    g_due += ms;
}

void vgm_pump(void)
{
    if (!g_active || g_lock) return;

    /* 期限に達していなければ何もしない（1ms タイマ割込みから頻繁に呼ばれる） */
    if ((int32_t)(TMR_MS - g_due) < 0) return;

    /* 期限を超えているあいだコマンドを処理する。1回の pump で回しすぎないよう上限。 */
    for (int guard = 0; guard < 4096; guard++) {
        if ((int32_t)(TMR_MS - g_due) < 0) return;

        int c = fget();
        if (c < 0) c = 0x66;

        switch (c) {
        case 0x51: {
            int a = fget(), d = fget();
            if (a < 0 || d < 0) { c = 0x66; goto end; }
            opll_write((uint8_t)a, (uint8_t)d);
            break;
        }
        case 0x50: {
            int b = fget();
            if (b < 0) { c = 0x66; goto end; }
            psg_byte((uint8_t)b);
            break;
        }
        case 0x61: {
            int lo = fget(), hi = fget();
            if (lo < 0 || hi < 0) { c = 0x66; goto end; }
            add_wait((uint32_t)lo | ((uint32_t)hi << 8));
            return;
        }
        case 0x62: add_wait(735); return;
        case 0x63: add_wait(882); return;
        case 0x66:
        end:
            opll_silence();
            psg_silence();
            pcm_off();                  /* ループ点の後ろの 0x93 で鳴らし直す */
            g_pos = g_loop_start;
            g_played = (g_loop_samples && g_total_samples >= g_loop_samples)
                     ? g_total_samples - g_loop_samples : 0;
            g_loops++;
            g_due = TMR_MS;
            g_samp_rem = 0;
            return;
        case 0x4F: (void)fget(); break;              /* GG stereo（mono機なので捨てる） */
        case 0x67: {                                  /* data block: 0x66 tt size(LE) + data */
            int32_t h = take(6);
            if (h < 0) { c = 0x66; goto end; }
            uint8_t tt = g_buf[h + 1];
            uint32_t sz = rd32((uint32_t)h + 2u) & 0x7FFFFFFFu;   /* bit31 = 2 個目のチップ */
            if (sz > g_len - g_pos) { c = 0x66; goto end; }
            /* 型 0x00 (YM2612 の PCM) の最初の 1 つだけ覚える (2 つ目からはつながった扱いになるが未対応) */
            if (tt == 0x00 && !g_pcm_addr) {
                g_pcm_addr = (uint32_t)(unsigned long)(g_buf + g_pos);
                g_pcm_len = sz;
                if (g_pcm_addr < 0x20000000u) g_pcm_addr = 0;     /* DDR3 でなければ PCM プレイヤは読めない */
            }
            g_pos += sz;
            break;
        }
        /* --- DAC ストリーム制御 (VGM 1.60)。ストリームは YM2612 の DAC に結ばれた 1 本だけ扱う --- */
        case 0x90: {                                  /* ss tt pp cc: ストリームをチップに結ぶ */
            int32_t h = take(4);
            if (h < 0) { c = 0x66; goto end; }
            if ((g_buf[h + 1] & 0x7Fu) == 0x02 && g_buf[h + 2] == 0x00 && g_buf[h + 3] == 0x2A) {
                if (g_st_id != g_buf[h]) { pcm_off(); g_st_fmt_ok = 0; g_st_rate = 0; }
                g_st_id = g_buf[h];
            } else if (g_st_id == g_buf[h]) {
                pcm_off();
                g_st_id = 0xFF;
            }
            break;
        }
        case 0x91: {                                  /* ss dd ll bb: データの型、1 回の進み */
            int32_t h = take(4);
            if (h < 0) { c = 0x66; goto end; }
            if (g_buf[h] == g_st_id)
                g_st_fmt_ok = g_buf[h + 1] == 0x00 && g_buf[h + 2] == 1 && g_buf[h + 3] == 0;
            break;
        }
        case 0x92: {                                  /* ss ff ff ff ff: レート */
            int32_t h = take(5);
            if (h < 0) { c = 0x66; goto end; }
            if (g_buf[h] == g_st_id) g_st_rate = rd32((uint32_t)h + 1u);
            break;
        }
        case 0x93: {                                  /* ss aaaaaaaa mm llllllll: 鳴らし始め */
            int32_t h = take(10);
            if (h < 0) { c = 0x66; goto end; }
            if (g_buf[h] != g_st_id) break;
            uint32_t pos = rd32((uint32_t)h + 1u);
            uint8_t  mm  = g_buf[h + 5];
            uint32_t ln  = rd32((uint32_t)h + 6u);
            if (pos == 0xFFFFFFFFu || (mm & 0x80u)) { pcm_off(); break; }   /* 位置そのまま・逆再生は未対応 */
            switch (mm & 0x0Fu) {
            case 1:  break;                                     /* コマンドの数 = バイト数 (1 バイトずつ) */
            case 2:  ln *= g_st_rate / 1000u; if (!ln) ln = 1; break;   /* ms (レートは 8000 / 16000) */
            default: ln = 0; break;                             /* 3 = データの終わりまで (0 = 前の長さ、も同じ扱い) */
            }
            stream_play(pos, ln, (mm & 0x10u) != 0);
            break;
        }
        case 0x94: {                                  /* ss: 止める (0xFF = 全部) */
            int32_t h = take(1);
            if (h < 0) { c = 0x66; goto end; }
            if (g_buf[h] == g_st_id || g_buf[h] == 0xFF) pcm_off();
            break;
        }
        case 0x95: {                                  /* ss bbbb ff: 短い形。ブロック 0 だけ */
            int32_t h = take(4);
            if (h < 0) { c = 0x66; goto end; }
            if (g_buf[h] != g_st_id) break;
            if (g_buf[h + 1] == 0 && g_buf[h + 2] == 0) stream_play(0, 0, g_buf[h + 3] & 1u);
            else pcm_off();
            break;
        }
        default:
            if (c >= 0x70 && c <= 0x7F) { add_wait((uint32_t)(c & 0x0F) + 1); return; }
            else if (c >= 0x80 && c <= 0x8F) { /* YM2612 DAC+wait: 0オペランド */ }
            else if (c >= 0x30 && c <= 0x3F) (void)fget();
            else if ((c >= 0x40 && c <= 0x4E) || (c >= 0x52 && c <= 0x5F)
                     || c == 0xA0 || (c >= 0xB0 && c <= 0xBF)) { (void)fget(); (void)fget(); }
            else if (c >= 0xC0 && c <= 0xDF) { (void)fget(); (void)fget(); (void)fget(); }
            else if (c >= 0xE0 && c <= 0xFF) { (void)fget(); (void)fget(); (void)fget(); (void)fget(); }
            break;
        }
    }
}

int vgm_uses_pcm(void) { return g_active && g_pcm_addr != 0; }

const volatile VgmShadow *vgm_shadow(void) { return &g_sh; }

void vgm_status(VgmStatus *out)
{
    out->total_samples  = g_total_samples;
    out->loop_samples   = g_loop_samples;
    out->played_samples = g_played;
    out->loops          = g_loops;
    out->active         = g_active;
}

const uint8_t *vgm_data(uint32_t *len)
{
    if (!g_active) { *len = 0; return 0; }
    *len = g_len;
    return g_buf;
}
