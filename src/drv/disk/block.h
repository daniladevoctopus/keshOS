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

#ifndef KESHOS_BLOCK_H
#define KESHOS_BLOCK_H

#include "ata.h"

#define BLOCK_DISK_COUNT 12

typedef int (*block_transfer_t)(void *, uint32_t, uint32_t, void *, int);
typedef int (*block_flush_t)(void *);

void block_init(void);
void ahci_init(void);
void nvme_init(void);
int block_register(const char *name, uint64_t sectors, void *context,
                   block_transfer_t transfer, block_flush_t flush);
int block_exists(int disk);
int block_is_atapi(int disk);
uint32_t block_sectors(int disk);
void block_name(int disk, char *name);
ata_error_t block_read(int disk, uint32_t lba, uint8_t count, void *buffer);
ata_error_t block_write(int disk, uint32_t lba, uint8_t count, const void *buffer);
int block_sync(int disk);

#endif

/*
 * ──────────────────────────────────────────────
 * End of file
 *
 * Developed by Danila_Dev13
 * SneakDeak Technologies, 2026
 * ──────────────────────────────────────────────
 */
