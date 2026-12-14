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
#include "../net/pci.h"
#include "../hpet.h"
#include "../../libk/core/mem.h"
#include "../../libk/string.h"
#include "../../libk/spinlock.h"
#include "../../libk/debug/log.h"

enum { AHCI_PORTS = 8, AHCI_DMA_SECTORS = PAGE_SIZE / 512 };
static struct ahci_disk {
    volatile uint32_t *port;
    uint64_t dma;
    spinlock_t lock;
    int failed;
} disks[AHCI_PORTS];
static unsigned used;

static int wait_clear(volatile uint32_t *reg, uint32_t mask)
{
    uint64_t start = hpet_monotonic_ns();
    for (unsigned i = 0; i < 16000000; ++i)
    {
        if (!(*reg & mask))
            return 0;
        if (!(i & 4095) && hpet_monotonic_ns() - start > 2000000000ULL)
            break;
        __asm__ volatile("pause");
    }
    return -1;
}

static int command(struct ahci_disk *disk, uint8_t opcode, uint32_t lba, unsigned count,
                   unsigned bytes, int write)
{
    volatile uint32_t *port = disk->port;
    if (disk->failed || wait_clear(&port[8], 0x88) || wait_clear(&port[14], 1))
        return -1;

    uint8_t *mem = (uint8_t *)(disk->dma + KERNEL_VIRT_OFFSET);
    uint32_t *header = (uint32_t *)mem;
    uint8_t *fis = mem + 1280;
    uint32_t *prd = (uint32_t *)(fis + 128);
    uint64_t table = disk->dma + 1280, buffer = disk->dma + PAGE_SIZE;
    memset(header, 0, 32);
    memset(fis, 0, 144);
    header[0] = 5 | (write ? 1u << 6 : 0) | (bytes ? 1u << 16 : 0);
    header[2] = (uint32_t)table;
    header[3] = table >> 32;
    if (bytes)
    {
        prd[0] = (uint32_t)buffer;
        prd[1] = buffer >> 32;
        prd[3] = bytes - 1;
    }
    fis[0] = 0x27;
    fis[1] = 0x80;
    fis[2] = opcode;
    if (opcode == 0x25 || opcode == 0x35)
    {
        fis[4] = lba;
        fis[5] = lba >> 8;
        fis[6] = lba >> 16;
        fis[7] = 0x40;
        fis[8] = lba >> 24;
        fis[12] = count;
        fis[13] = count >> 8;
    }

    port[4] = UINT32_MAX;
    port[12] = UINT32_MAX;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    port[14] = 1;
    if (wait_clear(&port[14], 1))
    {
        disk->failed = 1;
        return -1;
    }
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    return (port[4] & (1u << 30)) || (port[8] & 0x21) ? -1 : 0;
}

static int transfer(void *context, uint32_t lba, uint32_t count, void *data, int write)
{
    struct ahci_disk *disk = context;
    uint8_t *buffer = (uint8_t *)(disk->dma + PAGE_SIZE + KERNEL_VIRT_OFFSET);
    uint8_t *next = data;
    int result = 0;
    spinlock_acquire_raw(&disk->lock);
    while (count)
    {
        unsigned sectors = count > AHCI_DMA_SECTORS ? AHCI_DMA_SECTORS : count;
        unsigned bytes = sectors * 512;
        if (write)
            memcpy(buffer, next, bytes);
        if (command(disk, write ? 0x35 : 0x25, lba, sectors, bytes, write))
        {
            result = -1;
            break;
        }
        if (!write)
            memcpy(next, buffer, bytes);
        count -= sectors;
        lba += sectors;
        next += bytes;
    }
    spinlock_release_raw(&disk->lock);
    return result;
}

static int flush(void *context)
{
    struct ahci_disk *disk = context;
    spinlock_acquire_raw(&disk->lock);
    int result = command(disk, 0xea, 0, 0, 0, 0);
    spinlock_release_raw(&disk->lock);
    return result;
}

static int start_port(volatile uint32_t *port, int high_addresses)
{
    if ((port[10] & 0xf0f) != 0x103 || port[9] != 0x00000101 || used == AHCI_PORTS)
        return -1;
    port[6] &= ~1u;
    if (wait_clear(&port[6], 1u << 15))
        return -1;
    port[6] &= ~(1u << 4);
    if (wait_clear(&port[6], 1u << 14))
        return -1;

    uint64_t dma = alloc_pages(2);
    if (!dma)
        return -1;
    if (!high_addresses && dma + PAGE_SIZE * 2 > (1ULL << 32))
    {
        free_pages(dma, 2);
        return -1;
    }
    struct ahci_disk *disk = &disks[used++];
    disk->dma = dma;
    disk->port = port;
    spinlock_init(&disk->lock);
    memset((void *)(dma + KERNEL_VIRT_OFFSET), 0, PAGE_SIZE * 2);
    port[0] = (uint32_t)dma;
    port[1] = dma >> 32;
    port[2] = (uint32_t)(dma + 1024);
    port[3] = (dma + 1024) >> 32;
    port[5] = 0;
    port[6] |= (1u << 4) | 1u;
    if (command(disk, 0xec, 0, 0, 512, 0))
        return -1;

    const uint16_t *id = (const uint16_t *)(dma + PAGE_SIZE + KERNEL_VIRT_OFFSET);
    if (!(id[83] & (1u << 10)) ||
        ((id[106] & 0xd000) == 0x5000 && (id[117] != 256 || id[118])))
        return -1;
    uint64_t sectors = (uint64_t)id[100] | (uint64_t)id[101] << 16 |
                       (uint64_t)id[102] << 32 | (uint64_t)id[103] << 48;
    int index = block_register("SATA AHCI", sectors, disk, transfer, flush);
    if (index >= 0)
        log("AHCI: disk %d, %llu sectors", 4, 0, index, (unsigned long long)sectors);
    return index;
}

void ahci_init(void)
{
    for (pci_device_t *pci = pci_first_device(); pci; pci = pci_next_device(pci))
    {
        if (pci->class_code != 1 || pci->subclass != 6 || pci->prog_if != 1)
            continue;
        uint32_t bar = pci->bars[5];
        if (!bar || (bar & 1) || !(bar & ~15u))
            continue;
        pci_enable_memory_space(pci);
        volatile uint32_t *hba = map_mmio(bar & ~15u, 0x1100);
        if (!hba || hba[0] == UINT32_MAX)
            continue;
        if (hba[9] & 1)
        {
            hba[10] |= 2;
            if (wait_clear(&hba[10], 0x11))
                continue;
        }
        pci_enable_bus_mastering(pci);
        hba[1] = (hba[1] | (1u << 31)) & ~2u;
        pci->driver = "AHCI";
        uint32_t available = hba[3];
        for (unsigned i = 0; i < 32 && used < AHCI_PORTS; ++i)
            if (available & (1u << i))
                start_port(hba + 64 + i * 32, (hba[0] >> 31) != 0);
    }
}

/*
 * ──────────────────────────────────────────────
 * End of file
 *
 * Developed by Danila_Dev13
 * SneakDeak Technologies, 2026
 * ──────────────────────────────────────────────
 */
