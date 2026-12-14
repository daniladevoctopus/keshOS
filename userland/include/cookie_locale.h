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

#ifndef COOKIE_LOCALE_H
#define COOKIE_LOCALE_H

#ifdef __cplusplus
extern "C" {
#endif

enum cookie_language { COOKIE_EN, COOKIE_UK, COOKIE_RU, COOKIE_LANGUAGE_COUNT };
extern const char *const cookie_language_names[COOKIE_LANGUAGE_COUNT];
extern const char *const cookie_language_codes[COOKIE_LANGUAGE_COUNT];

int cookie_locale_get(void);
void cookie_locale_set(int language);
void cookie_locale_init(void);
int cookie_locale_from_code(const char *code);
int cookie_locale_for_account(const char *name);
int cookie_locale_save(int language);
const char *cookie_tr(const char *english);

#ifdef __cplusplus
}
#endif

#ifdef COOKIE_LOCALE_DEFINE

#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "../userlib.h"

const char *const cookie_language_names[COOKIE_LANGUAGE_COUNT] = {"English", "Українська", "Русский"};
const char *const cookie_language_codes[COOKIE_LANGUAGE_COUNT] = {"en", "uk", "ru"};

static int cookie_language;
static char cookie_catalog[98304];
static uint32_t cookie_entries[1024];
static int cookie_catalog_loaded;

static uint32_t cookie_hash(const char *str)
{
    uint32_t hash = 2166136261u;
    while (*str)
        hash = (hash ^ (unsigned char)*str++) * 16777619u;
    return hash;
}

static void cookie_catalog_load(void)
{
    cookie_catalog_loaded = 1;
    FILE *fp = fopen("/usr/share/keshos/locales.tsv", "rb");
    if (!fp)
        return;
    size_t size = fread(cookie_catalog, 1, sizeof(cookie_catalog) - 1, fp);
    int complete = !ferror(fp) && feof(fp);
    fclose(fp);
    if (!complete)
        return;
    cookie_catalog[size] = 0;
    for (char *entry = cookie_catalog; *entry;) {
        char *end = strchr(entry, '\n');
        if (!end)
            break;
        *end = 0;
        char *uk = strchr(entry, '\t');
        char *ru = uk ? strchr(uk + 1, '\t') : NULL;
        if (*entry != '#' && uk && ru && uk[1] && ru[1] && !strchr(ru + 1, '\t')) {
            *uk = *ru = 0;
            uint32_t hash = cookie_hash(entry);
            for (unsigned i = 0; i < sizeof(cookie_entries) / sizeof(*cookie_entries); ++i) {
                uint32_t *slot = &cookie_entries[(hash + i) & 1023u];
                if (!*slot) {
                    *slot = (uint32_t)(entry - cookie_catalog) + 1;
                    break;
                }
            }
        }
        entry = end + 1;
    }
}

int cookie_locale_get(void)
{
    return cookie_language;
}

void cookie_locale_set(int language)
{
    cookie_language = language >= COOKIE_EN && language < COOKIE_LANGUAGE_COUNT ? language : COOKIE_EN;
    if (cookie_language != COOKIE_EN && !cookie_catalog_loaded)
        cookie_catalog_load();
}

int cookie_locale_from_code(const char *code)
{
    for (int i = 0; i < COOKIE_LANGUAGE_COUNT; ++i)
        if (!strcmp(code, cookie_language_codes[i]))
            return i;
    return -1;
}

static int cookie_locale_read(const char *home)
{
    char path[96], code[4] = {0};
    if (snprintf(path, sizeof(path), "%s/.cookie-language", home) >= (int)sizeof(path))
        return COOKIE_EN;
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return COOKIE_EN;
    ssize_t size = read(fd, code, sizeof(code));
    close(fd);
    int language = size == 3 && code[2] == '\n' ? (code[2] = 0, cookie_locale_from_code(code)) : -1;
    return language < 0 ? COOKIE_EN : language;
}

int cookie_locale_for_account(const char *name)
{
    char home[48];
    size_t length = name ? strnlen(name, 32) : 0;
    if (!length || length >= 32 || strspn(name, "abcdefghijklmnopqrstuvwxyz0123456789_") != length)
        return COOKIE_EN;
    snprintf(home, sizeof(home), "/home/%s", name);
    return cookie_locale_read(home);
}

void cookie_locale_init(void)
{
    char home[48];
    cookie_locale_set(!zen_account_home(home, sizeof(home)) ? cookie_locale_read(home) : COOKIE_EN);
}

int cookie_locale_save(int language)
{
    char home[48], path[96], stage[96], code[4];
    if (language < COOKIE_EN || language >= COOKIE_LANGUAGE_COUNT ||
        zen_account_home(home, sizeof(home)))
        return -1;
    snprintf(path, sizeof(path), "%s/.cookie-language", home);
    snprintf(stage, sizeof(stage), "%s/.cookie-language.XXXXXX", home);
    snprintf(code, sizeof(code), "%s\n", cookie_language_codes[language]);
    int fd = mkstemp(stage);
    if (fd < 0)
        return -1;
    int written = write(fd, code, 3) == 3;
    int closed = close(fd) == 0;
    if (!written || !closed || rename(stage, path)) {
        unlink(stage);
        return -1;
    }
    cookie_locale_set(language);
    return 0;
}

const char *cookie_tr(const char *english)
{
    if (cookie_language == COOKIE_EN || !cookie_catalog_loaded)
        return english;
    uint32_t hash = cookie_hash(english);
    for (unsigned i = 0; i < sizeof(cookie_entries) / sizeof(*cookie_entries); ++i) {
        uint32_t offset = cookie_entries[(hash + i) & 1023u];
        if (!offset)
            break;
        const char *entry = cookie_catalog + offset - 1;
        if (!strcmp(entry, english)) {
            const char *uk = entry + strlen(entry) + 1;
            return cookie_language == COOKIE_UK ? uk : uk + strlen(uk) + 1;
        }
    }
    return english;
}

#endif
#endif

/*
 * ──────────────────────────────────────────────
 * End of file
 *
 * Developed by Danila_Dev13
 * SneakDeak Technologies, 2026
 * ──────────────────────────────────────────────
 */
