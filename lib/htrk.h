/* htrk.h -- ほびこんトラッカーの曲 (.HBT) の再生ルーチン (OPLL + PSG + PCM)。
 *
 * 使い方・曲の中身・ファイル: docs/htrk.md。SPDX-License-Identifier: 0BSD
 *
 * 使い方:
 *   htrk_init();                    起動時に 1 回 (音源を無音に)
 *   htrk_play(&song, 0, 0);         順番 0 の 0 行目から
 *   1ms 割り込みから htrk_tick_ms() を回す (vgm_pump() と同じ回し方)
 *
 * 音源への書き込みは htrk_out_opll() / htrk_out_psg() だけを通す。実機は htrk_hw.c (直叩き)。
 * PC で回すとき (VGM の書き出し、試験) は別の物をリンクする。
 *
 * 曲のデータはコピーしない。再生中に書き換えてよいのはマスの中身だけ (エディタ)。
 */
#ifndef HTRK_H
#define HTRK_H

#include <stdint.h>

#define HTRK_MAXTRK   24
#define HTRK_MAXINS   255

/* マス (セル)。docs/htrk.md「マス」 */
typedef struct {
    uint8_t note;   /* 0 空、1-96 C-0..B-7、HTRK_OFF、HTRK_CUT */
    uint8_t ins;    /* 0 空、1-255 */
    uint8_t vol;    /* 0 空、HTRK_VOL(0-15) */
    uint8_t fx;     /* 0 空、'0'-'9' 'A'-'Z' */
    uint8_t fxp;
} HtrkCell;

#define HTRK_OFF    0xFEu
#define HTRK_CUT    0xFFu
#define HTRK_NOVOL  0x00u                 /* 0 で埋めたマスがそのまま空になるように */
#define HTRK_VOL(v)     ((uint8_t)(0x10u | ((unsigned)(v) & 15u)))
#define HTRK_HASVOL(x)  (((x) & 0x10u) != 0)
#define HTRK_NOTE(oct, semi) ((uint8_t)(1 + (oct) * 12 + (semi)))

/* 楽器の種類 */
#define HTRK_INS_OPLL 1
#define HTRK_INS_PSG  2
#define HTRK_INS_PCM  3

typedef struct {
    uint8_t type;       /* HTRK_INS_* */
    uint8_t vol;        /* 既定の音量 0-15 */
    uint8_t patch;      /* OPLL: 音色 0-15 (0 = 自作)。PCM: サンプルの番号 1-255 */
    uint8_t sustain;    /* OPLL: 0x20 の bit5 */
    uint8_t custom[8];  /* OPLL: 自作音色 (0x00-0x07) */
    uint8_t noise;      /* PSG (NOI): bit4 白、bit1-0 速さ (Nxy と同じ並び) */
    uint8_t pad[3];
} HtrkIns;

/* トラックの種類 */
#define HTRK_K_FM   0
#define HTRK_K_RHY  1   /* hw: 0 BD 1 SD 2 TOM 3 CYM 4 HH */
#define HTRK_K_SQ   2
#define HTRK_K_NOI  3
#define HTRK_K_PCM  4

#define HTRK_F_RHYTHM 0x01u
#define HTRK_F_PCM8K  0x02u    /* PCM を 8kHz で混ぜる (既定は 16kHz) */

/* PCM のサンプル (符号付き 8bit、Protracker と同じ) */
typedef struct {
    char          name[16];
    const int8_t *data;
    uint32_t      len;        /* サンプル数 */
    uint32_t      loop_start;
    uint32_t      loop_len;   /* 0 = ループしない */
    uint32_t      c4rate;     /* C-4 を鳴らしたときの再生レート (Hz)。WAV ならそのファイルのレート */
} HtrkSample;
#define HTRK_MAXSMP 255

typedef struct {
    char     name[32];
    uint8_t  flags;     /* HTRK_F_* */
    uint8_t  npcm;      /* PCM の混ぜるチャンネル数 0-8 */
    uint8_t  speed;     /* 1 行のティック数 */
    uint8_t  bpm;       /* 32-255 */
    uint16_t rows;      /* 1 パターンの行数 1-256 */
    uint16_t norder;
    uint16_t npat;
    uint16_t nins;
    const uint8_t  *order;   /* [norder] パターン番号 */
    HtrkCell       *pat;     /* [npat][rows][ntrk] */
    const HtrkIns  *ins;     /* [nins]、楽器 i は ins[i - 1] */
    uint16_t nsmp;
    const HtrkSample *smp;   /* [nsmp]、サンプル i は smp[i - 1] */
} HtrkSong;

/* 曲のトラックの並び。kind[i] / hw[i] を埋めて数を返す (kind / hw は NULL でよい)。 */
int htrk_layout(const HtrkSong *s, uint8_t *kind, uint8_t *hw);
/* トラックの名前 ("FM1" "BD" "SQ1" など、3 字まで)。 */
const char *htrk_track_name(uint8_t kind, uint8_t hw);

static inline HtrkCell *htrk_cell(const HtrkSong *s, int ntrk, int pat, int row, int trk)
{
    return &s->pat[((uint32_t)pat * s->rows + (uint32_t)row) * (uint32_t)ntrk + (uint32_t)trk];
}

void htrk_init(void);
int  htrk_play(const HtrkSong *s, int order, int row);   /* 1 成功 */
#define HTRK_PLAY_PATTERN 0x01u   /* 今のパターンだけを繰り返す (順番を進めない。Bxx は行の頭へ) */
int  htrk_play_ex(const HtrkSong *s, int order, int row, unsigned flags);
/* 鳴らさずに曲をつなぐ (試し弾きの前に。音源は無音になる)。htrk_stop のあとも曲はつないだまま */
int  htrk_attach(const HtrkSong *s);
/* 試し弾き (エディタ)。トラック trk に音符を 1 つ (ins 0 = 今の楽器、vol HTRK_NOVOL = 楽器の音量)。
 * 再生中なら、次の行の音符で上書きされる */
void htrk_note_on(int trk, uint8_t note, uint8_t ins, uint8_t vol);
void htrk_note_off(int trk);
/* 楽器 insno の自作音色を OPLL (0x00-0x07) に書き直す (楽器の画面で値を変えたとき)。
 * 自作音色は同時に 1 つなので、ほかの自作楽器で鳴っている音も変わる */
void htrk_reload_custom(uint8_t insno);
void htrk_forget_custom(void);   /* 楽器の番号が変わったとき (消す・並べ替える・元に戻す): 自作音色を次に書き直す */
void htrk_stop(void);
void htrk_tick_ms(void);                                  /* 1ms ごとに (割り込みから) */
/* 1 ティック分を進める (htrk_tick_ms が中で呼ぶ。PC で回すときは直接)。戻りはティックの長さ (µs)。 */
uint32_t htrk_tick(void);

typedef struct {
    int      playing;
    uint16_t order, row;
    uint8_t  tick, speed, bpm;
    uint32_t loops;          /* 曲の終わりから頭へ戻った回数 (Bxx で戻ったのも数える) */
    uint8_t  level[HTRK_MAXTRK];   /* 今の音量 0-15 (鳴っていなければ 0)。メーター用 */
    uint8_t  kon[HTRK_MAXTRK];     /* 鳴らした回数 (折り返す)。短い音の取りこぼし防止 */
} HtrkStatus;
void htrk_status(HtrkStatus *out);

/* 書き込みの横取り: 以後の OPLL / PSG への書き込みを opll / psg へ回す (VGM の書き出しなど)。
 * その間 htrk_tick_ms は曲を進めず (呼び出し側が htrk_tick を回す)、PCM は無音。
 * htrk_capture(0, 0) で音源へ戻す。切り替えのたびに曲は止まり、全部の音を消す */
void htrk_capture(void (*opll)(uint8_t reg, uint8_t data), void (*psg)(uint8_t b1, uint8_t b2));

/* PCM: 混ぜた波形を n サンプル作る (16bit 符号付き、htrk_pcm_rate() Hz)。PCM のトラックが鳴っていなければ 0 を埋める。
 * 実機では htrk_hw.c が 1ms ごとに呼んで輪のバッファへ書く。PC の試験からも呼べる */
void     htrk_pcm_mix(int16_t *out, int n);
uint32_t htrk_pcm_rate(void);              /* つないでいる曲の PCM のレート (8000 / 16000) */
/* PCM を混ぜる強さ 0-16 (既定 HTRK_PCM_GAIN_DEFAULT)。1 本の最大 = 127 × 15 × 強さ。FM / PSG との釣り合い用。
 * 曲の中の釣り合いは PCM の楽器の音量で */
#define HTRK_PCM_GAIN_DEFAULT 4
void     htrk_pcm_set_gain(unsigned g);
/* 横取り (htrk_capture) の間だけ: 呼び出し側が htrk_tick で進めている曲の PCM を混ぜる (VGM の書き出し用)。
 * 横取りしていなければ 0 を埋める */
void     htrk_pcm_render(int16_t *out, int n);

/* 効果音: 外から渡したサンプル (符号付き 8bit、rate Hz) を PCM で鳴らす。曲の PC トラックとは別の声
 * (HTRK_SFX_VOICES 本) で、曲が無くても・曲の PC トラックが 0 本でも鳴る。OPLL / PSG には触らない。
 * htrk_play / htrk_stop / htrk_attach では切れない (曲の PCM のレートが変われば輪の張り直しで一瞬途切れる)。
 * 強さは既定で曲の PC トラックと同じ (htrk_pcm_set_gain)、htrk_sfx_set_gain で別にできる。
 * データは鳴っている間そのまま置いておく。
 * 戻りはハンドル (0 以上、失敗 -1)。空きがなければループしない物のうち一番古い物を止めて使う。
 * 止まった声のハンドルは無効になる (stop / busy / volume に渡しても何もしない・0) */
#define HTRK_SFX_VOICES 4
int  htrk_sfx_play(const int8_t *data, uint32_t len, uint32_t rate, uint8_t vol /* 0-15 */, int loop);
void htrk_sfx_stop(int h);                  /* h < 0 で全部 */
int  htrk_sfx_busy(int h);                  /* まだ鳴っているか */
void htrk_sfx_volume(int h, uint8_t vol);   /* 鳴っている間に音量を変える (0-15) */
/* 効果音の声だけの強さ 0-16 (1 本の最大 = 127 × 15 × 強さ)。HTRK_SFX_GAIN_PCM (既定) で曲の PC トラックと同じ。
 * 曲の PCM と重なって 16bit を超えた分は飽和する */
#define HTRK_SFX_GAIN_PCM 0xFFu
void htrk_sfx_set_gain(unsigned g);

/* 音源への書き込み (どこかで定義する。実機は htrk_hw.c) */
void htrk_out_opll(uint8_t reg, uint8_t data);
void htrk_out_psg(uint8_t b1, uint8_t b2);   /* SN76489 へ 2 バイト (1 バイトの命令は同じ物を 2 回) */
/* 1ms ごとに htrk_tick_ms から呼ぶ (PCM の輪のバッファを埋める)。実機は htrk_hw.c、PC は空でよい */
void htrk_out_pcm_ms(void);
/* 曲をつないだとき (htrk_play / htrk_attach) に呼ぶ。レートが変われば PCM プレイヤを張り直す */
void htrk_out_pcm_rate(uint32_t rate);

#endif
