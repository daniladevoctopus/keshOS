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

#include "format.hpp"
#include <bearssl/bearssl.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

extern "C" int kpm_fetch(const char *, int (*)(void *, const void *, size_t), void *);
extern "C" int kpm_lock(void);
extern "C" void kpm_unlock(void);

namespace kpm {

constexpr char root[] = "/var/lib/kpm";
constexpr char state_path[] = "/var/lib/kpm/state";
constexpr char cache_path[] = "/var/lib/kpm/index";
constexpr char directory[] = "/var/lib/kpm/txn";
constexpr char journal_path[] = "/var/lib/kpm/txn/plan";
constexpr char journal_temp[] = "/var/lib/kpm/txn/plan.tmp";
constexpr char marker_path[] = "/var/lib/kpm/txn/commit";
constexpr char marker_temp[] = "/var/lib/kpm/txn/commit.tmp";
constexpr unsigned max_ops = 256;

struct Config {
    char url[1024] = "https://keshpackages.vercel.app/v1/index.json";
    char key[path_size] = "/etc/kpm/repo.pub";
};

int error(const char *reason, const char *detail = nullptr) {
    fprintf(stderr, "kpm: %s%s%s\n", reason, detail ? ": " : "", detail ? detail : "");
    return 1;
}

bool file_exists(const char *path, bool &exists) {
    struct stat st;
    if (lstat(path, &st) == 0) {
        exists = true;
        return S_ISREG(st.st_mode);
    }
    exists = false;
    return errno == ENOENT;
}

bool ensure_directory(const char *path) {
    struct stat st;
    if (mkdir(path, 0755) != 0 && errno != EEXIST) return false;
    return lstat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

bool parents(const char *path) {
    char dir[path_size];
    if (path[0] != '/' || strlen(path) >= sizeof(dir)) return false;
    strcpy(dir, path);
    for (char *it = dir + 1; *it; ++it) {
        if (*it != '/') continue;
        *it = 0;
        if (!ensure_directory(dir)) return false;
        *it = '/';
    }
    return true;
}

bool regular_ancestors(const char *path) {
    char dir[path_size];
    if (path[0] != '/' || strlen(path) >= sizeof(dir)) return false;
    strcpy(dir, path);
    for (char *it = dir + 1; *it; ++it) {
        if (*it != '/') continue;
        *it = 0;
        struct stat st;
        if (lstat(dir, &st) == 0) {
            if (!S_ISDIR(st.st_mode)) return false;
        } else if (errno != ENOENT) return false;
        *it = '/';
    }
    return true;
}

bool read_file(const char *path, Blob &out, size_t limit) {
    bool exists;
    if (!file_exists(path, exists) || !exists) return false;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return false;
    unsigned char buffer[4096];
    bool ok = true;
    for (;;) {
        ssize_t count = read(fd, buffer, sizeof(buffer));
        if (count == 0) break;
        if (count < 0 || !out.append(buffer, count, limit)) {
            ok = false;
            break;
        }
    }
    if (close(fd) != 0) ok = false;
    return ok;
}

bool erase(const char *path) {
    bool exists;
    return file_exists(path, exists) && (!exists || unlink(path) == 0);
}

bool write_new(const char *path, const void *data, size_t size) {
    bool exists;
    if (!file_exists(path, exists) || exists) return false;
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_TRUNC, 0644);
    if (fd < 0) return false;
    const auto *bytes = static_cast<const unsigned char *>(data);
    bool ok = true;
    while (size) {
        ssize_t n = write(fd, bytes, size);
        if (n <= 0) {
            ok = false;
            break;
        }
        size -= n;
        bytes += n;
    }
    if (ok && fsync(fd) != 0) ok = false;
    if (close(fd) != 0) ok = false;
    if (!ok) erase(path);
    return ok;
}

bool config_load(Config &config) {
    bool exists;
    if (!file_exists("/etc/kpm.conf", exists)) return false;
    if (!exists) return true;
    Blob data;
    const char terminator = 0;
    if (!read_file("/etc/kpm.conf", data, 4096) || (data.size && memchr(data.data, 0, data.size)) ||
        !data.append(&terminator, 1, 4097)) return false;
    char *line = reinterpret_cast<char *>(data.data);
    while (*line) {
        char *next = strchr(line, '\n');
        if (next) *next++ = 0;
        size_t length = strlen(line);
        if (length && line[length - 1] == '\r') line[length - 1] = 0;
        if (*line && *line != '#') {
            if (!strncmp(line, "repository=", 11) && strlen(line + 11) < sizeof(config.url))
                strcpy(config.url, line + 11);
            else if (!strncmp(line, "key=", 4) && strlen(line + 4) < sizeof(config.key))
                strcpy(config.key, line + 4);
            else return false;
        }
        if (!next) break;
        line = next;
    }
    return true;
}

bool url_ok(const char *url) {
    unsigned start = 0;
    if (!strncmp(url, "https://", 8)) start = 8;
    if (!strncmp(url, "file:///", 8)) start = 7;
    if (!start || !url[start] || url[strlen(url) - 1] == '/') return false;
    for (const char *p = url + start; *p; ++p) {
        if (*p < '!' || *p > '~' || strchr("@?#\\%", *p)) return false;
    }
    const char *path = strchr(url + start, '/');
    return path && path[1] && (start == 7 || path > url + start);
}

struct Sink {
    Blob &buffer;
    size_t limit;
};

int append_http(void *opaque, const void *data, size_t count) {
    auto &sink = *static_cast<Sink *>(opaque);
    return sink.buffer.append(data, count, sink.limit) ? 0 : -1;
}

bool fetch(const char *url, Blob &out, size_t limit) {
    if (!url_ok(url)) return !error("invalid repository URL", url);
    if (!strncmp(url, "file://", 7)) return read_file(url + 7, out, limit);
    Sink sink{out, limit};
    int status = kpm_fetch(url, append_http, &sink);
    if (status != 200) {
        if (status > 0) fprintf(stderr, "kpm: HTTP %d for %s\n", status, url);
        return false;
    }
    return true;
}

bool fetch_signed(const char *url, Blob &data, size_t limit, Blob &signature) {
    char sig_url[1100];
    int n = snprintf(sig_url, sizeof(sig_url), "%s.sig", url);
    return n > 0 && static_cast<size_t>(n) < sizeof(sig_url) &&
           fetch(url, data, limit) && fetch(sig_url, signature, 512);
}

struct Key {
    unsigned char modulus[512], exponent[3] = {1, 0, 1};
    br_rsa_public_key key{modulus, 0, exponent, sizeof(exponent)};

    bool load(const char *path) {
        Blob text;
        if (!read_file(path, text, 1026)) return false;
        size_t size = text.size;
        if (size && text.data[size - 1] == '\n') --size;
        if (size && text.data[size - 1] == '\r') --size;
        if (size < 512 || size > 1024 || !unhex(reinterpret_cast<const char *>(text.data), size, modulus) ||
            modulus[0] < 128 || !(modulus[size / 2 - 1] & 1)) return false;
        key.nlen = size / 2;
        return true;
    }
};

void digest(const void *data, size_t size, unsigned char *out) {
    br_sha256_context ctx;
    br_sha256_init(&ctx);
    br_sha256_update(&ctx, data, size);
    br_sha256_out(&ctx, out);
}

bool verify(const Key &key, const void *data, size_t length, const void *sig, size_t siglen) {
    if (!length || siglen != key.key.nlen) return false;
    unsigned char actual[32], recovered[32];
    digest(data, length, actual);
    return br_rsa_i31_pkcs1_vrfy(static_cast<const unsigned char *>(sig), siglen, BR_HASH_OID_SHA256,
                               sizeof(actual), &key.key, recovered) && !memcmp(actual, recovered, sizeof(actual));
}

struct Operation {
    char path[path_size];
    uint32_t original, replace;
};

struct Journal {
    char magic[8];
    uint32_t count;
    Operation ops[max_ops];
};

bool installed_path(const char *absolute) {
    if (!strncmp(absolute, "/bin/", 5)) return path_ok(absolute + 1, "");
    if (strncmp(absolute, "/usr/share/", 11)) return false;
    const char *name = absolute + 11;
    const char *slash = strchr(name, '/');
    char component[48];
    if (!slash || static_cast<size_t>(slash - name) >= sizeof(component)) return false;
    memcpy(component, name, slash - name);
    component[slash - name] = 0;
    return name_ok(component) && path_ok(absolute + 1, component);
}

bool valid_target(const char *path) {
    return !strcmp(path, state_path) || !strcmp(path, cache_path) || installed_path(path);
}

bool paths_overlap(const char *x, const char *y) {
    size_t a = strlen(x), b = strlen(y);
    size_t n = a < b ? a : b;
    return !memcmp(x, y, n) && (a == b || (a < b ? y[n] : x[n]) == '/');
}

void slot(char *path, const char *prefix, unsigned i) {
    snprintf(path, path_size, "%s/%s-%u", directory, prefix, i);
}

bool cleanup(unsigned count, bool has_journal) {
    for (unsigned i = 0; i < count; ++i) {
        char path[path_size];
        slot(path, "new", i);
        if (!erase(path)) return false;
        slot(path, "old", i);
        if (!erase(path)) return false;
    }
    if (has_journal && !erase(journal_path)) return false;
    return erase(marker_path) && erase(marker_temp) && erase(journal_temp);
}

bool recover() {
    bool plan_exists, committed;
    if (!file_exists(journal_path, plan_exists) || !file_exists(marker_path, committed)) return false;
    if (!plan_exists) {
        DIR *dir = opendir(directory);
        if (!dir) return false;
        bool empty = true;
        struct dirent *entry;
        errno = 0;
        while ((entry = readdir(dir)) != nullptr) {
            if (strcmp(entry->d_name, ".") && strcmp(entry->d_name, "..")) {
                empty = false;
                break;
            }
        }
        bool ok = errno == 0;
        return closedir(dir) == 0 && ok && (empty || cleanup(max_ops, false));
    }
    Blob bytes;
    if (!read_file(journal_path, bytes, sizeof(Journal)) || bytes.size < offsetof(Journal, ops)) return false;
    const auto &plan = *reinterpret_cast<const Journal *>(bytes.data);
    if (memcmp(plan.magic, "KPMTX01", 8) || plan.count > max_ops ||
        bytes.size != offsetof(Journal, ops) + plan.count * sizeof(Operation)) return false;
    for (unsigned i = 0; i < plan.count; ++i) {
        const Operation &op = plan.ops[i];
        if (!memchr(op.path, 0, sizeof(op.path)) || !valid_target(op.path) ||
            !regular_ancestors(op.path) || op.original > 1 || op.replace > 1) return false;
        for (unsigned j = 0; j < i; ++j)
            if (paths_overlap(op.path, plan.ops[j].path)) return false;
    }
    if (!committed) {
        for (unsigned i = plan.count; i-- > 0;) {
            const Operation &op = plan.ops[i];
            char old[path_size], staged[path_size];
            slot(old, "old", i);
            slot(staged, "new", i);
            bool backup, pending;
            if (!file_exists(old, backup) || !file_exists(staged, pending)) return false;
            if (backup) {
                if (!op.original || !erase(op.path) || rename(old, op.path) != 0) return false;
            } else if (!op.original && op.replace && !pending) {
                if (!erase(op.path)) return false;
            }
        }
    }
    return cleanup(plan.count, true);
}

struct Transaction {
    Journal plan{"KPMTX01", 0, {}};
    bool active = true;

    ~Transaction() {
        if (active && !recover()) error("transaction recovery required");
    }

    bool stage(const char *path, const void *data, size_t size, bool replace) {
        bool exists;
        if (plan.count == max_ops || !valid_target(path) || !regular_ancestors(path) ||
            !file_exists(path, exists)) return false;
        for (unsigned i = 0; i < plan.count; ++i)
            if (paths_overlap(path, plan.ops[i].path)) return false;
        if (!replace && !exists) return true;
        char staged[path_size];
        slot(staged, "new", plan.count);
        if (replace && !write_new(staged, data, size)) return false;
        Operation &op = plan.ops[plan.count++];
        strcpy(op.path, path);
        op.original = exists;
        op.replace = replace;
        return true;
    }

    bool commit() {
        size_t bytes = offsetof(Journal, ops) + plan.count * sizeof(Operation);
        if (!write_new(journal_temp, &plan, bytes) || rename(journal_temp, journal_path) != 0) return false;
        for (unsigned i = 0; i < plan.count; ++i) {
            const Operation &op = plan.ops[i];
            char old[path_size], staged[path_size];
            slot(old, "old", i);
            slot(staged, "new", i);
            bool now_exists;
            if ((op.replace && !parents(op.path)) || !file_exists(op.path, now_exists) ||
                now_exists != (op.original != 0)) return false;
            if (op.original && rename(op.path, old) != 0) return false;
            if (op.replace && rename(staged, op.path) != 0) return false;
        }
        if (!write_new(marker_temp, "K", 1) || rename(marker_temp, marker_path) != 0) return false;
        active = false;
        if (!recover()) error("committed, but transaction cleanup will be retried");
        return true;
    }
};

struct IndexHeader {
    char magic[8], url[1024];
    uint32_t length, signature;
};

bool load_index(const Config &config, const Key &key, Catalog &catalog, const Blob &cache, bool freshness) {
    if (cache.size < sizeof(IndexHeader)) return false;
    const auto &header = *reinterpret_cast<const IndexHeader *>(cache.data);
    if (memcmp(header.magic, "KPMIX01", 8) ||
        !memchr(header.url, 0, sizeof(header.url)) || strcmp(config.url, header.url) ||
        header.length > max_index || header.signature > 512 ||
        cache.size != sizeof(header) + header.length + header.signature) return false;
    const unsigned char *index = cache.data + sizeof(header);
    if (!verify(key, index, header.length, index + header.length, header.signature) ||
        !catalog_parse(index, header.length, catalog)) return false;
    return !freshness || (time(nullptr) >= 1767225600 && uint64_t(time(nullptr)) < catalog.expires);
}

constexpr size_t max_cache = sizeof(IndexHeader) + max_index + 512;

int sync(const Config &config) {
    Blob index, signature;
    if (!fetch_signed(config.url, index, max_index, signature))
        return error("could not obtain the index and its detached signature; cache kept");
    Key key;
    if (!key.load(config.key)) return error("no valid trusted public key", config.key);
    if (!verify(key, index.data, index.size, signature.data, signature.size))
        return error("index signature verification failed");
    auto *catalog = static_cast<Catalog *>(calloc(2, sizeof(Catalog)));
    if (!catalog) return error("out of memory");
    int result = [&]() {
        time_t now = time(nullptr);
        if (!catalog_parse(index.data, index.size, catalog[0]) || now < 1767225600 ||
            uint64_t(now) >= catalog[0].expires) return error("invalid or expired signed index");
        Blob previous;
        if (read_file(cache_path, previous, max_cache) &&
            load_index(config, key, catalog[1], previous, false)) {
            if (catalog[0].serial < catalog[1].serial) return error("repository serial rollback");
            if (catalog[0].serial == catalog[1].serial) {
                const auto &old = *reinterpret_cast<const IndexHeader *>(previous.data);
                if (index.size != old.length || memcmp(previous.data + sizeof(IndexHeader), index.data, index.size))
                    return error("repository reused a serial for different content");
            }
        }
        IndexHeader header{"KPMIX01", "", uint32_t(index.size), uint32_t(signature.size)};
        strcpy(header.url, config.url);
        Blob cache;
        if (!cache.append(&header, sizeof(header), max_cache) ||
            !cache.append(index.data, index.size, max_cache) ||
            !cache.append(signature.data, signature.size, max_cache)) return error("out of memory");
        Transaction tx;
        if (!tx.stage(cache_path, cache.data, cache.size, true) || !tx.commit()) return error("index cache update failed");
        printf("Repository synchronized: %u packages, serial %u\n", catalog[0].count, catalog[0].serial);
        return 0;
    }();
    free(catalog);
    return result;
}

struct Installed {
    Metadata meta;
    uint32_t count;
    char files[max_files][path_size];
};

struct Database {
    char magic[8];
    uint32_t count;
    Installed records[max_packages];

    int find(const char *name) const {
        for (unsigned i = 0; i < count; ++i)
            if (!strcmp(records[i].meta.name, name)) return i;
        return -1;
    }

    int owner(const char *path) const {
        for (unsigned i = 0; i < count; ++i)
            for (unsigned f = 0; f < records[i].count; ++f)
                if (!strcmp(records[i].files[f], path)) return i;
        return -1;
    }

    bool valid() const {
        for (unsigned i = 0; i < count; ++i) {
            const Installed &rec = records[i];
            const Metadata &m = rec.meta;
            uint32_t v[3];
            if (!memchr(m.name, 0, sizeof(m.name)) || !name_ok(m.name) ||
                !memchr(m.version, 0, sizeof(m.version)) || !version(m.version, v) ||
                !memchr(m.description, 0, sizeof(m.description)) || m.dependency_count > max_dependencies ||
                !rec.count || rec.count > max_files) return false;
            for (unsigned j = 0; j < m.dependency_count; ++j) {
                const Dependency &dep = m.dependencies[j];
                if (!memchr(dep.name, 0, sizeof(dep.name)) || !name_ok(dep.name) ||
                    !memchr(dep.minimum, 0, sizeof(dep.minimum)) || !version(dep.minimum, v)) return false;
            }
            for (unsigned f = 0; f < rec.count; ++f)
                if (!memchr(rec.files[f], 0, path_size) || rec.files[f][0] != '/' ||
                    !path_ok(rec.files[f] + 1, m.name)) return false;
        }
        for (unsigned i = 0; i < count; ++i) {
            const Installed &rec = records[i];
            if (find(rec.meta.name) != int(i)) return false;
            for (unsigned f = 0; f < rec.count; ++f) {
                if (owner(rec.files[f]) != int(i)) return false;
                for (unsigned j = 0; j < f; ++j)
                    if (!strcmp(rec.files[f], rec.files[j])) return false;
            }
        }
        return true;
    }

    bool load() {
        strcpy(magic, "KPMDB01");
        bool exists;
        if (!file_exists(state_path, exists)) return false;
        if (!exists) return true;
        Blob content;
        if (!read_file(state_path, content, sizeof(*this)) || content.size < offsetof(Database, records)) return false;
        memcpy(this, content.data, content.size);
        return !memcmp(magic, "KPMDB01", 8) && count <= max_packages &&
               content.size == size() && valid();
    }

    size_t size() const { return offsetof(Database, records) + count * sizeof(Installed); }

    bool dependency_chain(unsigned i, unsigned char *marked) const {
        const auto &m = records[i].meta;
        if (marked[i] == 2) return true;
        if (marked[i] == 1) return !error("dependency cycle", m.name);
        marked[i] = 1;
        for (unsigned j = 0; j < m.dependency_count; ++j) {
            const auto &d = m.dependencies[j];
            int dep = find(d.name);
            if (dep < 0 || compare(records[dep].meta.version, d.minimum) < 0) {
                fprintf(stderr, "kpm: %s requires %s >= %s\n", m.name, d.name, d.minimum);
                return false;
            }
            if (!dependency_chain(dep, marked)) return false;
        }
        marked[i] = 2;
        return true;
    }

    bool dependencies() const {
        unsigned char marked[max_packages]{};
        for (unsigned i = 0; i < count; ++i)
            if (!dependency_chain(i, marked)) return false;
        return true;
    }
};

struct Plan {
    const Catalog &catalog;
    const Database &db;
    unsigned char visited[max_packages]{};
    const Package *order[max_packages]{};
    unsigned count = 0;

    bool add(const Package &pkg) {
        unsigned i = &pkg - catalog.packages;
        if (visited[i] == 2) return true;
        if (visited[i] == 1) return !error("dependency cycle", pkg.meta.name);
        int old = db.find(pkg.meta.name);
        if (old >= 0 && compare(pkg.meta.version, db.records[old].meta.version) < 0)
            return !error("downgrade refused", pkg.meta.name);
        visited[i] = 1;
        for (unsigned n = 0; n < pkg.meta.dependency_count; ++n) {
            const Dependency &dep = pkg.meta.dependencies[n];
            int installed = db.find(dep.name);
            if (installed >= 0 && compare(db.records[installed].meta.version, dep.minimum) >= 0) continue;
            const Package *candidate = catalog.find(dep.name);
            if (!candidate || compare(candidate->meta.version, dep.minimum) < 0)
                return !error("unsatisfied dependency", dep.name);
            if (!add(*candidate)) return false;
        }
        visited[i] = 2;
        order[count++] = &pkg;
        return true;
    }
};

bool stage_package(const Config &config, const Key &key, const Package &pkg, const Database &original,
                   Database &next, Transaction &tx) {
    char url[1100];
    const char *last = strrchr(config.url, '/');
    snprintf(url, sizeof(url), "%.*s%s", int(last - config.url + 1), config.url, pkg.file);
    Blob body, sig;
    if (!fetch_signed(url, body, max_archive, sig)) return !error("package or signature unavailable", pkg.meta.name);
    unsigned char got[32];
    digest(body.data, body.size, got);
    if (memcmp(got, pkg.digest, sizeof(got)) || !verify(key, body.data, body.size, sig.data, sig.size))
        return !error("package checksum or signature verification failed", pkg.meta.name);
    Archive archive{};
    if (!archive_parse(body, pkg, archive)) return !error("malformed or unsafe .kea package", pkg.meta.name);

    int index = next.find(pkg.meta.name);
    int old = original.find(pkg.meta.name);
    if (index < 0) {
        if (next.count == max_packages) return !error("installed package limit reached");
        index = next.count++;
    }
    Installed &record = next.records[index];
    record = {};
    record.meta = archive.meta;
    for (unsigned i = 0; i < archive.count; ++i) {
        const ArchiveFile &file = archive.files[i];
        char *path = record.files[record.count++];
        path[0] = '/';
        strcpy(path + 1, file.path);
        int owner = original.owner(path);
        bool exists;
        if (!regular_ancestors(path) || !file_exists(path, exists) ||
            (owner >= 0 && owner != old) || (owner < 0 && exists))
            return !error("package path conflicts with an existing file", path);
        if (!tx.stage(path, file.data, file.size, true)) return !error("could not stage package file", path);
    }
    if (old >= 0) {
        const Installed &previous = original.records[old];
        for (unsigned i = 0; i < previous.count; ++i) {
            bool keep = false;
            for (unsigned j = 0; j < record.count; ++j)
                if (!strcmp(previous.files[i], record.files[j])) keep = true;
            if (!keep && !tx.stage(previous.files[i], nullptr, 0, false))
                return !error("could not stage removal", previous.files[i]);
        }
    }
    return true;
}

int change(const char *cmd, const char *name, const Config &config, const Key &key, const Catalog &catalog,
           const Database &db, Database &next) {
    bool updating = !strcmp(cmd, "update");
    Plan plan{catalog, db};
    if (name) {
        auto *pkg = catalog.find(name);
        if (!pkg) return error("package not found", name);
        int old = db.find(name);
        if (updating && old < 0) return error("package is not installed", name);
        int comparison = old < 0 ? 1 : compare(pkg->meta.version, db.records[old].meta.version);
        if (comparison < 0) return error("downgrade refused", name);
        if (comparison == 0) {
            printf("%s is already current (%s)\n", name, db.records[old].meta.version);
            return 0;
        }
        if (!plan.add(*pkg)) return 1;
    } else {
        for (unsigned i = 0; i < db.count; ++i) {
            const auto &m = db.records[i].meta;
            auto *pkg = catalog.find(m.name);
            if (pkg && compare(pkg->meta.version, m.version) > 0 && !plan.add(*pkg)) return 1;
        }
    }
    if (!plan.count) {
        puts("No updates available");
        return 0;
    }
    next = db;
    Transaction tx;
    for (unsigned i = 0; i < plan.count; ++i)
        if (!stage_package(config, key, *plan.order[i], db, next, tx)) return 1;
    if (!next.valid() || !next.dependencies()) return error("proposed package state is not consistent");
    if (!tx.stage(state_path, &next, next.size(), true) || !tx.commit()) return error("installation failed");
    for (unsigned i = 0; i < plan.count; ++i)
        printf("Installed %s %s\n", plan.order[i]->meta.name, plan.order[i]->meta.version);
    return 0;
}

int remove_package(const char *name, const Database &db, Database &next) {
    int index = db.find(name);
    if (index < 0) return error("package is not installed", name);
    next = db;
    const Installed &rec = db.records[index];
    for (unsigned i = index + 1; i < next.count; ++i) next.records[i - 1] = next.records[i];
    --next.count;
    if (!next.dependencies()) return 1;
    Transaction tx;
    for (unsigned i = 0; i < rec.count; ++i)
        if (!tx.stage(rec.files[i], nullptr, 0, false)) return error("could not stage removal", rec.files[i]);
    if (!tx.stage(state_path, &next, next.size(), true) || !tx.commit()) return error("removal failed");
    printf("Removed %s\n", name);
    return 0;
}

void show(const Metadata &m, const char *label) {
    printf("%s: %s %s\n%s\n", label, m.name, m.version, m.description);
    if (m.dependency_count) {
        puts("Dependencies");
        for (unsigned i = 0; i < m.dependency_count; ++i)
            printf("  %s >= %s\n", m.dependencies[i].name, m.dependencies[i].minimum);
    }
}

struct Session {
    bool locked = false;
    ~Session() { if (locked) kpm_unlock(); }
};

int main_impl(int argc, char **argv) {
    Config config;
    if (!config_load(config)) return error("invalid /etc/kpm.conf");
    int i = 1;
    while (i < argc && (!strcmp(argv[i], "--repo") || !strcmp(argv[i], "--key"))) {
        if (i + 1 >= argc) return error("missing option value", argv[i]);
        if (!strcmp(argv[i], "--repo") && strlen(argv[i + 1]) < sizeof(config.url))
            strcpy(config.url, argv[i + 1]);
        else if (!strcmp(argv[i], "--key") && strlen(argv[i + 1]) < sizeof(config.key))
            strcpy(config.key, argv[i + 1]);
        else return error("option value too long");
        i += 2;
    }
    if (i == argc || !strcmp(argv[i], "--help")) {
        puts("kpm [--repo URL] [--key FILE] sync | search TEXT | install NAME | remove NAME | update [NAME] | list | info NAME");
        return 0;
    }
    const char *cmd = argv[i++];
    const char *arg = i < argc ? argv[i++] : nullptr;
    bool is_info = !strcmp(cmd, "info"), is_list = !strcmp(cmd, "list");
    bool is_install = !strcmp(cmd, "install"), is_update = !strcmp(cmd, "update");
    bool is_sync = !strcmp(cmd, "sync"), is_remove = !strcmp(cmd, "remove"), is_search = !strcmp(cmd, "search");
    if (i != argc || ((is_sync || is_list) && arg) ||
        ((is_info || is_install || is_remove || is_search) && !arg) ||
        ((is_info || is_install || is_update || is_remove) && arg && !name_ok(arg)) ||
        !(is_info || is_list || is_install || is_update || is_sync || is_remove || is_search))
        return error("invalid command or arguments; see kpm --help");
    if (!url_ok(config.url) || config.key[0] != '/') return error("invalid repository or key path");
    Session session;
    if (geteuid() == 0) {
        if (kpm_lock() < 0) return error("another kpm process is active");
        session.locked = true;
        if (!parents(journal_path) || !recover())
            return error("could not open or recover package state", root);
    } else if (!(is_list || is_search || is_info)) {
        return error("administrator authorization is required");
    }
    if (is_sync) return sync(config);
    auto *db = static_cast<Database *>(calloc(2, sizeof(Database)));
    auto *catalog = static_cast<Catalog *>(calloc(1, sizeof(Catalog)));
    int result = [&]() {
        if (!db || !catalog) return error("out of memory");
        if (!db->load()) return error("installed package database is damaged");
        if (is_list) {
            for (unsigned n = 0; n < db->count; ++n)
                printf("%s %s\n", db->records[n].meta.name, db->records[n].meta.version);
            return 0;
        }
        if (is_remove) return remove_package(arg, *db, db[1]);
        int installed = is_info ? db->find(arg) : -1;
        if (installed >= 0) show(db->records[installed].meta, "Installed");
        Key key;
        Blob cache;
        if (!key.load(config.key) || !read_file(cache_path, cache, max_cache) ||
            !load_index(config, key, *catalog, cache, true))
            return installed >= 0 ? 0 : error("no current verified index; run kpm sync");
        if (is_info) {
            const Package *pkg = catalog->find(arg);
            if (pkg) show(pkg->meta, "Available");
            return pkg || installed >= 0 ? 0 : error("package not found", arg);
        }
        if (is_search) {
            for (unsigned n = 0; n < catalog->count; ++n) {
                const auto &m = catalog->packages[n].meta;
                if (strstr(m.name, arg) || strstr(m.description, arg))
                    printf("%s %s - %s\n", m.name, m.version, m.description);
            }
            return 0;
        }
        return change(cmd, arg, config, key, *catalog, *db, db[1]);
    }();
    free(catalog);
    free(db);
    return result;
}

}

extern "C" int main(int argc, char **argv)
{
    return kpm::main_impl(argc, argv);
}

/*
 * ──────────────────────────────────────────────
 * End of file
 *
 * Developed by Danila_Dev13
 * SneakDeak Technologies, 2026
 * ──────────────────────────────────────────────
 */
