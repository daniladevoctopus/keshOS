#define COOKIE_LOCALE_DEFINE
#include "../../include/cookie_locale.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>
#include <unistd.h>
#include <errno.h>
#include <sys/stat.h>
#include "../../userlib.h"
#include "nk_harp.h"

#define WIN_W 600
#define WIN_H 520
#define BUF_CAP (256 * 1024)
#define PATH_CAP 512

static char text[BUF_CAP];
static int  text_len = 0;
static char saved[BUF_CAP], input[BUF_CAP];
static int saved_len;

static char path[PATH_CAP] = "/notepad.txt";
static int  path_len = 12;

static char status[64] = "";
static int  truncated = 0;
static char loaded_path[PATH_CAP] = "";

enum action { NONE, NEW_FILE, LOAD_FILE, CLOSE_EDITOR };

static int modified(void)
{
    return saved_len != text_len || memcmp(saved, text, (size_t)text_len);
}

static void mark_saved(void)
{
    saved_len = text_len;
    memcpy(saved, text, (size_t)text_len);
}

static int replace_file(const char *temp)
{
    struct stat existing;
    if (lstat(path, &existing) < 0)
        return errno == ENOENT && rename(temp, path) == 0;
    if (!S_ISREG(existing.st_mode)) return 0;
    char backup[PATH_CAP + 16];
    snprintf(backup, sizeof(backup), "%s.bak", path);
    if (lstat(backup, &existing) == 0 || errno != ENOENT || rename(path, backup) != 0)
        return 0;
    if (rename(temp, path) != 0) {
        if (rename(backup, path) != 0)
            snprintf(status, sizeof(status), "Save failed. Original is in the adjacent .bak file.");
        return 0;
    }
    if (unlink(backup) != 0)
        snprintf(status, sizeof(status), "Saved. Could not remove the adjacent .bak file.");
    return 1;
}

static void do_save(void)
{
    path[path_len] = 0;
    if (!path_len) { snprintf(status, sizeof(status), cookie_tr("Enter a file path.")); return; }
    if (truncated && !strcasecmp(path, loaded_path)) {
        snprintf(status, sizeof(status), "This file was truncated. Save a copy to a new path.");
        return;
    }
    char temp[PATH_CAP + 16];
    snprintf(temp, sizeof(temp), "%s.tmpXXXXXX", path);
    status[0] = 0;
    int fd = mkstemp(temp);
    if (fd < 0) {
        snprintf(status, sizeof(status), "Could not create a temporary file beside the document.");
        return;
    }
    FILE *file = fdopen(fd, "wb");
    int ok = 0;
    if (file) {
        size_t bytes = fwrite(text, 1, (size_t)text_len, file);
        ok = fclose(file) == 0 && bytes == (size_t)text_len;
    } else close(fd);
    if (!ok || !replace_file(temp)) {
        unlink(temp);
        if (!status[0]) snprintf(status, sizeof(status), cookie_tr("Save failed. Check the path and any .bak file."));
        return;
    }
    if (!status[0]) snprintf(status, sizeof(status), cookie_tr("Saved."));
    truncated = 0;
    mark_saved();
}

static void do_load(void)
{
    path[path_len] = 0;
    if (!path_len) { snprintf(status, sizeof(status), cookie_tr("Enter a file path.")); return; }
    FILE *f = fopen(path, "rb");
    if (!f) { snprintf(status, sizeof(status), cookie_tr("Could not open this file.")); return; }
    size_t count = fread(input, 1, BUF_CAP - 1, f);
    int extra = fgetc(f) != EOF;
    int failed = ferror(f);
    fclose(f);
    if (failed || memchr(input, 0, count)) {
        snprintf(status, sizeof(status), failed ? cookie_tr("Could not read this file.") : cookie_tr("This is a binary file."));
        return;
    }
    memcpy(text, input, count);
    text_len = (int)count;
    text[text_len] = 0;
    truncated = extra;
    snprintf(loaded_path, sizeof(loaded_path), "%s", path);
    snprintf(status, sizeof(status), extra ? "Showing the first 256 KB. Save a copy to keep edits." : cookie_tr("Loaded."));
    mark_saved();
}

static void do_new(void)
{
    text[0] = path[0] = 0;
    text_len = path_len = truncated = 0;
    mark_saved();
    snprintf(status, sizeof(status), cookie_tr("New document."));
}

int main(int argc, char **argv)
{
    cookie_locale_init();
	if (!harp_online()) {
        fprintf(stderr, "%s: WM unreachable.\n", argv[0]);
		return -1;
	}
    memset(text, 0, sizeof(text));
    char home[48];
    if (!zen_account_home(home, sizeof(home))) {
        snprintf(path, sizeof(path), "%s/notepad.txt", home);
        path_len = (int)strlen(path);
    }
    if (argc > 1) {
        if (strlen(argv[1]) < PATH_CAP) {
            strcpy(path, argv[1]);
            path_len = (int)strlen(path);
            if (access(path, F_OK))
                snprintf(status, sizeof(status), cookie_tr("New file."));
            else
                do_load();
        } else {
            path_len = 0;
            snprintf(status, sizeof(status), cookie_tr("Path is too long."));
        }
    }

    nk_harp_t *nh = nk_harp_init(cookie_tr("Typer"), 120, 80, WIN_W, WIN_H,
                                  "/lib/fonts/default.ttf");
    if (!nh) return 1;
    nh->ctx.style.edit.line_cursor = 1;

    enum action pending = NONE;
    int dirty = 0, done = 0;
    while (!done) {
        nk_harp_feed_events(nh);
        if (nh->close_req) {
            nh->close_req = 0;
            if (!dirty) break;
            pending = CLOSE_EDITOR;
        }

        if (nk_begin(&nh->ctx, "Typer",
            nk_rect(0, 0, WIN_W, WIN_H),
            NK_WINDOW_BORDER | NK_WINDOW_NO_SCROLLBAR)) {

            nk_layout_row_begin(&nh->ctx, NK_STATIC, 32, 4);
            nk_layout_row_push(&nh->ctx, 60);
            if (nk_button_label(&nh->ctx, cookie_tr("New")) && pending == NONE) {
                if (dirty) pending = NEW_FILE;
                else do_new();
            }
            nk_layout_row_push(&nh->ctx, WIN_W - 60 - 70 - 70 - 40);
            nk_edit_string(&nh->ctx, NK_EDIT_FIELD, path, &path_len,
                           PATH_CAP - 1, nk_filter_default);
            nk_layout_row_push(&nh->ctx, 70);
            if (nk_button_label(&nh->ctx, cookie_tr("Save")) && pending == NONE) { do_save(); dirty = modified(); }
            nk_layout_row_push(&nh->ctx, 70);
            if (nk_button_label(&nh->ctx, cookie_tr("Load")) && pending == NONE) {
                if (dirty) pending = LOAD_FILE;
                else do_load();
            }
            nk_layout_row_end(&nh->ctx);

            nk_layout_row_dynamic(&nh->ctx, WIN_H - (pending ? 132 : 88), 1);
            nk_edit_string(&nh->ctx, NK_EDIT_BOX | (pending ? NK_EDIT_READ_ONLY : 0), text, &text_len,
                           BUF_CAP - 1, nk_filter_default);
            if (nh->had_event) dirty = modified();
            if (pending) {
                nk_layout_row_dynamic(&nh->ctx, 32, 3);
                nk_label_colored(&nh->ctx, cookie_tr("Unsaved changes"), NK_TEXT_LEFT, NK_COOKIE(COOKIE_ACCENT));
                if (nk_button_label(&nh->ctx, cookie_tr("Keep editing"))) pending = NONE;
                if (nk_button_label(&nh->ctx, cookie_tr("Discard changes"))) {
                    if (pending == NEW_FILE) do_new();
                    else if (pending == LOAD_FILE) do_load();
                    else done = 1;
                    dirty = modified();
                    pending = NONE;
                }
            }
            nk_layout_row_dynamic(&nh->ctx, 22, 2);
            nk_label_colored(&nh->ctx, status, NK_TEXT_LEFT, NK_COOKIE(COOKIE_MUTED));
            char count[28];
            snprintf(count, sizeof(count), cookie_tr("%d bytes%s"), text_len, dirty ? "  *" : "");
            nk_label_colored(&nh->ctx, count, NK_TEXT_RIGHT, NK_COOKIE(COOKIE_MUTED));
        }
        nk_end(&nh->ctx);

        nk_harp_render(nh);
        nk_harp_flush(nh);
    }
    nk_harp_free(nh);
    return 0;
}
