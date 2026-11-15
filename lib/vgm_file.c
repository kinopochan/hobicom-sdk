/* vgm_file.c -- vgm.h の vgm_load()。ファイルを読み、LZE / gzip なら展開して、生の VGM を返す。
 *
 * 再生 (vgm.c) と分けてあるのは、vgm.c を iocs と解凍に依存させないため。
 * 読み込みは jintori の vgm_read_file() と同じく 64KB ずつ (iocs_fs_read の 1 回の上限に余裕を見る)。
 */
#include "vgm.h"
#include "iocs.h"
#include "lze.h"
#include "inflate.h"

static long read_all(const char *path, uint8_t *dst, long max)
{
    long total = 0;
    while (total < max) {
        long want = max - total;
        if (want > 0x10000L) want = 0x10000L;
        int got = iocs_fs_read(path, (int)total, (int)want, dst + total);
        if (got <= 0) break;
        total += got;
        if (got < (int)want) break;
    }
    return total;
}

const uint8_t *vgm_load(const char *path, uint8_t *work, long workcap,
                        uint8_t *dst, long dstcap, uint32_t *len)
{
    long got = read_all(path, work, workcap);
    long out;
    if (got < 8) return 0;
    if (lze_is_wrapped(work, got)) {
        out = lze_decode(work + LZE_MAGIC_LEN, got - LZE_MAGIC_LEN, dst, dstcap);
        if (out < 0x40) return 0;
        *len = (uint32_t)out;
        return dst;
    }
    if (gzip_is(work, got)) {
        out = gzip_decode(work, got, dst, dstcap);
        if (out < 0x40) return 0;
        *len = (uint32_t)out;
        return dst;
    }
    if (got >= workcap) return 0;          /* 入りきらなかった (切れている) */
    *len = (uint32_t)got;
    return work;
}
