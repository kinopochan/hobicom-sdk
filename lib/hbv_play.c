/* hbv_play.c -- 実機の HBV 再生本体 (hbv.h)。全読み込み (hbv_play) とストリーミング (hbv_play_stream)。
 * 仕様は docs/hbv-format.md (rev7)、レジスタは hobicom-artix の docs/dma.md / audio.md / graphics.md。
 *
 * 本体は betty の src/hbv.c と同じ処理 (2026-10-21 に写した)。betty 版は PC エミュレータでも動かす
 * ためにハードへのアクセスを hw.h のマクロ経由で書いているので、ここでは同じ名前のマクロを
 * 「そのまま読み書きする」定義にして、本体の字面を betty 版と揃えている (二重持ちの差分を見やすく
 * するため。SH-2 では生成コードは直接書いたのと同じ)。直すときは両方を直すこと。
 *
 * デコードループに判断は無い: 制御ワードを読んで DMA のコマンド FIFO へ積むだけ。
 *   SKIP n : prev から n ワード -> mode2 コピー / COPY n : 直後の n ワード -> mode2 コピー
 *   FILL n : 直後の 1 ワード×n -> mode0 塗り / END
 * 方式0(無圧縮)は 320x240 の 2D コピー 1 発。 */
#include "hbv.h"
#include "iocs.h"
#include <stdint.h>

/* betty の hw.h (SH2 側) と同じ: 直叩き */
#define HW_R32(a)    (*(volatile uint32_t *)(uint32_t)(a))
#define HW_W32(a, v) (*(volatile uint32_t *)(uint32_t)(a) = (uint32_t)(v))
#define HW_PTR(a)    ((void *)(uint32_t)(a))
#define HW_ADDR(p)   ((uint32_t)(p))
#define HW_BE16(v)   (v)
#define HW_BE32(v)   (v)
#define HW_LD16(p)   (*(const volatile uint16_t *)(p))

#define DDR3     0x20000000u
#define WADDR(a) (((uint32_t)(a) - DDR3) >> 4)   /* レイヤ BASE = 16 バイト語 */

#define DMA_W(i, v)  HW_W32(0x0B000300u + ((i) << 2), (v))
#define DMA_R(i)     HW_R32(0x0B000300u + ((i) << 2))
#define GLYR_W(i, v) HW_W32(0x0B000200u + ((i) << 2), (v))
#define AUD_W(i, v)  HW_W32(0x03000000u + ((i) << 2), (v))
#define AUD_R(i)     HW_R32(0x03000000u + ((i) << 2))
#define VBL  HW_R32(0x020000E4u)     /* bit0 = 前回読んでから vblank。読むとクリア */
#define TMR_US HW_R32(0x0200000Cu)   /* 1µs フリーラン */

/* 音声レジスタ（uint32 添字、audio.md、base 0x0300_0000）:
 *   [1]=+0x04 PCM_CTRL  W:[0]play [1]loop [2]rate(1=16k) [3]bit16 / R:[4]playing
 *   [2]=+0x08 PCM_START  [26:0] 先頭 32bit 語アドレス（DDR3 相対、含む）
 *   [3]=+0x0C PCM_END    [26:0] 末尾 32bit 語アドレス（含まない）
 *   [11]=+0x2C PCM_POS   [26:0] 再生頭からの経過語数（ループで 0、停止で保持）
 * 16bit サンプルは BE（wrd[31:16]=先, [15:0]=後。pcm_fetch はレーン反転しない）。 */
#define PWADDR(a) (((uint32_t)(a) - DDR3) >> 2)

#define SCR_W 320
#define SCR_H 240

/* DMA レジスタ（uint32 添字 = バイトオフセット/4、dma.md）:
 *   [0]DST [1]SIZE(w|h<<16) [2]STRIDE [3]FILL [5]CTRL [6]STATUS([0]busy [2]いま vblank)
 *   [8]SRC [9]SSTRIDE [10]KEYCOL  ([11] は欠番。キャッシュの無効化は cpuinfo の CACHE_CLEAR_ALL / SELF)
 * CTRL commit = (mode<<1)|1。mode0=塗り mode2=ワードコピー。 */

/* .hbv ヘッダ（草案 §3.1、64 バイト、自然アライメントでパディング無し） */
struct hbv_hdr {
    char     magic[4];        /* 'HBV\0' */
    uint16_t version;
    uint16_t flags;           /* bit0 = ループ */
    uint16_t w, h;
    uint16_t pixfmt;          /* 0 = RGB565 */
    uint16_t max_method;      /* 使用圧縮方式の最大値 */
    uint32_t interval_us;     /* フレーム間隔 */
    uint32_t nframes;
    uint32_t pcm_off, pcm_len, pcm_rate;
    uint8_t  pcm_bits, pcm_ch;
    uint16_t rsv0;
    uint32_t idx_off;         /* 索引表オフセット（ファイル先頭から） */
    uint32_t fs_off;          /* フレーム列オフセット */
    uint32_t uncomp_frame;    /* = 153600 */
    uint32_t comp_total;
    uint8_t  rsv1[8];
};
_Static_assert(sizeof(struct hbv_hdr) == 64, "hbv_hdr は 64 バイトでなければならない");

/* -DHBV_DMA_SAFE: 各 push の前に前の op の完了を待つ。コマンド FIFO 未対応の
 * 古い DMA / QEMU（1 op ずつ・積み過ぎは silent drop）でも動く。遅い。
 * 既定（未定義）は FIFO へ積みっぱなし = 草案の設計。 */
#ifdef HBV_DMA_SAFE
#define DMA_PRE()  do { while (DMA_R(6) & 1u) { } } while (0)
#else
#define DMA_PRE()  do { } while (0)
#endif

/* 1 run = 1 DMA op。DMA は CTRL を書いた時点の設定レジスタを丸ごとスナップショット
 * して積む（dma.md）ので、変わらないレジスタは書き直さない（2026-10-20）:
 * STRIDE / SSTRIDE / KEYCOL は hbv_play の頭で 1 回だけ（h=1 の run では使われず、
 * 無圧縮フレームの 2D コピーには 640 が要る）、SIZE と FILL は直前と同じなら書かない。
 * 直前の値はローカル変数（CPU レジスタ）に持つこと。キャッシュはライトスルーなので
 * グローバル変数に書くと毎回 DDR3 へ出て、I/O 書き込みを減らした分より遅くなった
 * （実機、実写 ~7300 op/フレーム: 毎回全部書く 15.2ms、グローバル変数版 19.7ms、
 * ローカル変数版 12.8ms。デコードは CPU 律速で DMA 待ちはほぼ 0）。 */
#define DMA_COMMIT_COPY() DMA_W(5, 1u | (2u << 1))   /* mode2 commit */
#define DMA_COMMIT_FILL() DMA_W(5, 1u)               /* mode0 commit */

static void dma_regs_init(void)
{
    DMA_W(2,  SCR_W << 1);           /* STRIDE */
    DMA_W(9,  SCR_W << 1);           /* SSTRIDE */
    DMA_W(10, 0);                    /* KEYCOL: 色キー無効 */
}

/* 計測用（hbv_set_stats 時のみ）。push ごとに STATUS を読む計測は、I/O の読み出しが
 * 1 回 ~2µs かかってデコード時間を倍にしてしまった（実機 15.5→31.8ms）ので廃止。
 * フレーム単位で「積み終わるまで」と「DMA 完了待ち」を分けて測る。 */
static HbvStats *g_stats;
static uint32_t g_ops;               /* decode_frame が積んだ op 数 */
/* fp = フレームデータ先頭（方式フィールドの位置）。into へ展開、prev を参照。 */
static void decode_frame(uint32_t fp, uint32_t into, uint32_t prev)
{
    const volatile uint16_t *p = (const volatile uint16_t *)HW_PTR(fp);
    uint16_t method = HW_LD16(p); p++;

    if (method == 0) {                       /* 無圧縮キーフレーム */
        DMA_PRE();
        DMA_W(0, into);
        DMA_W(1, SCR_W | (SCR_H << 16));
        DMA_W(8, HW_ADDR(p));
        DMA_COMMIT_COPY();
        g_ops = 1;
        return;
    }
    uint32_t size = 0xFFFFFFFFu, fill = 0xFFFFFFFFu;   /* DMA に書いてある値 */
    uint32_t di = 0;                         /* into 内のワード位置 */
    uint32_t ops = 0;
    for (;;) {
        uint16_t c = HW_LD16(p); p++;
        uint32_t t = c >> 14;
        uint32_t n = c & 0x3FFF;
        if (t == 3) break;                   /* END */
        uint32_t sz = n | (1u << 16);        /* 幅 n ワード、高さ 1 */
        DMA_PRE();
        DMA_W(0, into + (di << 1));
        if (sz != size) { DMA_W(1, sz); size = sz; }
        if (t == 0) {                        /* SKIP */
            DMA_W(8, prev + (di << 1));
            DMA_COMMIT_COPY();
        } else if (t == 1) {                 /* COPY */
            DMA_W(8, HW_ADDR(p));
            DMA_COMMIT_COPY();
            p += n;
        } else {                             /* FILL */
            uint32_t v = HW_LD16(p); p++;
            if (v != fill) { DMA_W(3, v); fill = v; }
            DMA_COMMIT_FILL();
        }
        di += n;
        ops++;
    }
    g_ops = ops;
}

static inline void flip(uint32_t buf)
{
    while (DMA_R(6) & 1u) { }                 /* FIFO ドレイン + 実行完了 */
    while (!(VBL & 1u)) { }                  /* vblank 境界へ */
    GLYR_W(0 * 8 + 0, WADDR(buf));            /* gfx0 BASE 差し替え */
}

/* --- 入力とシーク（2026-10-20）---
 * hbv_play / hbv_play_stream に input_cb を渡すと、停止・前後シークができる。NULL なら打ち切らない
 * （従来の abort_cb と同じ）。 */
static int (*g_input)(void);
static int g_seek;                                     /* 要求されたシーク（秒、負で戻る。0 = なし） */

/* 戻り: 1 = 停止。シークの要求は g_seek に入れる */
static int poll_input(void)
{
    if (!g_input) return 0;
    int c = g_input();
    if (c == HBV_IN_STOP) return 1;
    if (c == HBV_IN_BACK)           g_seek = -HBV_SEEK_BACK_SEC;
    else if (c == HBV_IN_FWD)       g_seek =  HBV_SEEK_FWD_SEC;
    else if (c == HBV_IN_BACK_LONG) g_seek = -HBV_SEEK_LONG_SEC;
    else if (c == HBV_IN_FWD_LONG)  g_seek =  HBV_SEEK_LONG_SEC;
    return 0;
}

/* いま now_us から g_seek 秒前後した時刻の手前で最も近いキーフレーム（索引表 bit31）。
 * 先へ進むのに見つかったのが今のフレーム cur より前（最後のキーフレームを過ぎている）なら、
 * 戻ってしまわないよう今の位置の手前のキーフレームにする。 */
static uint32_t seek_target(const volatile uint32_t *idx, uint32_t nframes, uint32_t interval,
                            uint32_t now_us, uint32_t cur)
{
    int64_t t = (int64_t)now_us + (int64_t)g_seek * 1000000;
    if (t < 0) t = 0;
    uint64_t f = (uint64_t)t / interval;
    if (f >= nframes) f = nframes - 1u;
    uint32_t k = (uint32_t)f;
    while (k > 0 && !(HW_BE32(idx[k]) & 0x80000000u)) k--;
    if (g_seek > 0 && k + 1u < cur) {                  /* 先に飛べるキーフレームが無い: 今の位置付近へ */
        k = cur - 1u;
        while (k > 0 && !(HW_BE32(idx[k]) & 0x80000000u)) k--;
    }
    return k;
}

void hbv_set_stats(HbvStats *s) { g_stats = s; }

static void stats_frame(uint32_t n, uint32_t dec_us, uint32_t push_us, int late)
{
    HbvStats *s = g_stats;
    s->frames++;
    s->ops_sum += g_ops;
    s->push_sum_us += push_us;
    s->late += (uint32_t)late;
    s->dec_sum_us += dec_us;
    if (dec_us > s->dec_max_us) { s->dec_max_us = dec_us; s->dec_max_frame = n; }
    uint32_t ms = dec_us / 1000u;
    s->hist[ms < 30u ? ms / 5u : (ms < 40u ? 6u : 7u)]++;
}

int hbv_load(const char *path, uint32_t dst, uint32_t cap)
{
    int fsize = iocs_fs_stat(path);
    if (fsize <= 0 || (uint32_t)fsize > cap) return -1;
    int total = 0;
    while (total < fsize) {
        int want = fsize - total;
        if (want > 4 * 1024 * 1024) want = 4 * 1024 * 1024;
        int got = iocs_fs_read(path, total, want, HW_PTR(dst + (uint32_t)total));
        if (got <= 0) return -1;
        total += got;
    }
    return total;
}

int hbv_play(uint32_t hbv, uint32_t size, uint32_t r0, uint32_t r1, uint32_t r2,
             int (*input_cb)(void), unsigned opts)
{
    g_input = input_cb;
    if (size < sizeof(struct hbv_hdr)) return -1;

    const struct hbv_hdr *hh = (const struct hbv_hdr *)HW_PTR(hbv);
    if (hh->magic[0] != 'H' || hh->magic[1] != 'B' ||
        hh->magic[2] != 'V' || hh->magic[3] != 0) return -1;
    if (HW_BE16(hh->w) != SCR_W || HW_BE16(hh->h) != SCR_H) return -1;
    if (HW_BE16(hh->max_method) > 2) return -1;                 /* 非対応方式 */
    if (HW_BE32(hh->fs_off) + HW_BE32(hh->comp_total) > size) return -1;

    const uint32_t nframes  = HW_BE32(hh->nframes);
    const uint32_t interval = HW_BE32(hh->interval_us);         /* µs */
    const volatile uint32_t *idx = (const volatile uint32_t *)HW_PTR(hbv + HW_BE32(hh->idx_off));
    const uint32_t fs_base = hbv + HW_BE32(hh->fs_off);
    const int loop = (HW_BE16(hh->flags) & HBV_FLAG_LOOP) && !(opts & HBV_PLAY_ONCE);
    const uint32_t ring[3] = { r0, r1, r2 };
    if (nframes == 0 || interval == 0) return -1;
    dma_regs_init();
    if (g_stats) {
        g_stats->interval_us = interval;
        g_stats->comp_total  = HW_BE32(hh->comp_total);
        g_stats->nframes     = nframes;
    }

    /* 時刻 = base_us + PCM_POS × 1 語の時間（PCM は位置 base から鳴らす。シークで変わる）。
     * 音声なしは 1ms 自走カウンタ（tick0 をずらしてシーク）。 */
    const uint32_t pcm_len  = HW_BE32(hh->pcm_len);
    const uint32_t pcm_addr = hbv + HW_BE32(hh->pcm_off);
    uint32_t us_per_word = 0, ctrl = 0, base_us = 0, tick0 = 0;
    if (pcm_len) {
        uint32_t rate = HW_BE32(hh->pcm_rate);
        if (rate == 0 || pcm_addr + pcm_len > hbv + size) return -1;
        us_per_word = ((hh->pcm_bits == 8) ? 4u : 2u) * 1000000u / rate;   /* 1 語のサンプル数 x 1 サンプルの µs */
        if (us_per_word == 0) return -1;
        ctrl = 1u | ((rate == 16000u) ? (1u << 2) : 0u) | ((hh->pcm_bits == 16u) ? (1u << 3) : 0u);
    }
#define NOW_US() (pcm_len ? base_us + (AUD_R(11) & 0x07FFFFFFu) * us_per_word \
                          : (iocs_gettick() - tick0) * 1000u)

    g_seek = 0;
    uint32_t n = 0;                                    /* 頭出しするフレーム（キーフレーム） */
    for (;;) {
        /* フレーム n（キーフレーム。prev は不使用だが引数に何か要るので自分を渡す）から */
        decode_frame(fs_base + (HW_BE32(idx[n]) & 0x7FFFFFFFu), ring[n % 3], ring[n % 3]);
        flip(ring[n % 3]);
        if (pcm_len) {
            /* HW ループはしない。ループ・シークのたびにその位置から鳴らし直す */
            uint32_t off = (uint32_t)((uint64_t)n * interval / us_per_word) * 4u;
            if (off >= pcm_len) off = (pcm_len - 4u) & ~3u;
            base_us = off / 4u * us_per_word;
            AUD_W(1, 0);                               /* いったん停止 */
            AUD_W(2, PWADDR(pcm_addr + off));          /* PCM_START */
            AUD_W(3, PWADDR(pcm_addr + pcm_len));      /* PCM_END（含まない） */
            AUD_W(1, ctrl);
        } else {
            tick0 = iocs_gettick() - n * interval / 1000u;
        }

        for (n = n + 1; n < nframes; n++) {
            uint32_t into = ring[n % 3];
            uint32_t prev = ring[(n - 1) % 3];
            uint32_t td = g_stats ? TMR_US : 0;
            decode_frame(fs_base + (HW_BE32(idx[n]) & 0x7FFFFFFFu), into, prev);
            if (g_stats) {
                uint32_t tp = TMR_US;                /* CPU が積み終わった */
                while (DMA_R(6) & 1u) { }            /* 計測: DMA 完了まで含める */
                /* 表示時刻（frame n）を過ぎてからデコードが終わった = 1 フレームの予算超過 */
                stats_frame(n, TMR_US - td, tp - td, NOW_US() >= n * interval);
            }

            /* 表示時刻まで待つ。この間に DMA はドレインしている。 */
            while (NOW_US() < n * interval) {
                if (pcm_len && n > 10u && !(AUD_R(1) & (1u << 4))) goto done;  /* PCM 断（保険）*/
                if (poll_input()) goto done;
                if (g_seek) break;
            }
            if (g_seek) break;
            flip(into);
            if (poll_input()) goto done;
            if (g_seek) break;
        }
        if (g_seek) {                                  /* 目標時刻の手前のキーフレームから */
            n = seek_target(idx, nframes, interval, NOW_US(), n);
            g_seek = 0;
            if (g_stats) g_stats->seeks++;
            continue;
        }
        if (!loop) break;
        n = 0;
    }
#undef NOW_US

done:
    while (DMA_R(6) & 1u) { }                         /* 残りの FIFO を流し切る */
    if (pcm_len) AUD_W(1, 0);                         /* PCM 停止 */
    return 0;
}
/* ================================================================== */
/*  ストリーミング再生（2026-10-20、草案 rev7）                         */
/* ================================================================== */
/* 前提: 実機の計測（hbvplay）で、デコードは --merge-skip 4 の実写で 1 フレーム平均 5.9ms
 * （24fps の予算 41.6ms の 14%）、SD は 8KB ずつで 2073KB/s（1 回最長 4ms）。表示時刻までの
 * 待ちの間に小分けに読めば、平均 1.6MB/s 程度の動画まで流せる見込み。
 *
 * フレーム列（索引表のオフセットで引く。間に PCM の塊が挟まっている）を先頭から順に読み、
 * リング [base, base+R) に置く。フレーム列の位置 x は base + x % R。リングの端をまたぐ
 * フレームは、デコード前に頭側を末尾の余白 [base+R, ...) へ CPU でコピーして連続させる
 * （DMA でコピーするとキャッシュに古い行が残るので CPU で。リング 1 周に 1 回だけ）。
 *
 * PCM: pcm_ring（L バイト）をループ再生し、「再生位置から先の連続した音」を CPU で書き足す。
 * リング先頭はメディア位置 mbase（バイト）に対応する。PCM_POS はループで 0 に戻るので
 * 周回数を数えて足す。データが間に合わず音が尽きそうになったら PCM を止めて読み込みを
 * 待ち（映像の時刻も PCM から取るので一緒に止まる）、止めた位置を新しい mbase にして
 * 再開する。PCM_POS は語（16bit なら 2 サンプル）単位なので、語の途中で止めるとその語の
 * 頭から鳴り直し、再開のたびに最大 1 サンプル重なる（PC 版で確認、62µs で聞こえない）。
 * 再開に備えて、いま鳴っている塊のデータは読み込みリングに残しておく（keep）。 */
#define PCM_AHEAD_GAP  4096u         /* 書き足しはリング 1 周より手前で止める（読み出しの先読み分） */
#define READ_OVH_US    500u          /* iocs_fs_read 1 回の固定コストの見込み（実機ベンチ ~0.4ms） */

static void copy16(uint32_t dst, uint32_t src, uint32_t bytes)
{
    volatile uint16_t *d = (volatile uint16_t *)HW_PTR(dst);
    const volatile uint16_t *s = (const volatile uint16_t *)HW_PTR(src);
    for (uint32_t i = 0; i < bytes / 2u; i++) d[i] = s[i];   /* バイト並びのまま運ぶ */
}

static void zero16(uint32_t dst, uint32_t bytes)
{
    volatile uint16_t *d = (volatile uint16_t *)HW_PTR(dst);
    for (uint32_t i = 0; i < bytes / 2u; i++) d[i] = 0;
}

static struct {
    const HbvStreamCfg *c;
    uint32_t fs_off, total;          /* フレーム列のファイル位置と長さ */
    uint32_t base, R;                /* 読み込みリング */
    uint32_t rd;                     /* 読んだバイト数（フレーム列先頭から） */
    uint32_t keep;                   /* これより前のデータはもう要らない（上書きしてよい） */
    uint64_t rate_x1k;               /* 再生中に読める速さの見込み（B/µs x1000） */
    const volatile uint32_t *idx;    /* 索引表（BE） */
    uint32_t nframes, interval;
    /* PCM */
    const volatile uint32_t *ctbl;   /* 塊表（BE、ファイル先頭からの位置） */
    uint32_t nchunks, cb, pcm_len, L, ctrl;
    uint32_t mbase, staged;          /* リング先頭のメディア位置 / ここまで書いた（バイト） */
    uint32_t last_pos, wraps;
    int late;                        /* 書き足しが再生に追い越されている（統計用） */
    uint32_t valid_from;             /* 読み込みリングの中で連続して読めているのは [valid_from, rd) */
    uint32_t dl_from, dl_end;        /* シーク直後: この音（メディア位置）は塊をファイルから直接読む */
    uint32_t tick0;                  /* 音声なしのとき: 再生開始の iocs_gettick */
    /* 表示切り替えの予測（vblank の時刻を TMR_US で持つ） */
    uint32_t vbl_last, vbl_p;        /* 直近の切り替えの vblank / 周期 */
    uint32_t us_per_kb;              /* 読み込み 1KB あたりの時間の見込み（直近の実測から） */
    uint32_t t_prev_flip;            /* 計測用: 直前の切り替えの時刻 */
} S;

static inline uint32_t fr_start(uint32_t n) { return HW_BE32(S.idx[n]) & 0x7FFFFFFFu; }
static inline uint32_t fr_end(uint32_t n)
{
    return n + 1u < S.nframes ? fr_start(n + 1u) : S.total;   /* 後ろの塊も含む（保守的） */
}
static inline uint32_t ck_rel(uint32_t k) { return HW_BE32(S.ctbl[k]) - S.fs_off; }
static inline uint32_t ck_len(uint32_t k)
{
    uint32_t len = S.pcm_len - k * S.cb;
    return len > S.cb ? S.cb : len;
}

/* 1 回読む（最大 maxlen、リングの端と keep+R は越えない）。戻り: 読んだバイト数 / 0 / -1 */
static int strm_read(uint32_t maxlen)
{
    uint32_t end = S.total;
    if (end > S.keep + S.R) end = S.keep + S.R;
    if (S.rd >= end) return 0;
    uint32_t len = end - S.rd;
    if (len > maxlen) len = maxlen;
    uint32_t a = S.rd % S.R;
    if (len > S.R - a) len = S.R - a;
    int got = iocs_fs_read(S.c->path, (int)(S.fs_off + S.rd), (int)len, HW_PTR(S.base + a));
    if (got <= 0) return -1;
    S.rd += (uint32_t)got;
    return got;
}

/* フレーム列の [start, start+span) を連続したアドレスで返す（端をまたげば余白へ寄せる） */
static uint32_t strm_addr(uint32_t start, uint32_t span)
{
    uint32_t a = start % S.R;
    if (a + span > S.R) copy16(S.base + S.R, S.base, a + span - S.R);
    return S.base + a;
}

/* 読み込みリングのフレーム列位置 rel から len バイトを dst へ（端をまたいでもよい） */
static void strm_copy_out(uint32_t dst, uint32_t rel, uint32_t len)
{
    uint32_t a = rel % S.R;
    if (a + len <= S.R) { copy16(dst, S.base + a, len); return; }
    copy16(dst, S.base + a, S.R - a);
    copy16(dst + (S.R - a), S.base, len - (S.R - a));
}

/* いま鳴っているメディア位置（バイト） */
static uint32_t pcm_played(void)
{
    uint32_t pos = AUD_R(11) & 0x07FFFFFFu;
    if (pos < S.last_pos) S.wraps++;
    S.last_pos = pos;
    return S.mbase + S.wraps * S.L + pos * 4u;
}

/* これより前のフレーム列データはもう要らない: 次にデコードするフレームと、いま鳴っている塊 */
static void update_keep(uint32_t frame_start)
{
    uint32_t k = frame_start;
    if (S.pcm_len) {
        uint32_t ck = pcm_played() / S.cb;
        if (ck < S.nchunks && ck * S.cb >= S.dl_end && ck_rel(ck) < k) k = ck_rel(ck);
    }
    S.keep = k;
}

/* 再生位置 played から 1 周弱先まで、届いている音を PCM リングへ書き足す。
 * 音の終わりより後は無音で埋める。 */
static void stage_pcm(uint32_t played)
{
    uint32_t limit = played + S.L - PCM_AHEAD_GAP;
    S.late = S.staged < played && S.staged < S.pcm_len;
    while (S.staged < limit) {
        uint32_t m = S.staged;
        uint32_t rp = (m - S.mbase) % S.L;
        uint32_t piece = limit - m;
        if (piece > S.L - rp) piece = S.L - rp;
        uint32_t dst = S.c->pcm_ring + rp;
        if (m >= S.pcm_len) { zero16(dst, piece); S.staged += piece; continue; }
        uint32_t k = m / S.cb, off = m % S.cb;
        if (piece > ck_len(k) - off) piece = ck_len(k) - off;
        if (m >= S.dl_from && m < S.dl_end) {               /* シーク直後の分: ファイルから直接 */
            if (iocs_fs_read(S.c->path, (int)(S.fs_off + ck_rel(k) + off), (int)piece, HW_PTR(dst))
                != (int)piece) return;
        } else {
            if (S.rd < ck_rel(k) + ck_len(k)) return;       /* まだ届いていない */
            strm_copy_out(dst, ck_rel(k) + off, piece);
        }
        S.staged += piece;
    }
}

/* メディア位置 at から PCM を鳴らし始める（リングを at 起点で作り直す） */
static void pcm_start(uint32_t at)
{
    AUD_W(1, 0);
    S.mbase = at; S.staged = at; S.wraps = 0; S.last_pos = 0;
    stage_pcm(at);
    AUD_W(2, PWADDR(S.c->pcm_ring));
    AUD_W(3, PWADDR(S.c->pcm_ring + S.L));
    AUD_W(1, S.ctrl);
}

/* フレーム from から先（horizon フレーム先まで、0 なら最後まで）を、読める速さ S.rate_x1k で
 * 読みながら再生しても追い越されないための読み込み位置（フレーム列の位置）:
 *   max_n( fr_end(n) - rate * (n - from) * interval ) */
static uint32_t need_upto(uint32_t from, uint32_t horizon)
{
    uint64_t need = 0;
    uint32_t end = horizon && from + horizon < S.nframes ? from + horizon : S.nframes;
    for (uint32_t n = from; n < end; n++) {
        uint64_t got = S.rate_x1k * ((uint64_t)(n - from) * S.interval) / 1000u;
        uint64_t e = fr_end(n);
        if (e > got && e - got > need) need = e - got;
    }
    return need > S.total ? S.total : (uint32_t)need;
}

/* 先読み（再生開始前・音切れからの再開前）。戻り: 0 / -3 */
static int prebuffer(uint32_t from, int show, uint32_t floor_bytes, uint32_t horizon)
{
    /* HBV_STREAM_PLAY_KBPS で読める前提で途中追い越しなしの量と、フレーム from から
     * HBV_STREAM_PREROLL の大きい方。規定（HBV_STREAM_KBPS）を満たすファイルは必ず
     * HBV_STREAM_PREROLL になる。少し超えるファイルも実測に近い速さで見積もるので待ちは短い。 */
    uint32_t want = need_upto(from, horizon);
    uint32_t floor_ = fr_start(from) + floor_bytes;
    if (want < floor_) want = floor_;
    if (want > S.total) want = S.total;
    uint32_t cap = S.keep + S.R - S.c->read_chunk;
    if (S.c->preroll_max && cap > S.rd + S.c->preroll_max) cap = S.rd + S.c->preroll_max;
    if (want > cap) want = cap;
    uint32_t from_rd = S.rd;
    while (S.rd < want) {
        if (show && S.c->progress) S.c->progress(S.rd - from_rd, want - from_rd);
        if (strm_read(want - S.rd < 0x40000u ? want - S.rd : 0x40000u) < 0) return -3;
    }
    if (show && S.c->progress) S.c->progress(S.rd - from_rd, want - from_rd);
    return 0;
}

/* 音と映像を止めて読み込みを待ち（フレーム n から先が追い越されない量まで）、止めた位置から
 * 再開する。音声なしなら時計（tick0）を止めていた分ずらす。戻り: 0 / -3 */
static int rebuffer(uint32_t n)
{
    uint32_t t = TMR_US, tk = iocs_gettick();
    uint32_t at = 0;
    if (S.pcm_len) {
        AUD_W(1, 0);                               /* 止める（PCM_POS は止めた値のまま） */
        at = pcm_played() & ~3u;
    }
    update_keep(fr_start(n));
    if (prebuffer(n, 0, HBV_STREAM_PREROLL, 0) < 0) return -3;
    if (S.pcm_len) pcm_start(at);
    else S.tick0 += iocs_gettick() - tk;
    if (g_stats) { g_stats->rebuffers++; g_stats->rebuffer_ms += (TMR_US - t) / 1000u; }
    return 0;
}

/* 音を書き足し、尽きそうなら（残り 0.25 秒未満）止めて読み込みを待つ。戻り: 0 / -3 */
static int pcm_guard(uint32_t n)
{
    if (!S.pcm_len) return 0;
    uint32_t played = pcm_played();
    stage_pcm(played);
    if (S.late && g_stats) g_stats->pcm_late++;
    if (S.staged >= S.pcm_len || S.staged >= played + S.cb / 4u) return 0;
    return rebuffer(n);
}

/* ストリーミング用の切り替え: DMA 完了を待ち、いま vblank 中（DMA STATUS[2]、水準）になるまで
 * 待って切り替える。vblank に入った時刻を次の予測の基準にする（すでに vblank 中に着いた
 * ときは予測した時刻 vb を使う）。
 * 以前は vblank の印（読むと消えるラッチ）を消してから次の印を待っていたため、予測が少し
 * 遅れて vblank が始まった後に着くと、その vblank を見逃して 1 周期（16.7ms）待っていた
 * （PC 版でほぼ毎回、実機全編でも合間の 25% が空いていた主因）。 */
static void flip_s(uint32_t buf, uint32_t vb)
{
    while (DMA_R(6) & 1u) { }
    uint32_t t = TMR_US;
    int waited = 0;
    while (!(DMA_R(6) & (1u << 2))) { waited = 1; }
    if (waited) t = TMR_US;
    else t = vb ? vb : t;
    GLYR_W(0 * 8 + 0, WADDR(buf));
    S.vbl_last = t;
}

/* フレーム k（キーフレーム）から再生し直す（シーク）。読み込みリングに k と対応する音の塊が
 * 残っていればそのまま、無ければその手前から読み直す。戻り: 0 / -3 */
static int strm_seek(uint32_t k, uint32_t into, uint32_t us_per_word)
{
    uint32_t t_seek = TMR_US;
    if (S.pcm_len) AUD_W(1, 0);
    uint32_t f = fr_start(k), x = f, m = 0, ck = 0;
    if (S.pcm_len) {
        m = (uint32_t)((uint64_t)k * S.interval / us_per_word) * 4u;
        if (m >= S.pcm_len) m = (S.pcm_len - 4u) & ~3u;
        ck = m / S.cb;
        if (ck_rel(ck) < x) x = ck_rel(ck);
    }
    uint32_t lo = S.rd > S.R - S.c->read_chunk ? S.rd - (S.R - S.c->read_chunk) : 0;
    if (lo < S.valid_from) lo = S.valid_from;
    S.dl_from = S.dl_end = 0;
    if (x < lo || x > S.rd) {
        /* 読み込みリングに無い → 映像はキーフレームから読み直す。音の塊は映像より先（手前）に
         * 置いてあるので、キーフレームより手前にある分（2〜3 個）だけファイルから直接 PCM リングへ
         * 読む（間の映像 2 秒分を読み飛ばす。全部読み直すと 1 秒強かかっていた） */
        S.rd = S.valid_from = f;
        if (S.pcm_len) {
            uint32_t j = ck;
            while (j < S.nchunks && ck_rel(j) < f) j++;
            S.dl_from = ck * S.cb;
            S.dl_end  = j * S.cb;
        }
        x = f;
    }
    S.keep = x;
    /* シークは待たせないよう、先読みはこの先 HBV_STREAM_SEEK_HORIZON 秒の範囲だけで計算する
     * （最後まで見ると、後ろに重い区間がある長い動画で 27MB・12 秒待った）。その先で足りなく
     * なれば音ごと止めて待つ。 */
    if (prebuffer(k, 0, HBV_STREAM_SEEK_PREROLL,
                  HBV_STREAM_SEEK_HORIZON * 1000000u / S.interval) < 0) return -3;
    while (S.rd < fr_end(k)) if (strm_read(0x40000u) < 0) return -3;
    decode_frame(strm_addr(fr_start(k), fr_end(k) - fr_start(k)), into, into);
    flip_s(into, 0);
    if (S.pcm_len) pcm_start(m);
    else S.tick0 = iocs_gettick() - k * S.interval / 1000u;
    if (g_stats) { g_stats->seeks++; g_stats->seek_ms += (TMR_US - t_seek) / 1000u; }
    return 0;
}

int hbv_play_stream(const HbvStreamCfg *c)
{
    S.c = c;
    g_input = c->input_cb;
    /* --- ヘッダ・索引表・塊表をバッファ先頭へ --- */
    if (iocs_fs_read(c->path, 0, 64, HW_PTR(c->buf)) != 64) return -3;
    const struct hbv_hdr *hh = (const struct hbv_hdr *)HW_PTR(c->buf);
    if (hh->magic[0] != 'H' || hh->magic[1] != 'B' ||
        hh->magic[2] != 'V' || hh->magic[3] != 0) return -1;
    if (HW_BE16(hh->w) != SCR_W || HW_BE16(hh->h) != SCR_H) return -1;
    if (HW_BE16(hh->max_method) > 2) return -1;
    const uint32_t flags    = HW_BE16(hh->flags);
    const uint32_t pcm_rate = HW_BE32(hh->pcm_rate);
    const uint32_t pcm_bits = hh->pcm_bits;
    S.interval = HW_BE32(hh->interval_us);
    S.pcm_len  = HW_BE32(hh->pcm_len);
    S.nframes  = HW_BE32(hh->nframes);
    S.fs_off   = HW_BE32(hh->fs_off);
    S.total    = HW_BE32(hh->comp_total);
    S.cb       = HW_BE16(hh->rsv0);                        /* rev7: 塊のバイト数 */
    const uint32_t ctbl_off = HW_BE32(*(const volatile uint32_t *)HW_PTR(c->buf + 56));
    S.nchunks = HW_BE32(*(const volatile uint32_t *)HW_PTR(c->buf + 60));
    if (S.pcm_len && !(flags & HBV_FLAG_PCM_CHUNKED)) return -2;   /* 先頭 PCM だけの旧形式 */
    if (S.pcm_len && (S.cb == 0 || (S.cb & 3u) || S.nchunks == 0 || (S.pcm_len & 3u))) return -1;
    if (S.nframes == 0 || S.interval == 0) return -1;

    uint32_t meta = c->buf + 64;
    uint32_t ilen = S.nframes * 4u, clen = S.pcm_len ? S.nchunks * 4u : 0;
    if (64u + ilen + clen + 0x10000u > c->buf_size) return -4;
    if (iocs_fs_read(c->path, (int)HW_BE32(hh->idx_off), (int)ilen, HW_PTR(meta)) != (int)ilen) return -3;
    S.idx = (const volatile uint32_t *)HW_PTR(meta);
    if (clen) {
        if (iocs_fs_read(c->path, (int)ctbl_off, (int)clen, HW_PTR(meta + ilen)) != (int)clen) return -3;
        S.ctbl = (const volatile uint32_t *)HW_PTR(meta + ilen);
    } else S.nchunks = 0;

    /* 1 フレームが占める最大の幅（＝端をまたいだときの余白） */
    uint32_t maxspan = 0;
    for (uint32_t n = 0; n < S.nframes; n++) {
        uint32_t sp = fr_end(n) - fr_start(n);
        if (sp > maxspan) maxspan = sp;
    }
    S.base = (meta + ilen + clen + 15u) & ~15u;
    uint32_t slack = (maxspan + 15u) & ~15u;
    uint32_t used = S.base - c->buf + slack;
    if (used + 2u * slack + c->read_chunk > c->buf_size) return -4;
    S.R = c->buf_size - used;
    S.rd = 0; S.keep = 0; S.valid_from = 0; S.dl_from = S.dl_end = 0;

    uint32_t us_per_word = 0;
    if (S.pcm_len) {
        S.L = (c->pcm_ring_size / S.cb) * S.cb;
        if (S.L < 3u * S.cb) return -4;
        us_per_word = ((pcm_bits == 8) ? 4u : 2u) * 1000000u / pcm_rate;
        if (us_per_word == 0) return -1;
        S.ctrl = 1u | (1u << 1)                         /* play + loop */
               | ((pcm_rate == 16000u) ? (1u << 2) : 0u)
               | ((pcm_bits == 16u)    ? (1u << 3) : 0u);
    }

    const uint32_t ring[3] = { c->r0, c->r1, c->r2 };
    dma_regs_init();
    if (g_stats) {
        g_stats->interval_us = S.interval;
        g_stats->comp_total  = S.total;
        g_stats->nframes     = S.nframes;
        g_stats->streaming   = 1;
        g_stats->min_ahead_kb = 0xFFFFFFFFu;
    }

    /* --- 先読み（規定は hbv.h の HBV_STREAM_*） --- */
    uint32_t t0 = TMR_US;
    /* B/µs x1000 = KB/s x 1.024 / 1000。（2026-10-20: 以前 / 1000 を忘れて 1000 倍に見積もり、
     * 規定を超えるファイルでも常に最低量しか先読みしていなかった） */
    S.rate_x1k = ((uint64_t)HBV_STREAM_PLAY_KBPS * 1024u + 500u) / 1000u;
    if (prebuffer(0, 1, HBV_STREAM_PREROLL, 0) < 0) return -3;
    if (g_stats) { g_stats->preroll = S.rd; g_stats->preroll_ms = (TMR_US - t0) / 1000u; }

    /* --- vblank の周期を測る（切り替え時刻の予測用。vblank に入る瞬間どうしの間隔） --- */
    while (DMA_R(6) & (1u << 2)) { }
    while (!(DMA_R(6) & (1u << 2))) { }
    uint32_t v1 = TMR_US;
    while (DMA_R(6) & (1u << 2)) { }
    while (!(DMA_R(6) & (1u << 2))) { }
    S.vbl_p = TMR_US - v1;
    if (S.vbl_p < 10000u || S.vbl_p > 25000u) S.vbl_p = 16683u;
    S.us_per_kb = 600u;
    S.t_prev_flip = 0;              /* 実機ベンチ: 1 回 ~0.4ms + 1KB ~0.43ms。最初は控えめに */

    /* --- フレーム 0 と PCM の開始 --- */
    while (S.rd < fr_end(0)) if (strm_read(0x40000u) < 0) return -3;
    update_keep(fr_start(0));
    decode_frame(strm_addr(fr_start(0), fr_end(0) - fr_start(0)), ring[0], ring[0]);
    flip_s(ring[0], 0);

    S.tick0 = 0;
    if (S.pcm_len) pcm_start(0);
    else S.tick0 = iocs_gettick();
#define NOW_US() (S.pcm_len ? pcm_played() / 4u * us_per_word : (iocs_gettick() - S.tick0) * 1000u)

    int rc = 0;
    g_seek = 0;
    for (uint32_t n = 1; n < S.nframes; n++) {
        if (g_seek) {                                  /* 目標時刻の手前のキーフレームから */
            uint32_t k = seek_target(S.idx, S.nframes, S.interval, NOW_US(), n);
            g_seek = 0;
            if (strm_seek(k, ring[k % 3], us_per_word) < 0) { rc = -3; goto done; }
            n = k;
            continue;
        }

        /* 2 フレーム以上遅れていたら、次のキーフレームまでデコードを飛ばす */
        uint32_t cf = NOW_US() / S.interval;
        if (cf > n + 2u) {
            uint32_t k = cf;
            while (k < S.nframes && !(HW_BE32(S.idx[k]) & 0x80000000u)) k++;
            if (k < S.nframes) {
                if (g_stats) g_stats->skipped += k - n;
                n = k;
            }
        }

        /* データが未着なら読んで待つ。1 フレーム以上遅れたら音ごと止めて読み込みを待つ
         * （映像だけ遅れて飛ばすより、止まってから続きを再生する方が見やすい） */
        update_keep(fr_start(n));
        if (S.rd < fr_end(n)) {
            uint32_t ts = TMR_US;
            while (S.rd < fr_end(n)) {
                if (strm_read(c->read_chunk) < 0) { rc = -3; goto done; }
                if (pcm_guard(n) < 0) { rc = -3; goto done; }
                if (S.rd < fr_end(n) && NOW_US() > (n + 1u) * S.interval)
                    if (rebuffer(n) < 0) { rc = -3; goto done; }
                if (poll_input()) goto done;
                if (g_seek) goto next_frame;
            }
            if (g_stats) { g_stats->stalls++; g_stats->stall_us += TMR_US - ts; }
        }

        uint32_t into = ring[n % 3];
        uint32_t prev = ring[(n - 1) % 3];
        uint32_t td = g_stats ? TMR_US : 0;
        decode_frame(strm_addr(fr_start(n), fr_end(n) - fr_start(n)), into, prev);
        if (g_stats) {
            uint32_t tp = TMR_US;
            while (DMA_R(6) & 1u) { }
            stats_frame(n, TMR_US - td, tp - td, NOW_US() >= n * S.interval);
            if (S.rd < S.total) {                  /* 読み終わった後は数えない */
                uint32_t ahead = (S.rd - fr_end(n)) >> 10;
                if (ahead < g_stats->min_ahead_kb) g_stats->min_ahead_kb = ahead;
            }
        }

        /* 切り替えまで: 音を書き足し、間に合う限り読む。切り替えは表示時刻の後の最初の
         * vblank なので、その予測時刻の「余白」手前まで読める（表示時刻で読むのをやめると
         * vblank 待ちの平均 8ms が丸ごと無駄になり、実機 60 秒版で 1.08MB/s しか読めなかった）。
         * 1 回に読む量は残り時間に合わせて 2KB〜read_chunk で選ぶ（8KB 固定だと切り替え前に
         * 平均 5ms ほど余って 1.16MB/s 止まり。大きく読めば 1 回の固定コスト ~0.4ms も薄まる）。 */
        const uint32_t due = n * S.interval;
        uint32_t vb = 0;
        for (;;) {
            if (pcm_guard(n) < 0) { rc = -3; goto done; }
            if (S.pcm_len && n > 10u && !(AUD_R(1) & (1u << 4))) goto done;   /* PCM 断（保険） */
            if (poll_input()) goto done;
            if (g_seek) goto next_frame;
            uint32_t t = NOW_US(), now = TMR_US;
            uint32_t due_abs = now + (due > t ? due - t : 0);
            vb = S.vbl_last + ((due_abs - S.vbl_last) + S.vbl_p - 1u) / S.vbl_p * S.vbl_p;
            /* 見込み違いで vblank を逃すと 1 回分（16.7ms）遅れるので、残りの 7/8 だけ使う */
            int32_t avail = ((int32_t)(vb - now) - (int32_t)c->read_margin_us) * 7 / 8
                          - (int32_t)READ_OVH_US;
            if (avail < (int32_t)(2u * S.us_per_kb)) break;
            uint32_t kb = (uint32_t)avail / S.us_per_kb & ~1u;   /* 2KB 単位 */
            uint32_t len = kb * 1024u;
            if (len > c->read_chunk) len = c->read_chunk;
            update_keep(fr_start(n));
            uint32_t tr = TMR_US;
            int got = strm_read(len);
            if (got < 0) { rc = -3; goto done; }
            if (got == 0) break;                      /* 読むものが無い（リングが一杯 / 最後まで読んだ） */
            {
                uint32_t d = TMR_US - tr;
                uint32_t pk = d > READ_OVH_US ? (d - READ_OVH_US) * 1024u / (uint32_t)got : 1u;
                /* 平均に寄せる（遅い回にすぐ合わせると、ときどき混じる遅い読み込みで見込みが
                 * 高止まりし、1 回に読む量が小さくなりすぎた: 実機全編で合間の 25% が空き）。
                 * 見込み違いへの備えは残り時間の 7/8 しか使わないことで取る。 */
                S.us_per_kb = pk > S.us_per_kb ? S.us_per_kb + ((pk - S.us_per_kb) >> 3)
                                               : S.us_per_kb - ((S.us_per_kb - pk) >> 3);
                if (S.us_per_kb < 100u) S.us_per_kb = 100u;
                if (g_stats) {
                    g_stats->reads++; g_stats->read_us += d; g_stats->read_bytes += (uint32_t)got;
                    if (d > g_stats->read_max_us) g_stats->read_max_us = d;
                }
            }
        }
        uint32_t ti = TMR_US;
        if (g_stats && S.rd < S.total && S.t_prev_flip)
            g_stats->active_us += ti - S.t_prev_flip;     /* 前の切り替えから（飛ばした分も含む） */
        while (NOW_US() < due) {                      /* 表示時刻まで（読めるものが無い時など） */
            if (pcm_guard(n) < 0) { rc = -3; goto done; }
            if (poll_input()) goto done;
            if (g_seek) goto next_frame;
        }
        flip_s(into, vb);
        if (g_stats && S.rd < S.total) {              /* まだ読むものがあった間の計測 */
            g_stats->idle_us += TMR_US - ti;
            g_stats->active_frames++;
            g_stats->active_us += TMR_US - ti;
        }
        S.t_prev_flip = TMR_US;
        if (poll_input()) goto done;
    next_frame: ;
    }
#undef NOW_US

done:
    while (DMA_R(6) & 1u) { }
    if (S.pcm_len) AUD_W(1, 0);
    return rc;
}
