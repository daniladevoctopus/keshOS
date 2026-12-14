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

#ifndef KESHOS_ACCOUNT_STORE_HPP
#define KESHOS_ACCOUNT_STORE_HPP

#include "../../include/kesh_utf8.h"
#include <bearssl/bearssl.h>
#include <stddef.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>
#include <stdint.h>

namespace accounts {

constexpr char directory[] = "/etc/keshos";
constexpr char slot_paths[2][32] = {"/etc/keshos/accounts.0", "/etc/keshos/accounts.1"};
constexpr uint32_t rounds = 600000;
constexpr uint32_t first_uid = 1000;
constexpr unsigned capacity = 32;
constexpr size_t password_capacity = 129;

struct Record {
    uint32_t uid;
    uint32_t avatar_generation;
    uint8_t admin;
    char name[32];
    char display[64];
    uint8_t salt[16];
    uint8_t password_hash[32];
};

inline void avatar_path(const Record &entry, char (&path)[64])
{
    if (entry.avatar_generation)
        snprintf(path, sizeof(path), "/etc/keshos/avatar-%u-%u.png", entry.uid, entry.avatar_generation);
    else
        strcpy(path, "/etc/keshos/default-avatar.png");
}

struct Database {
    char magic[8];
    uint32_t generation;
    uint32_t next_uid;
    Record records[capacity];
    uint8_t checksum[32];
};

inline void wipe(void *memory, size_t size)
{
    auto *bytes = static_cast<volatile uint8_t *>(memory);
    while (size--)
        *bytes++ = 0;
}

inline bool equal_bytes(const uint8_t *first, const uint8_t *second, size_t size)
{
    unsigned difference = 0;
    for (size_t i = 0; i < size; ++i)
        difference |= first[i] ^ second[i];
    return difference == 0;
}

inline bool login_name(const char *name)
{
    const size_t count = strnlen(name, 32);
    if (!count || count >= 32)
        return false;
    for (size_t i = 0; i < count; ++i) {
        const char c = name[i];
        if (!((c >= 'a' && c <= 'z') || (i && ((c >= '0' && c <= '9') || c == '_'))))
            return false;
    }
    return true;
}

inline bool display_name(const char *name)
{
    size_t size = strnlen(name, 64);
    if (!size || size >= 64)
        return false;
    for (const char *p = name; *p;) {
        uint32_t cp = kesh_utf8_next(&p);
        if (cp == 0xfffd || cp < 32 || (cp >= 127 && cp < 160))
            return false;
    }
    return true;
}

inline bool hardware_random(uint8_t salt[16])
{
    uint32_t a = 1, b, c, d;
    asm volatile("cpuid" : "+a"(a), "=b"(b), "=c"(c), "=d"(d));
    if (!(c & (1u << 30)))
        return false;
    for (unsigned i = 0; i < 2; ++i) {
        uint64_t value = 0;
        unsigned char available = 0;
        for (unsigned tries = 0; tries < 32 && !available; ++tries)
            asm volatile("rdrand %0" : "=r"(value), "=@ccc"(available));
        if (!available) {
            wipe(salt, 16);
            return false;
        }
        memcpy(salt + i * sizeof(value), &value, sizeof(value));
        wipe(&value, sizeof(value));
    }
    return true;
}

inline void derive(const char *password, const uint8_t salt[16], uint8_t result[32])
{
    br_hmac_key_context key;
    br_hmac_context hmac;
    uint8_t material[20] = {};
    uint8_t round[32];
    memcpy(material, salt, 16);
    material[19] = 1;
    br_hmac_key_init(&key, &br_sha256_vtable, password, strlen(password));
    br_hmac_init(&hmac, &key, sizeof(round));
    br_hmac_update(&hmac, material, sizeof(material));
    br_hmac_out(&hmac, round);
    memcpy(result, round, sizeof(round));
    for (uint32_t i = 1; i < rounds; ++i) {
        br_hmac_init(&hmac, &key, sizeof(round));
        br_hmac_update(&hmac, round, sizeof(round));
        br_hmac_out(&hmac, round);
        for (unsigned j = 0; j < sizeof(round); ++j)
            result[j] ^= round[j];
    }
    wipe(&key, sizeof(key));
    wipe(&hmac, sizeof(hmac));
    wipe(round, sizeof(round));
}

inline bool password_line(const char *prompt, char value[password_capacity])
{
    termios saved;
    bool terminal = isatty(STDIN_FILENO);
    if (terminal) {
        if (tcgetattr(STDIN_FILENO, &saved) < 0)
            return false;
        termios hidden = saved;
        hidden.c_lflag &= ~ECHO;
        if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &hidden) < 0)
            return false;
        fputs(prompt, stderr);
    }
    bool complete = fgets(value, password_capacity, stdin) != nullptr;
    if (terminal) {
        if (tcsetattr(STDIN_FILENO, TCSANOW, &saved) < 0)
            complete = false;
        fputc('\n', stderr);
    }
    size_t length = strnlen(value, password_capacity);
    if (!complete || !length || value[length - 1] != '\n') {
        wipe(value, password_capacity);
        return false;
    }
    value[length - 1] = 0;
    return true;
}

inline void digest(const Database &data, uint8_t checksum[32])
{
    br_sha256_context hash;
    br_sha256_init(&hash);
    br_sha256_update(&hash, &data, offsetof(Database, checksum));
    br_sha256_out(&hash, checksum);
}

inline bool valid(const Database &data)
{
    if (memcmp(data.magic, "KESHAC1", sizeof(data.magic)) || !data.generation ||
        data.next_uid < first_uid)
        return false;
    uint8_t checksum[32];
    digest(data, checksum);
    if (!equal_bytes(checksum, data.checksum, sizeof(checksum)))
        return false;

    unsigned admins = 0;
    for (unsigned i = 0; i < capacity; ++i) {
        const Record &entry = data.records[i];
        if (!entry.uid)
            continue;
        if (entry.uid < first_uid || entry.uid >= data.next_uid || entry.admin > 1 ||
            entry.avatar_generation > data.generation ||
            !login_name(entry.name) || !display_name(entry.display))
            return false;
        admins += entry.admin;
        for (unsigned j = 0; j < i; ++j) {
            const Record &prior = data.records[j];
            if (prior.uid && (prior.uid == entry.uid || !strcmp(prior.name, entry.name)))
                return false;
        }
    }
    return admins > 0;
}

inline bool transfer(int fd, void *buffer, size_t length, bool writing)
{
    auto *bytes = static_cast<unsigned char *>(buffer);
    while (length) {
        ssize_t count = writing ? write(fd, bytes, length) : read(fd, bytes, length);
        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0)
            return false;
        bytes += count;
        length -= static_cast<size_t>(count);
    }
    return true;
}

class Store {
public:
    Database data = {};
    int active = -1;

    bool load()
    {
        bool found = false;
        for (int slot = 0; slot < 2; ++slot) {
            int fd = open(slot_paths[slot], O_RDONLY);
            if (fd < 0) {
                if (errno != ENOENT)
                    return false;
                continue;
            }
            found = true;
            Database candidate;
            char extra;
            bool ok = transfer(fd, &candidate, sizeof(candidate), false) &&
                      read(fd, &extra, 1) == 0 && valid(candidate);
            close(fd);
            if (!ok)
                continue;
            if (active >= 0 && candidate.generation == data.generation &&
                !equal_bytes(candidate.checksum, data.checksum, 32))
                return false;
            if (active < 0 || candidate.generation > data.generation) {
                data = candidate;
                active = slot;
            }
        }
        if (active >= 0)
            return true;
        if (found)
            return false;
        memcpy(data.magic, "KESHAC1", 8);
        data.next_uid = first_uid;
        return true;
    }

    bool save()
    {
        if (data.generation == UINT32_MAX)
            return false;
        ++data.generation;
        digest(data, data.checksum);
        if (!valid(data))
            return false;
        int next = active == 0 ? 1 : 0;
        int fd = open(slot_paths[next], O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (fd < 0)
            return false;
        bool ok = transfer(fd, &data, sizeof(data), true) && fsync(fd) == 0;
        if (close(fd) != 0)
            ok = false;
        return ok;
    }

    Record *find(const char *name)
    {
        for (Record &entry : data.records)
            if (entry.uid && strcmp(entry.name, name) == 0)
                return &entry;
        return nullptr;
    }

    unsigned admin_count() const
    {
        unsigned count = 0;
        for (const Record &entry : data.records)
            if (entry.uid)
                count += entry.admin;
        return count;
    }
};

class WriteLock {
public:
    bool acquire()
    {
        if (mkdir(directory, 0700) < 0 && errno != EEXIST)
            return false;
        held = mkdir("/etc/keshos/accounts.lock", 0700) == 0;
        return held;
    }

    ~WriteLock()
    {
        if (held)
            rmdir("/etc/keshos/accounts.lock");
    }

private:
    bool held = false;
};

inline const char *commit_new(Store &store, Record &entry)
{
    if (!login_name(entry.name) || store.find(entry.name) || store.data.next_uid == UINT32_MAX)
        return "Account name or ID unavailable.";
    if (!store.admin_count() && !entry.admin)
        return "Create the first account as an administrator.";
    Record *slot = nullptr;
    for (Record &record : store.data.records) {
        if (!record.uid) {
            slot = &record;
            break;
        }
    }
    if (!slot)
        return "Account limit reached.";
    if (mkdir("/home", 0755) != 0 && errno != EEXIST)
        return "Unable to create /home.";
    char path[64];
    snprintf(path, sizeof(path), "/home/%s", entry.name);
    if (mkdir(path, 0700) != 0)
        return "Home directory unavailable. Existing home data was preserved.";
    entry.uid = store.data.next_uid++;
    *slot = entry;
    if (!store.save())
        return "Account state could not be committed. The reserved home was preserved.";
    return nullptr;
}

inline bool password_matches(Store &store, const char *name, const char *password)
{
    const Record *record = store.find(name);
    const Record missing = {};
    const Record &entry = record ? *record : missing;
    uint8_t result[32];
    derive(password, entry.salt, result);
    bool matches = equal_bytes(result, entry.password_hash, sizeof(result));
    wipe(result, sizeof(result));
    return matches && record;
}

inline bool authenticate(Store &store, const char *name)
{
    char password[password_capacity] = {};
    if (!password_line("Password: ", password))
        return false;
    bool matches = password_matches(store, name, password);
    wipe(password, sizeof(password));
    return matches;
}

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
