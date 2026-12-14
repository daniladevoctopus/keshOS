/*
 * keshOS — Cookie
 * ──────────────────────────────────────────────
 * Author: Danila_Dev13
 * Email: dansensey13@gmail.com
 * Contact: daniladev13@gmail.com
 *
 * Copyright (c) 2026 SneakDeak Technologies
 * ──────────────────────────────────────────────
 */

#include "block.h"
#include "../usb/usb_msc.h"
#include "../../libk/string.h"

#define LEGACY_DISKS 4

static struct block_device {
    const char *name;
    uint32_t sectors;
    void *context;
    block_transfer_t transfer;
    block_flush_t flush;
} devices[BLOCK_DISK_COUNT - LEGACY_DISKS];

static unsigned registered;

int block_register(const char *name, uint64_t sectors, void *context,
                   block_transfer_t transfer, block_flush_t flush)
{
    if (!sectors || !transfer || registered == BLOCK_DISK_COUNT - LEGACY_DISKS)
        return -1;
    unsigned index = registered++;
    devices[index] = (struct block_device){
        name, sectors > UINT32_MAX ? UINT32_MAX : (uint32_t)sectors, context, transfer, flush
    };
    return LEGACY_DISKS + (int)index;
}

static int usb_transfer(void *context, uint32_t lba, uint32_t count, void *data, int write)
{
    int disk = (int)(uintptr_t)context;
    return write ? usb_msc_write(disk, lba, count, data) : usb_msc_read(disk, lba, count, data);
}

static int usb_flush(void *context)
{
    return usb_msc_sync((int)(uintptr_t)context);
}

void block_init(void)
{
    ahci_init();
    nvme_init();
    for (int i = 0; i < usb_msc_count(); ++i)
    {
        uint64_t sectors;
        uint32_t size;
        if (!usb_msc_geometry(i, &sectors, &size) && size == 512)
            block_register("USB Mass Storage", sectors, (void *)(uintptr_t)i, usb_transfer, usb_flush);
    }
}

static struct block_device *lookup(int disk)
{
    return disk >= LEGACY_DISKS && disk < LEGACY_DISKS + (int)registered ?
           &devices[disk - LEGACY_DISKS] : NULL;
}

int block_exists(int disk)
{
    return disk >= 0 && (disk < LEGACY_DISKS ? ata_drive_exists(disk) == ATA_SUCCESS : lookup(disk) != NULL);
}

int block_is_atapi(int disk)
{
    return disk >= 0 && disk < LEGACY_DISKS && ata_is_atapi(disk);
}

uint32_t block_sectors(int disk)
{
    if (disk >= 0 && disk < LEGACY_DISKS)
        return ata_sector_count((uint8_t)disk);
    struct block_device *device = lookup(disk);
    return device ? device->sectors : 0;
}

void block_name(int disk, char *name)
{
    struct block_device *device = lookup(disk);
    if (device)
        strcpy(name, device->name);
    else
        ata_drive_model((uint8_t)disk, name);
}

static ata_error_t transfer(int disk, uint32_t lba, uint8_t count, void *data, int write)
{
    if (!count || !data)
        return ATA_ERR_INVALID_PARAM;
    if (disk >= 0 && disk < LEGACY_DISKS)
    {
        if ((uint64_t)lba + count > 0x10000000ULL)
            return ATA_ERR_INVALID_PARAM;
        return write ? ata_write_sectors(disk, lba, count, data) : ata_read_sectors(disk, lba, count, data);
    }
    struct block_device *device = lookup(disk);
    if (!device || lba >= device->sectors || count > device->sectors - lba)
        return ATA_ERR_INVALID_PARAM;
    return device->transfer(device->context, lba, count, data, write) == 0 ? ATA_SUCCESS : ATA_ERR_DRIVE_FAULT;
}

ata_error_t block_read(int disk, uint32_t lba, uint8_t count, void *buffer)
{
    return transfer(disk, lba, count, buffer, 0);
}

ata_error_t block_write(int disk, uint32_t lba, uint8_t count, const void *buffer)
{
    return transfer(disk, lba, count, (void *)buffer, 1);
}

int block_sync(int disk)
{
    if (disk >= 0 && disk < LEGACY_DISKS)
        return ata_cache_flush(disk) == ATA_SUCCESS ? 0 : -1;
    struct block_device *device = lookup(disk);
    return device && device->flush ? device->flush(device->context) : -1;
}

/*
 * ──────────────────────────────────────────────
 * End of file
 *
 * Developed by Danila_Dev13
 * SneakDeak Technologies, 2026
 * ──────────────────────────────────────────────
 */
