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

#include "rtl8168.h"
#include "pci.h"
#include "../../libk/core/mem.h"
#include "../../libk/string.h"
#include "../../libk/debug/log.h"

enum { RING_SIZE = 16, BUFFER_SIZE = 2048 };
#define OWN (1u << 31)
#define END_OF_RING (1u << 30)
#define FIRST (1u << 29)
#define LAST (1u << 28)

struct rtl_descriptor {
    volatile uint32_t status;
    uint32_t options;
    uint64_t address;
};

static volatile uint8_t *registers;
static struct rtl_descriptor *rx, *tx;
static unsigned next_rx, next_tx;
static uint8_t station[6];

static void write32(unsigned offset, uint32_t value)
{
    *(volatile uint32_t *)(registers + offset) = value;
}

static void write16(unsigned offset, uint16_t value)
{
    *(volatile uint16_t *)(registers + offset) = value;
}

static void configure_ring(struct rtl_descriptor *ring, uint64_t buffers, int receive)
{
    for (unsigned i = 0; i < RING_SIZE; ++i)
    {
        ring[i].address = buffers + i * BUFFER_SIZE;
        ring[i].options = 0;
        ring[i].status = (i == RING_SIZE - 1 ? END_OF_RING : 0) |
                         (receive ? OWN | BUFFER_SIZE : 0);
    }
}

int rtl8168_init(void)
{
    pci_device_t *device = pci_find_device(0x10ec, 0x8168);
    if (!device)
        return -1;
    uint64_t address = 0;
    for (unsigned i = 0; i < 5; ++i)
    {
        uint32_t bar = device->bars[i];
        if ((bar & 1) || !(bar & ~15u))
            continue;
        address = bar & ~15u;
        if (pci_is_64bit_bar(bar))
            address |= (uint64_t)device->bars[i + 1] << 32;
        break;
    }
    if (!address)
        return -1;
    pci_enable_memory_space(device);
    registers = map_mmio(address, 256);
    if (!registers)
        return -1;
    uint32_t version = *(volatile uint32_t *)(registers + 0x40);
    if (((version >> 20) & 0x7c8) != 0x380)
    {
        log("RTL8168: MAC revision %x requires additional setup", 2, 0, version >> 20);
        registers = NULL;
        return -1;
    }

    write16(0x3c, 0);
    registers[0x37] = 0x10;
    unsigned tries = 1000000;
    while ((registers[0x37] & 0x10) && --tries)
        __asm__ volatile("pause");
    if (!tries)
        goto failed;
    unsigned nonzero = 0;
    for (unsigned i = 0; i < 6; ++i)
    {
        station[i] = registers[i];
        nonzero |= station[i];
    }
    if (!nonzero || (station[0] & 1))
        goto failed;

    unsigned pages = 1 + (RING_SIZE * BUFFER_SIZE * 2) / PAGE_SIZE;
    uint64_t dma = alloc_pages(pages);
    if (!dma)
        goto failed;
    if (dma + (uint64_t)pages * PAGE_SIZE > (1ULL << 32))
    {
        free_pages(dma, pages);
        goto failed;
    }
    struct rtl_descriptor *table = (struct rtl_descriptor *)(dma + KERNEL_VIRT_OFFSET);
    rx = table;
    tx = table + RING_SIZE;
    configure_ring(rx, dma + PAGE_SIZE, 1);
    configure_ring(tx, dma + PAGE_SIZE + RING_SIZE * BUFFER_SIZE, 0);
    pci_enable_bus_mastering(device);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    registers[0x50] = 0xc0;
    registers[0xec] = 0x3f;
    write16(0xe0, 0x0008);
    write16(0xda, BUFFER_SIZE);
    write32(0x4c, 0);
    write32(0x08, 0);
    write32(0x0c, 0);
    write32(0x44, (7 << 13) | (7 << 8) | 0x0a);
    write32(0x40, (3 << 24) | (7 << 8));
    write32(0xe4, (uint32_t)dma);
    write32(0xe8, 0);
    write32(0x20, (uint32_t)(dma + RING_SIZE * sizeof(*table)));
    write32(0x24, 0);
    registers[0x37] = 0x0c;
    registers[0x50] = 0;
    write16(0x3e, 0xffff);
    device->driver = "RTL8168B";
    return 0;

failed:
    memset(station, 0, sizeof(station));
    registers = NULL;
    return -1;
}

void rtl8168_get_mac_address(uint8_t mac[6])
{
    memcpy(mac, station, 6);
}

uint32_t rtl8168_link_up(void)
{
    return registers && (registers[0x6c] & 2);
}

int rtl8168_send_packet(void *data, size_t length)
{
    if (!registers || !length || length > 1514 || !rtl8168_link_up())
        return -1;
    struct rtl_descriptor *slot = &tx[next_tx];
    if (slot->status & OWN)
        return -1;
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    uint8_t *buffer = (uint8_t *)(slot->address + KERNEL_VIRT_OFFSET);
    memcpy(buffer, data, length);
    size_t wire = length < 60 ? 60 : length;
    if (wire > length)
        memset(buffer + length, 0, wire - length);
    slot->options = 0;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    slot->status = (next_tx == RING_SIZE - 1 ? END_OF_RING : 0) | OWN | FIRST | LAST | (uint32_t)wire;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    registers[0x38] = 0x40;
    next_tx = (next_tx + 1) % RING_SIZE;
    return (int)length;
}

int rtl8168_receive_packet(void *data, size_t capacity)
{
    if (!registers)
        return -1;
    for (unsigned i = 0; i < RING_SIZE; ++i)
    {
        struct rtl_descriptor *slot = &rx[next_rx];
        uint32_t status = slot->status;
        if (status & OWN)
            break;
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        unsigned length = status & 0x3fff;
        int valid = (status & (FIRST | LAST | (1u << 21))) == (FIRST | LAST) &&
                    length >= 18 && length <= BUFFER_SIZE && length - 4 <= capacity;
        if (valid)
            memcpy(data, (const void *)(slot->address + KERNEL_VIRT_OFFSET), length - 4);
        slot->options = 0;
        __atomic_thread_fence(__ATOMIC_RELEASE);
        slot->status = (next_rx == RING_SIZE - 1 ? END_OF_RING : 0) | OWN | BUFFER_SIZE;
        next_rx = (next_rx + 1) % RING_SIZE;
        if (valid)
            return (int)length - 4;
    }
    return -1;
}

/*
 * ──────────────────────────────────────────────
 * End of file
 *
 * Developed by Danila_Dev13
 * SneakDeak Technologies, 2026
 * ──────────────────────────────────────────────
 */
