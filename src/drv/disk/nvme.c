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

enum { NVME_CONTROLLERS = 2, NVME_NAMESPACES = 8, NVME_DEPTH = 16 };
struct nvme_queue {
    uint64_t sq, cq;
    unsigned tail, head, phase;
    uint16_t next_id;
};
struct nvme_controller {
    volatile uint8_t *regs;
    unsigned stride;
    uint64_t buffer;
    struct nvme_queue queues[2];
    spinlock_t lock;
    int failed;
};
struct nvme_disk {
    struct nvme_controller *controller;
    uint32_t nsid;
};
static struct nvme_controller controllers[NVME_CONTROLLERS];
static struct nvme_disk namespaces[NVME_NAMESPACES];
static unsigned controller_count, namespace_count;

static volatile uint32_t *reg(struct nvme_controller *ctrl, unsigned offset)
{
    return (volatile uint32_t *)(ctrl->regs + offset);
}

static void write64(struct nvme_controller *ctrl, unsigned offset, uint64_t value)
{
    *reg(ctrl, offset) = (uint32_t)value;
    *reg(ctrl, offset + 4) = value >> 32;
}

static int wait_ready(struct nvme_controller *ctrl, unsigned ready)
{
    uint64_t start = hpet_monotonic_ns();
    for (unsigned i = 0; i < 16000000; ++i)
    {
        uint32_t status = *reg(ctrl, 0x1c);
        if (status & 2)
            break;
        if ((status & 1) == ready)
            return 0;
        if (!(i & 4095) && hpet_monotonic_ns() - start > 4000000000ULL)
            break;
        __asm__ volatile("pause");
    }
    return -1;
}

static int submit(struct nvme_controller *ctrl, unsigned qid, uint8_t opcode,
                  uint32_t nsid, uint64_t buffer, uint32_t d10, uint32_t d11, uint32_t d12)
{
    if (ctrl->failed)
        return -1;
    struct nvme_queue *q = &ctrl->queues[qid];
    uint32_t *sqe = (uint32_t *)(q->sq + KERNEL_VIRT_OFFSET) + q->tail * 16;
    volatile uint32_t *cqe = (volatile uint32_t *)(q->cq + KERNEL_VIRT_OFFSET) + q->head * 4;
    unsigned id = q->next_id++;
    memset(sqe, 0, 64);
    sqe[0] = opcode | id << 16;
    sqe[1] = nsid;
    sqe[6] = (uint32_t)buffer;
    sqe[7] = buffer >> 32;
    sqe[10] = d10;
    sqe[11] = d11;
    sqe[12] = d12;
    q->tail = (q->tail + 1) % NVME_DEPTH;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    *reg(ctrl, 0x1000 + (qid * 2) * ctrl->stride) = q->tail;
    uint64_t start = hpet_monotonic_ns();
    for (unsigned i = 0; i < 16000000; ++i)
    {
        uint32_t completion = cqe[3];
        if (((completion >> 16) & 1) == q->phase)
        {
            __atomic_thread_fence(__ATOMIC_ACQUIRE);
            uint16_t queue = cqe[2] >> 16;
            if ((uint16_t)completion != id || queue != qid)
                break;
            q->head = (q->head + 1) % NVME_DEPTH;
            if (!q->head)
                q->phase ^= 1;
            *reg(ctrl, 0x1000 + (qid * 2 + 1) * ctrl->stride) = q->head;
            return completion >> 17 ? -1 : 0;
        }
        if (!(i & 4095) && ((*reg(ctrl, 0x1c) & 2) ||
                            hpet_monotonic_ns() - start > 4000000000ULL))
            break;
        __asm__ volatile("pause");
    }
    ctrl->failed = 1;
    return -1;
}

static int transfer(void *context, uint32_t lba, uint32_t count, void *data, int write)
{
    struct nvme_disk *disk = context;
    struct nvme_controller *ctrl = disk->controller;
    uint8_t *buffer = (uint8_t *)(ctrl->buffer + KERNEL_VIRT_OFFSET);
    uint8_t *next = data;
    int result = 0;
    spinlock_acquire_raw(&ctrl->lock);
    while (count)
    {
        unsigned sectors = count > PAGE_SIZE / 512 ? PAGE_SIZE / 512 : count;
        unsigned bytes = sectors * 512;
        if (write)
            memcpy(buffer, next, bytes);
        if (submit(ctrl, 1, write ? 1 : 2, disk->nsid, ctrl->buffer, lba, 0, sectors - 1))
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
    spinlock_release_raw(&ctrl->lock);
    return result;
}

static int flush(void *context)
{
    struct nvme_disk *disk = context;
    struct nvme_controller *ctrl = disk->controller;
    spinlock_acquire_raw(&ctrl->lock);
    int result = submit(ctrl, 1, 0, disk->nsid, 0, 0, 0, 0);
    spinlock_release_raw(&ctrl->lock);
    return result;
}

static void identify_namespaces(struct nvme_controller *ctrl)
{
    uint32_t ids[NVME_NAMESPACES];
    if (submit(ctrl, 0, 6, 0, ctrl->buffer, 2, 0, 0))
        return;
    memcpy(ids, (const void *)(ctrl->buffer + KERNEL_VIRT_OFFSET), sizeof(ids));
    for (unsigned i = 0; i < NVME_NAMESPACES && ids[i] && namespace_count < NVME_NAMESPACES; ++i)
    {
        if (submit(ctrl, 0, 6, ids[i], ctrl->buffer, 0, 0, 0))
            continue;
        const uint8_t *id = (const uint8_t *)(ctrl->buffer + KERNEL_VIRT_OFFSET);
        unsigned format = (id[26] & 15) | ((id[26] & 0x60) >> 1);
        if (format >= 64 || format > id[25] || id[128 + format * 4] ||
            id[129 + format * 4] || id[130 + format * 4] != 9 || (id[29] & 7))
            continue;
        uint64_t sectors;
        memcpy(&sectors, id, sizeof(sectors));
        struct nvme_disk *disk = &namespaces[namespace_count];
        *disk = (struct nvme_disk){ctrl, ids[i]};
        int index = block_register("NVMe", sectors, disk, transfer, flush);
        if (index >= 0)
        {
            ++namespace_count;
            log("NVMe: namespace %u, disk %d, %llu sectors", 4, 0, ids[i], index,
                (unsigned long long)sectors);
        }
    }
}

static void start_controller(pci_device_t *pci)
{
    uint64_t address = pci->bars[0] & ~15u;
    if (pci_is_64bit_bar(pci->bars[0]))
        address |= (uint64_t)pci->bars[1] << 32;
    if (!address || (pci->bars[0] & 1))
        return;
    pci_enable_memory_space(pci);
    struct nvme_controller *ctrl = &controllers[controller_count];
    ctrl->regs = map_mmio(address, 0x4000);
    if (!ctrl->regs)
        return;
    uint32_t cap = *reg(ctrl, 0), capabilities = *reg(ctrl, 4);
    if ((cap & 0xffff) < NVME_DEPTH - 1 || !(capabilities & (1u << 5)) ||
        (capabilities & 0xf0000) || (capabilities & 15) > 7)
        return;

    ctrl->stride = 4u << (capabilities & 15);
    *reg(ctrl, 0x14) &= ~1u;
    if (wait_ready(ctrl, 0))
        return;
    uint64_t pages = alloc_pages(5);
    if (!pages)
        return;
    ++controller_count;
    memset((void *)(pages + KERNEL_VIRT_OFFSET), 0, PAGE_SIZE * 5);
    ctrl->queues[0] = (struct nvme_queue){.sq = pages, .cq = pages + PAGE_SIZE, .phase = 1};
    ctrl->queues[1] = (struct nvme_queue){
        .sq = pages + PAGE_SIZE * 2, .cq = pages + PAGE_SIZE * 3, .phase = 1
    };
    ctrl->buffer = pages + PAGE_SIZE * 4;
    spinlock_init(&ctrl->lock);
    pci_enable_bus_mastering(pci);
    *reg(ctrl, 0xc) = UINT32_MAX;
    *reg(ctrl, 0x24) = (NVME_DEPTH - 1) | ((NVME_DEPTH - 1) << 16);
    write64(ctrl, 0x28, ctrl->queues[0].sq);
    write64(ctrl, 0x30, ctrl->queues[0].cq);
    *reg(ctrl, 0x14) = (4u << 20) | (6u << 16) | 1u;
    if (wait_ready(ctrl, 1))
        return;
    uint32_t queue = ((NVME_DEPTH - 1) << 16) | 1;
    if (submit(ctrl, 0, 5, 0, ctrl->queues[1].cq, queue, 1, 0) ||
        submit(ctrl, 0, 1, 0, ctrl->queues[1].sq, queue, (1u << 16) | 1u, 0))
        return;
    pci->driver = "NVMe";
    identify_namespaces(ctrl);
}

void nvme_init(void)
{
    for (pci_device_t *pci = pci_first_device(); pci && controller_count < NVME_CONTROLLERS;
         pci = pci_next_device(pci))
        if (pci->class_code == 1 && pci->subclass == 8 && pci->prog_if == 2)
            start_controller(pci);
}

/*
 * ──────────────────────────────────────────────
 * End of file
 *
 * Developed by Danila_Dev13
 * SneakDeak Technologies, 2026
 * ──────────────────────────────────────────────
 */
