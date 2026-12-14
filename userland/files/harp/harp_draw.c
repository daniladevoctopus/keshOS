/**
 * 
 * @file : harp_draw.c
 * @brief : Harp renderer - anti-aliased primitives, shadows, icons, windows, dock and compositor.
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
#include "harp_input.h"
#include "../../include/cookie_locale.h"
#include "../../include/kesh_utf8.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <math.h>
#include <sys/time.h>
#include <time.h>
#include "../../include/cookie_theme.h"

#include "harp_draw.h"
#include "harp_wm.h"
#include "harp_anim.h"
#include "harp_menu.h"
#include "stb_image.h"

#define TITLE_FONT   14
#define MAX_DMG 8

static int hover_win = -1, hover_control;
static int pointer_x = -1, pointer_y = -1;

static uint32_t    *s_backbuf;
static uint32_t    *s_bgbuf;
static font_face_t *s_font;
static int          cx0, cy0, cx1, cy1;
static uint32_t     s_galpha = 255;
static img_t       *s_ic_power, *s_ic_restart, *s_ic_network, *s_ic_start, *s_ic_idle;

uint8_t dirty[MAX_DTY][MAX_DTX];
int     dtx_count, dty_count;
int     dirty_full = 1;

typedef struct { int x, y, w, h; } rect_t;
static rect_t dmg[MAX_DMG];
static int    dmg_n = 0;

void dirty_mark(int x, int y, int w, int h)
{
    if (dirty_full || w <= 0 || h <= 0) return;
    int tx0 = x / DTILE; if (tx0 < 0) tx0 = 0;
    int ty0 = y / DTILE; if (ty0 < 0) ty0 = 0;
    int tx1 = (x + w - 1) / DTILE; if (tx1 >= dtx_count) tx1 = dtx_count - 1;
    int ty1 = (y + h - 1) / DTILE; if (ty1 >= dty_count) ty1 = dty_count - 1;
    for (int ty = ty0; ty <= ty1; ty++)
        for (int tx = tx0; tx <= tx1; tx++)
            dirty[ty][tx] = 1;
}

void dirty_all(void) { dirty_full = 1; }

void draw_init(uint32_t *backbuf, uint32_t *bgbuf, font_face_t *font)
{
    s_backbuf = backbuf;
    s_bgbuf   = bgbuf;
    s_font    = font;
    dtx_count = ((int)SCR_W + DTILE - 1) / DTILE;
    if (dtx_count > MAX_DTX) dtx_count = MAX_DTX;
    dty_count = ((int)SCR_H + DTILE - 1) / DTILE;
    if (dty_count > MAX_DTY) dty_count = MAX_DTY;
    draw_reset_clip();
}

void draw_set_other_icons(img_t *power, img_t *restart, img_t *network, img_t *start, img_t *idle)
{
    s_ic_power = power; s_ic_restart = restart; s_ic_network = network; s_ic_start = start; s_ic_idle = idle;
}
img_t *draw_icon_power(void)   { return s_ic_power; }
img_t *draw_icon_restart(void) { return s_ic_restart; }

void draw_reset_clip(void) { cx0 = 0; cy0 = 0; cx1 = (int)SCR_W; cy1 = (int)SCR_H; }

void draw_set_clip(int x, int y, int w, int h)
{
    cx0 = x < 0 ? 0 : x;
    cy0 = y < 0 ? 0 : y;
    cx1 = x + w > (int)SCR_W ? (int)SCR_W : x + w;
    cy1 = y + h > (int)SCR_H ? (int)SCR_H : y + h;
    if (cx1 < cx0) cx1 = cx0;
    if (cy1 < cy0) cy1 = cy0;
}

void draw_push_clip(int x, int y, int w, int h, int save[4])
{
    save[0] = cx0; save[1] = cy0; save[2] = cx1; save[3] = cy1;
    int nx0 = x > cx0 ? x : cx0;
    int ny0 = y > cy0 ? y : cy0;
    int nx1 = x + w < cx1 ? x + w : cx1;
    int ny1 = y + h < cy1 ? y + h : cy1;
    if (nx1 < nx0) nx1 = nx0;
    if (ny1 < ny0) ny1 = ny0;
    cx0 = nx0; cy0 = ny0; cx1 = nx1; cy1 = ny1;
}

void draw_pop_clip(const int save[4]) { cx0 = save[0]; cy0 = save[1]; cx1 = save[2]; cy1 = save[3]; }

int clip_hit(int x, int y, int w, int h)
{
    return x < cx1 && x + w > cx0 && y < cy1 && y + h > cy0;
}

void draw_set_alpha(uint32_t a) { s_galpha = a > 255 ? 255 : a; }
uint32_t draw_get_alpha(void)   { return s_galpha; }

static inline uint32_t blend_rgb(uint32_t dst, uint32_t rgb, uint32_t a)
{
    if (a == 0) return dst;
    if (a >= 255) return 0xFF000000u | (rgb & 0xFFFFFFu);
    uint32_t ia = 255 - a;
    uint32_t rb = ((dst & 0x00FF00FFu) * ia + (rgb & 0x00FF00FFu) * a + 0x00800080u);
    uint32_t g  = ((dst & 0x0000FF00u) * ia + (rgb & 0x0000FF00u) * a + 0x00008000u);
    rb = ((rb + ((rb >> 8) & 0x00FF00FFu)) >> 8) & 0x00FF00FFu;
    g  = ((g  + ((g  >> 8) & 0x0000FF00u)) >> 8) & 0x0000FF00u;
    return 0xFF000000u | rb | g;
}

static inline uint32_t eff_alpha(uint32_t a)
{
    if (s_galpha >= 255) return a;
    return (a * s_galpha + 127) / 255;
}

static inline void put_a(int x, int y, uint32_t rgb, uint32_t a)
{
    if (x < cx0 || x >= cx1 || y < cy0 || y >= cy1) return;
    uint32_t *p = &s_backbuf[y * SCR_W + x];
    *p = blend_rgb(*p, rgb, a);
}

static uint8_t *cov_tab[48];

static const uint8_t *cov_for(int r)
{
    if (r < 1) r = 1;
    if (r > 47) r = 47;
    if (cov_tab[r]) return cov_tab[r];
    uint8_t *t = (uint8_t *)malloc((size_t)r * r);
    if (!t) return NULL;
    for (int j = 0; j < r; j++) {
        for (int i = 0; i < r; i++) {
            float dx = (float)r - (float)i - 0.5f;
            float dy = (float)r - (float)j - 0.5f;
            float d = sqrtf(dx * dx + dy * dy);
            float c = (float)r - d + 0.5f;
            if (c < 0.0f) c = 0.0f;
            if (c > 1.0f) c = 1.0f;
            t[j * r + i] = (uint8_t)(c * 255.0f + 0.5f);
        }
    }
    cov_tab[r] = t;
    return t;
}

void bb_rect_a(int x, int y, int w, int h, uint32_t argb)
{
    uint32_t a = eff_alpha(argb >> 24);
    uint32_t rgb = argb & 0xFFFFFFu;
    int x0 = x < cx0 ? cx0 : x;
    int y0 = y < cy0 ? cy0 : y;
    int x1 = x + w > cx1 ? cx1 : x + w;
    int y1 = y + h > cy1 ? cy1 : y + h;
    if (x0 >= x1 || y0 >= y1 || a == 0) return;
    for (int row = y0; row < y1; row++) {
        uint32_t *d = s_backbuf + row * SCR_W;
        if (a >= 255) { for (int i = x0; i < x1; i++) d[i] = 0xFF000000u | rgb; }
        else          { for (int i = x0; i < x1; i++) d[i] = blend_rgb(d[i], rgb, a); }
    }
}

typedef int (*src_fn)(int px, int py, uint32_t *out);

static void rrect_core(int x, int y, int w, int h, int r, uint32_t rgb, uint32_t a8,
                       round_corners_t corners)
{
    if (w <= 0 || h <= 0) return;
    if (!clip_hit(x, y, w, h)) return;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    if (corners == ROUND_NONE) r = 0;
    const uint8_t *lut = r > 0 ? cov_for(r) : NULL;
    if (r > 0 && !lut) r = 0;
    int y0 = y < cy0 ? cy0 : y;
    int y1 = y + h > cy1 ? cy1 : y + h;
    int x0 = x < cx0 ? cx0 : x;
    int x1 = x + w > cx1 ? cx1 : x + w;
    for (int py = y0; py < y1; py++) {
        int ry = py - y;
        int band = 0, j = 0;
        if (r > 0 && ry < r) { band = 1; j = ry; }
        else if (r > 0 && ry >= h - r) { band = 2; j = h - 1 - ry; }
        int tl = (band == 1 && (corners & 0x01)), tr = (band == 1 && (corners & 0x02));
        int bl = (band == 2 && (corners & 0x04)), br = (band == 2 && (corners & 0x08));
        int left_round = tl || bl, right_round = tr || br;
        uint32_t *d = s_backbuf + py * SCR_W;
        for (int px = x0; px < x1; px++) {
            int rx = px - x;
            uint32_t c = 255;
            if (left_round && rx < r) c = lut[j * r + rx];
            else if (right_round && rx >= w - r) c = lut[j * r + (w - 1 - rx)];
            if (c == 0) continue;
            uint32_t a = a8 == 255 ? c : (a8 * c + 127) / 255;
            a = eff_alpha(a);
            if (a == 0) continue;
            d[px] = blend_rgb(d[px], rgb, a);
        }
    }
}

void bb_rrect_a(int x, int y, int w, int h, int r, uint32_t argb, round_corners_t corners)
{
    rrect_core(x, y, w, h, r, argb & 0xFFFFFFu, argb >> 24, corners);
}

void bb_rrect_ring(int x, int y, int w, int h, int r, uint32_t argb)
{
    if (w < 4 || h < 4) return;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    uint32_t a8 = argb >> 24;
    uint32_t rgb = argb & 0xFFFFFFu;
    const uint8_t *outer = cov_for(r < 1 ? 1 : r);
    const uint8_t *inner = r > 1 ? cov_for(r - 1) : NULL;
    if (!outer) return;
    if (!clip_hit(x, y, w, h)) return;
    int y0 = y < cy0 ? cy0 : y;
    int y1 = y + h > cy1 ? cy1 : y + h;
    int x0 = x < cx0 ? cx0 : x;
    int x1 = x + w > cx1 ? cx1 : x + w;
    for (int py = y0; py < y1; py++) {
        int ry = py - y;
        int band = 0, j = 0;
        if (ry < r) { band = 1; j = ry; }
        else if (ry >= h - r) { band = 2; j = h - 1 - ry; }
        for (int px = x0; px < x1; px++) {
            int rx = px - x;
            int cxn = rx < r ? rx : (rx >= w - r ? w - 1 - rx : -1);
            uint32_t co = 255, ci = 0;
            if (band && cxn >= 0) {
                co = outer[j * r + cxn];
                if (inner && j >= 1 && cxn >= 1) ci = inner[(j - 1) * (r - 1) + (cxn - 1)];
                else if (!inner) ci = 0;
            } else {
                int edge = (ry == 0 || ry == h - 1 || rx == 0 || rx == w - 1);
                ci = edge ? 0 : 255;
            }
            if (band && cxn >= 0 && !inner) {
                int edge = (ry == 0 || ry == h - 1 || rx == 0 || rx == w - 1);
                ci = edge ? 0 : 255;
            }
            if (co <= ci) continue;
            uint32_t a = ((co - ci) * a8 + 127) / 255;
            a = eff_alpha(a);
            if (a) put_a(px, py, rgb, a);
        }
    }
}

static float smooth01(float s)
{
    if (s < 0.0f) s = 0.0f;
    if (s > 1.0f) s = 1.0f;
    return s * s * (3.0f - 2.0f * s);
}

#define SH_MAXDIM 2400
static uint16_t sh_px[SH_MAXDIM];
static uint16_t sh_py[SH_MAXDIM];

void bb_shadow(int x, int y, int w, int h, int r, int blur, int dy, uint32_t alpha)
{
    if (w <= 0 || h <= 0 || blur < 1 || alpha == 0) return;
    int ox = x - blur, oy = y - blur + dy;
    int ow = w + blur * 2, oh = h + blur * 2;
    if (ow > SH_MAXDIM || oh > SH_MAXDIM) return;
    if (!clip_hit(ox, oy, ow, oh)) return;
    float inv = 1.0f / (2.0f * (float)blur);
    for (int i = 0; i < ow; i++) {
        float t = (float)(ox + i - x);
        float a = smooth01((t + (float)blur) * inv) - smooth01((t - (float)w + (float)blur) * inv);
        if (a < 0.0f) a = 0.0f;
        sh_px[i] = (uint16_t)(a * 256.0f);
    }
    for (int j = 0; j < oh; j++) {
        float t = (float)(oy + j - (y + dy));
        float a = smooth01((t + (float)blur) * inv) - smooth01((t - (float)h + (float)blur) * inv);
        if (a < 0.0f) a = 0.0f;
        sh_py[j] = (uint16_t)(a * 256.0f);
    }
    int y0 = oy < cy0 ? cy0 : oy;
    int y1 = oy + oh > cy1 ? cy1 : oy + oh;
    int x0 = ox < cx0 ? cx0 : ox;
    int x1 = ox + ow > cx1 ? cx1 : ox + ow;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    for (int py = y0; py < y1; py++) {
        uint32_t vy = sh_py[py - oy];
        if (!vy) continue;
        int in_y = py - y;
        int skip_a = x, skip_b = x + w;
        if (in_y < 0 || in_y >= h) { skip_a = skip_b = 0; }
        else if (in_y < r || in_y >= h - r) { skip_a = x + r; skip_b = x + w - r; }
        uint32_t *d = s_backbuf + py * SCR_W;
        for (int px = x0; px < x1; px++) {
            if (px >= skip_a && px < skip_b) { px = skip_b - 1; continue; }
            uint32_t vx = sh_px[px - ox];
            if (!vx) continue;
            uint32_t a = (alpha * ((vx * vy) >> 8)) >> 8;
            a = eff_alpha(a);
            if (a) d[px] = blend_rgb(d[px], 0x000000u, a);
        }
    }
}

void bb_circle_a(float cx, float cy, float rad, uint32_t argb)
{
    uint32_t a8 = argb >> 24, rgb = argb & 0xFFFFFFu;
    int bx0 = (int)floorf(cx - rad - 1), bx1 = (int)ceilf(cx + rad + 1);
    int by0 = (int)floorf(cy - rad - 1), by1 = (int)ceilf(cy + rad + 1);
    for (int py = by0; py <= by1; py++) {
        if (py < cy0 || py >= cy1) continue;
        for (int px = bx0; px <= bx1; px++) {
            if (px < cx0 || px >= cx1) continue;
            float dx = (float)px + 0.5f - cx, dy = (float)py + 0.5f - cy;
            float c = rad - sqrtf(dx * dx + dy * dy) + 0.5f;
            if (c <= 0.0f) continue;
            if (c > 1.0f) c = 1.0f;
            uint32_t a = eff_alpha((uint32_t)(c * (float)a8 + 0.5f));
            if (a) put_a(px, py, rgb, a);
        }
    }
}

void bb_ring_a(float cx, float cy, float rad, float thick, uint32_t argb)
{
    uint32_t a8 = argb >> 24, rgb = argb & 0xFFFFFFu;
    float ro = rad, ri = rad - thick;
    int bx0 = (int)floorf(cx - ro - 1), bx1 = (int)ceilf(cx + ro + 1);
    int by0 = (int)floorf(cy - ro - 1), by1 = (int)ceilf(cy + ro + 1);
    for (int py = by0; py <= by1; py++) {
        if (py < cy0 || py >= cy1) continue;
        for (int px = bx0; px <= bx1; px++) {
            if (px < cx0 || px >= cx1) continue;
            float dx = (float)px + 0.5f - cx, dy = (float)py + 0.5f - cy;
            float d = sqrtf(dx * dx + dy * dy);
            float co = ro - d + 0.5f, ci = d - ri + 0.5f;
            float c = co < ci ? co : ci;
            if (c <= 0.0f) continue;
            if (c > 1.0f) c = 1.0f;
            uint32_t a = eff_alpha((uint32_t)(c * (float)a8 + 0.5f));
            if (a) put_a(px, py, rgb, a);
        }
    }
}

void bb_line_a(float x0, float y0, float x1, float y1, float thick, uint32_t argb)
{
    uint32_t a8 = argb >> 24, rgb = argb & 0xFFFFFFu;
    float hw = thick * 0.5f;
    float minx = x0 < x1 ? x0 : x1, maxx = x0 > x1 ? x0 : x1;
    float miny = y0 < y1 ? y0 : y1, maxy = y0 > y1 ? y0 : y1;
    int bx0 = (int)floorf(minx - hw - 1), bx1 = (int)ceilf(maxx + hw + 1);
    int by0 = (int)floorf(miny - hw - 1), by1 = (int)ceilf(maxy + hw + 1);
    float vx = x1 - x0, vy = y1 - y0;
    float len2 = vx * vx + vy * vy;
    for (int py = by0; py <= by1; py++) {
        if (py < cy0 || py >= cy1) continue;
        for (int px = bx0; px <= bx1; px++) {
            if (px < cx0 || px >= cx1) continue;
            float fx = (float)px + 0.5f - x0, fy = (float)py + 0.5f - y0;
            float t = len2 > 0.0f ? (fx * vx + fy * vy) / len2 : 0.0f;
            if (t < 0.0f) t = 0.0f;
            if (t > 1.0f) t = 1.0f;
            float dx = fx - vx * t, dy = fy - vy * t;
            float c = hw - sqrtf(dx * dx + dy * dy) + 0.5f;
            if (c <= 0.0f) continue;
            if (c > 1.0f) c = 1.0f;
            uint32_t a = eff_alpha((uint32_t)(c * (float)a8 + 0.5f));
            if (a) put_a(px, py, rgb, a);
        }
    }
}

static uint32_t s_txt_tmp[1024 * 64];

static void text_raw(uint32_t *buf, int bw, int bh, int x, int baseline, int size, uint32_t rgb, const char *s)
{
    font_draw(s_font, buf, bw, bh, x, baseline, size, rgb & 0xFFFFFFu, 0, s);
}

int text_w_sz(const char *str, int size)
{
    if (!str || !*str) return 0;
    return font_measure(s_font, size, str);
}

int text_baseline(int box_y, int box_h, int size)
{
    return box_y + (box_h + (size * 7) / 10) / 2;
}

void bb_text_at(int x, int baseline, int size, uint32_t rgb, const char *str)
{
    if (!str || !*str || !s_font) return;
    int tw = font_measure(s_font, size, str);
    int bx = x - 2, by = baseline - size - 2, bw = tw + 6, bh = size + size / 2 + 8;
    if (!clip_hit(bx, by, bw, bh)) return;
    if (s_galpha < 255) {
        int sx = x + tw / 2, sy = baseline - size / 3;
        if (sx >= 0 && sx < (int)SCR_W && sy >= 0 && sy < (int)SCR_H) {
            uint32_t under = s_backbuf[sy * SCR_W + sx];
            rgb = blend_rgb(under, rgb, s_galpha) & 0xFFFFFFu;
        }
    }
    if (bx >= cx0 && by >= cy0 && bx + bw <= cx1 && by + bh <= cy1) {
        text_raw(s_backbuf, (int)SCR_W, (int)SCR_H, x, baseline, size, rgb, str);
        return;
    }
    int tx0 = bx < 0 ? 0 : bx, ty0 = by < 0 ? 0 : by;
    int tx1 = bx + bw > (int)SCR_W ? (int)SCR_W : bx + bw;
    int ty1 = by + bh > (int)SCR_H ? (int)SCR_H : by + bh;
    int tw2 = tx1 - tx0, th2 = ty1 - ty0;
    if (tw2 <= 0 || th2 <= 0) return;
    if (tw2 > 1024 || th2 > 64) return;
    for (int row = 0; row < th2; row++)
        memcpy(s_txt_tmp + row * tw2, s_backbuf + (ty0 + row) * SCR_W + tx0, (size_t)tw2 * 4);
    text_raw(s_txt_tmp, tw2, th2, x - tx0, baseline - ty0, size, rgb, str);
    int ix0 = tx0 > cx0 ? tx0 : cx0, iy0 = ty0 > cy0 ? ty0 : cy0;
    int ix1 = tx1 < cx1 ? tx1 : cx1, iy1 = ty1 < cy1 ? ty1 : cy1;
    for (int py = iy0; py < iy1; py++)
        for (int px = ix0; px < ix1; px++)
            s_backbuf[py * SCR_W + px] = s_txt_tmp[(py - ty0) * tw2 + (px - tx0)];
}

void fit_text(char *dst, size_t dst_sz, const char *src, int max_w, int size)
{
    if (!dst || dst_sz == 0) return;
    if (!src) { dst[0] = 0; return; }
    size_t n = strlen(src);
    if (n >= dst_sz) {
        n = dst_sz - 1;
        while (n && ((unsigned char)src[n] & 0xc0) == 0x80)
            --n;
    }
    memcpy(dst, src, n);
    dst[n] = 0;
    if (text_w_sz(dst, size) <= max_w) return;
    while (dst[0] && text_w_sz(dst, size) + text_w_sz("..", size) > max_w)
        kesh_utf8_backspace(dst);
    n = strlen(dst);
    if (text_w_sz("..", size) > max_w)
        return;
    if (n + 3 < dst_sz) { dst[n] = '.'; dst[n + 1] = '.'; dst[n + 2] = 0; }
}

img_t *img_load_png(const char *path, int tw, int th)
{
    int iw = 0, ih = 0, comp = 0;
    uint8_t *rgba = stbi_load(path, &iw, &ih, &comp, 4);
    if (!rgba || iw <= 0 || ih <= 0) { if (rgba) stbi_image_free(rgba); return NULL; }
    img_t *im = (img_t *)malloc(sizeof(*im));
    uint32_t *px = (uint32_t *)malloc((size_t)tw * th * 4);
    if (!im || !px) { free(im); free(px); stbi_image_free(rgba); return NULL; }
    for (int dy = 0; dy < th; dy++) {
        int sy0 = dy * ih / th, sy1 = (dy + 1) * ih / th;
        if (sy1 <= sy0) sy1 = sy0 + 1;
        for (int dx = 0; dx < tw; dx++) {
            int sx0 = dx * iw / tw, sx1 = (dx + 1) * iw / tw;
            if (sx1 <= sx0) sx1 = sx0 + 1;
            uint32_t ar = 0, ag = 0, ab = 0, aa = 0, cnt = 0;
            for (int sy = sy0; sy < sy1 && sy < ih; sy++) {
                const uint8_t *row = rgba + ((size_t)sy * iw) * 4;
                for (int sx = sx0; sx < sx1 && sx < iw; sx++) {
                    const uint8_t *p = row + sx * 4;
                    uint32_t a = p[3];
                    ar += p[0] * a; ag += p[1] * a; ab += p[2] * a; aa += a; cnt++;
                }
            }
            if (!cnt) cnt = 1;
            uint32_t a = aa / cnt;
            uint32_t r = (ar / cnt) / 255, g = (ag / cnt) / 255, b = (ab / cnt) / 255;
            px[dy * tw + dx] = (a << 24) | (r << 16) | (g << 8) | b;
        }
    }
    stbi_image_free(rgba);
    im->w = tw; im->h = th; im->px = px;
    return im;
}

void img_free(img_t *im)
{
    if (!im) return;
    free(im->px);
    free(im);
}

static inline uint32_t lerp4(uint32_t p00, uint32_t p10, uint32_t p01, uint32_t p11, uint32_t fx, uint32_t fy, int sh)
{
    uint32_t a = ((p00 >> sh) & 0xFF) * (256 - fx) + ((p10 >> sh) & 0xFF) * fx;
    uint32_t b = ((p01 >> sh) & 0xFF) * (256 - fx) + ((p11 >> sh) & 0xFF) * fx;
    return ((a >> 8) * (256 - fy) + (b >> 8) * fy) >> 8;
}

static inline uint32_t img_sample(const img_t *im, int dx, int dy, int size)
{
    if (size == im->w && size == im->h) return im->px[dy * im->w + dx];
    int fxp = ((dx * 2 + 1) * im->w * 128) / size - 128;
    int fyp = ((dy * 2 + 1) * im->h * 128) / size - 128;
    if (fxp < 0) fxp = 0;
    if (fyp < 0) fyp = 0;
    int x0 = fxp >> 8, y0 = fyp >> 8;
    uint32_t fx = (uint32_t)(fxp & 255), fy = (uint32_t)(fyp & 255);
    int x1 = x0 + 1 < im->w ? x0 + 1 : im->w - 1;
    int y1 = y0 + 1 < im->h ? y0 + 1 : im->h - 1;
    if (x0 >= im->w) x0 = im->w - 1;
    if (y0 >= im->h) y0 = im->h - 1;
    uint32_t p00 = im->px[y0 * im->w + x0], p10 = im->px[y0 * im->w + x1];
    uint32_t p01 = im->px[y1 * im->w + x0], p11 = im->px[y1 * im->w + x1];
    return (lerp4(p00, p10, p01, p11, fx, fy, 24) << 24) | (lerp4(p00, p10, p01, p11, fx, fy, 16) << 16) |
           (lerp4(p00, p10, p01, p11, fx, fy, 8) << 8) | lerp4(p00, p10, p01, p11, fx, fy, 0);
}

void img_blit(const img_t *im, int x, int y, int size, uint32_t alpha)
{
    if (!im || size <= 0) return;
    alpha = eff_alpha(alpha);
    if (!clip_hit(x, y, size, size)) return;
    int y0 = y < cy0 ? cy0 : y, y1 = y + size > cy1 ? cy1 : y + size;
    int x0 = x < cx0 ? cx0 : x, x1 = x + size > cx1 ? cx1 : x + size;
    for (int py = y0; py < y1; py++) {
        uint32_t *d = s_backbuf + py * SCR_W;
        for (int px = x0; px < x1; px++) {
            uint32_t s = img_sample(im, px - x, py - y, size);
            uint32_t sa = s >> 24;
            if (!sa) continue;
            if (alpha < 255) {
                uint32_t rb = ((s & 0x00FF00FFu) * alpha + 0x00800080u) >> 8 & 0x00FF00FFu;
                uint32_t g  = ((s & 0x0000FF00u) * alpha + 0x00008000u) >> 8 & 0x0000FF00u;
                sa = (sa * alpha + 127) / 255;
                s = (sa << 24) | rb | g;
            }
            if (sa >= 255) { d[px] = 0xFF000000u | (s & 0xFFFFFFu); continue; }
            uint32_t dst = d[px], ia = 255 - sa;
            uint32_t rb = ((dst & 0x00FF00FFu) * ia + 0x00800080u);
            uint32_t g  = ((dst & 0x0000FF00u) * ia + 0x00008000u);
            rb = ((rb + ((rb >> 8) & 0x00FF00FFu)) >> 8) & 0x00FF00FFu;
            g  = ((g  + ((g  >> 8) & 0x0000FF00u)) >> 8) & 0x0000FF00u;
            uint32_t orb = (rb + (s & 0x00FF00FFu)) & 0x00FF00FFu;
            uint32_t og  = (g  + (s & 0x0000FF00u)) & 0x0000FF00u;
            d[px] = 0xFF000000u | orb | og;
        }
    }
}

void img_blit_mask(const img_t *im, int x, int y, int size, uint32_t rgb, uint32_t alpha)
{
    if (!im || size <= 0) return;
    alpha = eff_alpha(alpha);
    if (!clip_hit(x, y, size, size)) return;
    int y0 = y < cy0 ? cy0 : y, y1 = y + size > cy1 ? cy1 : y + size;
    int x0 = x < cx0 ? cx0 : x, x1 = x + size > cx1 ? cx1 : x + size;
    for (int py = y0; py < y1; py++) {
        uint32_t *d = s_backbuf + py * SCR_W;
        for (int px = x0; px < x1; px++) {
            uint32_t s = img_sample(im, px - x, py - y, size);
            uint32_t a = ((s >> 24) * alpha + 127) / 255;
            if (a) d[px] = blend_rgb(d[px], rgb, a);
        }
    }
}

#define ISH_MAX 128
static uint8_t ish_a[ISH_MAX * ISH_MAX];
static uint8_t ish_b[ISH_MAX * ISH_MAX];

void draw_window_t(const window_t *w, int focused)
{
    int fx = w->x + w->ax, fy = w->y + w->ay;
    int fw = w->w, fh = w->h + TITLEBAR_H;
    if (fw <= 0 || w->h <= 0) return;
    if (!clip_hit(fx - SHADOW_WIN, fy - SHADOW_WIN, fw + SHADOW_WIN * 2, fh + SHADOW_WIN * 2 + 12)) return;
    bb_shadow(fx, fy, fw, fh, WIN_R, SHADOW_WIN, 5, focused ? 110 : 74);
    uint32_t under_l[WIN_R * WIN_R], under_r[WIN_R * WIN_R];
    int by = fy + TITLEBAR_H + w->h - WIN_R;
    for (int j = 0; j < WIN_R; j++)
        for (int i = 0; i < WIN_R; i++) {
            int ly = by + j, lx = fx + i, rx = fx + fw - 1 - i;
            under_l[j * WIN_R + i] = (ly >= 0 && ly < (int)SCR_H && lx >= 0 && lx < (int)SCR_W) ? s_backbuf[ly * SCR_W + lx] : 0;
            under_r[j * WIN_R + i] = (ly >= 0 && ly < (int)SCR_H && rx >= 0 && rx < (int)SCR_W) ? s_backbuf[ly * SCR_W + rx] : 0;
        }
    uint32_t tcol = focused ? COOKIE_SURFACE : COOKIE_BACKGROUND;
    bb_rrect_a(fx, fy, fw, TITLEBAR_H + WIN_R, WIN_R, 0xFF000000u | tcol, ROUND_TOP);
    int client_x, client_y, client_w, client_h;
    window_client_rect(w, &client_x, &client_y, &client_w, &client_h);
    int cy_top = fy + TITLEBAR_H, cy_bot = fy + TITLEBAR_H + w->h;
    int py0 = cy_top < cy0 ? cy0 : cy_top, py1 = cy_bot > cy1 ? cy1 : cy_bot;
    int px0 = fx < cx0 ? cx0 : fx, px1 = fx + fw > cx1 ? cx1 : fx + fw;
    if (px0 < px1 && py0 < py1) {
        if (w->shmbuf) {
            int source_w = w->surface_w ? w->surface_w : w->w;
            int source_h = w->surface_h ? w->surface_h : w->h;
            const uint32_t *src = (const uint32_t *)w->shmbuf + (size_t)w->read_index * source_w * source_h;
            if (w->responsive || (source_w == w->w && source_h == w->h)) {
                for (int py = py0; py < py1; ++py)
                    memcpy(s_backbuf + py * SCR_W + px0,
                           src + (size_t)(py - cy_top) * source_w + px0 - fx, (size_t)(px1 - px0) * 4);
            } else {
                for (int py = py0; py < py1; ++py) {
                    uint32_t *row = s_backbuf + py * SCR_W;
                    int ry = py - client_y;
                    if (ry < 0 || ry >= client_h) {
                        for (int px = px0; px < px1; ++px)
                            row[px] = COOKIE_OPAQUE(COOKIE_CANVAS);
                        continue;
                    }
                    int sy = client_h > 1 ? ry * (source_h - 1) * 256 / (client_h - 1) : 0;
                    const uint32_t *top = src + (size_t)(sy >> 8) * source_w;
                    const uint32_t *bottom = (sy >> 8) + 1 < source_h ? top + source_w : top;
                    for (int px = px0; px < px1; ++px) {
                        int rx = px - client_x;
                        if (rx < 0 || rx >= client_w) {
                            row[px] = COOKIE_OPAQUE(COOKIE_CANVAS);
                            continue;
                        }
                        int sx = client_w > 1 ? rx * (source_w - 1) * 256 / (client_w - 1) : 0;
                        int col = sx >> 8, next = col + 1 < source_w ? col + 1 : col;
                        uint32_t first = blend_rgb(top[col], top[next], sx & 255);
                        uint32_t second = blend_rgb(bottom[col], bottom[next], sx & 255);
                        row[px] = blend_rgb(first, second, sy & 255);
                    }
                }
            }
        } else {
            for (int py = py0; py < py1; py++)
                for (int px = px0; px < px1; px++) s_backbuf[py * SCR_W + px] = COOKIE_OPAQUE(COOKIE_CANVAS);
        }
    }
    const uint8_t *lut = cov_for(WIN_R);
    if (lut) {
        for (int j = 0; j < WIN_R; j++)
            for (int i = 0; i < WIN_R; i++) {
                uint32_t c = lut[(WIN_R - 1 - j) * WIN_R + i];
                if (c == 255) continue;
                int ly = by + j;
                if (ly < cy0 || ly >= cy1) continue;
                int lx = fx + i, rx = fx + fw - 1 - i;
                if (lx >= cx0 && lx < cx1) {
                    uint32_t cur = s_backbuf[ly * SCR_W + lx];
                    s_backbuf[ly * SCR_W + lx] = blend_rgb(under_l[j * WIN_R + i], cur, c);
                }
                if (rx >= cx0 && rx < cx1) {
                    uint32_t cur = s_backbuf[ly * SCR_W + rx];
                    s_backbuf[ly * SCR_W + rx] = blend_rgb(under_r[j * WIN_R + i], cur, c);
                }
            }
    }
    bb_rrect_ring(fx, fy, fw, fh, WIN_R, COOKIE_OPAQUE(COOKIE_BORDER));
    bb_rect_a(fx + 1, fy + TITLEBAR_H - 1, fw - 2, 1, COOKIE_OPAQUE(COOKIE_BORDER));
    if (focused)
        bb_rrect_a(fx + 12, fy + (TITLEBAR_H - 14) / 2, 2, 14, 1, COOKIE_OPAQUE(COOKIE_ACCENT), ROUND_ALL);
    char lbl[48];
    fit_text(lbl, sizeof(lbl), w->title, fw - 100, TITLE_FONT);
    bb_text_at(fx + 22, text_baseline(fy, TITLEBAR_H, TITLE_FONT), TITLE_FONT,
               focused ? COOKIE_TEXT : COOKIE_MUTED, lbl);
    int bcx = fx + fw - 15, bcy = fy + TITLEBAR_H / 2;
    int max_x = bcx - 22, mcx = bcx - 44;
    int hovered = hover_win >= 0 && w == &windows[hover_win];
    if (hovered && hover_control == 1)
        bb_rrect_a(bcx - 10, bcy - 11, 21, 23, 5, COOKIE_OPAQUE(COOKIE_DANGER), ROUND_ALL);
    if (hovered && hover_control == 2)
        bb_rrect_a(mcx - 10, bcy - 11, 21, 23, 5, COOKIE_OPAQUE(COOKIE_HOVER), ROUND_ALL);
    if (hovered && hover_control == 3)
        bb_rrect_a(max_x - 10, bcy - 11, 21, 23, 5, COOKIE_OPAQUE(COOKIE_HOVER), ROUND_ALL);
    uint32_t glyph = COOKIE_OPAQUE(focused ? COOKIE_TEXT : COOKIE_MUTED);
    bb_line_a(bcx - 3.5f, bcy - 3.5f, bcx + 3.5f, bcy + 3.5f, 1.5f, glyph);
    bb_line_a(bcx - 3.5f, bcy + 3.5f, bcx + 3.5f, bcy - 3.5f, 1.5f, glyph);
    bb_line_a(mcx - 4.0f, bcy + 1.5f, mcx + 4.0f, bcy + 1.5f, 1.5f, glyph);
    bb_rrect_ring(max_x - 4, bcy - 4, 8, 8, 1, glyph);
    if (w->placement)
        bb_line_a(max_x - 2, bcy - 6, max_x + 5, bcy - 6, 1, glyph);
}

void draw_chrome_hover(int x, int y)
{
    pointer_x = x;
    pointer_y = y;
    int idx = y < dash_area_top() && !menu_is_open() ? win_at(x, y) : -1;
    int control = 0;
    if (idx >= 0) {
        if (close_btn_at(idx, x, y)) control = 1;
        else if (min_btn_at(idx, x, y)) control = 2;
        else if (max_btn_at(idx, x, y)) control = 3;
    }
    if (!control) idx = -1;
    if (idx == hover_win && control == hover_control) return;
    int changes[] = {hover_win, idx};
    for (int i = 0; i < 2; i++) {
        if (changes[i] < 0 || !windows[changes[i]].active) continue;
        const window_t *w = &windows[changes[i]];
        damage_rect(w->x + w->ax + w->w - 72, w->y + w->ay, 72, TITLEBAR_H);
    }
    hover_win = idx;
    hover_control = control;
}

static int running_for_app(int app)
{
    for (int i = 0; i < MAX_WINDOWS; i++)
        if (windows[i].active && !windows[i].desktop && app_for_title(windows[i].title) == app) return 1;
    return 0;
}

static void dash_tile(int x, int y, int size, const launcher_app_t *app)
{
    if (app->icon_dock) {
        img_blit((const img_t *)app->icon_dock, x, y, size, 255);
        return;
    }
    bb_rrect_a(x, y, size, size, 6, COOKIE_OPAQUE(app->color), ROUND_ALL);
    int tw = text_w_sz(app->label, 10);
    bb_text_at(x + (size - tw) / 2, text_baseline(y, size, 10), 10, COOKIE_ACCENT_HI, app->label);
}

static void draw_capture(int x, int y, int w)
{
    int cx = x + w / 2, cy = y + DASH_H / 2;
    if (screenshot_btn_at(pointer_x, pointer_y) >= 0)
        bb_rrect_a(x + 1, y + 6, w - 2, 30, 6, COOKIE_OPAQUE(COOKIE_HOVER), ROUND_ALL);
    uint32_t color = COOKIE_OPAQUE(COOKIE_MUTED);
    bb_rrect_ring(cx - 8, cy - 5, 16, 12, 2, color);
    bb_rect_a(cx - 3, cy - 7, 6, 2, color);
    bb_ring_a(cx, cy + 1, 2.6f, 1.2f, color);
}

static void draw_start(int x, int y, int w)
{
    int on = menu_is_open() || start_btn_at(pointer_x, pointer_y) >= 0;
    uint32_t fill = menu_is_open() ? COOKIE_SELECTED : on ? COOKIE_HOVER : COOKIE_CONTROL;
    bb_rrect_a(x + 5, y + 5, w - 9, DASH_H - 10, 6, COOKIE_OPAQUE(fill), ROUND_ALL);
    int ix = x + (w - 25) / 2, iy = y + (DASH_H - 25) / 2;
    if (on && s_ic_start) img_blit(s_ic_start, ix, iy, 25, 255);
    else if (s_ic_idle) img_blit(s_ic_idle, ix, iy, 25, 255);
    else if (s_ic_start) img_blit_mask(s_ic_start, ix, iy, 25, COOKIE_MUTED, 255);
    else bb_circle_a(ix + 12.5f, iy + 12.5f, 9.0f, COOKIE_OPAQUE(on ? COOKIE_ACCENT : COOKIE_MUTED));
}

static int sound_status = -1;

void draw_set_audio_status(int state)
{
    sound_status = state;
}

static void draw_system_status(int x, int y, int w)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    struct tm calendar;
    time_t now = tv.tv_sec;
    if (!gmtime_r(&now, &calendar)) return;
    char clock[16], date[24];
    strftime(clock, sizeof(clock), "%H:%M", &calendar);
    char month[16];
    strftime(month, sizeof(month), "%b", &calendar);
    snprintf(date, sizeof(date), "%d %s", calendar.tm_mday, cookie_tr(month));
    bb_rect_a(x, y + 9, 1, DASH_H - 18, COOKIE_OPAQUE(COOKIE_BORDER));
    int hovered = tray_item_at(pointer_x, pointer_y);
    if (hovered >= 0)
        bb_rrect_a(x + 4 + hovered * TRAY_SLOT, y + 6, TRAY_SLOT, 30, 6,
                   COOKIE_OPAQUE(COOKIE_HOVER), ROUND_ALL);
    if (s_ic_network)
        img_blit_mask(s_ic_network, x + 11, y + 13, 16,
                      menu_network_online() ? COOKIE_ACCENT : COOKIE_MUTED, 255);
    uint32_t speaker = COOKIE_OPAQUE(sound_status > 0 ? COOKIE_TEXT : COOKIE_MUTED);
    int a = x + TRAY_SLOT + 11, b = y + 16;
    bb_rect_a(a, b + 2, 5, 6, speaker);
    bb_rect_a(a + 5, b, 4, 10, speaker);
    if (sound_status > 0) {
        bb_rect_a(a + 12, b + 2, 2, 6, speaker);
        bb_rect_a(a + 16, b, 2, 10, speaker);
    } else {
        bb_rect_a(a + 12, b + 4, 6, 2, speaker);
    }
    a += TRAY_SLOT;
    uint32_t bell = COOKIE_OPAQUE(COOKIE_TEXT);
    bb_rrect_ring(a + 2, b - 1, 12, 11, 4, bell);
    bb_rect_a(a, b + 8, 16, 2, bell);
    bb_rect_a(a + 6, b + 12, 4, 2, bell);
    bb_text_at(x + w - 13 - text_w_sz(clock, 15), y + 17, 15, COOKIE_TEXT, clock);
    bb_text_at(x + w - 50 - text_w_sz(clock, 15), y + 17, 11, COOKIE_MUTED, input_layout_code());
    bb_text_at(x + w - 13 - text_w_sz(date, 11), y + 33, 11, COOKIE_MUTED, date);
}

void draw_dash(void)
{
    int dt = dash_area_top();
    int bar_w = (int)SCR_W - DASH_MARGIN * 2;
    if (!clip_hit(DASH_MARGIN, dt, bar_w, DASH_H)) return;
    bb_rrect_a(DASH_MARGIN, dt, bar_w, DASH_H, DASH_R, COOKIE_OPAQUE(COOKIE_SURFACE), ROUND_ALL);
    bb_rrect_ring(DASH_MARGIN, dt, bar_w, DASH_H, DASH_R, COOKIE_OPAQUE(COOKIE_BORDER));
    int x, y, w;
    start_dash_layout(&x, &y, &w);
    draw_start(x, y, w);
    screenshot_dash_layout(&x, &y, &w);
    draw_capture(x, y, w);
    clock_dash_layout(&x, &y, &w);
    draw_system_status(x, y, w);
    if (launcher_dash_layout(&x, &y, &w)) {
        bb_rect_a(x - 4, y + 9, 1, DASH_H - 18, COOKIE_OPAQUE(COOKIE_BORDER));
        int ix = x + LAUNCH_PAD, iy = y + (DASH_H - LAUNCH_ICON) / 2;
        int count = pinned_visible_count();
        for (int k = 0; k < count; k++) {
            int ai = dock_idx[k];
            if (anim_hover_value(k) > 0.0f)
                bb_rrect_a(ix - 3, iy - 2, LAUNCH_ICON + 6, LAUNCH_ICON + 4, 6, COOKIE_OPAQUE(COOKIE_HOVER), ROUND_ALL);
            dash_tile(ix, iy, LAUNCH_ICON, &launcher_apps[ai]);
            if (running_for_app(ai))
                bb_rrect_a(ix + 8, y + DASH_H - 5, LAUNCH_ICON - 16, 2, 1, COOKIE_OPAQUE(COOKIE_ACCENT), ROUND_ALL);
            ix += LAUNCH_ICON + LAUNCH_GAP;
        }
    }
    int visible;
    if (running_dash_layout(&x, &y, &w, &visible)) {
        int bx = x + DASH_PAD;
        int width = running_dash_button_width(w, visible);
        int hovered = dash_btn_at(pointer_x, pointer_y);
        for (int slot = 0; slot < visible; slot++) {
            int i = running_dash_window_at_slot(slot, visible);
            if (i < 0) break;
            int selected = (i == focused_win && !windows[i].minimized);
            int by = y + (DASH_H - BTN_H) / 2;
            uint32_t fill = selected ? COOKIE_SELECTED : hovered == i ? COOKIE_HOVER : COOKIE_CONTROL;
            bb_rrect_a(bx, by, width, BTN_H, 6, COOKIE_OPAQUE(fill), ROUND_ALL);
            bb_rrect_a(bx + 8, by + 8, 2, 12, 1, COOKIE_OPAQUE(selected ? COOKIE_ACCENT : COOKIE_BORDER), ROUND_ALL);
            int ai = app_for_title(windows[i].title);
            int tx = bx + 17;
            if (ai >= 0 && launcher_apps[ai].icon_dock) {
                img_blit((const img_t *)launcher_apps[ai].icon_dock, tx, by + 5, 18, windows[i].minimized ? 150 : 255);
                tx += 24;
            }
            char label[64];
            fit_text(label, sizeof(label), windows[i].title, bx + width - tx - 8, 13);
            bb_text_at(tx, text_baseline(by, BTN_H, 13), 13, selected ? COOKIE_TEXT : COOKIE_MUTED, label);
            bx += width + BTN_GAP;
        }
    }
}

static void desktop_fill(void)
{
    int x0 = cx0, x1 = cx1;
    if (x0 >= x1) return;
    for (int y = cy0; y < cy1; y++) {
        if (s_bgbuf) memcpy(s_backbuf + y * SCR_W + x0, s_bgbuf + y * SCR_W + x0, (size_t)(x1 - x0) * 4);
        else for (int x = x0; x < x1; x++) s_backbuf[y * SCR_W + x] = 0xFF0E0E0Eu;
    }
}

void damage_all(void)
{
    dmg_n = 1;
    dmg[0].x = 0; dmg[0].y = 0; dmg[0].w = (int)SCR_W; dmg[0].h = (int)SCR_H;
}

static int rects_touch(const rect_t *a, const rect_t *b)
{
    return a->x <= b->x + b->w && b->x <= a->x + a->w && a->y <= b->y + b->h && b->y <= a->y + a->h;
}

static void rect_union(rect_t *a, const rect_t *b)
{
    int x0 = a->x < b->x ? a->x : b->x, y0 = a->y < b->y ? a->y : b->y;
    int x1 = a->x + a->w > b->x + b->w ? a->x + a->w : b->x + b->w;
    int y1 = a->y + a->h > b->y + b->h ? a->y + a->h : b->y + b->h;
    a->x = x0; a->y = y0; a->w = x1 - x0; a->h = y1 - y0;
}

void damage_rect(int x, int y, int w, int h)
{
    if (w <= 0 || h <= 0) return;
    rect_t r;
    r.x = x < 0 ? 0 : x;
    r.y = y < 0 ? 0 : y;
    int x1 = x + w > (int)SCR_W ? (int)SCR_W : x + w;
    int y1 = y + h > (int)SCR_H ? (int)SCR_H : y + h;
    r.w = x1 - r.x; r.h = y1 - r.y;
    if (r.w <= 0 || r.h <= 0) return;
    for (int i = 0; i < dmg_n; i++) {
        if (rects_touch(&dmg[i], &r)) {
            rect_union(&dmg[i], &r);
            for (int j = 0; j < dmg_n; j++) {
                if (j == i) continue;
                if (rects_touch(&dmg[i], &dmg[j])) {
                    rect_union(&dmg[i], &dmg[j]);
                    dmg[j] = dmg[dmg_n - 1];
                    dmg_n--;
                    j = -1;
                    if (i >= dmg_n) i = dmg_n - 1;
                }
            }
            return;
        }
    }
    if (dmg_n == MAX_DMG) {
        for (int i = 1; i < dmg_n; i++) rect_union(&dmg[0], &dmg[i]);
        dmg_n = 1;
        rect_union(&dmg[0], &r);
        return;
    }
    dmg[dmg_n++] = r;
}

int damage_pending(void) { return dmg_n > 0; }

static void compose_desktop_layer(int x0, int y0, int x1, int y1)
{
    if (desktop_index < 0)
        return;
    const window_t *layer = &windows[desktop_index];
    const uint32_t *pixels = (const uint32_t *)layer->shmbuf;
    for (int y = y0; y < y1 && y < layer->h; ++y) {
        uint32_t *dst = s_backbuf + (size_t)y * SCR_W;
        const uint32_t *src = pixels + (size_t)y * layer->w;
        for (int x = x0; x < x1 && x < layer->w; ++x) {
            uint32_t alpha = src[x] >> 24;
            if (alpha)
                dst[x] = alpha == 255 ? src[x] : blend_rgb(dst[x], src[x], alpha);
        }
    }
}

static void compose_rect(const rect_t *r)
{
    draw_set_clip(r->x, r->y, r->w, r->h);
    draw_set_alpha(255);
    desktop_fill();
    compose_desktop_layer(cx0, cy0, cx1, cy1);
    for (int i = 0; i < zcount; i++) {
        int idx = zstack[i];
        if (!window_visible(&windows[idx])) continue;
        draw_window_t(&windows[idx], idx == focused_win);
    }
    ghosts_draw();
    if (desktop_popup.w > 0 && desktop_popup.h > 0) {
        int x0 = desktop_popup.x > cx0 ? desktop_popup.x : cx0;
        int y0 = desktop_popup.y > cy0 ? desktop_popup.y : cy0;
        int x1 = desktop_popup.x + desktop_popup.w;
        int y1 = desktop_popup.y + desktop_popup.h;
        compose_desktop_layer(x0, y0, x1 < cx1 ? x1 : cx1, y1 < cy1 ? y1 : cy1);
    }
    draw_set_alpha(255);
    menu_draw();
    draw_set_alpha(255);
    draw_dash();
    if (pin_menu_app >= 0 && pin_menu_app < launcher_app_count) {
        int x = pin_menu_x, y = pin_menu_y;
        bb_rrect_a(x, y, PIN_MENU_W, PIN_MENU_H, 7, COOKIE_OPAQUE(COOKIE_SURFACE), ROUND_ALL);
        bb_rrect_ring(x, y, PIN_MENU_W, PIN_MENU_H, 7, COOKIE_OPAQUE(COOKIE_BORDER));
        int hover = pointer_x >= x && pointer_x < x + PIN_MENU_W &&
                    pointer_y >= y && pointer_y < y + PIN_MENU_H;
        if (hover)
            bb_rrect_a(x + 2, y + 2, PIN_MENU_W - 4, PIN_MENU_H - 4, 5,
                       COOKIE_OPAQUE(COOKIE_HOVER), ROUND_ALL);
        bb_text_at(x + 10, text_baseline(y, PIN_MENU_H, 13), 13, COOKIE_TEXT,
                   cookie_tr(launcher_apps[pin_menu_app].dock ? "Unpin from taskbar" : "Pin to taskbar"));
    }
    dirty_mark(r->x, r->y, r->w, r->h);
    draw_reset_clip();
}

void compose_pending(void)
{
    rect_t list[MAX_DMG];
    int n = dmg_n;
    memcpy(list, dmg, sizeof(rect_t) * (size_t)n);
    dmg_n = 0;
    for (int i = 0; i < n; i++) compose_rect(&list[i]);
}

#define CUR_W 12
#define CUR_H 19
static const uint8_t cursor_shape[CUR_H][CUR_W] = {
    {1,0,0,0,0,0,0,0,0,0,0,0},{1,1,0,0,0,0,0,0,0,0,0,0},{1,2,1,0,0,0,0,0,0,0,0,0},
    {1,2,2,1,0,0,0,0,0,0,0,0},{1,2,2,2,1,0,0,0,0,0,0,0},{1,2,2,2,2,1,0,0,0,0,0,0},
    {1,2,2,2,2,2,1,0,0,0,0,0},{1,2,2,2,2,2,2,1,0,0,0,0},{1,2,2,2,2,2,2,2,1,0,0,0},
    {1,2,2,2,2,2,2,2,2,1,0,0},{1,2,2,2,2,2,2,2,2,2,1,0},{1,2,2,2,2,2,2,1,1,1,1,1},
    {1,2,2,2,1,2,2,1,0,0,0,0},{1,2,2,1,0,1,2,2,1,0,0,0},{1,2,1,0,0,1,2,2,1,0,0,0},
    {1,1,0,0,0,0,1,2,2,1,0,0},{1,0,0,0,0,0,1,2,2,1,0,0},{0,0,0,0,0,0,0,1,2,1,0,0},
    {0,0,0,0,0,0,0,0,1,1,0,0},
};
static int prev_cur_x = -1, prev_cur_y = -1;

static void cursor_stamp(uint32_t *fb_addr, int mx, int my, uint32_t pitch)
{
    for (int cy = 0; cy < CUR_H; cy++) {
        int fy = my + cy;
        if (fy < 0 || (uint32_t)fy >= SCR_H) continue;
        for (int cx = 0; cx < CUR_W; cx++) {
            int fx = mx + cx;
            if (fx < 0 || (uint32_t)fx >= SCR_W) continue;
            uint8_t s = cursor_shape[cy][cx];
            if (!s) continue;
            *((uint32_t *)((uint8_t *)fb_addr + fy * pitch) + fx) = (s == 1) ? 0xFF000000u : 0xFFFFFFFFu;
        }
    }
}

static void blit_region(uint32_t *fb_addr, uint32_t pitch, int x, int y, int w, int h)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > (int)SCR_W) w = (int)SCR_W - x;
    if (y + h > (int)SCR_H) h = (int)SCR_H - y;
    if (w <= 0 || h <= 0) return;
    for (int row = 0; row < h; row++) {
        int fy = y + row;
        memcpy((uint8_t *)fb_addr + fy * pitch + x * 4, s_backbuf + fy * SCR_W + x, (size_t)w * 4);
    }
}

static int dirty_overlaps_rect(int x, int y, int w, int h)
{
    if (dirty_full) return 1;
    int tx0 = x / DTILE; if (tx0 < 0) tx0 = 0;
    int ty0 = y / DTILE; if (ty0 < 0) ty0 = 0;
    int tx1 = (x + w - 1) / DTILE; if (tx1 >= dtx_count) tx1 = dtx_count - 1;
    int ty1 = (y + h - 1) / DTILE; if (ty1 >= dty_count) ty1 = dty_count - 1;
    for (int ty = ty0; ty <= ty1; ty++)
        for (int tx = tx0; tx <= tx1; tx++)
            if (dirty[ty][tx]) return 1;
    return 0;
}

void push_to_fb(uint32_t *fb_addr, uint32_t ptr_x, uint32_t ptr_y, uint32_t pitch)
{
    int ncx = (int)ptr_x, ncy = (int)ptr_y;
    int moved = (prev_cur_x != ncx || prev_cur_y != ncy);
    int cursor_hit = dirty_overlaps_rect(ncx, ncy, CUR_W, CUR_H);
    if (dirty_full) {
        for (int y = 0; y < (int)SCR_H; y++)
            memcpy((uint8_t *)fb_addr + y * pitch, s_backbuf + y * SCR_W, (size_t)SCR_W * 4);
        dirty_full = 0;
        memset(dirty, 0, sizeof(dirty));
        prev_cur_x = ncx; prev_cur_y = ncy;
        cursor_stamp(fb_addr, ncx, ncy, pitch);
        return;
    }
    if (moved && prev_cur_x >= 0) blit_region(fb_addr, pitch, prev_cur_x, prev_cur_y, CUR_W, CUR_H);
    for (int ty = 0; ty < dty_count; ty++) {
        for (int tx = 0; tx < dtx_count; tx++) {
            if (!dirty[ty][tx]) continue;
            dirty[ty][tx] = 0;
            int px = tx * DTILE, py = ty * DTILE;
            int pw = px + DTILE > (int)SCR_W ? (int)SCR_W - px : DTILE;
            int ph = py + DTILE > (int)SCR_H ? (int)SCR_H - py : DTILE;
            for (int row = 0; row < ph; row++) {
                int y = py + row;
                memcpy((uint8_t *)fb_addr + y * pitch + px * 4, s_backbuf + y * SCR_W + px, (size_t)pw * 4);
            }
        }
    }
    if (moved || prev_cur_x < 0 || cursor_hit) cursor_stamp(fb_addr, ncx, ncy, pitch);
    prev_cur_x = ncx; prev_cur_y = ncy;
}

void present_scaled(uint32_t *fb_addr, uint32_t pitch, int scale_q8, int alpha)
{
    int W = (int)SCR_W, H = (int)SCR_H;
    int dw = (W * scale_q8) >> 8, dh = (H * scale_q8) >> 8;
    if (dw < 2) dw = 2;
    if (dh < 2) dh = 2;
    int ox = (W - dw) / 2, oy = (H - dh) / 2;
    uint16_t *xmap = (uint16_t *)malloc((size_t)dw * 2);
    if (!xmap) return;
    for (int x = 0; x < dw; x++) xmap[x] = (uint16_t)(x * W / dw);
    uint32_t a = alpha < 0 ? 0 : (alpha > 256 ? 256 : (uint32_t)alpha);
    for (int y = 0; y < H; y++) {
        uint32_t *row = (uint32_t *)((uint8_t *)fb_addr + y * pitch);
        if (y < oy || y >= oy + dh) { memset(row, 0, (size_t)W * 4); continue; }
        const uint32_t *src = s_backbuf + ((y - oy) * H / dh) * W;
        if (ox > 0) memset(row, 0, (size_t)ox * 4);
        for (int x = 0; x < dw; x++) {
            uint32_t p = src[xmap[x]];
            uint32_t rb = (((p & 0x00FF00FFu) * a) >> 8) & 0x00FF00FFu;
            uint32_t g = (((p & 0x0000FF00u) * a) >> 8) & 0x0000FF00u;
            row[ox + x] = 0xFF000000u | rb | g;
        }
        if (ox + dw < W) memset(row + ox + dw, 0, (size_t)(W - ox - dw) * 4);
    }
    free(xmap);
}
