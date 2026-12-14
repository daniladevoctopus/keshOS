/**
 *
 * @file : settings.c
 * @brief : Settings - Nuklear app
 *          for managing boot apps, the Harp wallpaper + dock, power, and
 *          basic system info.
 *
 * MIT License
 * 
 * Copyright (c) 2026 Rishies2010
 * 
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 * 
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 * 
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 * 
 * @author : Rishies2010
 * @copyright (c) 2026
 * 
 */

#define COOKIE_LOCALE_DEFINE
#include "../../include/cookie_locale.h"
#include "../../include/keshos_version.h"
#include <stdio.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <sys/stat.h>
#include <sys/sysinfo.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <unistd.h>

#include "../../userlib.h"
#include "nk_harp.h"
#include "cookie_audio.h"
#include "hardware_info.h"
#include "stb_image.h"
#include "stb_image_resize2.h"

#define WIN_W 802
#define WIN_H 552
#define NAV_W 190

#define DRIVE_ROOT ""
#define BOOT_PATH DRIVE_ROOT "/sys/init.run"
#define HARP_DOCK_CFG DRIVE_ROOT "/lib/harp/harp.cfg"
#define HARP_BG_CFG DRIVE_ROOT "/lib/harp/wallpaper.cfg"
#define HARP_SND_CFG DRIVE_ROOT "/lib/harp/sound.cfg"
#define HARP_BG_DEFAULT DRIVE_ROOT COOKIE_WALLPAPER

#define MAX_BOOT 40
#define MAX_DOCK 24
#define THUMB_W 240
#define THUMB_H 135

static char *trim(char *s)
{
    while (*s == ' ' || *s == '\t')
        s++;
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == '\r' ||
                     s[n - 1] == ' ' || s[n - 1] == '\t'))
        s[--n] = 0;
    return s;
}

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

static int parse_hex_color(const char *s, uint32_t *out)
{
    if (!s || !*s)
        return 0;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X'))
        s += 2;
    if (*s == '#')
        s++;
    uint32_t value = 0;
    int digits = 0;
    while (*s)
    {
        int v = hex_nibble(*s++);
        if (v < 0)
            return 0;
        value = (value << 4) | (uint32_t)v;
        digits++;
    }
    if (digits == 6)
    {
        *out = 0xFF000000u | value;
        return 1;
    }
    if (digits == 8)
    {
        *out = value;
        return 1;
    }
    return 0;
}

static struct nk_color u32_to_nkcolor(uint32_t c)
{
    return nk_rgb((c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF);
}

static void ensure_lib_harp_dir(void)
{
    mkdir(DRIVE_ROOT "/lib", 0755);
    mkdir(DRIVE_ROOT "/lib/harp", 0755);
}

static void clamp_text_len(char *s, int *len, size_t cap)
{
    if (!s || !len || cap == 0)
        return;
    if (*len < 0)
        *len = 0;
    if ((size_t)*len >= cap)
        *len = (int)cap - 1;
    s[*len] = 0;
    *len = (int)strlen(s);
}

static void clean_cfg_field(char *s, int *len, size_t cap, int allow_semicolon)
{
    clamp_text_len(s, len, cap);
    for (int i = 0; s[i]; i++)
    {
        if (s[i] == '\r' || s[i] == '\n' || (!allow_semicolon && s[i] == ';'))
            s[i] = ' ';
    }
    char *p = trim(s);
    if (p != s)
        memmove(s, p, strlen(p) + 1);
    *len = (int)strlen(s);
}

enum
{
    PAGE_BOOT = 0,
    PAGE_WALLPAPER,
    PAGE_DOCK,
    PAGE_SOUND,
    PAGE_NETWORK,
    PAGE_POWER,
    PAGE_DEVICES,
    PAGE_ACCOUNTS,
    PAGE_ABOUT,
    PAGE_LANGUAGE,
    PAGE_COUNT
};

static const char *page_names[PAGE_COUNT] = {
    "Startup apps", "Appearance", "Taskbar", "Sound", "Network", "Power", "Device Manager", "Accounts", "About", "Language"};

static int page = PAGE_WALLPAPER;
static int page_loaded[PAGE_COUNT];
#define ABOUT_LOGO_SIZE 64
static uint8_t about_logo[ABOUT_LOGO_SIZE * ABOUT_LOGO_SIZE * 4];
static int about_logo_valid, about_logo_show;
static struct nk_rect about_logo_rect;
static int about_redraw_tick = 0;

typedef struct
{
    char text[220];
    int len;
    int enabled;
    int is_comment;
} boot_entry_t;

static boot_entry_t boot_entries[MAX_BOOT];
static int boot_count = 0;
static char boot_status[80] = "";

static void load_boot(void)
{
    boot_count = 0;
    FILE *fp = fopen(BOOT_PATH, "r");
    if (!fp)
    {
        snprintf(boot_status, sizeof(boot_status), cookie_tr("No init.run found yet."));
        return;
    }

    char line[256];
    while (boot_count < MAX_BOOT && fgets(line, sizeof(line), fp))
    {
        char *p = trim(line);
        if (!*p)
            continue;

        boot_entry_t *e = &boot_entries[boot_count];
        memset(e, 0, sizeof(*e));

        if (*p == '#')
        {
            p++;
            while (*p == ' ' || *p == '\t')
                p++;
            if (*p == '/' || *p == '!')
            {
                e->enabled = 0;
                e->is_comment = 0;
                strncpy(e->text, p, sizeof(e->text) - 1);
            }
            else
            {
                e->enabled = 1;
                e->is_comment = 1;
                strncpy(e->text, p, sizeof(e->text) - 1);
            }
        }
        else
        {
            e->enabled = 1;
            e->is_comment = 0;
            strncpy(e->text, p, sizeof(e->text) - 1);
        }
        e->len = (int)strlen(e->text);
        boot_count++;
    }
    fclose(fp);
    snprintf(boot_status, sizeof(boot_status), cookie_tr("Loaded %d entries."), boot_count);
}

static void save_boot(void)
{
    mkdir(DRIVE_ROOT "/sys", 0755);
    FILE *fp = fopen(BOOT_PATH, "w");
    if (!fp)
    {
        snprintf(boot_status, sizeof(boot_status), cookie_tr("Save failed."));
        return;
    }
    for (int i = 0; i < boot_count; i++)
    {
        boot_entry_t *e = &boot_entries[i];
        e->text[e->len] = 0;
        if (e->is_comment)
            fprintf(fp, "# %s\n", e->text);
        else if (e->enabled)
            fprintf(fp, "%s\n", e->text);
        else
            fprintf(fp, "# %s\n", e->text);
    }
    fclose(fp);
    snprintf(boot_status, sizeof(boot_status), cookie_tr("Saved. Applies on reboot."));
}

static void render_boot(nk_harp_t *nh)
{
    struct nk_context *ctx = &nh->ctx;

    nk_layout_row_dynamic(ctx, 20, 1);
    nk_label(ctx, cookie_tr("Startup Applications (/sys/init.run)"), NK_TEXT_LEFT);
    nk_layout_row_dynamic(ctx, 16, 1);
    nk_label_colored(ctx, cookie_tr("Order matters. Unchecked entries are saved disabled."),
                     NK_TEXT_LEFT, NK_COOKIE(COOKIE_MUTED));

    nk_layout_row_dynamic(ctx, 4, 1);
    nk_spacing(ctx, 1);

    int act_up = -1, act_down = -1, act_remove = -1;

    nk_layout_row_dynamic(ctx, 230, 1);
    if (nk_group_begin(ctx, "boot_list", NK_WINDOW_BORDER))
    {
        for (int i = 0; i < boot_count; i++)
        {
            boot_entry_t *e = &boot_entries[i];
            nk_layout_row_template_begin(ctx, 26);
            nk_layout_row_template_push_static(ctx, 22);
            nk_layout_row_template_push_static(ctx, 22);
            nk_layout_row_template_push_static(ctx, 22);
            nk_layout_row_template_push_dynamic(ctx);
            nk_layout_row_template_push_static(ctx, 22);
            nk_layout_row_template_end(ctx);

            if (nk_button_symbol(ctx, NK_SYMBOL_TRIANGLE_UP) && i > 0)
                act_up = i;
            if (nk_button_symbol(ctx, NK_SYMBOL_TRIANGLE_DOWN) && i < boot_count - 1)
                act_down = i;
            if (e->is_comment)
                nk_label(ctx, "#", NK_TEXT_CENTERED);
            else
                nk_checkbox_label(ctx, "", &e->enabled);
            nk_edit_string(ctx, NK_EDIT_FIELD, e->text, &e->len,
                           (int)sizeof(e->text) - 1, nk_filter_default);
            if (nk_button_symbol(ctx, NK_SYMBOL_X))
                act_remove = i;
        }
        nk_group_end(ctx);
    }

    if (act_up >= 0)
    {
        boot_entry_t tmp = boot_entries[act_up];
        boot_entries[act_up] = boot_entries[act_up - 1];
        boot_entries[act_up - 1] = tmp;
    }
    else if (act_down >= 0)
    {
        boot_entry_t tmp = boot_entries[act_down];
        boot_entries[act_down] = boot_entries[act_down + 1];
        boot_entries[act_down + 1] = tmp;
    }
    else if (act_remove >= 0)
    {
        for (int i = act_remove; i < boot_count - 1; i++)
            boot_entries[i] = boot_entries[i + 1];
        boot_count--;
    }

    nk_layout_row_dynamic(ctx, 4, 1);
    nk_spacing(ctx, 1);

    nk_layout_row_template_begin(ctx, 26);
    nk_layout_row_template_push_static(ctx, 140);
    nk_layout_row_template_push_static(ctx, 100);
    nk_layout_row_template_push_dynamic(ctx);
    nk_layout_row_template_end(ctx);

    if (nk_button_label(ctx, cookie_tr("+ Add Entry")) && boot_count < MAX_BOOT)
    {
        boot_entry_t *e = &boot_entries[boot_count];
        memset(e, 0, sizeof(*e));
        strncpy(e->text, DRIVE_ROOT "/bin/", sizeof(e->text) - 1);
        e->len = (int)strlen(e->text);
        e->enabled = 1;
        boot_count++;
    }
    if (nk_button_label(ctx, cookie_tr("Save")))
        save_boot();
    nk_label(ctx, boot_status, NK_TEXT_LEFT);
}

static char wall_path[128] = HARP_BG_DEFAULT;
static int wall_path_len = (int)sizeof(HARP_BG_DEFAULT) - 1;
static char wall_status[100] = "";

static uint32_t thumb_pixels[THUMB_W * THUMB_H];
static int thumb_valid = 0;

static struct nk_rect g_preview_rect;
static int g_preview_show = 0;

static void generate_thumbnail(const char *path)
{
    thumb_valid = 0;
    int iw = 0, ih = 0, comp = 0;
    uint8_t *img = stbi_load(path, &iw, &ih, &comp, 4);
    if (!img)
        return;

    uint8_t *resized = (uint8_t *)malloc((size_t)THUMB_W * THUMB_H * 4);
    if (!resized)
    {
        stbi_image_free(img);
        return;
    }

    if (!stbir_resize_uint8_linear(img, iw, ih, 0, resized, THUMB_W, THUMB_H, 0, STBIR_RGBA))
    {
        stbi_image_free(img);
        free(resized);
        return;
    }
    stbi_image_free(img);

    for (int i = 0; i < THUMB_W * THUMB_H; i++)
    {
        uint8_t *p = resized + (size_t)i * 4;
        thumb_pixels[i] = 0xFF000000u | ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
    }
    free(resized);
    thumb_valid = 1;
}

static void load_wall(void)
{
    strncpy(wall_path, HARP_BG_DEFAULT, sizeof(wall_path) - 1);
    if (geteuid() && access(".wallpaper.png", R_OK) == 0)
        snprintf(wall_path, sizeof(wall_path), "%s", ".wallpaper.png");
    FILE *fp = geteuid() ? NULL : fopen(HARP_BG_CFG, "r");
    if (fp)
    {
        char line[128];
        if (fgets(line, sizeof(line), fp))
        {
            char *p = trim(line);
            if (*p && strcmp(p, DRIVE_ROOT COOKIE_WALLPAPER_PREVIOUS) != 0)
                strncpy(wall_path, p, sizeof(wall_path) - 1);
        }
        fclose(fp);
    }
    wall_path[sizeof(wall_path) - 1] = 0;
    wall_path_len = (int)strlen(wall_path);
}

static void apply_wallpaper(nk_harp_t *nh)
{
    wall_path[wall_path_len] = 0;
    if (geteuid()) {
        char path[512];
        const char *argument = wall_path;
        if (!strcmp(wall_path, HARP_BG_DEFAULT))
            argument = "--reset";
        else if (wall_path[0] != '/') {
            char base[384];
            if (!getcwd(base, sizeof(base)) || snprintf(path, sizeof(path), "%s/%s", base, wall_path) >= (int)sizeof(path)) {
                snprintf(wall_status, sizeof(wall_status), "%s", cookie_tr("Wallpaper path is too long."));
                return;
            }
            argument = path;
        }
        char *argv[] = {"/bin/shelf", "--wallpaper", (char *)argument, NULL};
        int pid = zen_spawn(argv[0], argv), status = 0;
        if (pid <= 0 || waitpid(pid, &status, 0) != pid || !WIFEXITED(status) || WEXITSTATUS(status)) {
            snprintf(wall_status, sizeof(wall_status), "%s", cookie_tr("Choose a readable PNG in your home folder."));
            return;
        }
        generate_thumbnail(wall_path);
        snprintf(wall_status, sizeof(wall_status), "%s", cookie_tr("Wallpaper saved for this account."));
        return;
    }
    ensure_lib_harp_dir();
    FILE *fp = fopen(HARP_BG_CFG, "w");
    if (!fp)
    {
        snprintf(wall_status, sizeof(wall_status), cookie_tr("Failed to save wallpaper config."));
        return;
    }
    fprintf(fp, "%s\n", wall_path);
    fclose(fp);

    generate_thumbnail(wall_path);
    harp_reload_wallpaper(nh->win);

    if (thumb_valid)
        snprintf(wall_status, sizeof(wall_status), cookie_tr("Applied."));
    else
        snprintf(wall_status, sizeof(wall_status),
                 "Image couldn't be read. Applied fallback background.");
}

static void section_heading(nk_harp_t *nh, const char *title, int size);

static void render_wallpaper(nk_harp_t *nh)
{
    struct nk_context *ctx = &nh->ctx;

    nk_layout_row_dynamic(ctx, 29, 1);
    section_heading(nh, cookie_tr("Desktop wallpaper"), 22);
    nk_layout_row_dynamic(ctx, 20, 1);
    nk_label_colored(ctx, cookie_tr("Choose an image file or restore the Cookie wallpaper."),
                     NK_TEXT_LEFT, NK_COOKIE(COOKIE_MUTED));
    nk_layout_row_dynamic(ctx, 4, 1);
    nk_spacing(ctx, 1);

    nk_layout_row_template_begin(ctx, 26);
    nk_layout_row_template_push_static(ctx, 50);
    nk_layout_row_template_push_dynamic(ctx);
    nk_layout_row_template_end(ctx);
    nk_label(ctx, cookie_tr("Path"), NK_TEXT_LEFT);
    nk_edit_string(ctx, NK_EDIT_FIELD, wall_path, &wall_path_len,
                   (int)sizeof(wall_path) - 1, nk_filter_default);

    nk_layout_row_dynamic(ctx, 6, 1);
    nk_spacing(ctx, 1);

    nk_layout_row_dynamic(ctx, 32, 3);
    if (nk_button_label(ctx, cookie_tr("Preview")))
    {
        wall_path[wall_path_len] = 0;
        generate_thumbnail(wall_path);
        if (!thumb_valid)
            snprintf(wall_status, sizeof(wall_status), cookie_tr("Couldn't read image - check the path."));
        else
            snprintf(wall_status, sizeof(wall_status), cookie_tr("Preview updated."));
    }
    if (nk_button_label(ctx, cookie_tr("Apply")))
        apply_wallpaper(nh);
    if (nk_button_label(ctx, cookie_tr("Restore default"))) {
        snprintf(wall_path, sizeof(wall_path), "%s", HARP_BG_DEFAULT);
        wall_path_len = (int)strlen(wall_path);
        apply_wallpaper(nh);
    }

    nk_layout_row_dynamic(ctx, 4, 1);
    nk_spacing(ctx, 1);
    nk_layout_row_dynamic(ctx, 16, 1);
    nk_label_colored(ctx, wall_status, NK_TEXT_LEFT, NK_COOKIE(COOKIE_ACCENT));

    nk_layout_row_dynamic(ctx, 6, 1);
    nk_spacing(ctx, 1);

    if (thumb_valid)
    {
        nk_layout_row_static(ctx, THUMB_H, THUMB_W, 1);
        struct nk_rect b;
        if (nk_widget(&b, ctx) != NK_WIDGET_INVALID)
        {
            g_preview_rect = b;
            g_preview_show = 1;
        }
    }
    else
    {
        nk_layout_row_dynamic(ctx, 18, 1);
        nk_label_colored(ctx, cookie_tr("No preview available for this path."), NK_TEXT_LEFT, NK_COOKIE(COOKIE_MUTED));
    }
}

typedef struct
{
    char path[128];
    int path_len;
    char color[16];
    int color_len;
    char label[8];
    int label_len;
    char args[96];
    int args_len;
    char name[32];
    int name_len;
    char icon[32];
    int icon_len;
    int dock;
} dock_entry_t;

static dock_entry_t dock_entries[MAX_DOCK];
static int dock_count = 0;
static char dock_status[96] = "";

static void load_dock(void)
{
    dock_count = 0;
    FILE *fp = fopen(HARP_DOCK_CFG, "r");
    if (!fp)
    {
        snprintf(dock_status, sizeof(dock_status), cookie_tr("Taskbar shortcuts are unavailable."));
        return;
    }
    char line[320];
    while (dock_count < MAX_DOCK && fgets(line, sizeof(line), fp))
    {
        char *p = trim(line);
        if (!*p || *p == '#')
            continue;

        char *f[7] = {NULL, NULL, NULL, NULL, NULL, NULL, NULL};
        int n = 0;
        char *cur = p;
        while (n < 7)
        {
            f[n++] = cur;
            char *sep = strchr(cur, ';');
            if (!sep || n == 7)
                break;
            *sep = 0;
            cur = sep + 1;
        }
        if (n < 3)
            continue;

        char *path = trim(f[0]);
        if (!*path)
            continue;

        dock_entry_t *e = &dock_entries[dock_count];
        memset(e, 0, sizeof(*e));
        strncpy(e->path, path, sizeof(e->path) - 1);
        strncpy(e->color, trim(f[1]), sizeof(e->color) - 1);
        strncpy(e->label, trim(f[2]), sizeof(e->label) - 1);
        if (n > 3)
            strncpy(e->args, trim(f[3]), sizeof(e->args) - 1);
        if (n > 4)
            strncpy(e->icon, trim(f[4]), sizeof(e->icon) - 1);
        e->dock = (n > 5) ? (*trim(f[5]) != '0') : 1;
        if (n > 6)
            strncpy(e->name, trim(f[6]), sizeof(e->name) - 1);
        e->path_len = (int)strlen(e->path);
        e->color_len = (int)strlen(e->color);
        e->label_len = (int)strlen(e->label);
        e->args_len = (int)strlen(e->args);
        e->name_len = (int)strlen(e->name);
        e->icon_len = (int)strlen(e->icon);
        dock_count++;
    }
    fclose(fp);
    snprintf(dock_status, sizeof(dock_status), cookie_tr("Loaded %d app(s)."), dock_count);
}

static void save_dock(nk_harp_t *nh)
{
    ensure_lib_harp_dir();
    FILE *fp = fopen(HARP_DOCK_CFG, "w");
    if (!fp)
    {
        snprintf(dock_status, sizeof(dock_status), cookie_tr("Save failed."));
        return;
    }
    fprintf(fp, "#harp-cfg 3\n");
    fprintf(fp, "# path;color;label;args;icon;dock;name\n");
    fprintf(fp, "# icon : file name in /lib/harp/icons without .png (spaces become _), or - for a text tile\n");
    fprintf(fp, "# dock : 1 = pinned to the taskbar and listed in the app menu, 0 = app menu only\n");
    for (int i = 0; i < dock_count; i++)
    {
        dock_entry_t *e = &dock_entries[i];
        clean_cfg_field(e->path, &e->path_len, sizeof(e->path), 0);
        clean_cfg_field(e->color, &e->color_len, sizeof(e->color), 0);
        clean_cfg_field(e->label, &e->label_len, sizeof(e->label), 0);
        clean_cfg_field(e->args, &e->args_len, sizeof(e->args), 0);
        if (e->label_len > 3)
        {
            e->label_len = 3;
            e->label[3] = 0;
        }
        if (!*e->color)
            strncpy(e->color, "0x3C3C50", sizeof(e->color) - 1);
        if (!*e->label)
            strncpy(e->label, "APP", sizeof(e->label) - 1);
        e->color_len = (int)strlen(e->color);
        e->label_len = (int)strlen(e->label);
        clean_cfg_field(e->name, &e->name_len, sizeof(e->name), 0);
        clean_cfg_field(e->icon, &e->icon_len, sizeof(e->icon), 0);
        if (!*e->icon)
            strncpy(e->icon, "-", sizeof(e->icon) - 1);
        e->icon_len = (int)strlen(e->icon);
        fprintf(fp, "%s;%s;%s;%s;%s;%d;%s\n", e->path, e->color, e->label, e->args,
                e->icon, e->dock ? 1 : 0, e->name);
    }
    fclose(fp);
    harp_reload_dock(nh->win);
    snprintf(dock_status, sizeof(dock_status), cookie_tr("Saved."));
}

static void render_dock(nk_harp_t *nh)
{
    struct nk_context *ctx = &nh->ctx;
    if (geteuid()) {
        nk_layout_row_dynamic(ctx, 30, 1);
        section_heading(nh, cookie_tr("Taskbar shortcuts"), 22);
        nk_layout_row_dynamic(ctx, 60, 1);
        nk_label_wrap(ctx, "Right-click an app in the launcher, or its icon on the taskbar, to pin or unpin it. "
                           "Pinned apps are saved for your account.");
        return;
    }

    nk_layout_row_dynamic(ctx, 20, 1);
    nk_label(ctx, cookie_tr("Taskbar shortcuts"), NK_TEXT_LEFT);
    nk_layout_row_dynamic(ctx, 16, 1);
    nk_label_colored(ctx, cookie_tr("Use Pin for the taskbar. Enter an icon name, or - for a text tile."),
                     NK_TEXT_LEFT, NK_COOKIE(COOKIE_MUTED));

    nk_layout_row_dynamic(ctx, 4, 1);
    nk_spacing(ctx, 1);

    int act_up = -1, act_down = -1, act_remove = -1;

    nk_layout_row_dynamic(ctx, 350, 1);
    if (nk_group_begin(ctx, "dock_list", NK_WINDOW_BORDER))
    {
        if (dock_count == 0)
        {
            nk_layout_row_dynamic(ctx, 20, 1);
            nk_label(ctx, cookie_tr("No shortcuts configured."), NK_TEXT_LEFT);
        }
        for (int i = 0; i < dock_count; i++)
        {
            dock_entry_t *e = &dock_entries[i];
            nk_layout_row_template_begin(ctx, 24);
            nk_layout_row_template_push_static(ctx, 20);
            nk_layout_row_template_push_static(ctx, 20);
            nk_layout_row_template_push_static(ctx, 20);
            nk_layout_row_template_push_dynamic(ctx);
            nk_layout_row_template_push_static(ctx, 92);
            nk_layout_row_template_push_static(ctx, 49);
            nk_layout_row_template_push_static(ctx, 20);
            nk_layout_row_template_end(ctx);

            if (nk_button_symbol(ctx, NK_SYMBOL_TRIANGLE_UP) && i > 0)
                act_up = i;
            if (nk_button_symbol(ctx, NK_SYMBOL_TRIANGLE_DOWN) && i < dock_count - 1)
                act_down = i;

            clamp_text_len(e->color, &e->color_len, sizeof(e->color));
            e->color[e->color_len] = 0;
            uint32_t swatch;
            if (!parse_hex_color(e->color, &swatch))
                swatch = 0xFF3C3C50u;
            nk_button_color(ctx, u32_to_nkcolor(swatch));

            nk_edit_string(ctx, NK_EDIT_FIELD, e->path, &e->path_len,
                           (int)sizeof(e->path) - 1, nk_filter_default);
            nk_edit_string(ctx, NK_EDIT_FIELD, e->color, &e->color_len,
                           (int)sizeof(e->color) - 1, nk_filter_default);
            if (e->label_len > 3)
                e->label_len = 3;
            nk_edit_string(ctx, NK_EDIT_FIELD, e->label, &e->label_len,
                           4, nk_filter_default);

            if (nk_button_symbol(ctx, NK_SYMBOL_X))
                act_remove = i;

            nk_layout_row_template_begin(ctx, 24);
            nk_layout_row_template_push_static(ctx, 60);
            nk_layout_row_template_push_dynamic(ctx);
            nk_layout_row_template_end(ctx);
            nk_label(ctx, cookie_tr("Args"), NK_TEXT_RIGHT);
            nk_edit_string(ctx, NK_EDIT_FIELD, e->args, &e->args_len,
                           (int)sizeof(e->args) - 1, nk_filter_default);

            nk_layout_row_template_begin(ctx, 24);
            nk_layout_row_template_push_static(ctx, 60);
            nk_layout_row_template_push_dynamic(ctx);
            nk_layout_row_template_push_static(ctx, 40);
            nk_layout_row_template_push_dynamic(ctx);
            nk_layout_row_template_push_static(ctx, 64);
            nk_layout_row_template_end(ctx);
            nk_label(ctx, cookie_tr("Name"), NK_TEXT_RIGHT);
            nk_edit_string(ctx, NK_EDIT_FIELD, e->name, &e->name_len,
                           (int)sizeof(e->name) - 1, nk_filter_default);
            nk_label(ctx, cookie_tr("Icon"), NK_TEXT_RIGHT);
            nk_edit_string(ctx, NK_EDIT_FIELD, e->icon, &e->icon_len,
                           (int)sizeof(e->icon) - 1, nk_filter_default);
            nk_bool dock_on = e->dock ? 1 : 0;
            nk_checkbox_label(ctx, cookie_tr("Pin"), &dock_on);
            e->dock = dock_on ? 1 : 0;
        }
        nk_group_end(ctx);
    }

    if (act_up >= 0)
    {
        dock_entry_t tmp = dock_entries[act_up];
        dock_entries[act_up] = dock_entries[act_up - 1];
        dock_entries[act_up - 1] = tmp;
    }
    else if (act_down >= 0)
    {
        dock_entry_t tmp = dock_entries[act_down];
        dock_entries[act_down] = dock_entries[act_down + 1];
        dock_entries[act_down + 1] = tmp;
    }
    else if (act_remove >= 0)
    {
        for (int i = act_remove; i < dock_count - 1; i++)
            dock_entries[i] = dock_entries[i + 1];
        dock_count--;
    }

    nk_layout_row_dynamic(ctx, 4, 1);
    nk_spacing(ctx, 1);

    nk_layout_row_template_begin(ctx, 26);
    nk_layout_row_template_push_static(ctx, 140);
    nk_layout_row_template_push_static(ctx, 160);
    nk_layout_row_template_push_dynamic(ctx);
    nk_layout_row_template_end(ctx);

    if (nk_button_label(ctx, cookie_tr("+ Add App")) && dock_count < MAX_DOCK)
    {
        dock_entry_t *e = &dock_entries[dock_count];
        memset(e, 0, sizeof(*e));
        strncpy(e->path, DRIVE_ROOT "/bin/", sizeof(e->path) - 1);
        strncpy(e->color, "0x3C3C50", sizeof(e->color) - 1);
        strncpy(e->label, "APP", sizeof(e->label) - 1);
        strncpy(e->name, "App", sizeof(e->name) - 1);
        strncpy(e->icon, "-", sizeof(e->icon) - 1);
        e->dock = 1;
        e->name_len = (int)strlen(e->name);
        e->icon_len = (int)strlen(e->icon);
        e->path_len = (int)strlen(e->path);
        e->color_len = (int)strlen(e->color);
        e->label_len = (int)strlen(e->label);
        dock_count++;
    }
    if (nk_button_label(ctx, cookie_tr("Apply shortcuts")))
        save_dock(nh);
    nk_label(ctx, dock_status, NK_TEXT_LEFT);
}

static int power_confirm = 0;

static unsigned snd_output;
static int snd_loaded;
static int snd_sfx = 1;
static time_t snd_sampled = -1;
static struct {
    char name[16];
    uint32_t volume, mute;
    int available;
} snd_devices[2];
static const char *snd_status = "";

static void sample_sound(void)
{
    snd_sampled = time(NULL);
    for (unsigned i = 0; i < 2; ++i)
        snd_devices[i].available =
            cookie_audio_ioctl(i, COOKIE_SOUND_NAME, snd_devices[i].name) == 0 &&
            cookie_audio_ioctl(i, COOKIE_SOUND_VOLUME, &snd_devices[i].volume) == 0 &&
            cookie_audio_ioctl(i, COOKIE_SOUND_MUTE, &snd_devices[i].mute) == 0;
}

static void sound_select(unsigned output)
{
    char path[300];
    if (cookie_audio_preferences_path(geteuid() ? NULL : getenv("HOME"), path, sizeof(path)) < 0)
    {
        snd_status = "Could not save output selection.";
        return;
    }
    FILE *file = fopen(path, "r+");
    if (!file && errno == ENOENT)
        file = fopen(path, "w");
    if (!file)
    {
        snd_status = "Could not save output selection.";
        return;
    }
    int written = fputc('0' + output, file);
    if (fclose(file) || written == EOF)
    {
        snd_status = "Could not save output selection.";
        return;
    }
    snd_output = output;
    snd_status = "";
}

static hardware_info_t hardware_summary;
static hardware_info_t pci_inventory[64], disk_inventory[12], mode_inventory[64];
static int pci_items, disk_items, mode_items;

static void refresh_devices(void)
{
    pci_items = disk_items = mode_items = 0;
    zen_hardware_info(HARDWARE_SUMMARY, 0, &hardware_summary);
    while (pci_items < 64 && !zen_hardware_info(HARDWARE_PCI, pci_items, &pci_inventory[pci_items]))
        ++pci_items;
    for (unsigned i = 0; i < 12; ++i)
        if (!zen_hardware_info(HARDWARE_DISK, i, &disk_inventory[disk_items]))
            ++disk_items;
    while (mode_items < 64 && !zen_hardware_info(HARDWARE_MODE, mode_items, &mode_inventory[mode_items]))
        ++mode_items;
}

static void device_row(struct nk_context *ctx, const char *name, const char *value)
{
    nk_layout_row_dynamic(ctx, 25, 2);
    nk_label(ctx, cookie_tr(name), NK_TEXT_LEFT);
    nk_label(ctx, cookie_tr(value), NK_TEXT_LEFT);
}

static void render_devices(nk_harp_t *nh)
{
    struct nk_context *ctx = &nh->ctx;
    char value[80];
    nk_layout_row_dynamic(ctx, 34, 1);
    section_heading(nh, cookie_tr("Device Manager"), 22);
    snprintf(value, sizeof(value), cookie_tr("%u logical CPUs"), hardware_summary.summary.cores);
    device_row(ctx, "Processor", value);
    device_row(ctx, "ACPI", hardware_summary.summary.acpi ? "Enabled" : "Unavailable");
    fb_info_t display;
    if (!zen_display_info(&display))
    {
        snprintf(value, sizeof(value), "%llu x %llu, %u bpp", (unsigned long long)display.width,
                 (unsigned long long)display.height, (unsigned)display.bpp);
        device_row(ctx, "Current display mode", value);
    }
    snprintf(value, sizeof(value), cookie_tr("%u controller(s), %u storage device(s)"),
             hardware_summary.summary.usb_controllers, hardware_summary.summary.usb_disks);
    device_row(ctx, "USB", value);

    nk_layout_row_dynamic(ctx, 32, 1);
    section_heading(nh, cookie_tr("Storage"), 16);
    for (int i = 0; i < disk_items; ++i)
    {
        const hardware_info_t *item = &disk_inventory[i];
        if (item->disk.sectors)
            snprintf(value, sizeof(value), "%u MiB  |  %s", item->disk.sectors / 2048,
                     item->disk.volume == 0 ? "System volume" :
                     item->disk.volume > 0 ? "Mounted" : "Unmounted");
        else
            strcpy(value, "Optical drive");
        device_row(ctx, item->driver, value);
    }
    nk_layout_row_dynamic(ctx, 32, 1);
    section_heading(nh, cookie_tr("PCI devices"), 16);
    for (int i = 0; i < pci_items; ++i)
    {
        const hardware_info_t *item = &pci_inventory[i];
        snprintf(value, sizeof(value), "%02X:%02X.%X  %04X:%04X  Class %02X/%02X",
                 item->pci.bus, item->pci.slot, item->pci.function, item->pci.vendor,
                 item->pci.device, item->pci.class_code, item->pci.subclass);
        device_row(ctx, value, item->driver[0] ? item->driver : "No driver reported");
    }
    nk_layout_row_dynamic(ctx, 32, 1);
    section_heading(nh, cookie_tr("Firmware display modes"), 16);
    for (int i = 0; i < mode_items; ++i)
    {
        const hardware_info_t *item = &mode_inventory[i];
        snprintf(value, sizeof(value), "%u x %u", item->mode.width, item->mode.height);
        char depth[20];
        snprintf(depth, sizeof(depth), "%u bpp", item->mode.depth);
        device_row(ctx, value, depth);
    }
}

static void ipv4_row(struct nk_context *ctx, const char *label, const uint8_t address[4])
{
    char value[32];
    snprintf(value, sizeof(value), "%s", cookie_tr("Unavailable"));
    if (address[0] || address[1] || address[2] || address[3])
        snprintf(value, sizeof(value), "%u.%u.%u.%u",
                 address[0], address[1], address[2], address[3]);
    nk_layout_row_dynamic(ctx, 28, 2);
    nk_label(ctx, cookie_tr(label), NK_TEXT_LEFT);
    nk_label(ctx, value, NK_TEXT_LEFT);
}

static void render_network(nk_harp_t *nh)
{
    static zen_network_info_t info;
    static time_t last = -1;
    time_t now = time(NULL);
    if (last != now)
    {
        last = now;
        zen_network_info(&info);
    }

    struct nk_context *ctx = &nh->ctx;
    nk_layout_row_dynamic(ctx, 34, 1);
    section_heading(nh, cookie_tr("Network"), 22);
    nk_layout_row_dynamic(ctx, 28, 2);
    nk_label(ctx, "Ethernet", NK_TEXT_LEFT);
    const char *status = !(info.flags & ZEN_NET_ADAPTER) ? "No adapter" :
                         !(info.flags & ZEN_NET_LINK) ? "Cable disconnected" :
                         info.ip[0] ? "Connected" : "Waiting for an address";
    nk_label(ctx, cookie_tr(status), NK_TEXT_LEFT);
    nk_layout_row_dynamic(ctx, 28, 2);
    nk_label(ctx, "DHCP", NK_TEXT_LEFT);
    nk_label(ctx, info.flags & ZEN_NET_LEASE ? cookie_tr("Lease active") :
                  info.flags & ZEN_NET_DHCP ? cookie_tr("Requesting lease") : cookie_tr("Inactive"), NK_TEXT_LEFT);
    ipv4_row(ctx, "IP address", info.ip);
    ipv4_row(ctx, "Subnet mask", info.mask);
    ipv4_row(ctx, "Default gateway", info.gateway);
    ipv4_row(ctx, "DNS 1", info.dns[0]);
    ipv4_row(ctx, "DNS 2", info.dns[1]);
}

static void render_sound(nk_harp_t *nh)
{
    struct nk_context *ctx = &nh->ctx;
    if (!snd_loaded)
    {
        snd_output = cookie_audio_preferred_output(geteuid() ? NULL : getenv("HOME"));
        snd_loaded = 1;
        if (!geteuid())
        {
            FILE *file = fopen(HARP_SND_CFG, "r");
            if (file)
            {
                char line[64];
                int sounds;
                while (fgets(line, sizeof(line), file))
                    if (sscanf(line, "sfx=%d", &sounds) == 1)
                        snd_sfx = sounds != 0;
                fclose(file);
            }
        }
    }

    nk_layout_row_dynamic(ctx, 34, 1);
    section_heading(nh, cookie_tr("Sound"), 22);
    nk_layout_row_dynamic(ctx, 28, 1);
    nk_label(ctx, cookie_tr("Output device"), NK_TEXT_LEFT);
    if (snd_sampled != time(NULL))
        sample_sound();
    for (unsigned i = 0; i < 2; ++i)
        if (snd_devices[i].available)
        {
            int selected = snd_output == i;
            if (nk_selectable_label(ctx, snd_devices[i].name, NK_TEXT_LEFT, &selected) && selected)
                sound_select(i);
        }
    if (!snd_devices[snd_output].available)
    {
        nk_label(ctx, cookie_tr("No sound output available."), NK_TEXT_LEFT);
        return;
    }
    uint32_t volume = snd_devices[snd_output].volume;
    uint32_t mute = snd_devices[snd_output].mute;
    char label[32];
    snprintf(label, sizeof(label), cookie_tr("Volume  %u%%"), volume);
    nk_label(ctx, label, NK_TEXT_LEFT);
    int value = (int)volume;
    if (nk_slider_int(ctx, 0, &value, 100, 1) && value != (int)volume)
    {
        uint32_t level = (uint32_t)value;
        if (cookie_audio_ioctl(snd_output, COOKIE_SOUND_SET_VOLUME, &level) == 0)
        {
            snd_devices[snd_output].volume = level;
            snd_status = "";
        }
        else
            snd_status = "Could not set volume.";
    }
    int silenced = mute != 0;
    if (nk_checkbox_label(ctx, cookie_tr("Mute output"), &silenced) && silenced != (int)mute)
    {
        uint32_t enable = silenced != 0;
        if (cookie_audio_ioctl(snd_output, COOKIE_SOUND_SET_MUTE, &enable) == 0)
        {
            snd_devices[snd_output].mute = enable;
            snd_status = "";
        }
        else
            snd_status = "Could not change mute state.";
    }
    if (!geteuid())
    {
        if (nk_checkbox_label(ctx, cookie_tr("Play system sounds"), &snd_sfx))
        {
            ensure_lib_harp_dir();
            FILE *file = fopen(HARP_SND_CFG, "w");
            if (file)
            {
                fprintf(file, "volume=%u\nsfx=%d\n", volume, snd_sfx);
                if (fclose(file))
                    snd_status = "Could not save system sound settings.";
            }
            else
                snd_status = "Could not save system sound settings.";
        }
        if (nk_button_label(ctx, cookie_tr("Play test sound")))
        {
            while (waitpid(-1, NULL, WNOHANG) > 0)
            {
            }
            char *args[] = {"/bin/sfx", "notify", NULL};
            zen_spawn("/bin/sfx", args);
        }
    }
    nk_label(ctx, snd_status, NK_TEXT_LEFT);
}

static void render_power(nk_harp_t *nh)
{
    (void)nh;
    struct nk_context *ctx = &nh->ctx;

    nk_layout_row_dynamic(ctx, 20, 1);
    nk_label(ctx, cookie_tr("Power"), NK_TEXT_LEFT);
    nk_layout_row_dynamic(ctx, 16, 1);
    nk_spacing(ctx, 1);

    if (power_confirm == 0)
    {
        nk_layout_row_static(ctx, 34, 160, 2);
        if (nk_button_label(ctx, cookie_tr("Shut Down")))
            power_confirm = 1;
        if (nk_button_label(ctx, cookie_tr("Reboot")))
            power_confirm = 2;
    }
    else
    {
        nk_layout_row_dynamic(ctx, 20, 1);
        char prompt[96];
        snprintf(prompt, sizeof(prompt), cookie_tr(power_confirm == 1 ? "Shut down %s now?" : "Reboot %s now?"), KESHOS_NAME);
        nk_label(ctx, prompt, NK_TEXT_LEFT);
        nk_layout_row_dynamic(ctx, 6, 1);
        nk_spacing(ctx, 1);
        nk_layout_row_static(ctx, 30, 120, 2);
        if (nk_button_label(ctx, cookie_tr("Confirm")))
        {
            if (power_confirm == 1)
                zen_shutdown();
            else
                zen_reboot();
        }
        if (nk_button_label(ctx, cookie_tr("Cancel")))
            power_confirm = 0;
    }
}

static void section_heading(nk_harp_t *nh, const char *title, int size)
{
    struct nk_context *ctx = &nh->ctx;
    struct nk_user_font font = nh->nk_font;
    font.height = (float)size;
    nk_style_push_font(ctx, &font);
    nk_label(ctx, title, NK_TEXT_LEFT);
    nk_style_pop_font(ctx);
}

static void about_row(struct nk_context *ctx, const char *k, const char *v)
{
    const float widths[] = {136.0f, 304.0f};
    nk_layout_row(ctx, NK_STATIC, 18, 2, widths);
    nk_label_colored(ctx, cookie_tr(k), NK_TEXT_LEFT, NK_COOKIE(COOKIE_MUTED));
    nk_label(ctx, v, NK_TEXT_LEFT);
}

static void load_about_logo(void)
{
    int w, h, channels;
    unsigned char *pixels = stbi_load(COOKIE_LOGO_COLOR, &w, &h, &channels, 4);
    if (pixels) {
        about_logo_valid = stbir_resize_uint8_linear(pixels, w, h, 0, about_logo,
                           ABOUT_LOGO_SIZE, ABOUT_LOGO_SIZE, 0, STBIR_RGBA) != NULL;
        stbi_image_free(pixels);
    }
}

static void render_identity(nk_harp_t *nh)
{
    struct nk_context *ctx = &nh->ctx;
    nk_layout_row_dynamic(ctx, 188, 1);
    nk_style_push_style_item(ctx, &ctx->style.window.fixed_background,
                             nk_style_item_color(NK_COOKIE(COOKIE_SURFACE)));
    if (nk_group_begin(ctx, "identity", NK_WINDOW_BORDER | NK_WINDOW_NO_SCROLLBAR)) {
        nk_layout_space_begin(ctx, NK_STATIC, 80, 4);
        nk_layout_space_push(ctx, nk_rect(8, (80 - ABOUT_LOGO_SIZE) / 2, ABOUT_LOGO_SIZE, ABOUT_LOGO_SIZE));
        about_logo_show = nk_widget(&about_logo_rect, ctx) != NK_WIDGET_INVALID;
        nk_layout_space_push(ctx, nk_rect(92, 5, 430, 29));
        section_heading(nh, KESHOS_NAME, 24);
        nk_layout_space_push(ctx, nk_rect(92, 34, 430, 19));
        char version[64];
        snprintf(version, sizeof(version), "%s%s", cookie_tr("Version "), KESHOS_BUILD_VERSION);
        nk_label_colored(ctx, version, NK_TEXT_LEFT, NK_COOKIE(COOKIE_ACCENT));
        nk_layout_space_push(ctx, nk_rect(92, 53, 430, 21));
        nk_label(ctx, cookie_tr("A lightweight desktop OS with native apps and a POSIX shell."), NK_TEXT_LEFT);
        nk_layout_space_end(ctx);
        about_row(ctx, "Developer", KESHOS_DEVELOPER);
        about_row(ctx, "Organization", KESHOS_ORGANIZATION);
        about_row(ctx, "Language", cookie_language_names[cookie_locale_get()]);
        about_row(ctx, "Foundation", cookie_tr("Based on ZenOS"));
        nk_group_end(ctx);
    }
    nk_style_pop_style_item(ctx);
}

static void render_about(nk_harp_t *nh)
{
    struct nk_context *ctx = &nh->ctx;

    static utsname_t u;
    static zen_cpustat_t cs;
    static int ncpu, sampled;
    static char line_res[64], line_up[48], line_ram[64];
    static char line_cpu[24], line_procs[24], line_load[64];
    if (!sampled || about_redraw_tick == 0)
    {
        sampled = 1;
        uname(&u);
        fb_info_t fb = {0};
        zen_display_info(&fb);
        struct sysinfo si = {0};
        sysinfo(&si);
        ncpu = zen_cpustat(&cs) == 0 && cs.ncpu > 0 ? (int)cs.ncpu : get_nprocs();
        if (ncpu > 16) ncpu = 16;

        snprintf(line_res, sizeof(line_res), "%llu x %llu, %u bpp",
                 (unsigned long long)fb.width, (unsigned long long)fb.height, fb.bpp);
        long up = (long)si.uptime;
        snprintf(line_up, sizeof(line_up), "%ldh %ldm %lds",
                 up / 3600, (up % 3600) / 60, up % 60);

        unsigned long total_mb = si.totalram / 1024 / 1024;
        unsigned long free_mb = si.freeram / 1024 / 1024;
        unsigned long used_mb = total_mb > free_mb ? total_mb - free_mb : 0;
        snprintf(line_ram, sizeof(line_ram), "%lu MB / %lu MB", used_mb, total_mb);
        snprintf(line_cpu, sizeof(line_cpu), "%d", ncpu);
        snprintf(line_procs, sizeof(line_procs), "%u", si.procs);
        unsigned long decimals[3];
        for (int i = 0; i < 3; i++)
            decimals[i] = (unsigned long)(((si.loads[i] & 0xFFFFUL) * 100UL) >> 16);
        snprintf(line_load, sizeof(line_load), "%lu.%02lu, %lu.%02lu, %lu.%02lu",
                 (unsigned long)(si.loads[0] >> 16), decimals[0],
                 (unsigned long)(si.loads[1] >> 16), decimals[1],
                 (unsigned long)(si.loads[2] >> 16), decimals[2]);
    }

    render_identity(nh);
    nk_layout_row_dynamic(ctx, 73, 1);
    if (nk_group_begin(ctx, "credits", NK_WINDOW_BORDER | NK_WINDOW_NO_SCROLLBAR)) {
        nk_layout_row_dynamic(ctx, 20, 1);
        nk_label_colored(ctx, cookie_tr("License & credits"), NK_TEXT_LEFT, NK_COOKIE(COOKIE_ACCENT));
        nk_layout_row_dynamic(ctx, 22, 1);
        nk_label(ctx, cookie_tr("ZenOS and Harp by Rishies2010. Distributed under the MIT License."), NK_TEXT_LEFT);
        nk_group_end(ctx);
    }

    nk_layout_row_dynamic(ctx, 23, 1);
    section_heading(nh, cookie_tr("System details"), 16);
    nk_layout_row_dynamic(ctx, 150, 1);
    if (nk_group_begin(ctx, "system-details", NK_WINDOW_BORDER)) {
        about_row(ctx, "Host name", u.nodename);
        about_row(ctx, "Build", u.version);
        about_row(ctx, "Machine", u.machine);
        about_row(ctx, "Display", line_res);
        about_row(ctx, "CPUs", line_cpu);
        about_row(ctx, "Memory", line_ram);
        about_row(ctx, "Uptime", line_up);
        about_row(ctx, geteuid() ? "Account processes" : "Processes", line_procs);
        if (!geteuid())
        {
            about_row(ctx, "Load average", line_load);
            nk_layout_row_dynamic(ctx, 22, 1);
            nk_label(ctx, cookie_tr("CPU busy"), NK_TEXT_LEFT);
            for (int i = 0; i < ncpu; i += 2)
            {
                nk_layout_row_dynamic(ctx, 22, 2);
                for (int j = i; j < i + 2; j++)
                {
                    if (j < ncpu)
                    {
                        char cell[32];
                        snprintf(cell, sizeof(cell), "CPU %d: %u%%", j, cs.busy_pct[j]);
                        nk_label(ctx, cell, NK_TEXT_LEFT);
                    }
                    else
                        nk_spacing(ctx, 1);
                }
            }
        }
        nk_group_end(ctx);
    }
}

static void render_accounts(nk_harp_t *nh)
{
    struct nk_context *ctx = &nh->ctx;
    nk_layout_row_dynamic(ctx, 32, 1);
    section_heading(nh, cookie_tr("Accounts"), 22);
    nk_layout_row_dynamic(ctx, 28, 1);
    nk_label(ctx, cookie_tr("Create and manage local users, passwords and account types."), NK_TEXT_LEFT);
    nk_layout_row_dynamic(ctx, 36, 1);
    if (nk_button_label(ctx, cookie_tr("Manage local accounts"))) {
        struct harp_admin_request request = {.action = HS_ACCOUNTS};
        zen_harp_session(HS_REQUEST_ADMIN, (uint64_t)&request, 0, 0);
    }
}

static void render_language(nk_harp_t *nh)
{
    static int failed;
    struct nk_context *ctx = &nh->ctx;
    nk_layout_row_dynamic(ctx, 32, 1);
    section_heading(nh, cookie_tr("Language"), 22);
    nk_layout_row_dynamic(ctx, 32, 1);
    nk_label(ctx, cookie_tr("Interface language"), NK_TEXT_LEFT);
    for (int i = 0; i < COOKIE_LANGUAGE_COUNT; ++i) {
        if (nk_option_label(ctx, cookie_language_names[i], i == cookie_locale_get()) &&
            i != cookie_locale_get()) {
            failed = cookie_locale_save(i) != 0;
            if (!failed)
                harp_retitle(nh->win, cookie_tr("Settings"));
        }
    }
    nk_layout_row_dynamic(ctx, 60, 1);
    nk_label_wrap(ctx, cookie_tr(failed ? cookie_tr("Could not save the language preference.") :
        "Reopen running apps to apply the language. Press Ctrl+Alt+Space to change the keyboard layout."));
}

static void render_nav(nk_harp_t *nh)
{
    static const int order[] = {PAGE_WALLPAPER, PAGE_DOCK, PAGE_BOOT, PAGE_SOUND, PAGE_NETWORK, PAGE_POWER,
                                PAGE_DEVICES, PAGE_ACCOUNTS, PAGE_LANGUAGE, PAGE_ABOUT};
    struct nk_context *ctx = &nh->ctx;
    nk_layout_row_dynamic(ctx, 30, 1);
    section_heading(nh, cookie_tr("Settings"), 21);
    nk_layout_row_dynamic(ctx, 8, 1);
    nk_spacing(ctx, 1);
    nk_layout_row_dynamic(ctx, 34, 1);
    for (int i = 0; i < PAGE_COUNT; i++) {
        int target = order[i];
        if (target == PAGE_ACCOUNTS && !geteuid())
            continue;
        struct nk_style_button style = ctx->style.button;
        style.text_alignment = NK_TEXT_LEFT;
        style.padding = nk_vec2(12, 4);
        style.normal = nk_style_item_color(NK_COOKIE(target == page ? COOKIE_SELECTED : COOKIE_SURFACE));
        style.border = target == page ? 1.0f : 0.0f;
        style.border_color = NK_COOKIE(COOKIE_ACCENT);
        style.text_normal = NK_COOKIE(target == page ? COOKIE_ACCENT_HI : COOKIE_TEXT);
        if (nk_button_label_styled(ctx, &style, cookie_tr(page_names[target])))
            page = target;
    }
}

static void blit_about_logo(nk_harp_t *nh)
{
    int x0 = (int)about_logo_rect.x, y0 = (int)about_logo_rect.y;
    for (int y = 0; y < ABOUT_LOGO_SIZE; y++) {
        if (y0 + y < 0 || y0 + y >= nh->win->h) continue;
        for (int x = 0; x < ABOUT_LOGO_SIZE; x++) {
            if (x0 + x < 0 || x0 + x >= nh->win->w) continue;
            const uint8_t *pixel = about_logo + 4 * (y * ABOUT_LOGO_SIZE + x);
            uint32_t *dest = nh->win->buf + (y0 + y) * nh->win->w + x0 + x;
            uint32_t rgba = ((uint32_t)pixel[3] << 24) | ((uint32_t)pixel[0] << 16) |
                            ((uint32_t)pixel[1] << 8) | pixel[2];
            *dest = nk_harp_blend_px(*dest, rgba);
        }
    }
}

static void blit_thumbnail(nk_harp_t *nh, struct nk_rect b)
{
    int x0 = (int)b.x, y0 = (int)b.y;
    int ww = nh->win->w, wh = nh->win->h;
    for (int y = 0; y < THUMB_H; y++)
    {
        int dy = y0 + y;
        if (dy < 0 || dy >= wh)
            continue;
        uint32_t *dst = nh->win->buf + (size_t)dy * ww;
        const uint32_t *src = thumb_pixels + (size_t)y * THUMB_W;
        for (int x = 0; x < THUMB_W; x++)
        {
            int dx = x0 + x;
            if (dx < 0 || dx >= ww)
                continue;
            dst[dx] = src[x];
        }
    }
}

int main(int argc, char **argv)
{
    cookie_locale_init();
    if (argc > 1 && strcmp(argv[1], "--about") == 0)
        page = PAGE_ABOUT;
    else if (argc > 1 && strcmp(argv[1], "--network") == 0)
        page = PAGE_NETWORK;
    else if (argc > 1 && strcmp(argv[1], "--sound") == 0)
        page = PAGE_SOUND;
	if (!harp_online()) {
        fprintf(stderr, "%s: WM unreachable.\n", argv[0]);
		return -1;
	}

    nk_harp_t *nh = nk_harp_init(cookie_tr("Settings"), 90, 50, WIN_W, WIN_H,
                                 "/lib/fonts/default.ttf");
    if (!nh)
        return 1;

    while (!nh->close_req)
    {
        nk_harp_feed_events(nh);
        g_preview_show = 0;
        about_logo_show = 0;

        if (page == PAGE_ABOUT || page == PAGE_NETWORK || page == PAGE_SOUND)
        {
            if (++about_redraw_tick >= 50)
            {
                about_redraw_tick = 0;
                nk_harp_request_redraw(nh);
            }
        }
        else
        {
            about_redraw_tick = 0;
        }

        if (nk_begin(&nh->ctx, "Settings",
                     nk_rect(0, 0, WIN_W, WIN_H),
                     NK_WINDOW_BORDER | NK_WINDOW_NO_SCROLLBAR))
        {

            nk_layout_row_template_begin(&nh->ctx, WIN_H - 22);
            nk_layout_row_template_push_static(&nh->ctx, NAV_W);
            nk_layout_row_template_push_dynamic(&nh->ctx);
            nk_layout_row_template_end(&nh->ctx);

            nk_style_push_style_item(&nh->ctx, &nh->ctx.style.window.fixed_background,
                                     nk_style_item_color(NK_COOKIE(COOKIE_SURFACE)));
            if (nk_group_begin(&nh->ctx, "nav", NK_WINDOW_BORDER | NK_WINDOW_NO_SCROLLBAR))
            {
                render_nav(nh);
                nk_group_end(&nh->ctx);
            }
            nk_style_pop_style_item(&nh->ctx);

            if (nk_group_begin(&nh->ctx, "content", NK_WINDOW_BORDER))
            {
                if (!page_loaded[page]) {
                    if (page == PAGE_WALLPAPER) {
                        load_wall();
                        generate_thumbnail(wall_path);
                    } else if (page == PAGE_BOOT) load_boot();
                    else if (page == PAGE_DOCK) load_dock();
                    else if (page == PAGE_ABOUT) load_about_logo();
                    else if (page == PAGE_DEVICES) refresh_devices();
                    page_loaded[page] = 1;
                }
                switch (page)
                {
                case PAGE_BOOT:
                    render_boot(nh);
                    break;
                case PAGE_WALLPAPER:
                    render_wallpaper(nh);
                    break;
                case PAGE_DOCK:
                    render_dock(nh);
                    break;
                case PAGE_SOUND:
                    render_sound(nh);
                    break;
                case PAGE_NETWORK:
                    render_network(nh);
                    break;
                case PAGE_POWER:
                    render_power(nh);
                    break;
                case PAGE_DEVICES:
                    render_devices(nh);
                    break;
                case PAGE_ACCOUNTS:
                    render_accounts(nh);
                    break;
                case PAGE_LANGUAGE:
                    render_language(nh);
                    break;
                case PAGE_ABOUT:
                    render_about(nh);
                    break;
                }
                nk_group_end(&nh->ctx);
            }
        }
        nk_end(&nh->ctx);

        nk_harp_render(nh);

        if (nh->need_flush && page == PAGE_WALLPAPER && g_preview_show && thumb_valid)
            blit_thumbnail(nh, g_preview_rect);
        if (nh->need_flush && page == PAGE_ABOUT && about_logo_show && about_logo_valid)
            blit_about_logo(nh);

        nk_harp_flush(nh);
        zen_sleep_ms(10);
    }

    nk_harp_free(nh);
    return 0;
}
