/**
 * 
 * @file : /src/drv/pit.c
 * @brief : PIT timer - IRQ0 fallback tick source when HPET is unavailable.
 * 
 * This file is a part of the Zen (ZenOS)
 * Operating System, and is released under
 * the terms of the MIT Licensing : Read
 * LICENSE at the root of the repository.
 * 
 * @copyright (c) 2026
 * @author : Rishies2010
 * 
 */

#include <stdint.h>
#include "pit.h"
#include "hpet.h"
#include "../cpu/isr.h"
#include "../libk/ports.h"
#include "../libk/spinlock.h"
#include "../libk/debug/log.h"

#define PIT_CH0_DATA 0x40
#define PIT_CH2_DATA 0x42
#define PIT_CMD      0x43
#define PIT_BASE_HZ  1193182U
#define PIT_GATE_PORT 0x61
#define PIT_CH2_OUT   0x20

static spinlock_t pit_calibration_lock;

int pit_wait_10ms(void)
{
    const uint16_t count = PIT_BASE_HZ / 100;
    uint64_t flags = spinlock_acquire_irqsave(&pit_calibration_lock);
    uint8_t gate = inportb(PIT_GATE_PORT);
    outportb(PIT_GATE_PORT, gate & ~3u);
    outportb(PIT_CMD, 0xb0);
    outportb(PIT_CH2_DATA, (uint8_t)count);
    outportb(PIT_CH2_DATA, count >> 8);
    outportb(PIT_GATE_PORT, (gate & ~2u) | 1u);

    unsigned int polls = 0;
    while (polls < 100000 && !(inportb(PIT_GATE_PORT) & PIT_CH2_OUT))
        ++polls;

    outportb(PIT_GATE_PORT, gate);
    spinlock_release_irqrestore(&pit_calibration_lock, flags);
    return polls < 100000;
}

static void pit_handler(registers_t *r)
{
    (void)r;
    hpet_ticks++;
}

void pit_init(uint32_t frequency_hz)
{
    if (!frequency_hz)
        return;
    spinlock_init(&pit_calibration_lock);

    uint32_t divisor = PIT_BASE_HZ / frequency_hz;
    if (!divisor)
        divisor = 1;
    if (divisor > 65535)
        divisor = 65535;

    outportb(PIT_CMD, 0x36);
    outportb(PIT_CH0_DATA, (uint8_t)(divisor & 0xFF));
    outportb(PIT_CH0_DATA, (uint8_t)((divisor >> 8) & 0xFF));

    register_interrupt_handler(TIMER_IRQ_VECTOR, pit_handler, "PIT Timer");

    hpet_set_freq_hz(PIT_BASE_HZ / divisor);

    log("PIT Initialized (HPET fallback).", 4, 0);
}
