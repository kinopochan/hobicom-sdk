/* diskio.c -- FatFs の低レベルディスクI/O。sdio.h (SPI SD) に繋ぐ。
 *
 * 名前(sd_read_block等)やデバッググローバルは sdio.h (sd_init/sd_read)
 * に合わせてある。読み書き両対応 (FF_FS_READONLY=0)。書き込みは sdio.h の sd_write_multi (1 セクタは CMD24、2 以上は CMD25)。
 * CTRL_SYNC は sd_write_multi が busy 解除まで待って戻るので no-op でよい。
 *
 * **1 セクタの読み書きは 16 セクタ (8KB) のキャッシュを通す (2026-12-13)。**
 * FF_FS_TINY の FatFs はセクタの窓 (fs->win) を 1 枚しか持たず、ディレクトリ・FAT・
 * ファイルのデータで取り合うので、ファイルを 1 個作るたびにディレクトリを SD から
 * 読み直していた (QEMU で数えて、100 項目のディレクトリで 1 個作ると読み 10.4 回、
 * stat は 8 回。実機では 1 回 2ms 前後)。
 *   - 書き込みはすぐ SD に書く (write-through)。SD とキャッシュの中身は常に同じなので、
 *     CMD18 のまとめ読みはキャッシュを見なくてよい
 *   - 置き換えは順番に回すだけ (FIFO)。トレースからの試算で LRU とほぼ同じ効き
 *   - まとめ書き (count > 1) は重なるスロットを捨てるだけで、キャッシュには入れない
 *   - disk_initialize (カードの差し替え後の再マウントも通る) で全部捨てる
 */

#include <string.h>          /* memcpy (実体は ffstub.c) */
#include "ff.h"
#include "diskio.h"
#define SDIO_OWNER          /* sd_speed_div / sd_ccs の実体をこの TU に置く */
#include "../sdio.h"

static DSTATUS sd_stat = STA_NOINIT;

#define DC_N 16u                        /* 2 のべき */
static BYTE  dc_buf[DC_N][512];
static LBA_t dc_tag[DC_N];              /* セクタ番号 + 1。0 = 空 */
static UINT  dc_next;

static void dc_put(LBA_t sector, const BYTE *buff)
{
    UINT i = dc_next;
    dc_next = (i + 1u) & (DC_N - 1u);
    memcpy(dc_buf[i], buff, 512);
    dc_tag[i] = sector + 1u;
}

/* [sector, sector + count) と重なるスロットを捨てる (空の 0 は 0 - 1 - sector が大きいので掛からない) */
static void dc_drop(LBA_t sector, UINT count)
{
    UINT i;
    for (i = 0; i < DC_N; i++)
        if (dc_tag[i] - 1u - sector < count) dc_tag[i] = 0;
}

DSTATUS disk_status(BYTE pdrv) {
    if (pdrv != 0) return STA_NOINIT;
    return sd_stat;
}

DSTATUS disk_initialize(BYTE pdrv) {
    if (pdrv != 0) return STA_NOINIT;
    dc_drop(0, 0xFFFFFFFFu);            /* カードが替わったかもしれないので全部捨てる */
    sd_stat = (sd_init() == 0) ? 0 : STA_NOINIT;
    return sd_stat;
}

DRESULT disk_read(BYTE pdrv, BYTE *buff, LBA_t sector, UINT count) {
    if (pdrv != 0) return RES_PARERR;
    if (sd_stat & STA_NOINIT) return RES_NOTRDY;
    if (count == 1) {
        UINT i;
        for (i = 0; i < DC_N; i++)
            if (dc_tag[i] == sector + 1u) { memcpy(buff, dc_buf[i], 512); return RES_OK; }
        if (sd_read((unsigned int)sector, buff) != 0) return RES_ERROR;
        dc_put(sector, buff);
    } else {
        /* CMD18 マルチブロック: CMD17 の往復を count 回 → 1 回に */
        if (sd_read_multi((unsigned int)sector, buff, count) != 0) return RES_ERROR;
    }
    return RES_OK;
}

#if !FF_FS_READONLY
DRESULT disk_write(BYTE pdrv, const BYTE *buff, LBA_t sector, UINT count) {
    if (pdrv != 0) return RES_PARERR;
    if (sd_stat & STA_NOINIT) return RES_NOTRDY;
    /* count > 1 は CMD25 でまとめて (f_write がセクタ境界をまたぐ連続部分を直接渡す) */
    dc_drop(sector, count);             /* 失敗しても古い中身が残らないよう先に捨てる */
    if (sd_write_multi((unsigned int)sector, buff, count)) return RES_ERROR;
    if (count == 1) dc_put(sector, buff);
    return RES_OK;
}
#endif

DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void *buff) {
    (void)buff;
    if (pdrv != 0) return RES_PARERR;
    switch (cmd) {
    case CTRL_SYNC:
        return RES_OK;
    default:
        return RES_PARERR;
    }
}
