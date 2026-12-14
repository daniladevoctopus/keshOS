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

#ifndef KPM_FORMAT_HPP
#define KPM_FORMAT_HPP

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>

namespace kpm {

constexpr unsigned max_packages = 128;
constexpr unsigned max_dependencies = 16;
constexpr unsigned max_files = 64;
constexpr size_t max_index = 512 * 1024;
constexpr size_t max_archive = 16 * 1024 * 1024;
constexpr size_t max_manifest = 32 * 1024;
constexpr unsigned max_tokens = 12000;

struct Blob {
    unsigned char *data = nullptr;
    size_t size = 0, capacity = 0;
    ~Blob() { free(data); }
    Blob() = default;
    Blob(const Blob &) = delete;
    Blob &operator=(const Blob &) = delete;

    bool append(const void *src, size_t count, size_t limit) {
        if (count > limit - size) return false;
        if (!count) return true;
        if (size + count > capacity) {
            size_t want = capacity ? capacity : 4096;
            while (want < size + count) want *= 2;
            if (want > limit) want = limit;
            void *p = realloc(data, want);
            if (!p) return false;
            data = static_cast<unsigned char *>(p);
            capacity = want;
        }
        memcpy(data + size, src, count);
        size += count;
        return true;
    }
};

struct Token {
    const char *data;
    unsigned len, next, count;
    char type;
};

struct Json {
    Token *tokens = nullptr;
    const char *p = nullptr, *end = nullptr;
    unsigned used = 1;
    ~Json() { free(tokens); }

    void space() {
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) ++p;
    }

    bool parse(const void *data, size_t length) {
        if (!length) return false;
        p = static_cast<const char *>(data);
        end = p + length;
        tokens = static_cast<Token *>(calloc(max_tokens, sizeof(Token)));
        if (!tokens || !value(0)) return false;
        space();
        return p == end && tokens[1].type == '{';
    }

    bool value(unsigned depth) {
        space();
        if (depth > 8 || p == end || used == max_tokens) return false;
        Token &t = tokens[used++];
        t.type = *p;
        t.data = p;
        if (*p == '{' || *p == '[') {
            bool object = *p++ == '{';
            char close = object ? '}' : ']';
            space();
            if (p < end && *p != close) {
                while (true) {
                    unsigned key = used;
                    if (!value(depth + 1)) return false;
                    if (object) {
                        space();
                        if (tokens[key].type != '"' || p == end || *p++ != ':') return false;
                        if (!value(depth + 1)) return false;
                    }
                    ++t.count;
                    space();
                    if (p == end || *p != ',') break;
                    ++p;
                }
            }
            if (p == end || *p++ != close) return false;
        } else if (*p == '"') {
            t.data = ++p;
            while (p < end && *p != '"') {
                if (*p < ' ' || *p > '~' || *p == '\\') return false;
                ++p;
            }
            if (p == end) return false;
            t.len = p++ - t.data;
        } else if (*p >= '0' && *p <= '9') {
            t.type = '0';
            if (*p++ != '0')
                while (p < end && *p >= '0' && *p <= '9') ++p;
            t.len = p - t.data;
        } else {
            return false;
        }
        t.next = used;
        return true;
    }

    bool eq(unsigned id, const char *s) const {
        return id && tokens[id].type == '"' && strlen(s) == tokens[id].len &&
               memcmp(tokens[id].data, s, tokens[id].len) == 0;
    }

    unsigned field(unsigned id, const char *name) const {
        if (!id || tokens[id].type != '{') return 0;
        unsigned match = 0;
        for (unsigned i = id + 1; i < tokens[id].next; i = tokens[i + 1].next) {
            if (eq(i, name)) {
                if (match) return 0;
                match = i + 1;
            }
        }
        return match;
    }

    template <size_t N> bool string(unsigned id, char (&out)[N]) const {
        if (!id || tokens[id].type != '"' || tokens[id].len >= N) return false;
        memcpy(out, tokens[id].data, tokens[id].len);
        out[tokens[id].len] = 0;
        return true;
    }

    bool number(unsigned id, uint32_t &out) const {
        if (!id || tokens[id].type != '0' || tokens[id].len > 10) return false;
        uint64_t value = 0;
        for (unsigned i = 0; i < tokens[id].len; ++i)
            value = value * 10 + (tokens[id].data[i] - '0');
        if (value > UINT32_MAX) return false;
        out = value;
        return true;
    }
};

bool lower_or_digit(char c) {
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
}

bool name_ok(const char *s) {
    if (!lower_or_digit(*s)) return false;
    for (++s; *s; ++s)
        if (!lower_or_digit(*s) && *s != '-') return false;
    return true;
}

bool version(const char *s, uint32_t *v) {
    for (unsigned i = 0; i < 3; ++i) {
        if (*s < '0' || *s > '9' || (*s == '0' && s[1] >= '0' && s[1] <= '9')) return false;
        uint64_t value = 0;
        while (*s >= '0' && *s <= '9') {
            value = value * 10 + (*s++ - '0');
            if (value > UINT32_MAX) return false;
        }
        v[i] = value;
        if (*s++ != (i == 2 ? '\0' : '.')) return false;
    }
    return true;
}

int compare(const char *a, const char *b) {
    uint32_t x[3], y[3];
    if (!version(a, x) || !version(b, y)) return 0;
    for (unsigned i = 0; i < 3; ++i)
        if (x[i] != y[i]) return x[i] < y[i] ? -1 : 1;
    return 0;
}

int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

bool unhex(const char *s, size_t length, unsigned char *out) {
    if (length % 2) return false;
    for (size_t i = 0; i < length; i += 2) {
        int a = hex_digit(s[i]), b = hex_digit(s[i + 1]);
        if (a < 0 || b < 0) return false;
        out[i / 2] = (a << 4) | b;
    }
    return true;
}

struct Dependency {
    char name[48], minimum[36];
};

struct Metadata {
    char name[48], version[36], description[160];
    uint32_t dependency_count;
    Dependency dependencies[max_dependencies];
};

struct Package {
    Metadata meta;
    char file[128];
    unsigned char digest[32];
};

struct Catalog {
    uint32_t serial, expires, count;
    Package packages[max_packages];

    const Package *find(const char *name) const {
        for (unsigned i = 0; i < count; ++i)
            if (!strcmp(packages[i].meta.name, name)) return &packages[i];
        return nullptr;
    }
};

bool metadata(const Json &j, unsigned object, Metadata &m) {
    uint32_t v[3];
    if (!j.string(j.field(object, "name"), m.name) || !name_ok(m.name) ||
        !j.string(j.field(object, "version"), m.version) || !version(m.version, v) ||
        !j.string(j.field(object, "description"), m.description)) return false;
    unsigned list = j.field(object, "depends");
    if (!list || j.tokens[list].type != '[' || j.tokens[list].count > max_dependencies) return false;
    for (unsigned i = list + 1; i < j.tokens[list].next; i = j.tokens[i].next) {
        char entry[88];
        if (!j.string(i, entry)) return false;
        char *rule = strstr(entry, ">=");
        if (!rule) return false;
        *rule = 0;
        rule += 2;
        if (!name_ok(entry) || strlen(entry) >= sizeof(Dependency::name) ||
            !version(rule, v) || strlen(rule) >= sizeof(Dependency::minimum) ||
            !strcmp(entry, m.name)) return false;
        for (unsigned d = 0; d < m.dependency_count; ++d)
            if (!strcmp(m.dependencies[d].name, entry)) return false;
        Dependency &dep = m.dependencies[m.dependency_count++];
        strcpy(dep.name, entry);
        strcpy(dep.minimum, rule);
    }
    return true;
}

bool same_metadata(const Metadata &a, const Metadata &b) {
    if (strcmp(a.name, b.name) || strcmp(a.version, b.version) ||
        strcmp(a.description, b.description) || a.dependency_count != b.dependency_count) return false;
    for (unsigned i = 0; i < a.dependency_count; ++i)
        if (strcmp(a.dependencies[i].name, b.dependencies[i].name) ||
            strcmp(a.dependencies[i].minimum, b.dependencies[i].minimum)) return false;
    return true;
}

bool catalog_parse(const void *data, size_t size, Catalog &out) {
    Json j;
    uint32_t schema;
    if (!j.parse(data, size) || j.tokens[1].count != 5 ||
        !j.number(j.field(1, "schema"), schema) || schema != 1 ||
        !j.eq(j.field(1, "architecture"), "x86_64") ||
        !j.number(j.field(1, "serial"), out.serial) || !out.serial ||
        !j.number(j.field(1, "expires"), out.expires)) return false;
    unsigned list = j.field(1, "packages");
    if (!list || j.tokens[list].type != '[' || j.tokens[list].count > max_packages) return false;
    for (unsigned i = list + 1; i < j.tokens[list].next; i = j.tokens[i].next) {
        Package &pkg = out.packages[out.count];
        char hex[65], expected[128];
        if (j.tokens[i].type != '{' || j.tokens[i].count != 6 ||
            !metadata(j, i, pkg.meta) || out.find(pkg.meta.name) ||
            !j.string(j.field(i, "file"), pkg.file) ||
            !j.string(j.field(i, "sha256"), hex) || strlen(hex) != 64 ||
            !unhex(hex, 64, pkg.digest)) return false;
        size_t n = strlen(pkg.meta.name);
        memcpy(expected, pkg.meta.name, n);
        expected[n++] = '-';
        strcpy(expected + n, pkg.meta.version);
        strcat(expected, ".kea");
        if (strcmp(pkg.file, expected)) return false;
        ++out.count;
    }
    return true;
}

constexpr size_t path_size = 128;

bool path_ok(const char *path, const char *name) {
    if (!strncmp(path, "bin/", 4)) {
        path += 4;
        if (strchr(path, '/')) return false;
    } else {
        if (strncmp(path, "usr/share/", 10)) return false;
        path += 10;
        const size_t n = strlen(name);
        if (strncmp(path, name, n) || path[n] != '/') return false;
        path += n + 1;
    }
    for (;;) {
        const char *part = path;
        if (!lower_or_digit(*path)) return false;
        while (*path && *path != '/') {
            if (!lower_or_digit(*path) && *path != '-' && *path != '_' && *path != '.') return false;
            ++path;
        }
        if (path - part > 64 || path[-1] == '.') return false;
        if (!*path) return true;
        ++path;
    }
}

uint32_t get32(const unsigned char *p) {
    return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
}

void put32(unsigned char *p, uint32_t v) {
    for (unsigned i = 0; i < 4; ++i) p[i] = (v >> (i * 8)) & 255;
}

struct ArchiveFile {
    char path[path_size];
    uint32_t size;
    const unsigned char *data;
};

struct Archive {
    Metadata meta;
    unsigned count;
    ArchiveFile files[max_files];
};

bool archive_parse(const Blob &body, const Package &pkg, Archive &out) {
    if (body.size < 8 || memcmp(body.data, "KEA1", 4)) return false;
    uint32_t length = get32(body.data + 4);
    if (!length || length > max_manifest || length > body.size - 8) return false;
    Json j;
    if (!j.parse(body.data + 8, length) || j.tokens[1].count != 6 ||
        !j.eq(j.field(1, "architecture"), "x86_64") ||
        !metadata(j, 1, out.meta) || !same_metadata(pkg.meta, out.meta)) return false;
    unsigned list = j.field(1, "files");
    if (!list || j.tokens[list].type != '[' || !j.tokens[list].count ||
        j.tokens[list].count > max_files) return false;
    size_t offset = 8 + length;
    for (unsigned i = list + 1; i < j.tokens[list].next; i = j.tokens[i].next) {
        ArchiveFile &file = out.files[out.count];
        if (j.tokens[i].type != '{' || j.tokens[i].count != 2 ||
            !j.string(j.field(i, "path"), file.path) || strlen(file.path) >= path_size - 1 ||
            !path_ok(file.path, out.meta.name) ||
            !j.number(j.field(i, "size"), file.size) || file.size > body.size - offset) return false;
        for (unsigned n = 0; n < out.count; ++n)
            if (!strcmp(out.files[n].path, file.path)) return false;
        file.data = body.data + offset;
        offset += file.size;
        ++out.count;
    }
    return offset == body.size;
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
