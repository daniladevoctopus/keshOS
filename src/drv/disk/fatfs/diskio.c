#include "ff.h"
#include "diskio.h"
#include "../block.h"

static BYTE vol_to_pdrv[FF_VOLUMES] = {0, 1, 2, 3};

static BYTE resolve_pdrv(BYTE vol) {
    return vol < FF_VOLUMES ? vol_to_pdrv[vol] : vol;
}

void disk_map_volume(BYTE vol, BYTE pdrv) {
    if (vol < FF_VOLUMES)
        vol_to_pdrv[vol] = pdrv;
}

DSTATUS disk_initialize(BYTE pdrv) {
    pdrv = resolve_pdrv(pdrv);
    if (!block_exists(pdrv)) return STA_NODISK;
    return 0;
}

DSTATUS disk_status(BYTE pdrv) {
    pdrv = resolve_pdrv(pdrv);
    if (!block_exists(pdrv)) return STA_NODISK;
    return 0;
}

DRESULT disk_read(BYTE pdrv, BYTE *buff, LBA_t sector, UINT count) {
    pdrv = resolve_pdrv(pdrv);
    if (!count || sector >= block_sectors(pdrv) || count > block_sectors(pdrv) - sector) return RES_PARERR;
    while (count > 0) {
        UINT n = count > 254 ? 254 : count;
        if (block_read(pdrv, sector, (uint8_t)n, buff) != ATA_SUCCESS)
            return RES_ERROR;
        buff   += n * 512;
        sector += n;
        count  -= n;
    }
    return RES_OK;
}

DRESULT disk_write(BYTE pdrv, const BYTE *buff, LBA_t sector, UINT count) {
    pdrv = resolve_pdrv(pdrv);
    if (!count || sector >= block_sectors(pdrv) || count > block_sectors(pdrv) - sector) return RES_PARERR;
    while (count > 0) {
        UINT n = count > 254 ? 254 : count;
        if (block_write(pdrv, sector, (uint8_t)n, buff) != ATA_SUCCESS)
            return RES_ERROR;
        buff   += n * 512;
        sector += n;
        count  -= n;
    }
    return RES_OK;
}

DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void *buff) {
    pdrv = resolve_pdrv(pdrv);
    switch (cmd) {
        case CTRL_SYNC:
            return block_sync(pdrv) == 0 ? RES_OK : RES_ERROR;
        case GET_SECTOR_COUNT:
            *(LBA_t *)buff = block_sectors(pdrv);
            return RES_OK;
        case GET_SECTOR_SIZE:
            *(WORD *)buff = 512;
            return RES_OK;
        case GET_BLOCK_SIZE:
            *(DWORD *)buff = 1;
            return RES_OK;
        default:
            return RES_PARERR;
    }
}
