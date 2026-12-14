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

#ifndef KESH_UTF8_H
#define KESH_UTF8_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

static inline uint32_t kesh_utf8_next(const char **cursor)
{
    const unsigned char *s = (const unsigned char *)*cursor;
    unsigned first = *s;
    if (first < 0x80) {
        if (first)
            ++*cursor;
        return first;
    }
    unsigned length = first < 0xe0 ? 2 : first < 0xf0 ? 3 : 4;
    if (first < 0xc2 || first > 0xf4) {
        ++*cursor;
        return 0xfffd;
    }
    uint32_t cp = first & (0x7f >> length);
    for (unsigned i = 1; i < length; ++i) {
        unsigned byte = s[i];
        if ((byte & 0xc0) != 0x80) {
            *cursor += i;
            return 0xfffd;
        }
        cp = cp * 64 + (byte & 63);
    }
    *cursor += length;
    if ((length == 3 && cp < 0x800) || (length == 4 && cp < 0x10000) ||
        (cp >= 0xd800 && cp <= 0xdfff) || cp > 0x10ffff)
        return 0xfffd;
    return cp;
}

static inline size_t kesh_utf8_encode(uint32_t cp, char out[4])
{
    if (!cp || (cp >= 0xd800 && cp <= 0xdfff) || cp > 0x10ffff)
        return 0;
    if (cp < 0x80) {
        out[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        out[0] = (char)(0xc0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 63));
        return 2;
    }
    unsigned length = cp < 0x10000 ? 3 : 4;
    for (unsigned i = length - 1; i; --i) {
        out[i] = (char)(0x80 | (cp & 63));
        cp >>= 6;
    }
    out[0] = (char)((length == 3 ? 0xe0 : 0xf0) | cp);
    return length;
}

static inline int kesh_utf8_append(char *text, size_t capacity, uint32_t cp)
{
    char bytes[4];
    size_t length = kesh_utf8_encode(cp, bytes), used = strlen(text);
    if (!length || used >= capacity || length >= capacity - used)
        return 0;
    memcpy(text + used, bytes, length);
    text[used + length] = 0;
    return 1;
}

static inline void kesh_utf8_backspace(char *text)
{
    size_t length = strlen(text);
    if (length) {
        do {
            --length;
        } while (length && ((unsigned char)text[length] & 0xc0) == 0x80);
        text[length] = 0;
    }
}

static inline uint32_t kesh_utf8_lower(uint32_t cp)
{
    if (cp >= 'A' && cp <= 'Z')
        return cp + 32;
    if (cp >= 0x410 && cp <= 0x42f)
        return cp + 32;
    if (cp >= 0x400 && cp <= 0x40f)
        return cp + 80;
    return cp == 0x490 ? 0x491 : cp;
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
