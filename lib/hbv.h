#ifndef HOBICOM_HBV_H
#define HOBICOM_HBV_H

/* hbv.h -- HBV (ほびこん簡易動画)。フォーマット: docs/hbv-format.md (rev7)
 * (全ビッグエンディアン、320x240 RGB565、方式0=無圧縮/1,2=SKIP・COPY・FILLの列)。
 *
 * 2 つの部分がある:
 *   - hbv.c      : ヘッダの解析と CPU でのフレーム展開 (ソフト版)。libc / OS / ハードに依存しない。
 *                  PC 版の再生や、実機で 1 フレーム目を静止画として読むのに使う。仕様の読み方の見本
 *   - hbv_play.c : 実機の再生本体 (直叩き)。DMA のコマンド FIFO で展開し、レイヤ 0 の BASE を
 *                  差し替えて表示、音は PCM。下の hbv_load() / hbv_play() (全読み込み) と
 *                  hbv_play_stream() (SD から読みながら、rev7)。betty の src/hbv.c と同じ処理を
 *                  直叩きで書いたもの (betty 版は PC エミュレータで動かすためマクロ経由。二重持ち)
 * 出力は「その機械の uint16_t」の RGB565 なので、そのままフレームバッファ / テクスチャになる
 * (実機は BE なので .hbv の並びのまま、PC は LE でバイトが入れ替わって読める)。
 *
 * 元は jintori の src/hbv.h / hbv.c / hbv_sh2.c と betty の src/hbv.c (2026-10-19 に統合)。 */

#include <stddef.h>
#include <stdint.h>

#define HBV_W 320
#define HBV_H 240
#define HBV_PIXELS (HBV_W * HBV_H)
/* 1フレーム目(静止画)を読むためのバッファ量。方式0でも2+153600バイトなので十分。 */
#define HBV_FRAME_MAX 160000

#define HBV_FLAG_LOOP        0x1u   /* ループ再生 */
#define HBV_FLAG_PCM_CHUNKED 0x2u   /* rev7: PCM を 1 秒ずつの塊にしてフレームの間にも置いている */

typedef struct {
    uint16_t flags;         /* HBV_FLAG_*。bit0 = ループ(陣取りでは無視して1回で終わる) */
    uint16_t max_method;
    uint32_t interval_us;   /* フレーム間隔 */
    uint32_t nframes;
    uint32_t pcm_off, pcm_len, pcm_rate;
    uint8_t  pcm_bits, pcm_ch;
    uint32_t idx_off;       /* 索引表(u32 BE × nframes、bit31は別用途。下位31bitがフレーム列内オフセット) */
    uint32_t fs_off;        /* フレーム列の先頭 */
    uint32_t comp_total;    /* フレーム列のバイト数 (rev7 の分散配置では間の PCM の塊も含む) */
    uint32_t chunk_bytes;   /* rev7: PCM の塊 1 つのバイト数 (ヘッダ 38)。分散配置でなければ 0 */
    uint32_t ctbl_off;      /* rev7: PCM 塊表のオフセット (ヘッダ 56)。各要素 u32 BE = 塊のファイル位置 */
    uint32_t nchunks;       /* rev7: 塊の数 (ヘッダ 60) */
} HbvHeader;

/* 先頭64バイト(以上)を解析。マジック/大きさ(320x240)/方式(<=2)が合わなければ0、成功1。 */
int hbv_parse_header(const uint8_t *p, size_t n, HbvHeader *h);

/* 索引表のu32(BE)から、フレーム列先頭からのバイトオフセットを取り出す。 */
static inline uint32_t hbv_index_offset(const uint8_t *e) {
    return (((uint32_t)e[0] << 24) | ((uint32_t)e[1] << 16) | ((uint32_t)e[2] << 8) | e[3]) & 0x7FFFFFFFu;
}

/* フレームデータ(先頭が方式フィールド、availバイトまで有効)をoutへ展開する。
   prevは直前フレーム(SKIPの参照元)で、キーフレームや静止画の取り出しではNULL(全0扱い)。
   成功0、データ不足/範囲外は-1。outはHBV_PIXELS個。 */
int hbv_decode_frame(const uint8_t *fp, size_t avail, const uint16_t *prev, uint16_t *out);

/* pathの拡張子が.hbv(大文字小文字を区別しない)か。 */
static inline int hbv_is_path(const char *path) {
    size_t n = 0;
    while (path[n]) n++;
    if (n < 4 || path[n - 4] != '.') return 0;
    char a = path[n - 3], b = path[n - 2], c = path[n - 1];
    return (a | 0x20) == 'h' && (b | 0x20) == 'b' && (c | 0x20) == 'v';
}

/* ===== 実機の再生 (hbv_play.c、直叩き) ===== */

/* path を DDR3 の dst へ分割ロード。戻りはバイト数 / -1 (不在・cap を超える・読み込み失敗)。 */
int hbv_load(const char *path, uint32_t dst, uint32_t cap);

/* hbv_play の opts */
#define HBV_PLAY_ONCE 1u   /* ループ指定 (flags bit0) があっても 1 回で終わる */

/* 入力 (打ち切り・シーク)。input_cb は再生中に何度も呼ばれ、そのとき起きたコマンドを 1 つ返す
 * (押しっぱなしで繰り返さないよう、押された瞬間だけ返すこと)。NULL なら打ち切らない。
 * 0 / 1 を返すだけの従来の abort_cb (非 0 で打ち切り) はそのまま使える。
 * シークは今の時刻から下の秒数だけ前後した時刻の手前のキーフレーム (索引表 bit31) へ。 */
enum { HBV_IN_NONE = 0, HBV_IN_STOP = 1, HBV_IN_BACK, HBV_IN_FWD, HBV_IN_BACK_LONG, HBV_IN_FWD_LONG };
#define HBV_SEEK_BACK_SEC 10
#define HBV_SEEK_FWD_SEC  30
#define HBV_SEEK_LONG_SEC 60

/* DDR3 上の .hbv (hbv 番地から size バイト) をブロッキング再生する。
 * r0/r1/r2 は 153600 バイトの 3 枚リング (16 バイト境界)。
 * ループ指定 (flags bit0) があれば、打ち切られるまで頭から繰り返す (opts に HBV_PLAY_ONCE で無効)。
 * 戻り: 0 = 正常終了 (終わりか打ち切り)、-1 = エラー (ヘッダ不正 / サイズ不一致)。
 * 表示はレイヤ 0 の BASE を差し替えるので、終わったら呼び出し側がレイヤ 0 の BASE を戻すこと
 * (最終フレームを残したいなら戻さなくてよい)。PCM は終わりで止める。
 * -DHBV_DMA_SAFE でビルドすると、DMA のコマンドを 1 つずつ完了を待って積む
 * (コマンド FIFO の無い古い DMA / QEMU 用。遅い)。 */
int hbv_play(uint32_t hbv, uint32_t size, uint32_t r0, uint32_t r1, uint32_t r2,
             int (*input_cb)(void), unsigned opts);

/* ===== ストリーミング再生 (rev7、hbv_play.c) =====
 * .hbv を全部 RAM に載せず、表示切り替えまでの合間に SD から読みながら再生する。尺の上限が無い。
 * PCM 分散配置 (tools/hbv_encode.py --stream、HBV_FLAG_PCM_CHUNKED) のファイルが対象。音声なしも可。
 * 先頭にだけ PCM がある旧形式は -2 を返すので、呼び出し側は hbv_load + hbv_play で再生する。
 * ループ指定は無視して 1 回で終わる。
 *
 * 規定 (docs/hbv-format.md §2.7): 再生中 HBV_STREAM_KBPS で読める前提で、先読み HBV_STREAM_PREROLL の
 * まま最後まで追い越されないこと (エンコーダ --stream が検査)。実機 (SD 2.27MB/s) で再生中に読めた
 * 速さは 1.58〜1.60MB/s で、その ~88%。再生側の先読み計算は実測寄りの HBV_STREAM_PLAY_KBPS を使い、
 * 足りなくなったら音ごと止めて読み込みを待ち、続きから再開する。 */
#define HBV_STREAM_KBPS         1400u
#define HBV_STREAM_PREROLL      (4u * 1024 * 1024)
#define HBV_STREAM_PLAY_KBPS    1500u
#define HBV_STREAM_SEEK_PREROLL (1u * 1024 * 1024)   /* シーク後の先読み (足りなければ止めて待つ) */
#define HBV_STREAM_SEEK_HORIZON 10                    /* シーク後の先読み量はこの秒数先までで計算 */

typedef struct {
    const char *path;
    uint32_t buf, buf_size;          /* 読み込みリング (DDR3、16 バイト境界)。先頭に索引表・塊表、
                                        残りをフレーム列のリングにする。大きいほどシークで読み直さずに済む */
    uint32_t pcm_ring, pcm_ring_size;/* PCM のループ再生領域 (塊のバイト数の倍数に切り詰める。256KB = 8 秒程度) */
    uint32_t r0, r1, r2;             /* 153600 バイトの 3 枚リング (hbv_play と同じ) */
    uint32_t read_chunk;             /* 再生中に 1 回で読む量の上限 (実際は残り時間に合わせて 2KB 単位。64KB 推奨) */
    uint32_t read_margin_us;         /* 切り替え (vblank) の予測時刻のこれだけ手前で読み終える (2000 推奨) */
    uint32_t preroll_max;            /* 先読みの上限 (試験用。0 = 規定どおり) */
    void (*progress)(uint32_t done, uint32_t total);   /* 先読み中の進捗 (バイト、NULL 可) */
    int (*input_cb)(void);           /* hbv_play と同じ (NULL 可) */
} HbvStreamCfg;

/* 戻り: 0 = 正常終了、-1 = 不正なファイル、-2 = 分散配置でない、-3 = 読み込み失敗、
 *       -4 = バッファが小さすぎる。呼ぶ前に iocs_fs_cache で FS リードキャッシュを 1 スロット
 *       用意しておくこと (無いと分割読みの seek が先頭からのクラスタ辿りになる)。 */
int hbv_play_stream(const HbvStreamCfg *c);

/* 計測 (任意)。渡すと hbv_play / hbv_play_stream がフレームごとのデコード時間・読み込み・待ちなどを
 * 記録する (そのぶん DMA の完了待ちを切り替えより前に行う。表示タイミングは変わらない)。NULL で止める。 */
typedef struct {
    uint32_t interval_us, comp_total, nframes;
    uint32_t frames;          /* 計測したフレーム数 (頭出しのキーフレームを除く) */
    uint32_t late;            /* デコード完了時点で表示時刻を過ぎていた */
    uint32_t dec_sum_us, dec_max_us, dec_max_frame;
    uint32_t hist[8];         /* デコード時間 <5 <10 <15 <20 <25 <30 <40 >=40 ms */
    uint32_t seeks, seek_ms;
    uint32_t ops_sum;         /* DMA に積んだ op 数の合計 */
    uint32_t push_sum_us;     /* デコード時間のうち CPU が積み終わるまで (残りは DMA 完了待ち) */
    /* 以下 hbv_play_stream のみ */
    uint32_t streaming, preroll, preroll_ms;
    uint32_t reads, read_us, read_max_us, read_bytes;
    uint32_t active_frames, active_us, idle_us;   /* まだ読むものがあった間 (読める速さ = read_bytes / active_us) */
    uint32_t stalls, stall_us, skipped, pcm_late, rebuffers, rebuffer_ms;
    uint32_t min_ahead_kb;
} HbvStats;
void hbv_set_stats(HbvStats *s);

#endif
