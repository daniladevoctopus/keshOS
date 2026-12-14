/**
 *
 * @file : harp_main.c
 * @brief : Harp - Modern, sleek compositor and window manager.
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
 * The above licensing applies to all other parts of the software (Harp).
 *
 * @author : Rishies2010
 * @copyright (c) 2026
 *
 */

#define COOKIE_LOCALE_DEFINE
#include "../../include/cookie_locale.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/sysinfo.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <pthread.h>
#include <linux/input.h>

#include "../../userlib.h"
#include "harp_proto.h"
#include "harp_wm.h"
#include "libfont.h"
#include "harp_draw.h"
#include "harp_input.h"
#include "harp_anim.h"
#include "harp_menu.h"
#include "../../include/cookie_theme.h"
#include "../../include/account_greeter.h"
#include "../../include/cookie_audio.h"
#include <dirent.h>
#include "stb_image.h"
#include "stb_image_write.h"

#define FONT_SIZE 14
#define BASELINE(top) ((top) + FONT_SIZE)

#define DARKEN_PCT 255

static font_face_t *s_font;
static uint32_t *backbuf = NULL;
static uint32_t *bgbuf = NULL;
static size_t frame_bytes;
static fb_info_t fb;
static socket_file_t *ev_sock = NULL;
static int session_mode;
static uint32_t desktop_uid;
static struct saved_frame {
    uint32_t uid, pid;
    int x, y, w, h, restore_x, restore_y, restore_w, restore_h, placement, minimized;
} saved_frames[HARP_SESSION_WINDOWS];
static char pins_path[80];
int pin_menu_app = -1, pin_menu_x, pin_menu_y;
static int session_modal_closed;
int harp_session_request(unsigned operation, const char *path, const char *arguments);
void harp_admin_dialog(const fb_info_t *fb, uint32_t *pixels, const uint32_t *background,
                       unsigned operation, const char *target);
static char bg_path[128];
static char bg_cfg_path[80];
static char drive_root[32];
static char launcher_cfg_path[64];

#define LAUNCH_QUEUE_CAPACITY 32

typedef struct
{
    char path[sizeof(launcher_apps[0].path)];
    char args[sizeof(launcher_apps[0].args)];
    int launch_sound;
} launch_request_t;

static pthread_mutex_t launch_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t launch_ready = PTHREAD_COND_INITIALIZER;
static launch_request_t launch_queue[LAUNCH_QUEUE_CAPACITY];
static size_t launch_head, launch_count;
static char sfx_path[64];
static char font_path[64];
static char screenshot_dir[80];

#define TASK_SNAPSHOT_MAX 128

static void request_full_redraw(void);
static void damage_dash_row(void);
static void damage_window_idx(int idx);
static void reload_wallpaper(void);
static void load_launcher_cfg(void);
static void rebuild_pins(void);
const char *harp_session_name(void);

static const struct saved_frame *saved_frame_for(uint32_t pid)
{
    for (size_t i = 0; i < sizeof(saved_frames) / sizeof(saved_frames[0]); ++i)
        if (saved_frames[i].uid == desktop_uid && saved_frames[i].pid == pid)
            return &saved_frames[i];
    return NULL;
}

static void save_session_frames(int sign_out)
{
    for (size_t i = 0; i < sizeof(saved_frames) / sizeof(saved_frames[0]); ++i)
        if (saved_frames[i].uid == desktop_uid)
            saved_frames[i].uid = 0;
    if (!desktop_uid || sign_out)
        return;
    for (int i = 0; i < MAX_WINDOWS; ++i) {
        const window_t *w = &windows[i];
        if (!w->active || w->desktop)
            continue;
        for (size_t slot = 0; slot < sizeof(saved_frames) / sizeof(saved_frames[0]); ++slot) {
            if (saved_frames[slot].uid)
                continue;
            saved_frames[slot] = (struct saved_frame){desktop_uid, w->pid, w->x, w->y, w->w, w->h,
                w->restore_x, w->restore_y, w->restore_w, w->restore_h, w->placement, w->minimized};
            break;
        }
    }
}

static const char *path_basename(const char *path)
{
    const char *base = path;
    while (*path)
    {
        if (*path == '/' || *path == '\\')
            base = path + 1;
        path++;
    }
    return base;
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

static char upper_ascii(char c)
{
    if (c >= 'a' && c <= 'z')
        return (char)(c - 'a' + 'A');
    return c;
}

static char *trim_ws(char *s)
{
    while (*s == ' ' || *s == '\t')
        s++;
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n'))
        s[--n] = 0;
    return s;
}

static void set_launcher_label(char out[4], const char *src)
{
    int j = 0;
    while (src && *src && j < 3)
    {
        char c = *src++;
        if (c == ' ' || c == '\t')
            continue;
        out[j++] = upper_ascii(c);
    }
    if (j == 0)
    {
        out[0] = '?';
        j = 1;
    }
    out[j] = 0;
}

static uint32_t fallback_launcher_color(const char *seed)
{
    uint32_t h = 2166136261u;
    while (seed && *seed)
    {
        h ^= (uint8_t)*seed++;
        h *= 16777619u;
    }
    uint32_t r = 32 + ((h >> 0) & 0x3F);
    uint32_t g = 32 + ((h >> 8) & 0x3F);
    uint32_t b = 32 + ((h >> 16) & 0x3F);
    return 0xFF000000U | (r << 16) | (g << 8) | b;
}

static int parse_launcher_color(const char *s, uint32_t *out)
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
        *out = 0xFF000000U | value;
        return 1;
    }
    if (digits == 8)
    {
        *out = value;
        return 1;
    }
    return 0;
}

static void get_drive_root_from_cwd(void)
{
    char cwd[256];

    if (!getcwd(cwd, sizeof(cwd)))
    {
        strcpy(drive_root, "");
        return;
    }

    if (strncmp(cwd, "/mnt/drv", 8) != 0 ||
        (cwd[8] != '/' && cwd[8] != '\0'))
    {
        strcpy(drive_root, "");
        return;
    }

    char *slash = cwd + 8;

    while (*slash && *slash != '/')
        slash++;

    size_t len = (size_t)(slash - cwd);

    if (len >= sizeof(drive_root))
    {
        strcpy(drive_root, "");
        return;
    }

    memcpy(drive_root, cwd, len);
    drive_root[len] = '\0';
}

static void build_font_path(void)
{
    snprintf(font_path, sizeof(font_path), "%s/lib/fonts/default.ttf", drive_root);
}

static void build_bg_cfg_path(void)
{
    snprintf(bg_cfg_path, sizeof(bg_cfg_path), "%s/lib/harp/wallpaper.cfg", drive_root);
}

static int sfx_enabled = 1;

static void load_sound_cfg(void)
{
    char path[96];
    snprintf(path, sizeof(path), "%s/lib/harp/sound.cfg", drive_root);
    FILE *fp = fopen(path, "r");
    if (!fp)
        return;
    char line[64];
    int vol = -1;
    while (fgets(line, sizeof(line), fp))
    {
        int v;
        if (sscanf(line, "volume=%d", &v) == 1)
            vol = v;
        else if (sscanf(line, "sfx=%d", &v) == 1)
            sfx_enabled = v != 0;
    }
    fclose(fp);
    if (vol < 0 || vol > 100)
        return;
    int dev = open("/dev/dsp", O_WRONLY);
    if (dev < 0)
        return;
    uint32_t pct = (uint32_t)vol;
    zen_ioctl(dev, 0x4103, &pct);
    close(dev);
}

static void enqueue_launch(const char *path, const char *args, int launch_sound)
{
    if (session_mode) {
        if (desktop_uid && harp_session_request(GREETER_START_PROGRAM, path, args))
            zen_log("harp: started an account process", 4, 0);
        return;
    }
    launch_request_t request = {.launch_sound = launch_sound};
    snprintf(request.path, sizeof(request.path), "%s", path);
    snprintf(request.args, sizeof(request.args), "%s", args);

    pthread_mutex_lock(&launch_mutex);
    if (launch_count < LAUNCH_QUEUE_CAPACITY)
    {
        size_t tail = (launch_head + launch_count) % LAUNCH_QUEUE_CAPACITY;
        launch_queue[tail] = request;
        launch_count++;
        pthread_cond_signal(&launch_ready);
    }
    pthread_mutex_unlock(&launch_mutex);
}

static void play_sfx(const char *name)
{
    if (!session_mode && sfx_enabled)
        enqueue_launch(sfx_path, name, 0);
}

static void load_bg_path(void)
{
    snprintf(bg_path, sizeof(bg_path), "%s%s", drive_root, COOKIE_WALLPAPER);

    FILE *fp = fopen(bg_cfg_path, "r");
    if (!fp)
        return;

    char line[128];
    char previous[128];
    snprintf(previous, sizeof(previous), "%s%s", drive_root, COOKIE_WALLPAPER_PREVIOUS);
    if (fgets(line, sizeof(line), fp))
    {
        char *p = trim_ws(line);
        if (*p && strcmp(p, previous) != 0)
        {
            strncpy(bg_path, p, sizeof(bg_path) - 1);
            bg_path[sizeof(bg_path) - 1] = '\0';
        }
    }
    fclose(fp);
}

static void save_bg_path(const char *path)
{
    char lib_dir[48];
    char harp_dir[64];
    snprintf(lib_dir, sizeof(lib_dir), "%s/lib", drive_root);
    snprintf(harp_dir, sizeof(harp_dir), "%s/lib/harp", drive_root);
    mkdir(lib_dir, 0755);
    mkdir(harp_dir, 0755);

    FILE *fp = fopen(bg_cfg_path, "w");
    if (!fp)
        return;
    fprintf(fp, "%s\n", path);
    fclose(fp);
}

static void build_screenshot_dir(void)
{
    snprintf(screenshot_dir, sizeof(screenshot_dir), "%s/lib/harp/scrshot", drive_root);
}

static void ensure_screenshot_dir(void)
{
    char lib_dir[48];
    char harp_dir[64];
    snprintf(lib_dir, sizeof(lib_dir), "%s/lib", drive_root);
    snprintf(harp_dir, sizeof(harp_dir), "%s/lib/harp", drive_root);
    mkdir(lib_dir, 0755);
    mkdir(harp_dir, 0755);
    mkdir(screenshot_dir, 0755);
}

static int save_screenshot(void)
{
    if (session_mode)
        return 0;
    ensure_screenshot_dir();

    char path[112];
    struct stat st;
    int slot = 1;
    do
    {
        snprintf(path, sizeof(path), "%s/scrshot%d.png", screenshot_dir, slot++);
    } while (slot < 100000 && stat(path, &st) == 0);

    uint8_t *rgba = (uint8_t *)malloc((size_t)fb.width * (size_t)fb.height * 4);
    if (!rgba)
        return 0;

    for (uint32_t y = 0; y < fb.height; y++)
    {
        const uint32_t *src = (const uint32_t *)((const uint8_t *)(uintptr_t)fb.addr + (size_t)y * fb.pitch);
        uint8_t *dst = rgba + (size_t)y * (size_t)fb.width * 4;
        for (uint32_t x = 0; x < fb.width; x++)
        {
            uint32_t p = src[x];
            dst[x * 4 + 0] = (uint8_t)((p >> 16) & 0xFF);
            dst[x * 4 + 1] = (uint8_t)((p >> 8) & 0xFF);
            dst[x * 4 + 2] = (uint8_t)(p & 0xFF);
            dst[x * 4 + 3] = (uint8_t)((p >> 24) & 0xFF);
        }
    }

    int ok = stbi_write_png(path, (int)fb.width, (int)fb.height, 4, rgba, (int)fb.width * 4);
    free(rgba);
    return ok;
}

static int split_args(char *line, char *argv[], int max)
{
    int argc = 0;
    while (*line && argc < max - 1)
    {
        while (*line == ' ' || *line == '\t')
            line++;
        if (!*line)
            break;
        if (*line == '"')
        {
            line++;
            argv[argc++] = line;
            while (*line && *line != '"')
                line++;
            if (*line)
                *line++ = '\0';
        }
        else
        {
            argv[argc++] = line;
            while (*line && *line != ' ' && *line != '\t')
                line++;
            if (*line)
                *line++ = '\0';
        }
    }
    argv[argc] = NULL;
    return argc;
}

static void *launch_worker(void *arg)
{
    (void)arg;
    for (;;)
    {
        pthread_mutex_lock(&launch_mutex);
        while (!launch_count)
            pthread_cond_wait(&launch_ready, &launch_mutex);
        launch_request_t request = launch_queue[launch_head];
        launch_head = (launch_head + 1) % LAUNCH_QUEUE_CAPACITY;
        launch_count--;
        pthread_mutex_unlock(&launch_mutex);

        char *argv[18] = {request.path};
        split_args(request.args, argv + 1, 17);
        int pid = zen_spawn(request.path, argv);
        if (pid >= 0 && request.launch_sound)
        {
            char *sound_argv[] = {sfx_path, "launch", NULL};
            zen_spawn(sfx_path, sound_argv);
        }
    }
}

static void launch_launcher_app(int idx)
{
    if (idx < 0 || idx >= launcher_app_count || !launcher_apps[idx].active)
        return;
    enqueue_launch(launcher_apps[idx].path, launcher_apps[idx].args, sfx_enabled);
}

#pragma pack(push, 1)
typedef struct
{
    uint8_t id_len;
    uint8_t cmap_type;
    uint8_t data_type;
    uint16_t cmap_origin;
    uint16_t cmap_length;
    uint8_t cmap_depth;
    uint16_t x_origin;
    uint16_t y_origin;
    uint16_t width;
    uint16_t height;
    uint8_t bpp;
    uint8_t descriptor;
} tga_hdr_t;
#pragma pack(pop)

static inline uint32_t tga_decode_pixel(const uint8_t *p, int bpp)
{
    if (bpp == 1)
    {
        uint8_t v = p[0];
        return 0xFF000000 | ((uint32_t)v << 16) | ((uint32_t)v << 8) | v;
    }
    uint8_t b = p[0], g = p[1], r = p[2];
    uint8_t a = (bpp == 4) ? p[3] : 0xFF;
    return ((uint32_t)a << 24) | ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
}

static uint32_t *tga_load(const char *path, int *out_w, int *out_h)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;

    tga_hdr_t h;
    if (fread(&h, sizeof(h), 1, f) != 1)
    {
        fclose(f);
        return NULL;
    }
    if (h.id_len)
        fseek(f, h.id_len, SEEK_CUR);

    uint32_t *cmap = NULL;
    if (h.cmap_type && h.cmap_length > 0)
    {
        int ce = h.cmap_depth >> 3;
        cmap = (uint32_t *)malloc(h.cmap_length * 4);
        if (cmap)
        {
            uint8_t ce_buf[4];
            for (int i = 0; i < h.cmap_length; i++)
            {
                fread(ce_buf, ce, 1, f);
                cmap[i] = tga_decode_pixel(ce_buf, ce);
            }
        }
        else
        {
            fseek(f, (long)h.cmap_length * (h.cmap_depth >> 3), SEEK_CUR);
        }
    }

    int iw = (int)h.width, ih = (int)h.height;

    int is_cmap = (h.data_type == 1 || h.data_type == 9);
    int img_bpp = is_cmap ? 1 : (h.bpp >> 3);
    if (iw <= 0 || ih <= 0 || (img_bpp != 1 && img_bpp != 3 && img_bpp != 4))
    {
        if (cmap)
            free(cmap);
        fclose(f);
        return NULL;
    }

    int flip_v = !(h.descriptor & 0x20);
    int sw = (int)SCR_W, sh = (int)SCR_H;
    int crop_w = iw < sw ? iw : sw;
    int crop_h = ih < sh ? ih : sh;
    int src_x0 = (iw - crop_w) / 2;
    int src_y0 = (ih - crop_h) / 2;
    int src_y1 = src_y0 + crop_h - 1;

    uint32_t *px = (uint32_t *)malloc(crop_w * crop_h * 4);
    uint8_t *row = (uint8_t *)malloc(iw * img_bpp);
    if (!px || !row)
    {
        free(px);
        free(row);
        if (cmap)
            free(cmap);
        fclose(f);
        return NULL;
    }

    if (h.data_type == 1 || h.data_type == 2 || h.data_type == 3)
    {
        long row_bytes = (long)iw * img_bpp;
        for (int y = 0; y < ih; y++)
        {
            int src_y = flip_v ? (ih - 1 - y) : y;
            if (src_y < src_y0 || src_y > src_y1)
            {
                fseek(f, row_bytes, SEEK_CUR);
                continue;
            }
            fread(row, img_bpp, iw, f);
            int dst_y = src_y - src_y0;
            for (int x = 0; x < crop_w; x++)
            {
                uint8_t *p = row + (src_x0 + x) * img_bpp;
                uint32_t c = (is_cmap && cmap) ? cmap[p[0] < h.cmap_length ? p[0] : 0]
                                               : tga_decode_pixel(p, img_bpp);
                px[dst_y * crop_w + x] = c;
            }
        }
    }
    else if (h.data_type == 9 || h.data_type == 10 || h.data_type == 11)
    {
        uint32_t *full = (uint32_t *)malloc(iw * ih * 4);
        if (!full)
        {
            free(px);
            free(row);
            if (cmap)
                free(cmap);
            fclose(f);
            return NULL;
        }
        int total = iw * ih, i = 0;
        uint8_t tmp[5];
        while (i < total)
        {
            fread(tmp, 1, 1, f);
            int rep = (tmp[0] & 0x7F) + 1;
            if (tmp[0] & 0x80)
            {
                fread(tmp + 1, img_bpp, 1, f);
                uint32_t c = (is_cmap && cmap) ? cmap[tmp[1] < h.cmap_length ? tmp[1] : 0]
                                               : tga_decode_pixel(tmp + 1, img_bpp);
                for (int k = 0; k < rep && i < total; k++, i++)
                {
                    int fy = flip_v ? (ih - 1 - i / iw) : i / iw;
                    full[fy * iw + (i % iw)] = c;
                }
            }
            else
            {
                for (int k = 0; k < rep && i < total; k++, i++)
                {
                    fread(tmp + 1, img_bpp, 1, f);
                    uint32_t c = (is_cmap && cmap) ? cmap[tmp[1] < h.cmap_length ? tmp[1] : 0]
                                                   : tga_decode_pixel(tmp + 1, img_bpp);
                    int fy = flip_v ? (ih - 1 - i / iw) : i / iw;
                    full[fy * iw + (i % iw)] = c;
                }
            }
        }
        for (int dy = 0; dy < crop_h; dy++)
            for (int dx = 0; dx < crop_w; dx++)
                px[dy * crop_w + dx] = full[(src_y0 + dy) * iw + (src_x0 + dx)];
        free(full);
    }
    else
    {
        free(px);
        free(row);
        if (cmap)
            free(cmap);
        fclose(f);
        return NULL;
    }

    free(row);
    if (cmap)
        free(cmap);
    fclose(f);
    *out_w = crop_w;
    *out_h = crop_h;
    return px;
}

static uint32_t *image_load(const char *path, int *out_w, int *out_h)
{
    const char *ext = strrchr(path, '.');
    if (ext && (!strcmp(ext, ".tga") || !strcmp(ext, ".TGA")))
        return tga_load(path, out_w, out_h);

    int iw = 0;
    int ih = 0;
    int comp = 0;
    uint8_t *rgba = stbi_load(path, &iw, &ih, &comp, 4);
    if (!rgba)
        return NULL;

    int sw = (int)SCR_W;
    int sh = (int)SCR_H;
    int crop_w = iw < sw ? iw : sw;
    int crop_h = ih < sh ? ih : sh;
    int src_x0 = (iw - crop_w) / 2;
    int src_y0 = (ih - crop_h) / 2;

    uint32_t *px = (uint32_t *)malloc(crop_w * crop_h * 4);
    if (!px)
    {
        stbi_image_free(rgba);
        return NULL;
    }

    for (int y = 0; y < crop_h; y++)
    {
        const uint8_t *src = rgba + ((size_t)(src_y0 + y) * (size_t)iw + (size_t)src_x0) * 4;
        uint32_t *dst = px + (size_t)y * (size_t)crop_w;
        for (int x = 0; x < crop_w; x++)
        {
            const uint8_t *p = src + (size_t)x * 4;
            uint32_t a = p[3];
            uint32_t r = p[0];
            uint32_t g = p[1];
            uint32_t b = p[2];
            if (a != 255)
            {
                r = (r * a) / 255;
                g = (g * a) / 255;
                b = (b * a) / 255;
            }
            dst[x] = 0xFF000000U | (r << 16) | (g << 8) | b;
        }
    }

    stbi_image_free(rgba);
    *out_w = crop_w;
    *out_h = crop_h;
    return px;
}

static int memory_available(uint64_t bytes)
{
    struct sysinfo info;
    return sysinfo(&info) == 0 && info.mem_unit &&
           info.freeram >= (bytes + info.mem_unit - 1) / info.mem_unit;
}

static void bake_bgbuf(void)
{
    if (!memory_available(frame_bytes * 4 + 8 * 1024 * 1024))
        return;
    int bw = 0, bh = 0;
    uint32_t *img = image_load(bg_path, &bw, &bh);
    bgbuf = (uint32_t *)malloc(SCR_W * SCR_H * 4);
    if (!bgbuf)
    {
        if (img)
            free(img);
        return;
    }
    for (uint32_t i = 0; i < SCR_W * SCR_H; i++)
        bgbuf[i] = 0xFF0E0E0E;
    if (img)
    {
        int ox = ((int)SCR_W - bw) / 2, oy = ((int)SCR_H - bh) / 2;
        for (int y = 0; y < bh; y++)
        {
            int dy = oy + y;
            if (dy < 0 || (uint32_t)dy >= SCR_H)
                continue;
            for (int x = 0; x < bw; x++)
            {
                int dx = ox + x;
                if (dx < 0 || (uint32_t)dx >= SCR_W)
                    continue;
                bgbuf[dy * SCR_W + dx] = img[y * bw + x] | 0xFF000000;
            }
        }
        free(img);
    }
}

static void poll_ipc(void)
{
    if (!session_mode && !ev_sock)
        return;
    wm_msg_t msg;
    for (unsigned packet_count = 0; packet_count < 64; ++packet_count)
    {
        int desktop = 0, responsive = 0;
        if (session_mode) {
            struct harp_session_packet packet;
            if (zen_harp_session(HS_NEXT, (uint64_t)&packet, 0, 0) != 1)
                break;
            if (packet.type == HS_POPUP) {
                if (desktop_index >= 0 && windows[desktop_index].pid == packet.pid) {
                    desktop_popup = (struct harp_desktop_popup){packet.x, packet.y, packet.w, packet.h};
                    damage_all();
                }
                continue;
            }
            if (packet.type == HS_ADMIN) {
                if (focused_win >= 0 && windows[focused_win].pid == packet.pid &&
                    zen_harp_session(HS_SUSPEND_INPUT, 1, 0, 0) == 0) {
                    captured_win = drag_win = -1;
                    dragging = 0;
                    harp_admin_dialog(&fb, backbuf, bgbuf, packet.x, packet.title);
                    zen_harp_session(HS_SUSPEND_INPUT, 0, 0, 0);
                    session_modal_closed = 1;
                    damage_all();
                    break;
                }
                continue;
            }
            memset(&msg, 0, sizeof(msg));
            switch (packet.type) {
            case HS_DESKTOP_OPEN: desktop = 1; msg.type = WM_MSG_REGISTER; break;
            case HS_LAYOUT_OPEN: responsive = 1; msg.type = WM_MSG_REGISTER; break;
            case HS_OPEN: msg.type = WM_MSG_REGISTER; break;
            case HS_DIRTY: msg.type = WM_MSG_DIRTY; break;
            case HS_CLOSE: msg.type = WM_MSG_UNREGISTER; break;
            case HS_TITLE: msg.type = WM_MSG_RETITLE; break;
            case HS_CAPTURE: msg.type = WM_MSG_CAPTURE; break;
            default: continue;
            }
            msg.pid = packet.pid;
            msg.x = packet.x;
            msg.y = packet.y;
            msg.w = packet.w;
            msg.h = packet.h;
            memcpy(msg.title, packet.title, sizeof(msg.title));
        } else {
            if (socket_available(ev_sock) < sizeof(msg))
                break;
            uint32_t got = 0;
            socket_read(ev_sock, &msg, sizeof(msg), &got);
            if (got < sizeof(msg))
                break;
        }

        if (msg.type == WM_MSG_REGISTER)
        {
            if (msg.w <= 0 || msg.h <= 0)
                continue;
            if (desktop && (desktop_index >= 0 || msg.w != (int)SCR_W || msg.h != (int)SCR_H))
                continue;
            int slot = -1;
            for (int i = 0; i < MAX_WINDOWS; i++)
                if (!windows[i].active)
                {
                    slot = i;
                    break;
                }
            if (slot < 0)
                continue;
            window_t *w = &windows[slot];
            memset(w, 0, sizeof(*w));
            if (session_mode) {
                size_t bytes = (size_t)msg.w * msg.h * sizeof(uint32_t);
                w->shmbuf = malloc(bytes);
                if (!w->shmbuf || zen_harp_session(HS_PIXELS, msg.pid, (uint64_t)w->shmbuf, bytes)) {
                    free(w->shmbuf);
                    continue;
                }
                w->session = 1;
            }
            w->active = 1;
            w->desktop = desktop;
            w->pid = msg.pid;
            w->x = msg.x;
            w->y = msg.y;
            w->w = msg.w;
            w->h = msg.h;
            w->surface_w = msg.w;
            w->surface_h = msg.h;
            if (responsive) {
                w->responsive = 1;
                w->w = msg.x;
                w->h = msg.y;
                w->x = ((int)SCR_W - w->w) / 2;
                w->y = (dash_area_top() - TITLEBAR_H - w->h) / 2;
            }
            strncpy(w->title, msg.title, 63);
            w->title[63] = 0;
            snprintf(w->shmname, sizeof(w->shmname), "wm:shm_%u", msg.pid);
            snprintf(w->evname, sizeof(w->evname), "wm:ev_%u", msg.pid);
            shm_info_t si;

            if (!session_mode && zen_shm_open(w->shmname, &si) == 0 && si.addr &&
                si.size >= (uint64_t)(msg.w * msg.h * 4) * 2)
                w->shmbuf = (uint8_t *)si.addr;
            w->read_index = 0;
            if (!session_mode)
                socket_open(w->evname, &w->evsock);
            w->dirty_valid = 0;
            if (desktop) {
                w->x = w->y = 0;
                desktop_index = slot;
                if (focused_win < 0)
                    set_focused_window(slot);
                damage_all();
                continue;
            }
            const struct saved_frame *saved = saved_frame_for(w->pid);
            if (saved) {
                w->x = saved->x;
                w->y = saved->y;
                w->w = saved->w;
                w->h = saved->h;
                w->restore_x = saved->restore_x;
                w->restore_y = saved->restore_y;
                w->restore_w = saved->restore_w;
                w->restore_h = saved->restore_h;
                w->placement = saved->placement;
                w->minimized = saved->minimized;
            }
            fit_window(w);
            z_raise(slot);
            if (!w->minimized) {
                set_focused_window(slot);
                if (!saved)
                    anim_window_start(slot, ANIM_OPEN);
            }
            damage_all();
        }
        else if (msg.type == WM_MSG_DIRTY)
        {
            for (int i = 0; i < MAX_WINDOWS; i++)
            {
                if (!windows[i].active || windows[i].pid != msg.pid)
                    continue;
                if (session_mode) {
                    window_t *w = &windows[i];
                    size_t bytes = (size_t)w->surface_w * w->surface_h * sizeof(uint32_t);
                    if (zen_harp_session(HS_PIXELS, w->pid, (uint64_t)w->shmbuf, bytes) == 0) {
                        if (w->desktop)
                            damage_all();
                        else
                            damage_window_idx(i);
                    }
                    break;
                }
                windows[i].read_index = msg.buf_index;
                if (windows[i].w != windows[i].surface_w || windows[i].h != windows[i].surface_h)
                    damage_window_idx(i);
                else
                    damage_rect(windows[i].x + windows[i].ax + msg.x,
                                windows[i].y + windows[i].ay + TITLEBAR_H + msg.y, msg.w, msg.h);
                break;
            }
        }
        else if (msg.type == WM_MSG_RETITLE)
        {
            for (int i = 0; i < MAX_WINDOWS; i++)
            {
                if (!windows[i].active || windows[i].pid != msg.pid)
                    continue;
                strncpy(windows[i].title, msg.title, 63);
                windows[i].title[63] = 0;
                damage_window_idx(i);
                damage_dash_row();
                break;
            }
        }
        else if (msg.type == WM_MSG_UNREGISTER)
        {
            for (int i = 0; i < MAX_WINDOWS; i++)
            {
                if (!windows[i].active || windows[i].pid != msg.pid)
                    continue;
                wm_close_window(i);
                play_sfx("close");
                damage_dash_row();
                break;
            }
        }
        else if (msg.type == WM_MSG_CAPTURE)
        {
            for (int i = 0; i < MAX_WINDOWS; i++)
            {
                if (!windows[i].active || windows[i].pid != msg.pid)
                    continue;
                if (msg.x && focused_win == i)
                {
                    captured_win = i;
                }
                else if (captured_win == i)
                {
                    captured_win = -1;
                }
                break;
            }
        }
        else if (msg.type == WM_MSG_RELOAD_BG)
        {
            reload_wallpaper();
        }
        else if (msg.type == WM_MSG_RELOAD_DOCK)
        {
            load_launcher_cfg();
            menu_reload_apps();
            damage_all();
        }
    }
}

static int task_alive(uint32_t pid)
{
    task_info_t infos[TASK_SNAPSHOT_MAX];
    int count = zen_list_tasks(infos, TASK_SNAPSHOT_MAX);

    if (count <= 0)
        return 0;

    for (int i = 0; i < count; i++)
    {
        if (infos[i].pid == pid)
            return 1;
    }

    return 0;
}

#define CFG_HEADER "#harp-cfg 3"

static void write_default_cfg(FILE *fp)
{
    fprintf(fp, "%s\n", CFG_HEADER);
    fprintf(fp, "# path;color;label;args;icon;dock;name\n");
    fprintf(fp, "# icon : file name inside /lib/harp/icons without .png (spaces become _), or - for a text tile\n");
    fprintf(fp, "# dock : 1 = pinned to the taskbar and listed in the app menu, 0 = app menu only\n");
    fprintf(fp, "%s/bin/console;0x2F6FED;CON;;Console;1;Console\n", drive_root);
    fprintf(fp, "%s/bin/shelf;0xE0A030;SHF;;Shelf;1;Shelf\n", drive_root);
    fprintf(fp, "%s/bin/settings;0x424242;CFG;;Settings;1;Settings\n", drive_root);
    fprintf(fp, "%s/bin/ink;0x8E44AD;INK;;Ink;0;Ink\n", drive_root);
    fprintf(fp, "%s/bin/typer;0x2E8B57;TYP;;Typer;0;Typer\n", drive_root);
    fprintf(fp, "%s/bin/sysinfo;0x1F6F8B;SYS;;System Info;0;System Info\n", drive_root);
    fprintf(fp, "%s/bin/package_manager;0x414141;KPM;;Package_Manager;0;Package Manager\n", drive_root);
    fprintf(fp, "%s/bin/calculator;0x4A4A52;CAL;;Calculator;0;Calculator\n", drive_root);
    fprintf(fp, "%s/bin/glance;0x715233;IMG;" COOKIE_WALLPAPER ";Glance;0;Glance\n", drive_root);
}

static void ensure_launcher_cfg(void)
{
    snprintf(launcher_cfg_path, sizeof(launcher_cfg_path), "%s/lib/harp/harp.cfg", drive_root);
    FILE *fp = fopen(launcher_cfg_path, "r");
    if (fp)
    {
        char first[64] = "";
        if (fgets(first, sizeof(first), fp))
            trim_ws(first);
        fclose(fp);
        if (strcmp(first, CFG_HEADER) == 0 || strcmp(first, "#harp-cfg 2") == 0)
            return;
        char bak[80];
        snprintf(bak, sizeof(bak), "%s.bak", launcher_cfg_path);
        remove(bak);
        rename(launcher_cfg_path, bak);
    }
    char sys_dir[48];
    char lib_dir[48];
    char harp_dir[64];
    snprintf(sys_dir, sizeof(sys_dir), "%s/sys", drive_root);
    snprintf(lib_dir, sizeof(lib_dir), "%s/lib", drive_root);
    snprintf(harp_dir, sizeof(harp_dir), "%s/lib/harp", drive_root);
    mkdir(sys_dir, 0755);
    mkdir(lib_dir, 0755);
    mkdir(harp_dir, 0755);
    fp = fopen(launcher_cfg_path, "w");
    if (!fp)
        return;
    write_default_cfg(fp);
    fclose(fp);
}

static void free_launcher_icons(void)
{
    for (int i = 0; i < MAX_LAUNCH_APPS; i++)
    {
        img_free((img_t *)launcher_apps[i].icon_dock);
        img_free((img_t *)launcher_apps[i].icon_menu);
        launcher_apps[i].icon_dock = NULL;
        launcher_apps[i].icon_menu = NULL;
    }
}

static int icon_name_is_none(const char *n)
{
    return !n[0] || !strcmp(n, "-") || !strcmp(n, "none") || !strcmp(n, "text") || !strcmp(n, "NONE");
}

static void load_app_icons(launcher_app_t *app)
{
    const char *icon = app->icon;
    if (strcmp(icon, "-") == 0 && strcmp(path_basename(app->path), "package_manager") == 0)
        icon = "Package_Manager";
    if (icon_name_is_none(icon))
        return;
    char file[40];
    size_t j = 0;
    for (const char *p = icon; *p && j < sizeof(file) - 1; p++)
        file[j++] = (*p == ' ') ? '_' : *p;
    file[j] = 0;
    char path[128];
    snprintf(path, sizeof(path), "%s/lib/harp/icons/%s.png", drive_root, file);
    app->icon_dock = img_load_png(path, 48, 48);
    app->icon_menu = img_load_png(path, 72, 72);
    if (!app->icon_dock || !app->icon_menu)
    {
        img_free((img_t *)app->icon_dock);
        img_free((img_t *)app->icon_menu);
        app->icon_dock = NULL;
        app->icon_menu = NULL;
    }
}

static void load_system_icons(void)
{
    char path[128];
    snprintf(path, sizeof(path), "%s/lib/harp/other/power.png", drive_root);
    img_t *power = img_load_png(path, 64, 64);
    snprintf(path, sizeof(path), "%s/lib/harp/other/restart.png", drive_root);
    img_t *restart = img_load_png(path, 64, 64);
    snprintf(path, sizeof(path), "%s/lib/harp/other/network.png", drive_root);
    img_t *network = img_load_png(path, 64, 64);
    snprintf(path, sizeof(path), "%s%s", drive_root, COOKIE_LOGO_COLOR);
    img_t *start = img_load_png(path, 48, 48);
    snprintf(path, sizeof(path), "%s%s", drive_root, COOKIE_LOGO_IDLE);
    img_t *idle = img_load_png(path, 48, 48);
    draw_set_other_icons(power, restart, network, start, idle);
}

static int safe_app_name(const char *name)
{
    if (!*name || *name == '.')
        return 0;
    for (const unsigned char *p = (const unsigned char *)name; *p; ++p)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '-' || *p == '_'))
            return 0;
    return 1;
}

static int printable_label(const char *text)
{
    if (!*text)
        return 0;
    for (const unsigned char *p = (const unsigned char *)text; *p; ++p)
        if (*p < 32 || *p > 126)
            return 0;
    return 1;
}

static void add_packaged_launchers(void)
{
    DIR *dir = opendir("/usr/share");
    if (!dir)
        return;
    struct dirent *item;
    while (launcher_app_count < MAX_LAUNCH_APPS && (item = readdir(dir))) {
        if (!safe_app_name(item->d_name) || strlen(item->d_name) > 47)
            continue;
        char descriptor[96], name[32], path[128], extra[4];
        snprintf(descriptor, sizeof(descriptor), "/usr/share/%s/harp.launch", item->d_name);
        FILE *entry = fopen(descriptor, "r");
        if (!entry)
            continue;
        int read = fgets(name, sizeof(name), entry) && fgets(path, sizeof(path), entry) &&
                   strchr(name, '\n') && strchr(path, '\n') && !fgets(extra, sizeof(extra), entry);
        fclose(entry);
        if (!read)
            continue;
        char *label = trim_ws(name), *binary = trim_ws(path);
        if (!printable_label(label) || strncmp(binary, "/bin/", 5) ||
            !safe_app_name(binary + 5) || access(binary, F_OK))
            continue;
        int duplicate = 0;
        for (int i = 0; i < launcher_app_count; ++i)
            duplicate |= strcmp(path_basename(launcher_apps[i].path), binary + 5) == 0;
        if (duplicate)
            continue;
        launcher_app_t *app = &launcher_apps[launcher_app_count++];
        app->active = 1;
        app->color = fallback_launcher_color(binary);
        snprintf(app->path, sizeof(app->path), "%s", binary);
        snprintf(app->name, sizeof(app->name), "%s", label);
        set_launcher_label(app->label, label);
    }
    closedir(dir);
}

static void rebuild_pins(void)
{
    dock_count = 0;
    for (int i = 0; i < launcher_app_count; ++i)
        if (launcher_apps[i].dock)
            dock_idx[dock_count++] = i;
}

static void load_pins(void)
{
    if (!pins_path[0])
        return;
    FILE *fp = fopen(pins_path, "r");
    if (!fp) {
        char previous[96];
        snprintf(previous, sizeof(previous), "%s.old", pins_path);
        fp = fopen(previous, "r");
    }
    if (!fp)
        return;
    char line[136];
    if (fgets(line, sizeof(line), fp) && !strcmp(line, "#pins 1\n")) {
        for (int i = 0; i < launcher_app_count; ++i)
            launcher_apps[i].dock = 0;
        for (unsigned n = 0; n < MAX_LAUNCH_APPS && fgets(line, sizeof(line), fp); ++n) {
            if (!strchr(line, '\n'))
                break;
            const char *path = trim_ws(line);
            for (int i = 0; i < launcher_app_count; ++i)
                if (!strcmp(path, launcher_apps[i].path))
                    launcher_apps[i].dock = 1;
        }
    }
    fclose(fp);
}

static int save_pins(void)
{
    char scratch[104], previous[96];
    snprintf(scratch, sizeof(scratch), "%s.%u", pins_path, (unsigned)getpid());
    snprintf(previous, sizeof(previous), "%s.old", pins_path);
    FILE *fp = fopen(scratch, "w");
    if (!fp)
        return 0;
    int ok = fputs("#pins 1\n", fp) >= 0;
    for (int i = 0; ok && i < launcher_app_count; ++i)
        if (launcher_apps[i].dock)
            ok = fprintf(fp, "%s\n", launcher_apps[i].path) > 0;
    ok = fflush(fp) == 0 && fsync(fileno(fp)) == 0 && ok;
    if (fclose(fp))
        ok = 0;
    if (ok) {
        unlink(previous);
        ok = (rename(pins_path, previous) == 0 || errno == ENOENT) &&
             rename(scratch, pins_path) == 0;
        if (!ok && access(pins_path, F_OK))
            rename(previous, pins_path);
    }
    unlink(scratch);
    return ok;
}

static void load_launcher_cfg(void)
{
    pin_menu_app = -1;
    free_launcher_icons();
    launcher_app_count = 0;
    dock_count = 0;
    memset(launcher_apps, 0, sizeof(launcher_apps));
    FILE *fp = fopen(launcher_cfg_path, "r");
    if (!fp)
        return;
    char line[320];
    while (launcher_app_count < MAX_LAUNCH_APPS && fgets(line, sizeof(line), fp))
    {
        char *p = trim_ws(line);
        if (*p == 0 || *p == '#')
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
        char *path = trim_ws(f[0]);
        char *color = trim_ws(f[1]);
        char *label = trim_ws(f[2]);
        char *args = n > 3 ? trim_ws(f[3]) : "";
        char *icon = n > 4 ? trim_ws(f[4]) : "";
        char *dock = n > 5 ? trim_ws(f[5]) : "1";
        char *name = n > 6 ? trim_ws(f[6]) : "";
        if (*path == 0)
            continue;
        while (path[0] == '/' && path[1] == '/')
            path++;
        launcher_app_t *app = &launcher_apps[launcher_app_count];
        memset(app, 0, sizeof(*app));
        strncpy(app->path, path, sizeof(app->path) - 1);
        if (!parse_launcher_color(color, &app->color))
            app->color = fallback_launcher_color(app->path);
        if (*label)
            set_launcher_label(app->label, label);
        else
            set_launcher_label(app->label, path_basename(app->path));
        if (strcmp(path_basename(app->path), "glance") == 0 &&
            strcmp(args, COOKIE_WALLPAPER_PREVIOUS) == 0)
            args = COOKIE_WALLPAPER;
        strncpy(app->args, args, sizeof(app->args) - 1);
        strncpy(app->icon, icon, sizeof(app->icon) - 1);
        strncpy(app->name, *name ? name : path_basename(app->path), sizeof(app->name) - 1);
        app->dock = (*dock != '0');
        load_app_icons(app);
        app->active = 1;
        if (app->dock)
            dock_idx[dock_count++] = launcher_app_count;
        launcher_app_count++;
    }
    fclose(fp);
    static const struct {
        const char *name, *path, *label;
    } services[] = {
        {"Task Manager", "/bin/task_manager", "TSK"},
        {"Notification Center", "/bin/notification_center", "NTF"},
        {"Audio Player", "/bin/audio_player", "AUD"}
    };
    for (unsigned i = 0; i < sizeof(services) / sizeof(services[0]) &&
                         launcher_app_count < MAX_LAUNCH_APPS; ++i)
    {
        if (access(services[i].path, F_OK))
            continue;
        launcher_app_t *app = &launcher_apps[launcher_app_count++];
        memset(app, 0, sizeof(*app));
        strcpy(app->path, services[i].path);
        strcpy(app->name, services[i].name);
        set_launcher_label(app->label, services[i].label);
        app->color = fallback_launcher_color(app->path);
        app->active = 1;
    }
    add_packaged_launchers();
    load_pins();
    rebuild_pins();
}

static int packages_changed(void)
{
    static struct stat previous;
    struct stat current = {0};
    stat("/var/lib/kpm/state", &current);
    if (current.st_size == previous.st_size && current.st_ino == previous.st_ino &&
        current.st_mtime == previous.st_mtime)
        return 0;
    previous = current;
    return 1;
}

static void request_full_redraw(void)
{
    damage_all();
}

static void damage_dash_row(void)
{
    damage_rect(0, dash_area_top() - 24, (int)SCR_W, DASH_H + DASH_MARGIN + 32);
}

static void damage_window_idx(int idx)
{
    if (idx < 0 || idx >= MAX_WINDOWS)
        return;
    int x, y, w, h;
    anim_window_rect(&windows[idx], &x, &y, &w, &h);
    damage_rect(x, y, w, h);
}

static void reload_wallpaper(void)
{
    load_bg_path();
    if (bgbuf)
    {
        free(bgbuf);
        bgbuf = NULL;
    }
    bake_bgbuf();
    draw_init(backbuf, bgbuf, s_font);
    request_full_redraw();
}

static void reap_dead_windows(void)
{
    int changed = 0;
    for (int i = 0; i < MAX_WINDOWS; i++)
    {
        if (!windows[i].active)
            continue;
        if (task_alive(windows[i].pid))
            continue;
        wm_close_window(i);
        changed = 1;
        play_sfx("close");
    }
    if (changed)
        damage_dash_row();
}

static void fade_out_and_power(int restart)
{
    present_scaled((uint32_t *)(uintptr_t)fb.addr, fb.pitch, 230, 0);
    if (restart)
        zen_reboot();
    else
        zen_shutdown();
}

static void minimize_window(int idx)
{
    windows[idx].minimized = 1;
    anim_window_start(idx, ANIM_MIN);
    set_focused_window(z_top());
    damage_all();
}

static void restore_window(int idx)
{
    windows[idx].minimized = 0;
    z_raise(idx);
    set_focused_window(idx);
    anim_window_start(idx, ANIM_UNMIN);
    damage_all();
}

enum { WINDOW_FLOATING, WINDOW_MAXIMIZED, WINDOW_LEFT, WINDOW_RIGHT };

static void place_window(int idx, int placement)
{
    if (idx < 0 || !windows[idx].active || windows[idx].desktop)
        return;
    window_t *window = &windows[idx];
    if (placement == window->placement)
        return;
    damage_window_idx(idx);
    if (!window->placement) {
        window->restore_x = window->x;
        window->restore_y = window->y;
        window->restore_w = window->w;
        window->restore_h = window->h;
    }
    window->placement = placement;
    if (!placement) {
        window->x = window->restore_x;
        window->y = window->restore_y;
        window->w = window->restore_w;
        window->h = window->restore_h;
        clamp_window(window);
    } else {
        int half = (int)SCR_W / 2;
        window->x = placement == WINDOW_RIGHT ? half : 0;
        window->y = 0;
        window->w = placement == WINDOW_MAXIMIZED ? (int)SCR_W :
                    placement == WINDOW_LEFT ? half : (int)SCR_W - half;
        window->h = dash_area_top() - TITLEBAR_H;
    }
    fit_window(window);
    damage_window_idx(idx);
}

static void reap_spawned_children(void)
{
    int status = 0;
    while (waitpid(-1, &status, WNOHANG) > 0)
    {
        int code = (status >> 8) & 0xFF;
        if (code == 4 || code == 6 || code == 7 || code == 8 || code == 11)
            play_sfx("crash");
    }
}

uint32_t harp_run_greeter(const fb_info_t *framebuffer, uint32_t *pixels, const uint32_t *background, uint32_t lock);

static int enter_session(unsigned operation, uint32_t lock)
{
    if (zen_harp_session(HS_ACTIVATE, 0, 0, 0))
        return 0;
    save_session_frames(operation == GREETER_SIGN_OUT);
    desktop_uid = 0;
    pins_path[0] = 0;
    pin_menu_app = -1;
    if (operation)
        harp_session_request(operation, NULL, NULL);
    for (int i = 0; i < MAX_WINDOWS; ++i)
        free(windows[i].shmbuf);
    wm_init();
    captured_win = -1;
    anim_reset_session();
    menu_close();
    input_set_kbd_grab(0);
    uint32_t uid = harp_run_greeter(&fb, backbuf, bgbuf, lock);
    if (!uid || zen_harp_session(HS_ACTIVATE, uid, 0, 0))
        return 0;
    desktop_uid = uid;
    cookie_locale_set(cookie_locale_for_account(harp_session_name()));
    input_reset_layout();
    snprintf(pins_path, sizeof(pins_path), "/home/%s/.dock-pins", harp_session_name());
    load_launcher_cfg();
    menu_reload_apps();
    harp_session_request(GREETER_START_DESKTOP, NULL, NULL);
    damage_all();
    return 1;
}

int main(int argc, char *argv[])
{
    session_mode = argc >= 2 && !strcmp(argv[1], "--local-login");
    if (argc > 2) {
        printf("Invalid Harp arguments.\n");
        return 1;
    }
    if (session_mode && (socket_exists(WM_SOCK) || zen_greeter_claim() != 0 ||
                         zen_harp_session(HS_BIND, 0, 0, 0) != 0))
        return 1;
    get_drive_root_from_cwd();
    if (zen_fbinfo(&fb) != 0 || fb.width == 0 || fb.height == 0 ||
        fb.width > 16384 || fb.height > 16384)
        return 1;
    SCR_W = (uint32_t)fb.width;
    SCR_H = (uint32_t)fb.height;
    frame_bytes = (size_t)SCR_W * SCR_H * sizeof(*backbuf);
    if (!memory_available(frame_bytes * 2 + 24 * 1024 * 1024))
    {
        zen_log("harp: insufficient free memory for the desktop", 2, 0);
        fputs("Harp: insufficient free memory for the desktop.\n", stderr);
        return ENOMEM;
    }

    snprintf(sfx_path, sizeof(sfx_path), "%s/bin/sfx", drive_root);
    if (!session_mode) {
        pthread_t launch_thread;
        if (pthread_create(&launch_thread, NULL, launch_worker, NULL) != 0) {
            fputs("harp: could not start the application launcher\n", stderr);
            return 1;
        }
        pthread_detach(launch_thread);
    }
    menu_set_session_mode(session_mode);
    build_font_path();
    build_screenshot_dir();
    build_bg_cfg_path();
    ensure_launcher_cfg();
    load_launcher_cfg();
    if (argc == 2 && !session_mode)
    {
        strncpy(bg_path, argv[1], sizeof(bg_path) - 1);
        bg_path[sizeof(bg_path) - 1] = '\0';
        save_bg_path(bg_path);
    }
    else
    {
        load_bg_path();
    }
    backbuf = mmap(NULL, frame_bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (backbuf == MAP_FAILED)
        return errno == ENOMEM ? ENOMEM : 1;

    wm_init();

    if (!session_mode && socket_create(WM_SOCK) < 0)
    {
        munmap(backbuf, frame_bytes);
        write(STDERR_FILENO, "Harp is already running.\nMultiple instances cannot be run.", 58);
        return 1;
    }
    if (!session_mode && (socket_open(WM_SOCK, &ev_sock) < 0 || !ev_sock))
    {
        socket_delete(WM_SOCK);
        munmap(backbuf, frame_bytes);
        return 1;
    }

    bake_bgbuf();

    s_font = font_load(font_path);
    if (!s_font && strcmp(font_path, "/lib/fonts/default.ttf") != 0)
        s_font = font_load("/lib/fonts/default.ttf");
    if (!s_font)
    {
        fprintf(stderr, "harp: failed to load font: %s\n", font_path);
        socket_close(ev_sock);
        socket_delete(WM_SOCK);
        munmap(backbuf, frame_bytes);
        return 1;
    }
    font_prime_ascii(s_font, 11);
    font_prime_ascii(s_font, 16);

    draw_init(backbuf, bgbuf, s_font);
    load_system_icons();

    int kbd_fd = open("/dev/input/event0", O_RDONLY);
    int mouse_fd = open("/dev/input/event1", O_RDONLY);
    if (kbd_fd < 0 || mouse_fd < 0)
    {
        socket_close(ev_sock);
        socket_delete(WM_SOCK);
        munmap(backbuf, frame_bytes);
        return 1;
    }
    input_init(kbd_fd, mouse_fd, SCR_W / 2, SCR_H / 2);
    zen_fbclaim();
    if (session_mode) {
        if (!enter_session(0, 0))
            return 1;
    } else {
        load_sound_cfg();
        play_sfx("boot");
    }

    damage_all();
    compose_pending();
    dirty_all();
    push_to_fb((uint32_t *)(uintptr_t)fb.addr, input_ptr_x(), input_ptr_y(), fb.pitch);
    zen_log("harp: desktop ready", 4, 0);
    uint32_t prev_btn = 0;
    int prev_mx = -1, prev_my = -1;
    int hover_task = -1, hover_capture = -1;
    time_t clock_sec = 0;
    int reap_tick = 0;
    int hover_slot = -1;
    int sizing = 0, size_start_w = 0, size_start_h = 0;
    int desktop_hidden = 0;
    uint32_t title_click_tick = 0, title_click_pid = 0;
    while (1)
    {
        reap_spawned_children();
        poll_ipc();
        if (session_modal_closed) {
            session_modal_closed = 0;
            prev_btn = input_ptr_btn();
            prev_mx = prev_my = -1;
        }
        input_pump_keyboard();
        input_pump_mouse();
        uint32_t mx = input_ptr_x();
        uint32_t my = input_ptr_y();
        uint8_t btn = input_ptr_btn();
        uint32_t mods = input_modifiers();
        int moved = ((int)mx != prev_mx || (int)my != prev_my);
        if (input_consume_super())
            menu_toggle();
        int window_action = input_take_window_action();
        int target = focused_win;
        if (window_action == INPUT_WINDOW_DESKTOP) {
            if (desktop_hidden) {
                for (int i = 0; i < MAX_WINDOWS; ++i)
                    if (desktop_hidden & (1 << i))
                        if (windows[i].active && !windows[i].desktop && windows[i].minimized)
                            restore_window(i);
                desktop_hidden = 0;
            } else {
                for (int i = 0; i < MAX_WINDOWS; ++i) {
                    if (windows[i].active && !windows[i].desktop && !windows[i].minimized) {
                        desktop_hidden |= 1 << i;
                        minimize_window(i);
                    }
                }
                if (desktop_index >= 0)
                    set_focused_window(desktop_index);
            }
        } else if (target >= 0 && !windows[target].desktop) {
            if (window_action == INPUT_WINDOW_CLOSE) send_close_req(target);
            else if (window_action == INPUT_WINDOW_MAXIMIZE) place_window(target, WINDOW_MAXIMIZED);
            else if (window_action == INPUT_WINDOW_LEFT) place_window(target, WINDOW_LEFT);
            else if (window_action == INPUT_WINDOW_RIGHT) place_window(target, WINDOW_RIGHT);
            else if (window_action == INPUT_WINDOW_RESTORE) {
                if (windows[target].placement)
                    place_window(target, WINDOW_FLOATING);
                else
                    minimize_window(target);
            }
        }
        input_set_kbd_grab(menu_is_visible());
        if (input_consume_esc() && menu_is_open())
            menu_close();
        if (menu_is_open()) {
            int app = menu_take_launch();
            if (app >= 0) {
                launch_launcher_app(app);
                menu_close();
                input_set_kbd_grab(0);
            }
        }
        int wheel = input_consume_wheel();
        if (wheel && menu_is_open())
            menu_scroll_by(wheel);
        if (input_consume_tab())
        {
            int start = -1;
            for (int i = 0; i < zcount; i++)
                if (zstack[i] == focused_win)
                {
                    start = i;
                    break;
                }
            for (int n = 1; n < zcount; n++)
            {
                int i = (start + n) % zcount;
                int idx = zstack[i];
                if (windows[idx].active && !windows[idx].minimized)
                {
                    z_raise(idx);
                    set_focused_window(idx);
                    damage_all();
                    break;
                }
            }
        }
        if (moved)
        {
            if (tray_item_at((int)mx, (int)my) != tray_item_at(prev_mx, prev_my))
                damage_dash_row();
            int task = dash_btn_at((int)mx, (int)my);
            int capture = screenshot_btn_at((int)mx, (int)my);
            if (task != hover_task || capture != hover_capture) {
                hover_task = task;
                hover_capture = capture;
                damage_dash_row();
            }
            draw_chrome_hover((int)mx, (int)my);
            int hs = -1;
            int lb = launcher_btn_at((int)mx, (int)my);
            if (lb >= 0)
            {
                for (int k = 0; k < dock_count; k++)
                    if (dock_idx[k] == lb)
                        hs = k;
            }
            else if (start_btn_at((int)mx, (int)my) >= 0)
                hs = MAX_LAUNCH_APPS;
            if (hs != hover_slot)
            {
                if (hover_slot >= 0)
                    anim_hover_target(hover_slot, 0);
                if (hs >= 0)
                    anim_hover_target(hs, 1);
                hover_slot = hs;
            }
            if (menu_is_open())
                menu_hover((int)mx, (int)my);
        }
        if ((btn & 1) && !(prev_btn & 1))
        {
            drag_win = -1;
            sizing = 0;
            int consumed = 0;
            if (pin_menu_app >= 0) {
                if ((int)mx >= pin_menu_x && (int)mx < pin_menu_x + PIN_MENU_W &&
                    (int)my >= pin_menu_y && (int)my < pin_menu_y + PIN_MENU_H) {
                    launcher_app_t *app = &launcher_apps[pin_menu_app];
                    app->dock = !app->dock;
                    if (!save_pins())
                        app->dock = !app->dock;
                    rebuild_pins();
                }
                pin_menu_app = -1;
                damage_all();
                consumed = 1;
            }
            if (!consumed && menu_is_visible())
            {
                int app_idx = -1;
                int res = menu_click((int)mx, (int)my, &app_idx);
                if (res == MENU_LAUNCH)
                {
                    launch_launcher_app(app_idx);
                    menu_close();
                    consumed = 1;
                }
                else if (res == MENU_SETTINGS || res == MENU_ABOUT)
                {
                    char path[128];
                    snprintf(path, sizeof(path), "%s/bin/settings", drive_root);
                    enqueue_launch(path, res == MENU_ABOUT ? "--about" : "", sfx_enabled);
                    menu_close();
                    consumed = 1;
                }
                else if (res == MENU_SHUTDOWN)
                {
                    fade_out_and_power(0);
                    consumed = 1;
                }
                else if (res == MENU_RESTART)
                {
                    fade_out_and_power(1);
                    consumed = 1;
                }
                else if (session_mode && (res == MENU_LOCK || res == MENU_SWITCH_USER || res == MENU_SIGN_OUT))
                {
                    unsigned op = res == MENU_SIGN_OUT ? GREETER_SIGN_OUT : GREETER_PAUSE_SESSION;
                    uint32_t lock = res == MENU_LOCK ? desktop_uid : 0;
                    if (!enter_session(op, lock))
                        return 1;
                    prev_btn = input_ptr_btn();
                    prev_mx = -1;
                    prev_my = -1;
                    hover_task = hover_capture = hover_slot = -1;
                    desktop_hidden = 0;
                    title_click_tick = title_click_pid = 0;
                    continue;
                }
                else if (res == MENU_INSIDE)
                {
                    consumed = 1;
                }
                else if (res == MENU_OUTSIDE)
                {
                    menu_close();
                    if (start_btn_at((int)mx, (int)my) >= 0)
                        consumed = 1;
                }
                else
                {
                    consumed = 1;
                }
            }
            if (!consumed)
            {
                int clicked = win_at((int)mx, (int)my);
                int sb = screenshot_btn_at((int)mx, (int)my);
                int pb = start_btn_at((int)mx, (int)my);
                int lb = launcher_btn_at((int)mx, (int)my);
                int db = dash_btn_at((int)mx, (int)my);
                int tray = tray_item_at((int)mx, (int)my);
                if (tray == 0)
                    enqueue_launch("/bin/settings", "--network", 0);
                else if (tray == 1)
                    enqueue_launch("/bin/settings", "--sound", 0);
                else if (tray == 2)
                    enqueue_launch("/bin/notification_center", "", 0);
                else if (sb >= 0)
                {
                    save_screenshot();
                }
                else if (pb >= 0)
                {
                    menu_toggle();
                }
                else if (lb >= 0)
                {
                    launch_launcher_app(lb);
                }
                else if (db >= 0)
                {
                    if (windows[db].minimized)
                        restore_window(db);
                    else if (db == focused_win)
                        minimize_window(db);
                    else
                    {
                        z_raise(db);
                        set_focused_window(db);
                        damage_all();
                    }
                }
                else if (clicked >= 0)
                {
                    int already = (clicked == focused_win);
                    int on_top = (z_top() == clicked);
                    if (!on_top || !already)
                    {
                        z_raise(clicked);
                        set_focused_window(clicked);
                        damage_all();
                    }
                    if (close_btn_at(clicked, (int)mx, (int)my) && already)
                    {
                        send_close_req(clicked);
                    }
                    else if (min_btn_at(clicked, (int)mx, (int)my) && already)
                    {
                        minimize_window(clicked);
                    }
                    else if (max_btn_at(clicked, (int)mx, (int)my))
                    {
                        place_window(clicked, windows[clicked].placement ? WINDOW_FLOATING : WINDOW_MAXIMIZED);
                    }
                    else if (resize_corner_at(clicked, (int)mx, (int)my))
                    {
                        drag_win = clicked;
                        sizing = 1;
                        size_start_w = windows[clicked].w;
                        size_start_h = windows[clicked].h;
                        drag_start_x = (int)mx;
                        drag_start_y = (int)my;
                    }
                    else if (titlebar_at(clicked, (int)mx, (int)my))
                    {
                        uint32_t now = anim_now();
                        if (title_click_pid == windows[clicked].pid && now - title_click_tick < 350) {
                            place_window(clicked, windows[clicked].placement ? WINDOW_FLOATING : WINDOW_MAXIMIZED);
                            title_click_pid = 0;
                        } else {
                            title_click_pid = windows[clicked].pid;
                            title_click_tick = now;
                            drag_win = clicked;
                        }
                        drag_start_x = (int)mx;
                        drag_start_y = (int)my;
                        drag_base_x = windows[clicked].x;
                        drag_base_y = windows[clicked].y;
                    }
                }
                else if (desktop_index >= 0 && (int)my < dash_area_top())
                {
                    set_focused_window(desktop_index);
                    damage_all();
                }
            }
        }
        if (desktop_uid && (btn & 4) && !(prev_btn & 4)) {
            if (menu_is_visible()) {
                pin_menu_app = menu_app_at((int)mx, (int)my);
            } else {
                pin_menu_app = launcher_btn_at((int)mx, (int)my);
                int running = dash_btn_at((int)mx, (int)my);
                if (pin_menu_app < 0 && running >= 0)
                    pin_menu_app = app_for_title(windows[running].title);
                if (pin_menu_app < 0 && desktop_index >= 0 &&
                    client_window_at((int)mx, (int)my) == desktop_index)
                    set_focused_window(desktop_index);
            }
            if (pin_menu_app >= 0) {
                pin_menu_x = (int)mx + PIN_MENU_W <= (int)SCR_W ? (int)mx : (int)SCR_W - PIN_MENU_W;
                pin_menu_y = (int)my - PIN_MENU_H - 4;
                if (pin_menu_y < 0)
                    pin_menu_y = 0;
                damage_all();
            }
        }
        if ((btn & 1) && drag_win >= 0 && moved && sizing)
        {
            window_t *w = &windows[drag_win];
            int width = size_start_w + (int)mx - drag_start_x;
            int height = size_start_h + (int)my - drag_start_y;
            damage_window_idx(drag_win);
            w->w = width < 144 ? 144 : width > (int)SCR_W ? (int)SCR_W : width;
            int limit = dash_area_top() - TITLEBAR_H;
            w->h = height < 100 ? 100 : height > limit ? limit : height;
            fit_window(w);
            damage_window_idx(drag_win);
            dragging = 1;
        }
        else if ((btn & 1) && drag_win >= 0 && moved)
        {
            if (windows[drag_win].placement) {
                place_window(drag_win, WINDOW_FLOATING);
                drag_base_x = (int)mx - windows[drag_win].w / 2;
                drag_base_y = (int)my - TITLEBAR_H / 2;
                drag_start_x = (int)mx;
                drag_start_y = (int)my;
            }
            int limit_y = dash_area_top() - TITLEBAR_H;
            int nx = drag_base_x + ((int)mx - drag_start_x);
            int ny = drag_base_y + ((int)my - drag_start_y);
            if (ny < 0)
                ny = 0;
            if (ny > limit_y)
                ny = limit_y;
            damage_window_idx(drag_win);
            windows[drag_win].x = nx;
            windows[drag_win].y = ny;
            damage_window_idx(drag_win);
            dragging = 1;
        }
        if (!(btn & 1) && (prev_btn & 1))
        {
            if (drag_win >= 0)
            {
                damage_window_idx(drag_win);
                if (dragging && !sizing && my <= 12)
                    place_window(drag_win, WINDOW_MAXIMIZED);
                else if (dragging && !sizing && mx <= 12)
                    place_window(drag_win, WINDOW_LEFT);
                else if (dragging && !sizing && mx + 12 >= SCR_W)
                    place_window(drag_win, WINDOW_RIGHT);
                else
                    clamp_window(&windows[drag_win]);
                damage_window_idx(drag_win);
            }
            drag_win = -1;
            dragging = 0;
            sizing = 0;
        }
        for (int i = 0; i < MAX_WINDOWS; ++i) {
            window_t *window = &windows[i];
            if (!window->active || !window->responsive ||
                (window->w == window->announced_w && window->h == window->announced_h))
                continue;
            harp_event_t event = {.type = HARP_EVENT_RESIZE, .w = window->w, .h = window->h};
            if (send_window_event(window, &event) == 0) {
                window->announced_w = window->w;
                window->announced_h = window->h;
            }
        }
        int ui_block = menu_is_visible() || pin_menu_app >= 0 || sizing;
        int cw = ui_block ? -1
                          : ((captured_win >= 0 && windows[captured_win].active && !windows[captured_win].minimized)
                                 ? captured_win
                                 : client_window_at((int)mx, (int)my));
        if (captured_win >= 0 && cw == captured_win)
        {
            if (!dragging && moved)
            {
                int32_t dx = (int32_t)mx - prev_mx;
                int32_t dy = (int32_t)my - prev_my;
                send_mouse_raw_event(cw, dx, dy, mods);
            }
            if (!dragging)
            {
                uint8_t changed = btn ^ prev_btn;
                if (changed & 1)
                    send_mouse_event(cw, HARP_EVENT_MOUSE_BUTTON, BTN_LEFT, (btn & 1) ? 1 : 0, (int)mx, (int)my, mods);
                if (changed & 2)
                    send_mouse_event(cw, HARP_EVENT_MOUSE_BUTTON, BTN_MIDDLE, (btn & 2) ? 1 : 0, (int)mx, (int)my, mods);
                if (changed & 4)
                    send_mouse_event(cw, HARP_EVENT_MOUSE_BUTTON, BTN_RIGHT, (btn & 4) ? 1 : 0, (int)mx, (int)my, mods);
            }
        }
        else
        {
            if (!dragging && moved && cw >= 0)
                send_mouse_event(cw, HARP_EVENT_MOUSE_MOVE, 0, 0, (int)mx, (int)my, mods);
            if (!dragging && cw >= 0)
            {
                uint8_t changed = btn ^ prev_btn;
                if (changed & 1)
                    send_mouse_event(cw, HARP_EVENT_MOUSE_BUTTON, BTN_LEFT, (btn & 1) ? 1 : 0, (int)mx, (int)my, mods);
                if (changed & 2)
                    send_mouse_event(cw, HARP_EVENT_MOUSE_BUTTON, BTN_MIDDLE, (btn & 2) ? 1 : 0, (int)mx, (int)my, mods);
                if (changed & 4)
                    send_mouse_event(cw, HARP_EVENT_MOUSE_BUTTON, BTN_RIGHT, (btn & 4) ? 1 : 0, (int)mx, (int)my, mods);
            }
        }
        if (wheel && !ui_block && cw >= 0)
            send_mouse_event(cw, HARP_EVENT_MOUSE_WHEEL, 0, wheel, (int)mx, (int)my, mods);
        if (captured_win >= 0 && moved)
        {
            window_t *cwin = &windows[captured_win];
            uint32_t center_x = (uint32_t)(cwin->x + cwin->w / 2);
            uint32_t center_y = (uint32_t)(cwin->y + TITLEBAR_H + cwin->h / 2);
            input_set_ptr_pos(center_x, center_y);
            mx = center_x;
            my = center_y;
        }
        uint32_t now_ms = anim_now();
        struct timeval now;
        gettimeofday(&now, NULL);
        if (now.tv_sec != clock_sec)
        {
            clock_sec = now.tv_sec;
            if (desktop_uid) {
                int language = cookie_locale_for_account(harp_session_name());
                if (language != cookie_locale_get()) {
                    cookie_locale_set(language);
                    menu_reload_apps();
                    damage_all();
                }
            }
            int cx = 0, cy = 0, cwd = 0;
            clock_dash_layout(&cx, &cy, &cwd);
            damage_rect(cx, cy, cwd, DASH_H);
            menu_tick_second();
            char home[64];
            const char *profile = getenv("HOME");
            if (session_mode && desktop_uid)
            {
                snprintf(home, sizeof(home), "/home/%s", harp_session_name());
                profile = home;
            }
            unsigned output = cookie_audio_preferred_output(profile);
            uint32_t mute, volume;
            int available = cookie_audio_ioctl(output, COOKIE_SOUND_MUTE, &mute) == 0 &&
                            cookie_audio_ioctl(output, COOKIE_SOUND_VOLUME, &volume) == 0;
            draw_set_audio_status(available ? !mute && volume > 0 : -1);
            if (packages_changed()) {
                load_launcher_cfg();
                menu_reload_apps();
                damage_all();
            }
        }
        input_set_kbd_grab(menu_is_open());
        anim_step(now_ms);
        if (damage_pending())
        {
            compose_pending();
            push_to_fb((uint32_t *)(uintptr_t)fb.addr, mx, my, fb.pitch);
        }
        else if (moved)
        {
            push_to_fb((uint32_t *)(uintptr_t)fb.addr, mx, my, fb.pitch);
        }
        int idle = !moved && btn == prev_btn;
        prev_btn = btn;
        prev_mx = (int)mx;
        prev_my = (int)my;
        if (++reap_tick >= 64)
        {
            reap_tick = 0;
            reap_dead_windows();
        }
        if (anim_active())
            input_wait(1);
        else if (idle)
            input_wait(4);
    }
    return 0;
}
