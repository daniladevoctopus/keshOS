#include "blkdev.h"
#include "zblk.h"
#include "block.h"
#include "devfs.h"
#include "vfs.h"
#include "../../libk/string.h"

static int blk_ioctl(int n, unsigned long req, void *argp)
{
    int cd = block_is_atapi(n);
    if (!argp && req != ZBLK_DETACH && req != ZBLK_ATTACH)
        return -1;
    switch (req)
    {
    case ZBLK_INFO:
    {
        zblk_info_t *i = (zblk_info_t *)argp;
        memset(i, 0, sizeof(*i));
        if (cd)
        {
            uint32_t s = 0;
            if (atapi_capacity((uint8_t)n, &s) != ATA_SUCCESS)
                return -1;
            i->sectors = s;
            i->sector_size = 2048;
            i->kind = ZBLK_KIND_CD;
            strcpy(i->model, "ATAPI optical drive");
        }
        else
        {
            i->sectors = block_sectors(n);
            i->sector_size = 512;
            i->kind = ZBLK_KIND_DISK;
            block_name(n, i->model);
        }
        i->vol = vfs_drive_vol(n);
        vfs_drive_path(n, i->mount, sizeof(i->mount));
        return 0;
    }
    case ZBLK_RW:
    {
        zblk_rw_t *r = (zblk_rw_t *)argp;
        if (!r->buf || r->count == 0 || r->count > 128)
            return -1;
        uint8_t *b = (uint8_t *)r->buf;
        if (cd)
        {
            if (r->write || r->lba + r->count > 0xFFFFFFFFULL)
                return -1;
            for (uint32_t k = 0; k < r->count; k++)
                if (atapi_read_sectors((uint8_t)n, (uint32_t)r->lba + k, 1, b + (uint32_t)k * 2048) != ATA_SUCCESS)
                    return -1;
            return 0;
        }
        if (r->lba >= block_sectors(n) || r->count > block_sectors(n) - r->lba)
            return -1;
        uint32_t done = 0;
        while (done < r->count)
        {
            uint32_t c = r->count - done;
            if (c > 254)
                c = 254;
            ata_error_t e = r->write
                ? block_write((uint8_t)n, (uint32_t)r->lba + done, (uint8_t)c, b + (uint32_t)done * 512)
                : block_read((uint8_t)n, (uint32_t)r->lba + done, (uint8_t)c, b + (uint32_t)done * 512);
            if (e != ATA_SUCCESS)
                return -1;
            done += c;
        }
        return 0;
    }
    case ZBLK_DETACH:
        return vfs_detach_drive(n);
    case ZBLK_ATTACH:
        return vfs_attach_drive(n);
    }
    return -1;
}

#define BLK_IOCTL(n) \
    static int blk##n##_ioctl(unsigned long r, void *a) { return blk_ioctl(n, r, a); }

BLK_IOCTL(0)
BLK_IOCTL(1)
BLK_IOCTL(2)
BLK_IOCTL(3)
BLK_IOCTL(4)
BLK_IOCTL(5)
BLK_IOCTL(6)
BLK_IOCTL(7)
BLK_IOCTL(8)
BLK_IOCTL(9)
BLK_IOCTL(10)
BLK_IOCTL(11)

static int (*const blk_ioctls[BLOCK_DISK_COUNT])(unsigned long, void *) = {
    blk0_ioctl, blk1_ioctl, blk2_ioctl, blk3_ioctl, blk4_ioctl, blk5_ioctl,
    blk6_ioctl, blk7_ioctl, blk8_ioctl, blk9_ioctl, blk10_ioctl, blk11_ioctl
};
static const char *const hd_names[BLOCK_DISK_COUNT] = {
    "hd0", "hd1", "hd2", "hd3", "hd4", "hd5", "hd6", "hd7", "hd8", "hd9", "hd10", "hd11"
};
static const char *const sr_names[4] = {"sr0", "sr1", "sr2", "sr3"};

void blkdev_register_devfs(void)
{
    for (int n = 0; n < BLOCK_DISK_COUNT; n++)
    {
        if (block_exists(n))
            devfs_register(hd_names[n], 0, 0, blk_ioctls[n]);
        else if (block_is_atapi(n))
            devfs_register(sr_names[n], 0, 0, blk_ioctls[n]);
    }
}
