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

#ifndef KESHOS_ENTROPY_H
#define KESHOS_ENTROPY_H

#include <stdint.h>
#include <stddef.h>
#include "../string.h"

static inline int kernel_entropy(void *buffer, size_t length)
{
    if (!length)
        return 0;
    uint32_t a = 1, b, c, d;
    __asm__ volatile("cpuid" : "+a"(a), "=b"(b), "=c"(c), "=d"(d));
    if (!(c & (1U << 30)))
        return -5;
    uint8_t *out = buffer;
    for (size_t offset = 0; offset < length;)
    {
        uint64_t value;
        unsigned char ready = 0;
        for (unsigned attempt = 0; attempt < 32 && !ready; ++attempt)
            __asm__ volatile("rdrand %0" : "=r"(value), "=@ccc"(ready));
        if (!ready)
        {
            memset(buffer, 0, offset);
            return -5;
        }
        size_t chunk = length - offset;
        if (chunk > sizeof(value))
            chunk = sizeof(value);
        memcpy(out + offset, &value, chunk);
        offset += chunk;
    }
    return 0;
}

#endif

/*
 * ──────────────────────────────────────────────
 * End of file
 *
 * Developed by Danila_Dev13
 * SneakDeak Technologies, 2026
 * ──────────────────────────────────────────────
 */
