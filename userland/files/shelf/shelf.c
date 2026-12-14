#define COOKIE_LOCALE_DEFINE
#include "../../include/cookie_locale.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>
#include <stdarg.h>
#include <errno.h>
#include <fcntl.h>
#include <time.h>
#include <unistd.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/types.h>
#include "../../userlib.h"
#include "nk_harp.h"
#include "shelf_dialog.h"
#include "account_greeter.h"
#include "../harp/stb_image.h"

#define WIN_W 820
#define WIN_H 560
#define SIDE_W 132
#define HISTORY 32
#define MAX_RESULTS 1000
#define SCAN_MS 4
#define ROW_H 26
#define P SHELF_PATH_MAX

enum { MODE_BROWSE, MODE_OPEN, MODE_SAVE, MODE_FOLDER, MODE_MESSAGE, MODE_CONFIRM, MODE_INPUT };
enum { DLG_NONE, DLG_RENAME, DLG_MKDIR, DLG_MKFILE, DLG_DELETE, DLG_OVERWRITE,
       DLG_INFO, DLG_SHORTCUT, DLG_ASSOCIATE };

typedef struct
{
    char name[P];
    int is_dir;
    int selected;
    int slot;
    long long size;
} entry_t;

static nk_harp_t *nh;
static entry_t *items;
static int count, cap, cursor = -1, anchor = -1;
static char cwd[P] = "/";
static char location[P] = "/";
static char status[192];
static char field[P];
static int mode = MODE_BROWSE;
static int dialog = DLG_NONE;
static int show_hidden, editing, done, exit_code = 1, follow_cursor, focus_field;
static char (*clip)[P];
static int clip_count, clip_cut;
static char target[P];
static const char *opt_title = "Shelf";
static const char *opt_filter = "";
static const char *opt_text = "";
static const char *opt_out = NULL;
static int last_click = -1;
static int desktop_view;
static char home[P], desktop_dir[P], trash_files[P], trash_paths[P];
static int drag_item = -1, press_x, press_y, drag_motion;
static int pointer_x, pointer_y, desktop_page;
static int desktop_popup;
static struct nk_rect floating_bounds;
static char association_target[24];
static struct nk_rect shelf_rows;
static nk_uint shelf_scroll;
static int shelf_popup;
static int shelf_pressed = -1, shelf_moved, shelf_start_x, shelf_start_y, suppress_row_click;
static nk_harp_bitmap_t desktop_images[3], wallpaper;
static void click_row(int i);
static long long last_click_ms;
static char history[HISTORY][P];
static int history_len, history_pos;
static char query[P];
static int sort_by;
static char **pending;
static int pending_head, pending_count, pending_cap;
static DIR *scan_dir;
static char scan_path[P];
static int scanning, found;
static const char *sort_names[] = {"Sort: name", "Sort: size", "Sort: type"};

static void say(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(status, sizeof(status), fmt, ap);
    va_end(ap);
}

static long long now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static int join(char *out, const char *dir, const char *name)
{
    int n = name[0] == '/' ? snprintf(out, P, "%s", name)
                           : snprintf(out, P, "%s%s%s", dir, dir[strlen(dir) - 1] == '/' ? "" : "/", name);
    if (n >= P)
    {
        errno = ENAMETOOLONG;
        return -1;
    }
    return 0;
}

static const char *base_name(const char *path)
{
    const char *s = strrchr(path, '/');
    return s ? s + 1 : path;
}

static void parent_of(char *out, const char *path)
{
    snprintf(out, P, "%s", path);
    char *s = strrchr(out, '/');
    if (s)
        s[s == out] = '\0';
}

static int exists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0;
}

static int is_directory(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static int valid_name(const char *n)
{
    return n[0] && !strchr(n, '/') && strcmp(n, ".") && strcmp(n, "..");
}

static int ends_with(const char *name, const char *ext, size_t len)
{
    size_t n = strlen(name);
    return n >= len && !strncasecmp(name + n - len, ext, len);
}

static int matches_filter(const char *name)
{
    const char *p = opt_filter;
    if (!*p)
        return 1;
    while (*p)
    {
        size_t len = strcspn(p, ";");
        if (len && ends_with(name, p, len))
            return 1;
        p += len;
        if (*p == ';')
            p++;
    }
    return 0;
}

static int compare(const void *a, const void *b)
{
    const entry_t *x = a, *y = b;
    if (x->is_dir != y->is_dir)
        return y->is_dir - x->is_dir;
    if (sort_by == 1 && x->size != y->size)
        return x->size < y->size ? 1 : -1;
    if (sort_by == 2)
    {
        const char *a_ext = strrchr(x->name, '.'), *b_ext = strrchr(y->name, '.');
        int by_ext = strcasecmp(a_ext ? a_ext : "", b_ext ? b_ext : "");
        if (by_ext)
            return by_ext;
    }
    return strcasecmp(x->name, y->name);
}

static int contains(const char *name, const char *part)
{
    size_t n = strlen(part);
    for (; *name; name++)
        if (!strncasecmp(name, part, n))
            return 1;
    return !n;
}

static int wanted(const char *name, int is_dir)
{
    if (!show_hidden && name[0] == '.')
        return 0;
    if (!contains(name, query))
        return 0;
    if (is_dir)
        return 1;
    if (mode == MODE_FOLDER)
        return 0;
    return (mode != MODE_OPEN && mode != MODE_SAVE) || matches_filter(name);
}

static int add_item(const char *name, int is_dir, long long size)
{
    if (count == cap)
    {
        int bigger = cap ? cap * 2 : 128;
        entry_t *grown = realloc(items, bigger * sizeof(*items));
        if (!grown)
            return -1;
        items = grown;
        cap = bigger;
    }
    entry_t *e = &items[count++];
    snprintf(e->name, sizeof(e->name), "%s", name);
    e->is_dir = is_dir;
    e->selected = 0;
    e->slot = -1;
    e->size = size;
    return 0;
}

static void push_pending(const char *path)
{
    if (pending_count == pending_cap)
    {
        int bigger = pending_cap ? pending_cap * 2 : 64;
        char **grown = realloc(pending, bigger * sizeof(*pending));
        if (!grown)
            return;
        pending = grown;
        pending_cap = bigger;
    }
    char *copy = strdup(path);
    if (copy)
        pending[pending_count++] = copy;
}

static void stop_scan(void)
{
    if (scan_dir)
        closedir(scan_dir);
    scan_dir = NULL;
    while (pending_head < pending_count)
        free(pending[pending_head++]);
    pending_head = pending_count = 0;
    scanning = 0;
}

static int scan_step(void)
{
    if (!scanning || dialog)
        return 0;
    long long until = now_ms() + SCAN_MS;
    int before = count;
    do
    {
        if (!scan_dir)
        {
            if (pending_head == pending_count || found >= MAX_RESULTS)
            {
                int limited = found >= MAX_RESULTS;
                stop_scan();
                say("%d item%s, search %s", count, count == 1 ? "" : "s", limited ? "limit reached" : "complete");
                return 1;
            }
            snprintf(scan_path, sizeof(scan_path), "%s", pending[pending_head]);
            free(pending[pending_head++]);
            scan_dir = opendir(scan_path);
            continue;
        }
        struct dirent *de = readdir(scan_dir);
        if (!de)
        {
            closedir(scan_dir);
            scan_dir = NULL;
            continue;
        }
        char full[P];
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..") || join(full, scan_path, de->d_name))
            continue;
        if (!show_hidden && de->d_name[0] == '.')
            continue;
        int is_dir = de->d_type == DT_DIR;
        if (is_dir)
            push_pending(full);
        if (strcmp(scan_path, cwd) && wanted(de->d_name, is_dir))
        {
            struct stat st;
            long long size = !is_dir && !stat(full, &st) ? (long long)st.st_size : 0;
            if (!add_item(full, is_dir, size))
                found++;
        }
    } while (now_ms() < until);
    if (count == before)
        return 0;
    say("%d item%s, searching...", count, count == 1 ? "" : "s");
    return 1;
}

static int load_dir(const char *path)
{
    char next[P], full[P];
    snprintf(next, sizeof(next), "%s", path);
    DIR *d = opendir(next);
    if (!d)
    {
        say(cookie_tr("Cannot open %s"), next);
        return -1;
    }
    stop_scan();
    snprintf(cwd, sizeof(cwd), "%s", next);
    snprintf(location, sizeof(location), "%s", next);
    count = 0;
    cursor = anchor = last_click = -1;
    struct dirent *de;
    while ((de = readdir(d)))
    {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..") || join(full, cwd, de->d_name))
            continue;
        struct stat st;
        int ok = stat(full, &st) == 0;
        int dirflag = ok && S_ISDIR(st.st_mode);
        if (wanted(de->d_name, dirflag) && add_item(de->d_name, dirflag, ok ? (long long)st.st_size : 0))
            break;
    }
    closedir(d);
    qsort(items, count, sizeof(*items), compare);
    if (desktop_view) {
        char file[P];
        unsigned char occupied[MAX_RESULTS] = {0};
        FILE *layout = join(file, home, ".desktop-layout") ? NULL : fopen(file, "r");
        if (layout) {
            char line[P + 32];
            for (int n = 0; n < MAX_RESULTS && fgets(line, sizeof(line), layout); ++n) {
                char *end;
                long slot = strtol(line, &end, 10);
                if (end == line || *end != '\t' || slot < 0 || slot >= MAX_RESULTS || occupied[slot])
                    continue;
                char *name = end + 1;
                name[strcspn(name, "\r\n")] = 0;
                for (int i = 0; i < count; ++i)
                    if (items[i].slot < 0 && !strcmp(items[i].name, name)) {
                        items[i].slot = (int)slot;
                        occupied[slot] = 1;
                        break;
                    }
            }
            fclose(layout);
        }
        int first = 0;
        for (int i = 0; i < count; ++i)
            if (items[i].slot < 0) {
                while (first < MAX_RESULTS && occupied[first])
                    ++first;
                if (first < MAX_RESULTS) {
                    items[i].slot = first;
                    occupied[first++] = 1;
                }
            }
    }
    say("%d item%s%s", count, count == 1 ? "" : "s", query[0] ? ", searching..." : "");
    if (query[0])
    {
        found = 0;
        scanning = 1;
        push_pending(home[0] ? home : "/");
    }
    follow_cursor = 1;
    return 0;
}

static void reload(void)
{
    char keep[192];
    snprintf(keep, sizeof(keep), "%s", status);
    load_dir(cwd);
    if (keep[0])
        say("%s", keep);
}

static uint32_t desktop_fingerprint(void)
{
    uint32_t value = 2166136261U;
    DIR *d = opendir(desktop_dir);
    if (!d)
        return 0;
    struct dirent *de;
    while ((de = readdir(d))) {
        if (de->d_name[0] == '.')
            continue;
        for (const unsigned char *p = (const unsigned char *)de->d_name; *p; ++p)
            value = (value ^ *p) * 16777619U;
        value = (value ^ de->d_type) * 16777619U;
    }
    closedir(d);
    return value;
}

static void navigate(const char *path)
{
    char from[P];
    snprintf(from, sizeof(from), "%s", cwd);
    query[0] = '\0';
    if (load_dir(path) || !strcmp(from, cwd))
        return;
    if (history_len)
        history_len = history_pos + 1;
    else
        snprintf(history[history_len++], P, "%s", from);
    if (history_len == HISTORY)
        memmove(history[0], history[1], (size_t)(--history_len) * P);
    snprintf(history[history_len], P, "%s", cwd);
    history_pos = history_len++;
}

static void travel(int step)
{
    int next = history_pos + step;
    if (next < 0 || next >= history_len)
        return;
    query[0] = '\0';
    if (!load_dir(history[next]))
        history_pos = next;
}

static void go_up(void)
{
    char parent[P];
    snprintf(parent, sizeof(parent), "%s", cwd);
    char *s = strrchr(parent, '/');
    if (!s)
        return;
    if (s == parent)
        s[1] = '\0';
    else
        *s = '\0';
    navigate(parent);
}

static int selection_count(void)
{
    int n = 0;
    for (int i = 0; i < count; i++)
        n += items[i].selected;
    return n;
}

static void select_only(int i)
{
    for (int k = 0; k < count; k++)
        items[k].selected = k == i;
    cursor = anchor = i;
}

static int copy_file(const char *src, const char *dst)
{
    static char buf[65536];
    FILE *in = fopen(src, "rb");
    if (!in)
        return -1;
    FILE *out = fopen(dst, "wb");
    if (!out)
    {
        fclose(in);
        return -1;
    }
    size_t n;
    int rc = 0;
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0)
        if (fwrite(buf, 1, n, out) != n)
        {
            rc = -1;
            break;
        }
    if (ferror(in))
        rc = -1;
    fclose(in);
    if (fclose(out))
        rc = -1;
    if (rc)
        unlink(dst);
    return rc;
}

static int walk(const char *src, const char *dst, int depth)
{
    int dir = is_directory(src);
    if (!dir)
        return dst ? copy_file(src, dst) : unlink(src);
    if (depth > 32 || (dst && mkdir(dst, 0755)))
        return -1;
    char (*names)[256] = NULL;
    int n = 0, room = 0, rc = 0;
    DIR *d = opendir(src);
    if (!d)
        return -1;
    struct dirent *de;
    while ((de = readdir(d)))
    {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
            continue;
        if (n == room)
        {
            room = room ? room * 2 : 32;
            void *grown = realloc(names, room * sizeof(*names));
            if (!grown)
            {
                rc = -1;
                break;
            }
            names = grown;
        }
        snprintf(names[n++], 256, "%s", de->d_name);
    }
    closedir(d);
    for (int i = 0; i < n && !rc; i++)
    {
        char a[P], b[P];
        if (join(a, src, names[i]) || (dst && join(b, dst, names[i])))
            rc = -1;
        else
            rc = walk(a, dst ? b : NULL, depth + 1);
    }
    free(names);
    if (!rc && !dst)
        rc = rmdir(src);
    return rc;
}

static int inside(const char *parent, const char *child)
{
    size_t n = strlen(parent);
    return !strncasecmp(parent, child, n) && (child[n] == '/' || child[n] == '\0');
}

static int free_name(char *out, const char *dir, const char *name, int is_dir)
{
    if (join(out, dir, name))
        return -1;
    const char *dot = is_dir ? NULL : strrchr(name, '.');
    int stem = dot && dot != name ? (int)(dot - name) : (int)strlen(name);
    for (int i = 1; exists(out) && i < 1000; i++)
    {
        char alt[256];
        if (snprintf(alt, sizeof(alt), "%.*s copy %d%s", stem, name, i, name + stem) >= (int)sizeof(alt) || join(out, dir, alt))
            return -1;
    }
    return exists(out) ? -1 : 0;
}

static int in_trash(void)
{
    return trash_files[0] && inside(trash_files, cwd);
}

static int trash_ready(void)
{
    char root[P];
    if (!home[0] || join(root, home, ".Trash") || join(trash_files, root, "files") ||
        join(trash_paths, root, "paths"))
        return 0;
    return (mkdir(root, 0700) == 0 || is_directory(root)) &&
           (mkdir(trash_files, 0700) == 0 || is_directory(trash_files)) &&
           (mkdir(trash_paths, 0700) == 0 || is_directory(trash_paths));
}

static int move_to_trash(const char *source, int directory)
{
    char dest[P], index_entry[P];
    if (!trash_ready() || !inside(home, source) || inside(trash_files, source) ||
        free_name(dest, trash_files, base_name(source), directory) ||
        join(index_entry, trash_paths, base_name(dest)))
        return -1;
    int fd = open(index_entry, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0)
        return -1;
    size_t length = strlen(source) + 1;
    int saved = write(fd, source, length) == (ssize_t)length && fsync(fd) == 0;
    if (close(fd) != 0)
        saved = 0;
    if (saved && rename(source, dest) == 0)
        return 0;
    unlink(index_entry);
    return -1;
}

static void restore_from_trash(void)
{
    int restored = 0, failed = 0;
    for (int i = 0; i < count; ++i) {
        if (!items[i].selected)
            continue;
        char source[P], index_entry[P], dest[P] = {0}, parent[P];
        if (join(source, trash_files, items[i].name) || join(index_entry, trash_paths, items[i].name)) {
            ++failed;
            continue;
        }
        FILE *f = fopen(index_entry, "rb");
        size_t used = f ? fread(dest, 1, sizeof(dest), f) : 0;
        if (f)
            fclose(f);
        if (!used || used >= sizeof(dest) || dest[used - 1] != 0 || !inside(home, dest) ||
            inside(trash_files, dest) || inside(trash_paths, dest)) {
            ++failed;
            continue;
        }
        parent_of(parent, dest);
        char original_name[P];
        snprintf(original_name, sizeof(original_name), "%s", base_name(dest));
        if ((exists(dest) && free_name(dest, parent, original_name, items[i].is_dir)) ||
            rename(source, dest)) {
            ++failed;
            continue;
        }
        unlink(index_entry);
        ++restored;
    }
    reload();
    say("Restored %d, failed %d", restored, failed);
}

static void open_trash(void)
{
    if (!trash_ready()) {
        say(cookie_tr("Trash is unavailable"));
        return;
    }
    if (desktop_view) {
        char *args[] = {"/bin/shelf", trash_files, NULL};
        if (zen_spawn(args[0], args) <= 0)
            say(cookie_tr("Could not open Trash"));
    } else {
        navigate(trash_files);
    }
}

static void clip_set(int cut)
{
    int n = selection_count();
    if (!n)
        return;
    void *grown = realloc(clip, n * sizeof(*clip));
    if (!grown)
        return;
    clip = grown;
    clip_count = 0;
    clip_cut = cut;
    for (int i = 0; i < count; i++)
        if (items[i].selected && !join(clip[clip_count], cwd, items[i].name))
            clip_count++;
    if (home[0]) {
        char path[P];
        if (!join(path, home, ".file-clipboard")) {
            FILE *fp = fopen(path, "wb");
            if (fp) {
                fputc(cut ? 'X' : 'C', fp);
                for (int i = 0; i < clip_count; ++i)
                    fwrite(clip[i], 1, strlen(clip[i]) + 1, fp);
                fclose(fp);
            }
        }
    }
    say("%s %d item%s", cut ? cookie_tr("Cut") : cookie_tr("Copied"), clip_count, clip_count == 1 ? "" : "s");
}

static void load_clipboard(void)
{
    char path[P];
    if (!home[0] || join(path, home, ".file-clipboard"))
        return;
    FILE *fp = fopen(path, "rb");
    clip_count = 0;
    if (!fp)
        return;
    int type = fgetc(fp);
    char (*read)[P] = malloc(MAX_RESULTS * sizeof(*read));
    if (!read || (type != 'X' && type != 'C')) {
        free(read);
        fclose(fp);
        return;
    }
    clip_cut = type == 'X';
    int c, length = 0;
    while (clip_count < MAX_RESULTS && (c = fgetc(fp)) != EOF) {
        if (c == 0) {
            read[clip_count][length] = 0;
            if (length && inside(home, read[clip_count]))
                ++clip_count;
            length = 0;
        } else if (length < P - 1) {
            read[clip_count][length++] = (char)c;
        } else {
            break;
        }
    }
    fclose(fp);
    free(clip);
    clip = read;
}

static void paste(void)
{
    if (in_trash())
        return;
    load_clipboard();
    int ok = 0, failed = 0;
    for (int i = 0; i < clip_count; i++)
    {
        const char *src = clip[i];
        char dst[P];
        int dir = is_directory(src);
        if (!exists(src) || (dir && inside(src, cwd)))
        {
            failed++;
            continue;
        }
        if (clip_cut && !join(dst, cwd, base_name(src)) && !strcasecmp(src, dst))
            continue;
        if (free_name(dst, cwd, base_name(src), dir))
        {
            failed++;
            continue;
        }
        int rc;
        if (!clip_cut)
            rc = walk(src, dst, 0);
        else if ((rc = rename(src, dst)) && errno == EXDEV && !(rc = walk(src, dst, 0)))
            rc = walk(src, NULL, 0);
        rc ? failed++ : ok++;
    }
    if (clip_cut && !failed) {
        clip_count = 0;
        char path[P];
        if (home[0] && !join(path, home, ".file-clipboard"))
            unlink(path);
    }
    if (failed)
        say("Pasted %d, failed %d", ok, failed);
    else
        say("Pasted %d item%s", ok, ok == 1 ? "" : "s");
    reload();
}

static void duplicate(void)
{
    int ok = 0, failed = 0;
    for (int i = 0; i < count; i++)
    {
        char src[P], dst[P], dir[P];
        if (!items[i].selected)
            continue;
        int bad = join(src, cwd, items[i].name);
        if (!bad)
            parent_of(dir, src);
        if (bad || free_name(dst, dir, base_name(src), items[i].is_dir) || walk(src, dst, 0))
            failed++;
        else
            ok++;
    }
    if (!ok && !failed)
        return;
    if (failed)
        say("Duplicated %d, failed %d", ok, failed);
    else
        say("Duplicated %d", ok);
    reload();
}

static long long tree_size(const char *path, int depth)
{
    struct stat st;
    if (stat(path, &st))
        return 0;
    if (!S_ISDIR(st.st_mode))
        return (long long)st.st_size;
    DIR *d = depth < 8 ? opendir(path) : NULL;
    if (!d)
        return 0;
    long long total = 0;
    struct dirent *de;
    char child[P];
    while ((de = readdir(d)))
        if (strcmp(de->d_name, ".") && strcmp(de->d_name, "..") && !join(child, path, de->d_name))
            total += tree_size(child, depth + 1);
    closedir(d);
    return total;
}

static long long info_size;

static void finish(const char *result)
{
    if (opt_out)
    {
        FILE *f = fopen(opt_out, "w");
        if (!f)
        {
            say("Cannot return result");
            return;
        }
        fputs(result, f);
        fclose(f);
    }
    else
        puts(result);
    exit_code = 0;
    done = 1;
}

static int valid_app(const char *name)
{
    if (!*name || *name == '.' || strlen(name) > 31)
        return 0;
    for (const char *c = name; *c; ++c)
        if (!((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '-' || *c == '_'))
            return 0;
    return 1;
}

static int file_extension(const char *path, char (*ext)[24])
{
    const char *name = base_name(path), *dot = strrchr(name, '.');
    if (!dot || dot == name || !dot[1] || strlen(dot + 1) >= sizeof(*ext))
        return 0;
    snprintf(*ext, sizeof(*ext), "%s", dot + 1);
    return valid_app(*ext);
}

static int user_association(const char *path, char app[40])
{
    char ext[24], config[P], line[72];
    if (!home[0] || !file_extension(path, &ext) || join(config, home, ".file-associations"))
        return 0;
    FILE *fp = fopen(config, "r");
    if (!fp)
        return 0;
    for (unsigned n = 0; n < 256 && fgets(line, sizeof(line), fp); ++n) {
        char *equals = strchr(line, '=');
        if (!equals || !strchr(line, '\n'))
            continue;
        *equals++ = 0;
        equals[strcspn(equals, "\r\n")] = 0;
        if (!strcasecmp(ext, line) && valid_app(equals))
            snprintf(app, 40, "/bin/%s", equals);
    }
    fclose(fp);
    return app[0] && access(app, F_OK) == 0;
}

static void launch(const char *path)
{
    unsigned char magic[4] = {0};
    FILE *f = fopen(path, "rb");
    if (!f)
    {
        say("Cannot read %s", base_name(path));
        return;
    }
    if (ends_with(path, ".shortcut", 9)) {
        char application[P] = {0};
        int ready = fgets(application, sizeof(application), f) != NULL && fgetc(f) == EOF;
        fclose(f);
        application[sizeof(application) - 1] = 0;
        if (ready) {
            application[strcspn(application, "\r\n")] = 0;
            if (home[0] && inside(home, application) && !ends_with(application, ".shortcut", 9)) {
                if (is_directory(application)) {
                    char *args[] = {"/bin/shelf", application, NULL};
                    ready = zen_spawn(args[0], args) > 0;
                } else {
                    launch(application);
                    return;
                }
                say(ready ? cookie_tr("Opened %s") : "Unavailable shortcut: %s", base_name(path));
                return;
            }
            ready = !strncmp(application, "/bin/", 5) && valid_app(application + 5);
        }
        if (ready) {
            char *args[] = {application, NULL};
            ready = zen_spawn(application, args) > 0;
        }
        say(ready ? cookie_tr("Opened %s") : "Invalid or unavailable shortcut: %s", base_name(path));
        return;
    }
    size_t got = fread(magic, 1, 4, f);
    fclose(f);
    static const struct
    {
        const char *ext, *app, *flag;
    } types[] = {
        {".png", "/bin/glance"}, {".jpg", "/bin/glance"}, {".jpeg", "/bin/glance"}, {".bmp", "/bin/glance"},
        {".gif", "/bin/glance"}, {".tga", "/bin/glance"}, {".psd", "/bin/glance"}, {".hdr", "/bin/glance"},
        {".wav", "/bin/audio_player"}, {".mp3", "/bin/audio_player"},
        {".pic", "/bin/glance"}, {".pnm", "/bin/glance"}, {".ppm", "/bin/glance"}, {".pgm", "/bin/glance"},
        {".cw", "/bin/classicube"}, {".lvl", "/bin/classicube"}, {".mine", "/bin/classicube"},
        {".fcm", "/bin/classicube"}, {".mclevel", "/bin/classicube"},
        {".html", "/bin/netsurf"}, {".htm", "/bin/netsurf"}, {".xhtml", "/bin/netsurf"},
        {".xht", "/bin/netsurf"}, {".shtml", "/bin/netsurf"}, {".svg", "/bin/netsurf"},
        {".wad", "/bin/doom", "-iwad"}};
    char url[P * 3 + 8];
    const char *app = "/bin/typer", *flag = NULL;
    char configured[40] = {0};
    for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); i++)
        if (ends_with(path, types[i].ext, strlen(types[i].ext)))
        {
            app = types[i].app;
            flag = types[i].flag;
        }
    if (user_association(path, configured)) {
        app = configured;
        flag = NULL;
    }
    char *argv[] = {(char *)app, (char *)(flag ? flag : path), flag ? (char *)path : NULL, NULL};
    if (!strcmp(app, "/bin/netsurf"))
    {
        if (got != 4 || memcmp(magic, "\177ELF", 4)) {
            if (access(app, X_OK) != 0 && access(app, F_OK) != 0) {
                say("Install NetSurf with Package Manager to open this file.");
                return;
            }
        }
        memcpy(url, "file://", 7);
        size_t used = 7;
        const char *digits = "0123456789ABCDEF";
        for (const unsigned char *p = (const unsigned char *)path; *p; p++) {
            unsigned char ch = *p;
            if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                (ch >= '0' && ch <= '9') || strchr("/-._~", ch)) {
                url[used++] = (char)ch;
            } else {
                url[used++] = '%';
                url[used++] = digits[ch >> 4];
                url[used++] = digits[ch & 15];
            }
        }
        url[used] = 0;
        argv[1] = url;
    }
    if (got == 4 && !memcmp(magic, "\177ELF", 4))
    {
        argv[0] = (char *)path;
        argv[1] = NULL;
    }
    if (zen_spawn(argv[0], argv) <= 0)
        say(cookie_tr("Could not open %s"), base_name(path));
    else
        say(cookie_tr("Opened %s"), base_name(path));
}

static void accept_save(void)
{
    char name[P], path[P];
    snprintf(name, sizeof(name), "%s", field);
    if (!valid_name(name))
    {
        say(cookie_tr("Enter a valid file name"));
        return;
    }
    if (*opt_filter && !matches_filter(name))
    {
        size_t used = strlen(name);
        snprintf(name + used, sizeof(name) - used, "%.*s", (int)strcspn(opt_filter, ";"), opt_filter);
    }
    if (join(path, cwd, name) || is_directory(path))
    {
        say(cookie_tr("That name cannot be used"));
        return;
    }
    if (exists(path))
    {
        snprintf(target, sizeof(target), "%s", path);
        dialog = DLG_OVERWRITE;
        return;
    }
    finish(path);
}

static void activate(int i)
{
    char path[P];
    if (i < 0 || i >= count || join(path, cwd, items[i].name))
        return;
    if (in_trash())
        return;
    if (items[i].is_dir && desktop_view) {
        char *args[] = {"/bin/shelf", path, NULL};
        if (zen_spawn(args[0], args) <= 0)
            say(cookie_tr("Could not open %s"), path);
    } else if (items[i].is_dir)
        navigate(path);
    else if (mode == MODE_OPEN)
        finish(path);
    else if (mode == MODE_SAVE)
    {
        char dir[P];
        parent_of(dir, path);
        snprintf(field, sizeof(field), "%s", base_name(path));
        if (strcmp(dir, cwd))
            navigate(dir);
        accept_save();
    }
    else if (mode == MODE_BROWSE)
        launch(path);
}

static void accept_picker(void)
{
    char path[P];
    if (mode == MODE_SAVE)
        accept_save();
    else if (mode == MODE_FOLDER)
    {
        if (cursor >= 0 && items[cursor].selected && !join(path, cwd, items[cursor].name))
            finish(path);
        else
            finish(cwd);
    }
    else if (cursor >= 0 && items[cursor].selected)
        activate(cursor);
    else
        say(cookie_tr("Select a file first"));
}

static void begin(int kind)
{
    int n = selection_count();
    if ((kind == DLG_RENAME || kind == DLG_INFO || kind == DLG_ASSOCIATE) && n != 1)
    {
        say(cookie_tr("Select exactly one item"));
        return;
    }
    if (kind == DLG_DELETE && !n)
        return;
    field[0] = '\0';
    for (int i = 0; i < count; i++)
        if (items[i].selected)
        {
            join(target, cwd, items[i].name);
            if (kind == DLG_RENAME)
                snprintf(field, sizeof(field), "%s", base_name(items[i].name));
            if (kind == DLG_ASSOCIATE &&
                (!home[0] || items[i].is_dir || !file_extension(items[i].name, &association_target))) {
                say(cookie_tr("Select a file with an extension"));
                return;
            }
            break;
        }
    if (kind == DLG_INFO)
        info_size = tree_size(target, 0);
    dialog = kind;
    focus_field = kind <= DLG_MKFILE || kind == DLG_SHORTCUT || kind == DLG_ASSOCIATE;
}

static void commit_dialog(void)
{
    char path[P];
    int kind = dialog;
    if (kind == DLG_OVERWRITE)
    {
        dialog = DLG_NONE;
        finish(target);
        return;
    }
    if (kind == DLG_INFO)
    {
        dialog = DLG_NONE;
        return;
    }
    if (kind == DLG_DELETE)
    {
        int failed = 0, permanent = in_trash() || !home[0];
        for (int i = 0; i < count; i++) {
            if (!items[i].selected)
                continue;
            if (join(path, cwd, items[i].name) ||
                (permanent ? walk(path, NULL, 0) : move_to_trash(path, items[i].is_dir))) {
                ++failed;
            } else if (permanent && !strcmp(cwd, trash_files)) {
                char index_entry[P];
                if (!join(index_entry, trash_paths, items[i].name))
                    unlink(index_entry);
            }
        }
        say(failed ? "Could not delete %d item(s)" : permanent ? cookie_tr("Deleted") : cookie_tr("Moved to Trash"), failed);
    }
    else if (kind == DLG_ASSOCIATE)
    {
        char application[40], config[P];
        if (!valid_app(field) || join(config, home, ".file-associations")) {
            say("Enter an application name from /bin");
            return;
        }
        snprintf(application, sizeof(application), "/bin/%s", field);
        if (access(application, F_OK)) {
            say("Application is unavailable");
            return;
        }
        FILE *fp = fopen(config, "a");
        int ok = fp && fprintf(fp, "%s=%s\n", association_target, field) > 0;
        if (fp && fclose(fp))
            ok = 0;
        say(ok ? "Default application saved" : "Could not save the association");
    }
    else if (kind == DLG_SHORTCUT)
    {
        if (valid_app(field))
            snprintf(path, sizeof(path), "/bin/%s", field);
        else if (home[0] && inside(home, field) && !ends_with(field, ".shortcut", 9))
            snprintf(path, sizeof(path), "%s", field);
        else
            path[0] = 0;
        if (!path[0] || !exists(path)) {
            say("Enter an app name or a path in your home folder");
            return;
        }
        char name[P], entry[P];
        if (snprintf(name, sizeof(name), "%s.shortcut", base_name(path)) >= (int)sizeof(name) ||
            join(entry, cwd, name)) {
            say("The shortcut name is too long");
            return;
        }
        int fd = open(entry, O_WRONLY | O_CREAT | O_EXCL, 0600);
        if (fd < 0) {
            say("Could not create the shortcut");
            return;
        }
        int written = write(fd, path, strlen(path)) == (ssize_t)strlen(path);
        if (close(fd) != 0 || !written) {
            unlink(entry);
            say("Could not save the shortcut");
            return;
        }
        say("Shortcut created");
    }
    else
    {
        char dir[P];
        if (kind == DLG_RENAME)
            parent_of(dir, target);
        else
            snprintf(dir, sizeof(dir), "%s", cwd);
        if (!valid_name(field) || join(path, dir, field))
        {
            say(cookie_tr("Invalid name"));
            return;
        }
        if (exists(path) && !(kind == DLG_RENAME && !strcasecmp(path, target)))
        {
            say(cookie_tr("%s already exists"), field);
            return;
        }
        int rc = 0;
        if (kind == DLG_RENAME)
            rc = strcmp(path, target) ? rename(target, path) : 0;
        else if (kind == DLG_MKDIR)
            rc = mkdir(path, 0755);
        else
        {
            FILE *f = fopen(path, "w");
            rc = !f || fclose(f);
        }
        say(rc ? cookie_tr("Operation failed") : cookie_tr("Done"));
    }
    dialog = DLG_NONE;
    reload();
}

static void move_cursor(int step, int extend)
{
    if (!count)
        return;
    int i = cursor < 0 ? 0 : cursor + step;
    i = i < 0 ? 0 : i >= count ? count - 1 : i;
    if (extend && (mode == MODE_BROWSE) && anchor >= 0)
    {
        for (int k = 0; k < count; k++)
            items[k].selected = (k - anchor) * (k - i) <= 0;
        cursor = i;
    }
    else
        select_only(i);
    if (mode == MODE_SAVE && !items[i].is_dir)
        snprintf(field, sizeof(field), "%s", base_name(items[i].name));
    follow_cursor = 1;
}

static uint32_t mods;

static void shortcut(const harp_event_t *ev)
{
    int ctrl = mods & HARP_MOD_CTRL;
    int simple = mode >= MODE_MESSAGE;
    if (ev->code == KEY_ESC)
    {
        if (dialog)
            dialog = DLG_NONE;
        else if (mode != MODE_BROWSE)
            done = 1;
        else
            for (int i = 0; i < count; i++)
                items[i].selected = 0;
        return;
    }
    if (simple || dialog || editing)
        return;
    if (in_trash() && (ev->code == KEY_F2 ||
        (ctrl && (ev->code == KEY_N || ev->code == KEY_X || ev->code == KEY_U || ev->code == KEY_R))))
        return;
    if (ev->code == KEY_UP)
        move_cursor(-1, mods & HARP_MOD_SHIFT);
    else if (ev->code == KEY_DOWN)
        move_cursor(1, mods & HARP_MOD_SHIFT);
    else if (ev->code == KEY_ENTER)
        mode == MODE_BROWSE ? activate(cursor) : accept_picker();
    else if (ev->code == KEY_BACKSPACE && !desktop_view)
        go_up();
    else if (ctrl && ev->code == KEY_H)
    {
        show_hidden = !show_hidden;
        reload();
    }
    else if (ctrl && ev->code == KEY_N)
        begin(DLG_MKDIR);
    else if (mode != MODE_BROWSE)
        return;
    else if (ctrl && ev->code == KEY_C)
        clip_set(0);
    else if (ctrl && ev->code == KEY_X)
        clip_set(1);
    else if (ctrl && ev->code == KEY_U)
        duplicate();
    else if (ctrl && ev->code == KEY_V)
        paste();
    else if ((ctrl && ev->code == KEY_R) || ev->code == KEY_F2)
        begin(DLG_RENAME);
    else if ((ctrl && ev->code == KEY_D) || ev->code == KEY_DELETE)
        begin(DLG_DELETE);
    else if (ctrl && ev->code == KEY_A)
        for (int i = 0; i < count; i++)
            items[i].selected = 1;
}

static int desktop_rows(void)
{
    int rows = (nh->win->h - 92) / 95;
    return rows > 0 ? rows : 1;
}

static int desktop_page_size(void)
{
    int cols = (nh->win->w - 16) / 114;
    return desktop_rows() * (cols > 0 ? cols : 1);
}

static struct nk_rect desktop_cell(int i)
{
    int visible = items[i].slot - desktop_page * desktop_page_size();
    int rows = desktop_rows();
    if (visible < 0 || visible >= desktop_page_size())
        return nk_rect(-1000, -1000, 0, 0);
    return nk_rect(16 + (visible / rows) * 114, 17 + (visible % rows) * 95, 106, 86);
}

static void page_desktop(int step)
{
    int page = desktop_page + step, limit = 0;
    for (int i = 0; i < count; ++i)
        if (items[i].slot > limit)
            limit = items[i].slot;
    limit /= desktop_page_size();
    desktop_page = page < 0 ? 0 : page > limit ? limit : page;
}

static int desktop_hit(int x, int y)
{
    for (int i = 0; i < count; ++i) {
        struct nk_rect cell = desktop_cell(i);
        if (x >= cell.x && x < cell.x + cell.w && y >= cell.y && y < cell.y + cell.h)
            return i;
    }
    return -1;
}

static void move_selection_to_folder(int index)
{
    if (index < 0 || !items[index].is_dir || items[index].selected)
        return;
    char directory[P];
    if (join(directory, cwd, items[index].name))
        return;
    unsigned moved = 0;
    for (int i = 0; i < count; ++i) {
        char source[P], dest[P];
        if (items[i].selected && !join(source, cwd, items[i].name) &&
            !free_name(dest, directory, items[i].name, items[i].is_dir) && rename(source, dest) == 0)
            ++moved;
    }
    reload();
    say(moved ? "Moved %u item(s)" : "Items could not be moved", moved);
}

static void position_icons(void)
{
    int col = (pointer_x - 16) / 114, row = (pointer_y - 17) / 95;
    if (pointer_x < 16 || pointer_y < 17 || row >= desktop_rows())
        return;
    int local = col * desktop_rows() + row, capacity = desktop_page_size();
    if (local >= capacity)
        return;
    int target = local + desktop_page * capacity;
    int distance = target - items[drag_item].slot;
    for (int i = 0; i < count; ++i) {
        if (!items[i].selected)
            continue;
        int shifted = items[i].slot + distance;
        if (shifted < desktop_page * capacity || shifted >= (desktop_page + 1) * capacity ||
            shifted >= MAX_RESULTS)
            return;
        for (int j = 0; j < count; ++j)
            if (!items[j].selected && items[j].slot == shifted)
                return;
    }
    char file[P];
    FILE *layout = join(file, home, ".desktop-layout") ? NULL : fopen(file, "w");
    for (int i = 0; i < count; ++i) {
        if (items[i].selected)
            items[i].slot += distance;
        if (layout && !strpbrk(items[i].name, "\t\r\n"))
            fprintf(layout, "%d\t%s\n", items[i].slot, items[i].name);
    }
    if (layout)
        fclose(layout);
}

static void desktop_pointer(const harp_event_t *ev)
{
    static int primary;
    const int event = ev->type;
    pointer_x = ev->x;
    pointer_y = ev->y;
    if (dialog || desktop_popup)
        return;
    if (event == HARP_EVENT_MOUSE_MOVE && primary &&
        (abs(pointer_x - press_x) > 5 || abs(pointer_y - press_y) > 5))
        drag_motion = 1;
    if (event != HARP_EVENT_MOUSE_BUTTON)
        return;
    int over = desktop_hit(pointer_x, pointer_y);
    if (ev->code == BTN_RIGHT && !ev->value) {
        if (over >= 0 && !items[over].selected)
            select_only(over);
        else if (over < 0)
            select_only(-1);
    } else if (ev->code == BTN_LEFT && ev->value) {
        primary = 1;
        press_x = pointer_x;
        press_y = pointer_y;
        drag_item = over;
        drag_motion = 0;
    } else if (ev->code == BTN_LEFT && primary) {
        primary = 0;
        if (drag_motion && drag_item >= 0) {
            if (!items[drag_item].selected)
                select_only(drag_item);
            if (over >= 0)
                move_selection_to_folder(over);
            else
                position_icons();
        } else if (drag_motion) {
            int x0 = pointer_x < press_x ? pointer_x : press_x;
            int y0 = pointer_y < press_y ? pointer_y : press_y;
            int x1 = pointer_x > press_x ? pointer_x : press_x;
            int y1 = pointer_y > press_y ? pointer_y : press_y;
            for (int i = 0; i < count; ++i) {
                struct nk_rect cell = desktop_cell(i);
                items[i].selected = cell.w && cell.x <= x1 && cell.y <= y1 &&
                                   cell.x + cell.w >= x0 && cell.y + cell.h >= y0;
            }
        } else if (over >= 0) {
            click_row(over);
        } else {
            select_only(-1);
        }
        drag_item = -1;
        drag_motion = 0;
    }
}

static int shelf_row_at(int x, int y)
{
    struct nk_context *ctx = &nh->ctx;
    if (x < shelf_rows.x || y < shelf_rows.y || x >= shelf_rows.x + shelf_rows.w ||
        y >= shelf_rows.y + shelf_rows.h)
        return -1;
    int offset = y - (int)(shelf_rows.y + ctx->style.window.group_padding.y) + (int)shelf_scroll;
    int step = ROW_H + (int)ctx->style.window.spacing.y;
    int row = offset / step;
    return offset >= 0 && row < count ? row : -1;
}

static void shelf_drag(const harp_event_t *ev)
{
    if (mode != MODE_BROWSE || dialog || shelf_popup || in_trash())
        return;
    if (ev->type == HARP_EVENT_MOUSE_MOVE) {
        if (shelf_pressed >= 0 && (abs(ev->x - shelf_start_x) > 5 || abs(ev->y - shelf_start_y) > 5))
            shelf_moved = 1;
        return;
    }
    if (ev->code != BTN_LEFT)
        return;
    int row = shelf_row_at(ev->x, ev->y);
    if (ev->value) {
        shelf_pressed = row;
        shelf_start_x = ev->x;
        shelf_start_y = ev->y;
        shelf_moved = 0;
    } else {
        if (shelf_moved && shelf_pressed >= 0 && shelf_pressed < count) {
            if (!items[shelf_pressed].selected)
                select_only(shelf_pressed);
            move_selection_to_folder(row);
            suppress_row_click = 1;
        }
        shelf_pressed = -1;
    }
}

static void feed(void)
{
    static harp_event_t keys[32];
    int nkeys = 0;
    harp_event_t ev;
    nk_input_begin(&nh->ctx);
    nk_input_key(&nh->ctx, NK_KEY_TEXT_SELECT_ALL, 0);
    nh->had_event = 0;
    while (harp_poll_event(nh->win, &ev))
    {
        if (!desktop_view || ev.type != HARP_EVENT_MOUSE_MOVE || dialog || desktop_popup || drag_motion ||
            desktop_hit(pointer_x, pointer_y) != desktop_hit(ev.x, ev.y))
            nh->had_event = 1;
        if (ev.type == HARP_EVENT_CLOSE_REQ)
            nh->close_req = 1;
        else if (ev.type == HARP_EVENT_BLUR)
            mods = 0;
        else if (ev.type == HARP_EVENT_MOUSE_MOVE)
        {
            nk_input_motion(&nh->ctx, ev.x, ev.y);
            if (desktop_view)
                desktop_pointer(&ev);
            else
                shelf_drag(&ev);
        }
        else if (ev.type == HARP_EVENT_MOUSE_WHEEL) {
            if (desktop_view && !desktop_popup && !dialog)
                page_desktop(ev.value < 0 ? 1 : -1);
            else
                nk_input_scroll(&nh->ctx, nk_vec2(0.0f, (float)ev.value));
        }
        else if (ev.type == HARP_EVENT_MOUSE_BUTTON)
        {
            mods = ev.modifiers;
            if (desktop_view)
                desktop_pointer(&ev);
            else
                shelf_drag(&ev);
            int b = ev.code == BTN_RIGHT ? NK_BUTTON_RIGHT : ev.code == BTN_MIDDLE ? NK_BUTTON_MIDDLE : NK_BUTTON_LEFT;
            nk_input_button(&nh->ctx, b, ev.x, ev.y, ev.value != 0);
        }
        else if (ev.type == HARP_EVENT_KEY)
        {
            mods = ev.modifiers;
            if (!ev.value)
                continue;
            if (ev.code == KEY_A && (mods & HARP_MOD_CTRL))
                nk_input_key(&nh->ctx, NK_KEY_TEXT_SELECT_ALL, 1);
            else if (ev.code == KEY_BACKSPACE)
                nk_input_key(&nh->ctx, NK_KEY_BACKSPACE, 1);
            else if (ev.code == KEY_ENTER)
                nk_input_key(&nh->ctx, NK_KEY_ENTER, 1);
            else if (ev.code == KEY_LEFT)
                nk_input_key(&nh->ctx, NK_KEY_LEFT, 1);
            else if (ev.code == KEY_RIGHT)
                nk_input_key(&nh->ctx, NK_KEY_RIGHT, 1);
            else if (!(mods & HARP_MOD_CTRL) && ev.key >= 0x20 && ev.key < 0x7F)
                nk_input_char(&nh->ctx, (char)ev.key);
            if (nkeys < 32)
                keys[nkeys++] = ev;
        }
    }
    nk_input_end(&nh->ctx);
    for (int i = 0; i < nkeys; i++)
        shortcut(&keys[i]);
    if (!nh->had_event)
    {
        struct timespec idle = {0, 8000000};
        nanosleep(&idle, NULL);
    }
}

static int text_field(char *buf)
{
    int len = (int)strlen(buf);
    if (focus_field && buf == field)
    {
        nk_edit_focus(&nh->ctx, 0);
        nh->ctx.current->edit.cursor = len;
        focus_field = 0;
    }
    nk_flags f = nk_edit_string(&nh->ctx, NK_EDIT_FIELD | NK_EDIT_SIG_ENTER, buf, &len, P - 1, nk_filter_default);
    buf[len] = '\0';
    if (f & NK_EDIT_ACTIVE)
        editing = 1;
    return (f & NK_EDIT_COMMITED) != 0;
}

static void size_text(char *out, size_t n, long long v)
{
    if (v < 1024)
        snprintf(out, n, "%lld B", v);
    else if (v < 1024 * 1024)
        snprintf(out, n, "%lld KB", v / 1024);
    else
        snprintf(out, n, "%lld.%lld MB", v >> 20, (v % (1 << 20)) * 10 >> 20);
}

static void click_row(int i)
{
    long long now = now_ms();
    int twice = last_click == i && now - last_click_ms < 400;
    last_click = i;
    last_click_ms = now;
    if (mode == MODE_BROWSE && (mods & HARP_MOD_CTRL))
    {
        items[i].selected = !items[i].selected;
        cursor = anchor = i;
        return;
    }
    if (mode == MODE_BROWSE && (mods & HARP_MOD_SHIFT) && anchor >= 0)
    {
        for (int k = 0; k < count; k++)
            items[k].selected = (k - anchor) * (k - i) <= 0;
        cursor = i;
        return;
    }
    select_only(i);
    if (mode == MODE_SAVE && !items[i].is_dir)
        snprintf(field, sizeof(field), "%s", base_name(items[i].name));
    if (twice)
    {
        last_click = -1;
        activate(i);
    }
}

static int menu_item(const char *label)
{
    return nk_contextual_item_label(&nh->ctx, cookie_tr(label), NK_TEXT_LEFT);
}

static void load_bitmap(nk_harp_bitmap_t *bitmap, const char *path)
{
    int w, h, channels;
    if (!stbi_info(path, &w, &h, &channels) || w <= 0 || h <= 0 || (size_t)w * h > 4096U * 2160U)
        return;
    unsigned char *pixels = stbi_load(path, &w, &h, &channels, 4);
    if (pixels) {
        stbi_image_free((void *)bitmap->rgba);
        *bitmap = (nk_harp_bitmap_t){w, h, pixels};
    }
}

static int prepare_avatar(const char *source, const char *dest)
{
    nk_harp_bitmap_t bitmap = {0};
    load_bitmap(&bitmap, source);
    if (!bitmap.rgba)
        return 1;
    int size = bitmap.width < bitmap.height ? bitmap.width : bitmap.height;
    int offset_x = (bitmap.width - size) / 2;
    int offset_y = (bitmap.height - size) / 2;
    uint8_t row[GREETER_AVATAR_EDGE * 4];
    int fd = open(dest, O_WRONLY | O_CREAT | O_EXCL, 0600);
    int ok = fd >= 0;
    for (int y = 0; ok && y < GREETER_AVATAR_EDGE; ++y) {
        int sy = offset_y + y * size / GREETER_AVATAR_EDGE;
        for (int x = 0; x < GREETER_AVATAR_EDGE; ++x) {
            int sx = offset_x + x * size / GREETER_AVATAR_EDGE;
            memcpy(row + x * 4, bitmap.rgba + 4 * (sy * bitmap.width + sx), 4);
        }
        ok = write(fd, row, sizeof(row)) == (ssize_t)sizeof(row);
    }
    if (fd >= 0) {
        if (close(fd))
            ok = 0;
        if (!ok)
            unlink(dest);
    }
    stbi_image_free((void *)bitmap.rgba);
    return ok ? 0 : 1;
}

static int wallpaper_setting(int reset, int load, const char *selection)
{
    char config[P], image[P];
    if (!home[0] || join(config, home, ".wallpaper") || join(image, home, ".wallpaper.png"))
        return 0;
    if (reset) {
        unlink(config);
        if (unlink(image) == 0 || errno == ENOENT) {
            stbi_image_free((void *)wallpaper.rgba);
            memset(&wallpaper, 0, sizeof(wallpaper));
            return 1;
        }
        return 0;
    }
    char path[P] = {0};
    if (load) {
        if (exists(image)) {
            load_bitmap(&wallpaper, image);
            return wallpaper.rgba != NULL;
        }
        FILE *fp = fopen(config, "rb");
        if (!fp) {
            stbi_image_free((void *)wallpaper.rgba);
            memset(&wallpaper, 0, sizeof(wallpaper));
            return 0;
        }
        size_t got = fread(path, 1, sizeof(path), fp);
        fclose(fp);
        if (!got || got == sizeof(path) || path[got - 1] != 0)
            return 0;
    } else if (selection) {
        if (snprintf(path, sizeof(path), "%s", selection) >= (int)sizeof(path))
            return 0;
    } else if (cursor < 0 || items[cursor].is_dir || join(path, cwd, items[cursor].name)) {
        say("Select a PNG image");
        return 0;
    }
    if (!inside(home, path) || !ends_with(path, ".png", 4))
        return 0;
    nk_harp_bitmap_t candidate = {0};
    load_bitmap(&candidate, path);
    if (!candidate.rgba) {
        say("Could not load that PNG");
        return 0;
    }
    int ok = 1;
    if (!load) {
        char stage[P], previous[P];
        ok = !join(stage, home, ".wallpaper-new.png") &&
             !join(previous, home, ".wallpaper-old.png") && copy_file(path, stage) == 0;
        if (ok) {
            unlink(previous);
            ok = (rename(image, previous) == 0 || errno == ENOENT) && rename(stage, image) == 0;
            if (!ok)
                rename(previous, image);
            else
                unlink(config);
            unlink(stage);
        }
    }
    if (ok) {
        stbi_image_free((void *)wallpaper.rgba);
        wallpaper = candidate;
    } else {
        stbi_image_free((void *)candidate.rgba);
        say("Could not save the wallpaper setting");
    }
    return ok;
}

static void draw_bitmap(struct nk_command_buffer *canvas, struct nk_rect area, nk_harp_bitmap_t *bitmap)
{
    if (bitmap->rgba) {
        struct nk_image image = nk_image_ptr(bitmap);
        nk_draw_image(canvas, area, &image, nk_rgb(255, 255, 255));
    }
}

static void draw_desktop(void)
{
    struct nk_context *c = &nh->ctx;
    struct nk_command_buffer *canvas = nk_window_get_canvas(c);
    int width = nh->win->w, height = nh->win->h;
    if (wallpaper.rgba) {
        int crop_w = wallpaper.width, crop_h = wallpaper.height;
        if (crop_w * height > crop_h * width)
            crop_w = crop_h * width / height;
        else
            crop_h = crop_w * height / width;
        struct nk_rect crop = nk_rect((wallpaper.width - crop_w) / 2,
            (wallpaper.height - crop_h) / 2, crop_w, crop_h);
        struct nk_image image = nk_subimage_ptr(&wallpaper, wallpaper.width, wallpaper.height, crop);
        nk_draw_image(canvas, nk_rect(0, 0, width, height), &image, nk_rgb(255, 255, 255));
    }
    int hovered = desktop_hit(pointer_x, pointer_y);
    for (int i = 0; i < count; ++i) {
        struct nk_rect cell = desktop_cell(i);
        if (!cell.w || cell.x + cell.w > width)
            continue;
        int selected = items[i].selected;
        struct nk_color text = NK_COOKIE(COOKIE_TEXT);
        if (selected)
            nk_fill_rect(canvas, cell, 7, NK_COOKIE(COOKIE_SELECTED));
        else if (i == hovered)
            nk_fill_rect(canvas, cell, 7, nk_rgba(36, 36, 36, 190));
        int icon = items[i].is_dir ? 0 : ends_with(items[i].name, ".shortcut", 9) ? 2 : 1;
        draw_bitmap(canvas, nk_rect(cell.x + 30, cell.y + 3, 46, 46), &desktop_images[icon]);
        char label[27];
        int cut = (int)strlen(items[i].name) - (icon == 2 ? 9 : 0);
        int visible = cut > 15 ? 12 : cut;
        snprintf(label, sizeof(label), "%.*s%s", visible, items[i].name, cut > 15 ? "..." : "");
        float tw = nh->nk_font.width(nh->nk_font.userdata, nh->nk_font.height, label, (int)strlen(label));
        float label_x = cell.x + (cell.w - tw) / 2;
        nk_fill_rect(canvas, nk_rect(label_x - 3, cell.y + 51, tw + 6, 20), 4, nk_rgba(20, 20, 20, 220));
        nk_draw_text(canvas, nk_rect(label_x, cell.y + 53, tw + 2, 18), label,
                     (int)strlen(label), &nh->nk_font, nk_rgba(0, 0, 0, 0), text);
    }
    if (drag_motion && drag_item < 0) {
        int x = pointer_x < press_x ? pointer_x : press_x;
        int y = pointer_y < press_y ? pointer_y : press_y;
        struct nk_rect bounds = nk_rect(x, y, abs(pointer_x - press_x), abs(pointer_y - press_y));
        nk_stroke_rect(canvas, bounds, 1, 1, NK_COOKIE(COOKIE_ACCENT));
    }
    if (status[0] && strcmp(status, "0 items")) {
        struct nk_rect footer = nk_rect(16, height - 81, 320, 24);
        nk_fill_rect(canvas, footer, 5, nk_rgba(20, 20, 20, 220));
        footer.x += 7;
        nk_draw_text(canvas, footer, status, (int)strlen(status), &nh->nk_font,
                     nk_rgba(0, 0, 0, 0), NK_COOKIE(COOKIE_TEXT));
    }
    desktop_popup = nk_contextual_begin(c, 0, nk_vec2(184, 360), nk_rect(0, 0, width, height - 50));
    if (desktop_popup) {
        floating_bounds = nk_window_get_bounds(c);
        nk_layout_row_dynamic(c, 25, 1);
        if (selection_count()) {
            if (menu_item("Open")) activate(cursor);
            if (menu_item("Set default app")) begin(DLG_ASSOCIATE);
            if (menu_item("Copy")) clip_set(0);
            if (menu_item("Cut")) clip_set(1);
            if (menu_item("Rename")) begin(DLG_RENAME);
            if (menu_item("Move to Trash")) begin(DLG_DELETE);
            if (menu_item("Set as wallpaper")) wallpaper_setting(0, 0, NULL);
        } else {
            if (menu_item("New folder")) begin(DLG_MKDIR);
            if (menu_item("New file")) begin(DLG_MKFILE);
            if (menu_item("New shortcut")) begin(DLG_SHORTCUT);
            if (menu_item("Reset wallpaper")) wallpaper_setting(1, 0, NULL);
            if (menu_item("Refresh")) reload();
        }
        if (menu_item("Paste")) paste();
        if (menu_item("Open Trash")) open_trash();
        nk_contextual_end(c);
    }
}

static void draw_list(float height)
{
    struct nk_context *c = &nh->ctx;
    struct nk_rect area = nk_widget_bounds(c);
    shelf_rows = area;
    if (mode == MODE_BROWSE && nk_input_is_mouse_click_in_rect(&c->input, NK_BUTTON_RIGHT, area))
    {
        nk_uint sx = 0, sy = 0;
        nk_group_get_scroll(c, "files", &sx, &sy);
        int i = (int)((c->input.mouse.pos.y - area.y - c->style.window.group_padding.y + sy) / (ROW_H + c->style.window.spacing.y));
        if (i >= 0 && i < count && !items[i].selected)
            select_only(i);
        else if (i < 0 || i >= count)
            select_only(-1);
        nh->force_redraw = 1;
    }
    shelf_popup = mode == MODE_BROWSE && nk_contextual_begin(c, 0, nk_vec2(168, 350), area);
    if (shelf_popup)
    {
        nk_layout_row_dynamic(c, 24, 1);
        if (in_trash()) {
            if (menu_item("Restore")) restore_from_trash();
            if (menu_item("Delete permanently")) begin(DLG_DELETE);
        } else {
            if (menu_item("Open")) activate(cursor);
            if (home[0] && menu_item("Set default app")) begin(DLG_ASSOCIATE);
            if (menu_item("Copy")) clip_set(0);
            if (menu_item("Cut")) clip_set(1);
            if (menu_item("Paste")) paste();
            if (menu_item("Rename")) begin(DLG_RENAME);
            if (menu_item(home[0] ? "Move to Trash" : "Delete permanently")) begin(DLG_DELETE);
            if (menu_item("New folder")) begin(DLG_MKDIR);
            if (menu_item("New file")) begin(DLG_MKFILE);
            if (home[0] && menu_item("New shortcut")) begin(DLG_SHORTCUT);
        }
        if (menu_item("Properties"))
            begin(DLG_INFO);
        nk_contextual_end(c);
    }
    if (follow_cursor)
    {
        nk_uint sx = 0, sy = 0;
        nk_group_get_scroll(c, "files", &sx, &sy);
        int step = ROW_H + (int)c->style.window.spacing.y;
        int top = cursor < 0 ? 0 : cursor * step;
        int view = (int)height - 20;
        if (cursor < 0)
            sy = 0;
        else if (top < (int)sy)
            sy = top;
        else if (top + step > (int)sy + view)
            sy = top + step - view;
        nk_group_set_scroll(c, "files", sx, sy);
        follow_cursor = 0;
        nh->force_redraw = 1;
    }
    if (!nk_group_begin(c, "files", NK_WINDOW_BORDER))
        return;
    int clicked = -1;
    for (int i = 0; i < count; i++)
    {
        char label[P + 2], size[32] = "folder";
        if (items[i].name[0] == '/')
        {
            char dir[P];
            parent_of(dir, items[i].name);
            snprintf(label, sizeof(label), "%s%s  -  %.*s", base_name(items[i].name), items[i].is_dir ? "/" : "", P / 2, dir);
        }
        else
            snprintf(label, sizeof(label), "%s%s", items[i].name, items[i].is_dir ? "/" : "");
        if (!items[i].is_dir)
            size_text(size, sizeof(size), items[i].size);
        nk_layout_row_begin(c, NK_DYNAMIC, ROW_H, 2);
        nk_layout_row_push(c, 0.80f);
        nk_bool sel = items[i].selected;
        if (nk_selectable_label(c, label, NK_TEXT_LEFT, &sel))
            clicked = i;
        nk_layout_row_push(c, 0.18f);
        nk_label_colored(c, size, NK_TEXT_RIGHT, NK_COOKIE(COOKIE_MUTED));
        nk_layout_row_end(c);
    }
    if (!count)
    {
        nk_layout_row_dynamic(c, ROW_H, 1);
        nk_label(c, cookie_tr("Nothing here"), NK_TEXT_CENTERED);
    }
    nk_group_end(c);
    nk_uint horizontal = 0;
    nk_group_get_scroll(c, "files", &horizontal, &shelf_scroll);
    if (clicked >= 0 && !suppress_row_click)
        click_row(clicked);
    suppress_row_click = 0;
}

static void draw_buttons(const char *yes, const char *no)
{
    struct nk_context *c = &nh->ctx;
    nk_layout_row_dynamic(c, 28, 4);
    nk_spacing(c, no ? 2 : 3);
    if (no && nk_button_label(c, no))
        dialog ? (void)(dialog = DLG_NONE) : (void)(done = 1);
    if (nk_button_label(c, yes))
    {
        if (dialog)
            commit_dialog();
        else if (mode == MODE_INPUT)
            finish(field);
        else
            finish("ok");
    }
}

static void draw_dialog(void)
{
    struct nk_context *c = &nh->ctx;
    const char *titles[] = {"", "Rename", "New folder", "New file",
        in_trash() || !home[0] ? "Delete permanently?" : "Move to Trash?",
        "Replace existing file?", "Properties", "New shortcut", "Set default app"};
    nk_layout_row_dynamic(c, 24, 1);
    nk_label(c, cookie_tr(titles[dialog]), NK_TEXT_LEFT);
    if (dialog <= DLG_MKFILE || dialog == DLG_SHORTCUT || dialog == DLG_ASSOCIATE)
    {
        nk_layout_row_dynamic(c, 28, 1);
        if (text_field(field))
        {
            commit_dialog();
            return;
        }
        nk_layout_row_dynamic(c, 20, 1);
        nk_label_colored(c, status, NK_TEXT_LEFT, NK_COOKIE(COOKIE_MUTED));
    }
    else if (dialog == DLG_DELETE)
    {
        char line[320];
        int n = selection_count();
        if (n == 1)
            snprintf(line, sizeof(line), "%s", base_name(target));
        else
            snprintf(line, sizeof(line), cookie_tr("%d items"), n);
        nk_layout_row_dynamic(c, 22, 1);
        nk_label(c, line, NK_TEXT_LEFT);
    }
    else
    {
        struct stat st;
        nk_layout_row_dynamic(c, 22, 1);
        nk_label_wrap(c, target);
        if (dialog == DLG_INFO && !stat(target, &st))
        {
            char line[96], size[32];
            size_text(size, sizeof(size), info_size);
            snprintf(line, sizeof(line), "%s, %s", S_ISDIR(st.st_mode) ? cookie_tr("Folder") : cookie_tr("File"), size);
            nk_label(c, line, NK_TEXT_LEFT);
            time_t t = st.st_mtime;
            struct tm *tm = localtime(&t);
            if (t && tm && strftime(line, sizeof(line), "Modified %Y-%m-%d %H:%M", tm))
                nk_label(c, line, NK_TEXT_LEFT);
        }
    }
    draw_buttons(dialog == DLG_DELETE ? (in_trash() || !home[0] ? "Delete" : "Move") :
                 dialog == DLG_OVERWRITE ? "Replace" : "OK",
                 dialog == DLG_INFO ? NULL : "Cancel");
}

static void draw_simple(void)
{
    struct nk_context *c = &nh->ctx;
    nk_layout_row_dynamic(c, mode == MODE_INPUT ? 40 : 90, 1);
    nk_label_wrap(c, opt_text);
    if (mode == MODE_INPUT)
    {
        nk_layout_row_dynamic(c, 28, 1);
        if (text_field(field))
            finish(field);
    }
    draw_buttons(mode == MODE_CONFIRM ? "Yes" : "OK",
                 mode == MODE_MESSAGE ? NULL : mode == MODE_CONFIRM ? "No" : "Cancel");
}

static int side_button(const char *label)
{
    struct nk_context *c = &nh->ctx;
    struct nk_style_button style = c->style.button;
    style.text_alignment = NK_TEXT_LEFT;
    style.padding = nk_vec2(10, 2);
    style.normal = nk_style_item_color(NK_COOKIE(COOKIE_SURFACE));
    style.border = 0.0f;
    return nk_button_label_styled(c, &style, cookie_tr(label));
}

static void side_heading(struct nk_context *c, const char *label)
{
    nk_layout_row_dynamic(c, 20, 1);
    nk_label_colored(c, cookie_tr(label), NK_TEXT_LEFT, NK_COOKIE(COOKIE_ACCENT));
    nk_layout_row_dynamic(c, 24, 1);
}

static void draw_sidebar(void)
{
    struct nk_context *c = &nh->ctx;
    if (!nk_group_begin(c, "side", 0))
        return;
    if (in_trash()) {
        side_heading(c, "Trash");
        if (side_button("Restore")) restore_from_trash();
        if (side_button("Delete forever")) begin(DLG_DELETE);
        if (side_button("Select all"))
            for (int i = 0; i < count; ++i)
                items[i].selected = 1;
        if (side_button("Home")) navigate(home);
        nk_group_end(c);
        return;
    }
    side_heading(c, mode == MODE_BROWSE ? "File actions" : "Folders");
    if (mode == MODE_BROWSE)
    {
        if (side_button("Open"))
            activate(cursor);
        if (side_button("Copy"))
            clip_set(0);
        if (side_button("Cut"))
            clip_set(1);
        if (side_button("Paste"))
            paste();
        if (side_button("Duplicate"))
            duplicate();
        if (side_button("Rename"))
            begin(DLG_RENAME);
        if (home[0] && side_button("Open Trash"))
            open_trash();
        if (side_button(!home[0] ? "Delete" : "Move to Trash"))
            begin(DLG_DELETE);
        if (side_button("Select all"))
            for (int i = 0; i < count; i++)
                items[i].selected = 1;
        if (side_button("Properties"))
            begin(DLG_INFO);
        if (side_button("New file"))
            begin(DLG_MKFILE);
    }
    if (side_button("New folder"))
        begin(DLG_MKDIR);
    side_heading(c, "View");
    if (side_button(show_hidden ? "Hide dotfiles" : "Show hidden"))
    {
        show_hidden = !show_hidden;
        reload();
    }
    if (side_button(sort_names[sort_by]))
    {
        sort_by = (sort_by + 1) % 3;
        reload();
    }
    if (side_button("Refresh"))
        reload();
    nk_group_end(c);
}

static void draw_browser(int h)
{
    struct nk_context *c = &nh->ctx;
    nk_layout_row_begin(c, NK_STATIC, 32, 7);
    nk_layout_row_push(c, 30);
    if (nk_button_label(c, "<"))
        travel(-1);
    nk_layout_row_push(c, 30);
    if (nk_button_label(c, ">"))
        travel(1);
    nk_layout_row_push(c, 40);
    if (nk_button_label(c, cookie_tr("Up")))
        go_up();
    nk_layout_row_push(c, WIN_W - 30 - 30 - 40 - 40 - 50 - 160 - 60);
    int go = text_field(location);
    nk_layout_row_push(c, 40);
    if (nk_button_label(c, cookie_tr("Go")) || go)
    {
        char wanted[P];
        snprintf(wanted, sizeof(wanted), "%s", location);
        if (wanted[0] == '/')
            navigate(wanted);
        else
            say(cookie_tr("Use an absolute path"));
    }
    nk_layout_row_push(c, 50);
    nk_label_colored(c, cookie_tr("Search"), NK_TEXT_RIGHT, NK_COOKIE(COOKIE_MUTED));
    nk_layout_row_push(c, 160);
    char before[P];
    snprintf(before, sizeof(before), "%s", query);
    text_field(query);
    if (strcmp(before, query))
    {
        char typed[P];
        snprintf(typed, sizeof(typed), "%s", location);
        load_dir(cwd);
        snprintf(location, sizeof(location), "%s", typed);
    }
    nk_layout_row_end(c);

    int height = h - (mode == MODE_BROWSE ? 74 : mode == MODE_SAVE ? 118 : 84);
    nk_layout_row_begin(c, NK_STATIC, height, 2);
    nk_layout_row_push(c, SIDE_W);
    draw_sidebar();
    nk_layout_row_push(c, WIN_W - SIDE_W - 24);
    draw_list(height);
    nk_layout_row_end(c);

    if (mode == MODE_BROWSE)
    {
        nk_layout_row_dynamic(c, 18, 1);
        nk_label_colored(c, status, NK_TEXT_LEFT, NK_COOKIE(COOKIE_MUTED));
        return;
    }
    if (mode == MODE_SAVE)
    {
        nk_layout_row_dynamic(c, 28, 1);
        if (text_field(field))
            accept_save();
    }
    nk_layout_row_begin(c, NK_STATIC, 28, 3);
    nk_layout_row_push(c, WIN_W - 80 - 80 - 34);
    nk_label_colored(c, status, NK_TEXT_LEFT, NK_COOKIE(COOKIE_MUTED));
    nk_layout_row_push(c, 80);
    if (nk_button_label(c, cookie_tr("Cancel")))
        done = 1;
    nk_layout_row_push(c, 80);
    if (nk_button_label(c, mode == MODE_SAVE ? cookie_tr("Save") : mode == MODE_FOLDER ? cookie_tr("Choose") : cookie_tr("Open")))
        accept_picker();
    nk_layout_row_end(c);
}

int main(int argc, char **argv)
{
    cookie_locale_init();
    if (geteuid() && argc == 4 && !strcmp(argv[1], "--prepare-avatar"))
        return prepare_avatar(argv[2], argv[3]);
    const char *flags[] = {"", "--open", "--save", "--folder", "--message", "--confirm", "--input"};
    const char *start = "/";
    char account_cwd[P];
    if (geteuid() != 0 && getcwd(account_cwd, sizeof(account_cwd))) {
        start = account_cwd;
        if (!strncmp(account_cwd, "/home/", 6)) {
            size_t end = 6 + strcspn(account_cwd + 6, "/");
            snprintf(home, sizeof(home), "%.*s", (int)end, account_cwd);
        }
    }
    desktop_view = home[0] && argc == 2 && !strcmp(argv[1], "--desktop");
    if (home[0] && argc == 3 && !strcmp(argv[1], "--wallpaper"))
        return wallpaper_setting(!strcmp(argv[2], "--reset"), 0, argv[2]) ? 0 : 1;
    if (home[0])
        trash_ready();
    const char *title = NULL;
    for (int i = 1; !desktop_view && i < argc; i++)
    {
        int m = 0;
        for (int k = 1; k < 7; k++)
            if (!strcmp(argv[i], flags[k]))
                m = k;
        if (m)
            mode = m;
        else if (argv[i][0] != '-')
            start = argv[i];
        else if (i + 1 < argc)
        {
            const char *key = argv[i], *val = argv[++i];
            if (!strcmp(key, "--title"))
                title = val;
            else if (!strcmp(key, "--dir"))
                start = val;
            else if (!strcmp(key, "--filter"))
                opt_filter = val;
            else if (!strcmp(key, "--name"))
                snprintf(field, sizeof(field), "%s", val);
            else if (!strcmp(key, "--text"))
                opt_text = val;
            else if (!strcmp(key, "--out"))
                opt_out = val;
        }
    }
    const char *defaults[] = {"Shelf", "Open file", "Save file", "Choose folder", "Message", "Confirm", "Input"};
    opt_title = title ? title : cookie_tr(defaults[mode]);

    if (!harp_online())
    {
        fprintf(stderr, "%s: WM unreachable.\n", argv[0]);
        return 1;
    }
    int simple = mode >= MODE_MESSAGE;
    int w = simple ? 420 : WIN_W, h = simple ? 200 : WIN_H;
    if (desktop_view) {
        fb_info_t display = {0};
        if (zen_display_info(&display) || !display.width || !display.height ||
            display.width > HARP_SESSION_LIMIT || display.height > HARP_SESSION_LIMIT ||
            display.width * display.height * 4 > HARP_SESSION_BYTES ||
            join(desktop_dir, home, "Desktop") ||
            (mkdir(desktop_dir, 0700) && !is_directory(desktop_dir)))
            return 1;
        start = desktop_dir;
        w = (int)display.width;
        h = (int)display.height;
        load_bitmap(&desktop_images[0], "/lib/harp/icons/Shelf.png");
        load_bitmap(&desktop_images[1], "/lib/harp/icons/Typer.png");
        load_bitmap(&desktop_images[2], "/lib/harp/icons/Start_Menu.png");
        wallpaper_setting(0, 1, NULL);
    }
    focus_field = mode == MODE_INPUT;
    nh = nk_harp_init_surface(opt_title, desktop_view ? 0 : 60, desktop_view ? 0 : 40,
                              w, h, "/lib/fonts/default.ttf", desktop_view);
    if (!nh)
        return 1;
    if (!simple && load_dir(start))
        load_dir("/");

    int settle = 2;
    struct harp_desktop_popup previous_popup = {0};
    time_t desktop_scan = time(NULL);
    uint32_t desktop_seen = desktop_view ? desktop_fingerprint() : 0;
    char wallpaper_file[P] = {0};
    struct stat last_wallpaper = {0};
    if (desktop_view && !join(wallpaper_file, home, ".wallpaper.png"))
        stat(wallpaper_file, &last_wallpaper);
    while (!nh->close_req && !done)
    {
        feed();
        if (desktop_view && !dialog && !desktop_popup && !drag_motion && drag_item < 0) {
            time_t now = time(NULL);
            if (now != desktop_scan) {
                desktop_scan = now;
                uint32_t stamp = desktop_fingerprint();
                if (stamp && stamp != desktop_seen) {
                    desktop_seen = stamp;
                    reload();
                    page_desktop(0);
                    nh->force_redraw = 1;
                }
                struct stat current = {0};
                stat(wallpaper_file, &current);
                if (current.st_mtime != last_wallpaper.st_mtime || current.st_size != last_wallpaper.st_size ||
                    current.st_ino != last_wallpaper.st_ino) {
                    last_wallpaper = current;
                    wallpaper_setting(0, 1, NULL);
                    nh->force_redraw = 1;
                }
            }
        }
        int was = dialog;
        char shown[P];
        snprintf(shown, sizeof(shown), "%s", cwd);
        int had = nh->had_event;
        editing = 0;
        static int last_dialog;
        int closed = last_dialog && !dialog;
        last_dialog = dialog;
        floating_bounds = nk_rect(0, 0, 0, 0);
        if (desktop_view && !dialog) {
            nk_style_push_style_item(&nh->ctx, &nh->ctx.style.window.fixed_background,
                                     nk_style_item_color(nk_rgba(0, 0, 0, 0)));
            if (nk_begin(&nh->ctx, "Desktop", nk_rect(0, 0, w, h), NK_WINDOW_NO_SCROLLBAR))
                draw_desktop();
            nk_end(&nh->ctx);
            nk_style_pop_style_item(&nh->ctx);
        } else if (desktop_view) {
            floating_bounds = nk_rect((w - 420) / 2, (h - 140) / 2, 420, 140);
            if (nk_begin(&nh->ctx, "Desktop action", floating_bounds, NK_WINDOW_BORDER | NK_WINDOW_NO_SCROLLBAR))
                draw_dialog();
            nk_end(&nh->ctx);
        } else {
            if (nk_begin(&nh->ctx, opt_title, nk_rect(0, 0, w, h), NK_WINDOW_BORDER | NK_WINDOW_NO_SCROLLBAR))
            {
                if (closed)
                    nk_edit_unfocus(&nh->ctx);
                if (dialog)
                    draw_dialog();
                else if (simple)
                    draw_simple();
                else
                    draw_browser(h);
            }
            nk_end(&nh->ctx);
        }
        if (desktop_view && (nh->first_frame || had || nh->force_redraw || was != dialog))
        {
            nk_harp_render_full(nh);
        }
        else
            nk_harp_render(nh);
        nk_harp_flush(nh);
        if (desktop_view) {
            struct harp_desktop_popup popup = {(int)floating_bounds.x, (int)floating_bounds.y,
                                             (int)floating_bounds.w, (int)floating_bounds.h};
            if (memcmp(&popup, &previous_popup, sizeof(popup))) {
                if (!zen_harp_session(HS_DESKTOP_POPUP, (uint64_t)&popup, 0, 0))
                    previous_popup = popup;
            }
        }
        if (scan_step() || had || was != dialog || strcmp(shown, cwd))
            settle = 2;
        if (settle > 0)
        {
            nh->force_redraw = 1;
            settle--;
        }
    }
    nk_harp_free(nh);
    return exit_code;
}
