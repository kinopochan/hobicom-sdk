/* diskio.c -- FatFs の低レベルディスクI/O。sdio.h (SPI SD) に繋ぐ。
 *
 * 名前(sd_read_block等)やデバッググローバルは sdio.h (sd_init/sd_read)
 * に合わせてある。読み書き両対応 (FF_FS_READONLY=0)。書き込みは sdio.h の sd_write_multi (1 セクタは CMD24、2 以上は CMD25)。
 * CTRL_SYNC は sd_write_multi が busy 解除まで待って戻るので no-op でよい。
 */

#include "ff.h"
#include "diskio.h"
#define SDIO_OWNER          /* sd_speed_div / sd_ccs の実体をこの TU に置く */
#include "../sdio.h"

static DSTATUS sd_stat = STA_NOINIT;

DSTATUS disk_status(BYTE pdrv) {
    if (pdrv != 0) return STA_NOINIT;
    return sd_stat;
}

DSTATUS disk_initialize(BYTE pdrv) {
    if (pdrv != 0) return STA_NOINIT;
    sd_stat = (sd_init() == 0) ? 0 : STA_NOINIT;
    return sd_stat;
}

DRESULT disk_read(BYTE pdrv, BYTE *buff, LBA_t sector, UINT count) {
    if (pdrv != 0) return RES_PARERR;
    if (sd_stat & STA_NOINIT) return RES_NOTRDY;
    if (count == 1) {
        if (sd_read((unsigned int)sector, buff) != 0) return RES_ERROR;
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
    return sd_write_multi((unsigned int)sector, buff, count) ? RES_ERROR : RES_OK;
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
