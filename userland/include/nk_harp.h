#pragma once

#include "kesh_utf8.h"
#include <string.h>
#include <time.h>
#include <stdlib.h>
#include <math.h>

#define NK_INCLUDE_DEFAULT_ALLOCATOR
#define NK_INCLUDE_STANDARD_VARARGS
#include "nuklear.h"

#include "harp_api.h"
#include "libfont.h"
#include "cookie_theme.h"

#define NK_COOKIE(rgb) nk_rgb(((rgb) >> 16) & 255, ((rgb) >> 8) & 255, (rgb) & 255)

#define NK_FONT_SIZE 14
#define NK_BASELINE(top) ((top) + NK_FONT_SIZE)
#define NK_HARP_FADES 256
#define NK_HARP_FADE_MS 140

typedef struct
{
    int width, height;
    const unsigned char *rgba;
} nk_harp_bitmap_t;

typedef struct
{
    short x, y, w, h;
    uint32_t from, to;
    uint32_t t0, frame;
} nk_harp_fade_t;

typedef struct
{
    harp_window_t *win;
    uint32_t *backbuf;
    font_face_t *font;
    int font_size;
    struct nk_user_font nk_font;
    struct nk_context ctx;
    int close_req;
    int backbuf_cleared;
    int scx, scy, scw, sch;
    int had_event;
    int scroll_page;
    int first_frame;
    int force_redraw;
    int sync_countdown;
    int need_flush;
    uint32_t frame;
    int animating;
    nk_harp_fade_t fades[NK_HARP_FADES];
} nk_harp_t;

static nk_harp_t *g_nh = NULL;

static inline uint32_t nk_harp_blend_px(uint32_t dst, uint32_t src)
{
    uint32_t a = src >> 24;
    if (a == 0)
        return dst;
    if (a == 255)
        return src;
    uint32_t sr = (src >> 16) & 0xFF, sg = (src >> 8) & 0xFF, sb = src & 0xFF;
    uint32_t dr = (dst >> 16) & 0xFF, dg = (dst >> 8) & 0xFF, db = dst & 0xFF;
    uint32_t ia = 255 - a;
    return 0xFF000000 | (((sr * a + dr * ia) / 255) << 16) | (((sg * a + dg * ia) / 255) << 8) | ((sb * a + db * ia) / 255);
}

static float nk_harp_text_width(nk_handle handle, float height, const char *text, int len)
{
    (void)handle;
    nk_harp_t *nh = g_nh;
    if (!nh || !text || len <= 0)
        return 0;
    int sz = (int)height;
    if (sz < 8)
        sz = 8;
    char tmp[512];
    int copy = len < 511 ? len : 511;
    while (copy < len && copy > 0 && ((unsigned char)text[copy] & 0xc0) == 0x80)
        --copy;
    memcpy(tmp, text, copy);
    tmp[copy] = '\0';
    return (float)font_measure(nh->font, sz, tmp);
}

static void nk_harp_fill_rect(nk_harp_t *nh, int x, int y, int w, int h, uint32_t col)
{
    if (w <= 0 || h <= 0)
        return;
    int x1 = x < 0 ? 0 : x;
    int y1 = y < 0 ? 0 : y;
    int x2 = x + w > nh->win->w ? nh->win->w : x + w;
    int y2 = y + h > nh->win->h ? nh->win->h : y + h;
    if (x1 < nh->scx)
        x1 = nh->scx;
    if (y1 < nh->scy)
        y1 = nh->scy;
    if (x2 > nh->scx + nh->scw)
        x2 = nh->scx + nh->scw;
    if (y2 > nh->scy + nh->sch)
        y2 = nh->scy + nh->sch;
    if (x1 >= x2 || y1 >= y2)
        return;
    uint8_t a = (col >> 24) & 0xFF;
    for (int row = y1; row < y2; row++)
    {
        uint32_t *line = nh->backbuf + row * nh->win->w + x1;
        if (a == 255)
        {
            for (int i = 0; i < x2 - x1; i++)
                line[i] = col;
        }
        else
        {
            for (int i = 0; i < x2 - x1; i++)
                line[i] = nk_harp_blend_px(line[i], col);
        }
    }
}

static inline uint32_t nk_harp_cov(uint32_t col, float cov)
{
    if (cov <= 0.0f)
        return 0;
    if (cov >= 1.0f)
        return col;
    return (col & 0x00FFFFFFu) | ((uint32_t)((col >> 24) * cov + 0.5f) << 24);
}

static inline void nk_harp_plot(nk_harp_t *nh, int x, int y, uint32_t col, float cov)
{
    if (x < nh->scx || y < nh->scy || x >= nh->scx + nh->scw || y >= nh->scy + nh->sch)
        return;
    uint32_t src = nk_harp_cov(col, cov);
    uint32_t *d = nh->backbuf + y * nh->win->w + x;
    *d = nk_harp_blend_px(*d, src);
}

static inline float nk_harp_clamp01(float v)
{
    return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
}

static inline int nk_harp_clamp_radius(int r, int w, int h)
{
    if (r > w / 2)
        r = w / 2;
    if (r > h / 2)
        r = h / 2;
    return r < 0 ? 0 : r;
}

static inline float nk_harp_corner_cov(int px, int py, int w, int h, int r)
{
    if (px < 0 || py < 0 || px >= w || py >= h)
        return 0.0f;
    float fx = px + 0.5f, fy = py + 0.5f;
    float dx = fx < r ? r - fx : (fx > w - r ? fx - (w - r) : 0.0f);
    float dy = fy < r ? r - fy : (fy > h - r ? fy - (h - r) : 0.0f);
    if (dx <= 0.0f || dy <= 0.0f)
        return 1.0f;
    return nk_harp_clamp01(r + 0.5f - sqrtf(dx * dx + dy * dy));
}

static void nk_harp_rrect_row(nk_harp_t *nh, int x, int y, int w, int h, int r, int row, uint32_t col)
{
    if (r < 1 || (row >= r && row < h - r))
    {
        nk_harp_fill_rect(nh, x, y + row, w, 1, col);
        return;
    }
    for (int i = 0; i < r; i++)
    {
        float cov = nk_harp_corner_cov(i, row, w, h, r);
        nk_harp_plot(nh, x + i, y + row, col, cov);
        nk_harp_plot(nh, x + w - 1 - i, y + row, col, cov);
    }
    nk_harp_fill_rect(nh, x + r, y + row, w - r * 2, 1, col);
}

static void nk_harp_fill_rrect(nk_harp_t *nh, int x, int y, int w, int h, int r, uint32_t col)
{
    if (w <= 0 || h <= 0 || !(col >> 24))
        return;
    r = nk_harp_clamp_radius(r, w, h);
    for (int row = 0; row < h; row++)
        nk_harp_rrect_row(nh, x, y, w, h, r, row, col);
}

static void nk_harp_stroke_rrect(nk_harp_t *nh, int x, int y, int w, int h, int r, int t, uint32_t col)
{
    if (w <= 0 || h <= 0 || t <= 0 || !(col >> 24))
        return;
    r = nk_harp_clamp_radius(r, w, h);
    int ir = r > t ? r - t : 0;
    for (int row = 0; row < h; row++)
    {
        int edge = row < t || row >= h - t || row < r || row >= h - r;
        for (int i = 0; i < w; i++)
        {
            if (!edge && i == t && w > t * 2)
                i = w - t;
            float cov = nk_harp_corner_cov(i, row, w, h, r) -
                        nk_harp_corner_cov(i - t, row - t, w - t * 2, h - t * 2, ir);
            nk_harp_plot(nh, x + i, y + row, col, cov);
        }
    }
}

static void nk_harp_stroke_circle(nk_harp_t *nh, int x, int y, int w, int h, int t, uint32_t col)
{
    nk_harp_stroke_rrect(nh, x, y, w, h, (w < h ? w : h) / 2, t, col);
}

static void nk_harp_stroke_line(nk_harp_t *nh, int x0, int y0, int x1, int y1, int t, uint32_t col)
{
    float half = (t < 1 ? 1 : t) * 0.5f;
    float dx = (float)(x1 - x0), dy = (float)(y1 - y0);
    float len2 = dx * dx + dy * dy;
    int pad = (int)half + 1;
    int lx = (x0 < x1 ? x0 : x1) - pad, hx = (x0 > x1 ? x0 : x1) + pad;
    int ly = (y0 < y1 ? y0 : y1) - pad, hy = (y0 > y1 ? y0 : y1) + pad;
    if (lx < nh->scx)
        lx = nh->scx;
    if (ly < nh->scy)
        ly = nh->scy;
    if (hx >= nh->scx + nh->scw)
        hx = nh->scx + nh->scw - 1;
    if (hy >= nh->scy + nh->sch)
        hy = nh->scy + nh->sch - 1;
    for (int y = ly; y <= hy; y++)
        for (int x = lx; x <= hx; x++)
        {
            float u = len2 > 0.0f ? nk_harp_clamp01(((x - x0) * dx + (y - y0) * dy) / len2) : 0.0f;
            float ex = x - x0 - u * dx, ey = y - y0 - u * dy;
            nk_harp_plot(nh, x, y, col, nk_harp_clamp01(half + 0.5f - sqrtf(ex * ex + ey * ey)));
        }
}

static void nk_harp_fill_triangle(nk_harp_t *nh,
                                  int ax, int ay, int bx, int by, int cx, int cy, uint32_t col)
{
    int lx = ax < bx ? ax : bx, hx = ax > bx ? ax : bx;
    int ly = ay < by ? ay : by, hy = ay > by ? ay : by;
    lx = cx < lx ? cx : lx;
    hx = cx > hx ? cx : hx;
    ly = cy < ly ? cy : ly;
    hy = cy > hy ? cy : hy;
    for (int y = ly; y <= hy; y++)
        for (int x = lx; x <= hx; x++)
        {
            int hits = 0;
            for (int sy = 0; sy < 4; sy++)
                for (int sx = 0; sx < 4; sx++)
                {
                    float px = x + (sx + 0.5f) / 4.0f, py = y + (sy + 0.5f) / 4.0f;
                    float e0 = (bx - ax) * (py - ay) - (by - ay) * (px - ax);
                    float e1 = (cx - bx) * (py - by) - (cy - by) * (px - bx);
                    float e2 = (ax - cx) * (py - cy) - (ay - cy) * (px - cx);
                    if ((e0 >= 0 && e1 >= 0 && e2 >= 0) || (e0 <= 0 && e1 <= 0 && e2 <= 0))
                        hits++;
                }
            nk_harp_plot(nh, x, y, col, hits / 16.0f);
        }
}

static void nk_harp_draw_text(nk_harp_t *nh,
                              int x, int y, int w, int h,
                              const char *text, int len,
                              float font_height,
                              uint32_t fg, uint32_t bg)
{
    (void)w;
    (void)h;
    if (!text || len <= 0)
        return;
    int sz = (int)font_height;
    if (sz < 8)
        sz = 8;
    if (y + sz + 2 <= nh->scy || y >= nh->scy + nh->sch)
        return;
    char tmp[512];
    int copy = len < 511 ? len : 511;
    memcpy(tmp, text, copy);
    tmp[copy] = '\0';
    int avail = nh->scx + nh->scw - x;
    if (avail <= 0)
        return;
    while (tmp[0] && font_measure(nh->font, sz, tmp) > avail)
        kesh_utf8_backspace(tmp);
    if (!tmp[0])
        return;
    font_draw(nh->font, nh->backbuf, nh->win->w, nh->win->h,
              x, y + sz, sz,
              fg | 0xFF000000, bg,
              tmp);
}

static void nk_harp_set_scissor(nk_harp_t *nh, int x, int y, int w, int h)
{
    if (x < 0)
    {
        w += x;
        x = 0;
    }
    if (y < 0)
    {
        h += y;
        y = 0;
    }
    if (x + w > nh->win->w)
        w = nh->win->w - x;
    if (y + h > nh->win->h)
        h = nh->win->h - y;
    if (w < 0)
        w = 0;
    if (h < 0)
        h = 0;
    nh->scx = x;
    nh->scy = y;
    nh->scw = w;
    nh->sch = h;
}

static inline uint32_t nk_color_to_u32(struct nk_color c)
{
    return ((uint32_t)c.a << 24) | ((uint32_t)c.r << 16) |
           ((uint32_t)c.g << 8) | (uint32_t)c.b;
}

static inline uint32_t nk_harp_now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000u + ts.tv_nsec / 1000000u);
}

static inline uint32_t nk_harp_mix(uint32_t a, uint32_t b, float t)
{
    uint32_t out = 0;
    for (int sh = 0; sh < 32; sh += 8)
    {
        float ca = (float)((a >> sh) & 0xFF), cb = (float)((b >> sh) & 0xFF);
        out |= (uint32_t)(ca + (cb - ca) * t + 0.5f) << sh;
    }
    return out;
}

static uint32_t nk_harp_fade(nk_harp_t *nh, int x, int y, int w, int h, uint32_t col, uint32_t now)
{
    unsigned slot = ((unsigned)x * 73856093u ^ (unsigned)y * 19349663u ^
                     (unsigned)w * 83492791u ^ (unsigned)h) % NK_HARP_FADES;
    nk_harp_fade_t *f = &nh->fades[slot];
    int same = f->x == x && f->y == y && f->w == w && f->h == h;
    if (same && f->frame == nh->frame)
        return col;
    if (!same || nh->frame - f->frame > 1)
    {
        *f = (nk_harp_fade_t){(short)x, (short)y, (short)w, (short)h, col, col,
                              now - NK_HARP_FADE_MS, nh->frame};
        return col;
    }
    f->frame = nh->frame;
    float t = nk_harp_clamp01((float)(now - f->t0) / NK_HARP_FADE_MS);
    float u = 1.0f - t;
    uint32_t cur = nk_harp_mix(f->from, f->to, 1.0f - u * u * u);
    if (col != f->to)
    {
        f->from = cur;
        f->to = col;
        f->t0 = now;
        t = 0.0f;
    }
    if (t < 1.0f && f->from != f->to)
        nh->animating = 1;
    return cur;
}

static void nk_harp_render_ex(nk_harp_t *nh, int full_clear)
{
    nh->need_flush = 0;
    int need_raster = full_clear || nh->first_frame || nh->had_event || nh->force_redraw;
    nh->first_frame = 0;
    nh->force_redraw = 0;

    if (need_raster)
    {
        uint32_t now = nk_harp_now();
        nh->frame++;
        nh->animating = 0;
        if (full_clear)
        {
            memset(nh->backbuf, 0, (size_t)nh->win->w * nh->win->h * sizeof(uint32_t));
            nh->backbuf_cleared = 1;
        }
        nh->scx = 0;
        nh->scy = 0;
        nh->scw = nh->win->w;
        nh->sch = nh->win->h;

        const struct nk_command *cmd;
        nk_foreach(cmd, &nh->ctx)
        {
            switch (cmd->type)
            {
            case NK_COMMAND_NOP:
                break;

            case NK_COMMAND_SCISSOR:
            {
                const struct nk_command_scissor *s = (const struct nk_command_scissor *)cmd;
                nk_harp_set_scissor(nh, s->x, s->y, s->w, s->h);
            }
            break;

            case NK_COMMAND_LINE:
            {
                const struct nk_command_line *l = (const struct nk_command_line *)cmd;
                nk_harp_stroke_line(nh, l->begin.x, l->begin.y, l->end.x, l->end.y,
                                    l->line_thickness, nk_color_to_u32(l->color));
            }
            break;

            case NK_COMMAND_RECT:
            {
                const struct nk_command_rect *r = (const struct nk_command_rect *)cmd;
                nk_harp_stroke_rrect(nh, r->x, r->y, r->w, r->h, r->rounding,
                                     r->line_thickness, nk_color_to_u32(r->color));
            }
            break;

            case NK_COMMAND_RECT_FILLED:
            {
                const struct nk_command_rect_filled *r = (const struct nk_command_rect_filled *)cmd;
                uint32_t col = nk_color_to_u32(r->color);
                int widget = r->h >= 6 && r->h <= 56;
                if (widget)
                    col = nk_harp_fade(nh, r->x, r->y, r->w, r->h, col, now);
                int rad = r->rounding;
                if (!rad && r->w == r->h && r->w >= 8 && r->w <= 24)
                    rad = r->w / 3;
                nk_harp_fill_rrect(nh, r->x, r->y, r->w, r->h, rad, col);
            }
            break;

            case NK_COMMAND_RECT_MULTI_COLOR:
            {
                const struct nk_command_rect_multi_color *m = (const struct nk_command_rect_multi_color *)cmd;
                uint32_t tl = nk_color_to_u32(m->left), tr = nk_color_to_u32(m->top);
                uint32_t br = nk_color_to_u32(m->right), bl = nk_color_to_u32(m->bottom);
                for (int j = 0; j < m->h; j++)
                {
                    float v = m->h > 1 ? (float)j / (m->h - 1) : 0.0f;
                    uint32_t a = nk_harp_mix(tl, bl, v), b = nk_harp_mix(tr, br, v);
                    for (int i = 0; i < m->w; i++)
                        nk_harp_plot(nh, m->x + i, m->y + j,
                                     nk_harp_mix(a, b, m->w > 1 ? (float)i / (m->w - 1) : 0.0f), 1.0f);
                }
            }
            break;

            case NK_COMMAND_CIRCLE_FILLED:
            {
                const struct nk_command_circle_filled *c = (const struct nk_command_circle_filled *)cmd;
                nk_harp_fill_rrect(nh, c->x, c->y, c->w, c->h,
                                   (c->w < c->h ? c->w : c->h) / 2, nk_color_to_u32(c->color));
            }
            break;

            case NK_COMMAND_CIRCLE:
            {
                const struct nk_command_circle *c = (const struct nk_command_circle *)cmd;
                nk_harp_stroke_circle(nh, c->x, c->y, c->w, c->h,
                                      c->line_thickness, nk_color_to_u32(c->color));
            }
            break;

            case NK_COMMAND_TRIANGLE_FILLED:
            {
                const struct nk_command_triangle_filled *t = (const struct nk_command_triangle_filled *)cmd;
                nk_harp_fill_triangle(nh,
                                      t->a.x, t->a.y, t->b.x, t->b.y, t->c.x, t->c.y,
                                      nk_color_to_u32(t->color));
            }
            break;

            case NK_COMMAND_TRIANGLE:
            {
                const struct nk_command_triangle *t = (const struct nk_command_triangle *)cmd;
                uint32_t col = nk_color_to_u32(t->color);
                int th = t->line_thickness;
                nk_harp_stroke_line(nh, t->a.x, t->a.y, t->b.x, t->b.y, th, col);
                nk_harp_stroke_line(nh, t->b.x, t->b.y, t->c.x, t->c.y, th, col);
                nk_harp_stroke_line(nh, t->c.x, t->c.y, t->a.x, t->a.y, th, col);
            }
            break;

            case NK_COMMAND_TEXT:
            {
                const struct nk_command_text *t = (const struct nk_command_text *)cmd;
                nk_harp_draw_text(nh, t->x, t->y, t->w, t->h,
                                  t->string, t->length, t->height,
                                  nk_color_to_u32(t->foreground),
                                  nk_color_to_u32(t->background));
            }
            break;

            case NK_COMMAND_IMAGE:
            {
                const struct nk_command_image *im = (const struct nk_command_image *)cmd;
                const nk_harp_bitmap_t *bitmap = im->img.handle.ptr;
                if (!bitmap || !bitmap->rgba || !im->w || !im->h)
                    break;
                int src_x = im->img.region[2] ? im->img.region[0] : 0;
                int src_y = im->img.region[3] ? im->img.region[1] : 0;
                int src_w = im->img.region[2] ? im->img.region[2] : bitmap->width;
                int src_h = im->img.region[3] ? im->img.region[3] : bitmap->height;
                if (src_x + src_w > bitmap->width || src_y + src_h > bitmap->height)
                    break;
                int top = im->y > nh->scy ? im->y : nh->scy;
                int left = im->x > nh->scx ? im->x : nh->scx;
                int bottom = im->y + im->h < nh->scy + nh->sch ? im->y + im->h : nh->scy + nh->sch;
                int right = im->x + im->w < nh->scx + nh->scw ? im->x + im->w : nh->scx + nh->scw;
                for (int y = top; y < bottom; ++y) {
                    int source_y = src_y + (y - im->y) * src_h / im->h;
                    for (int x = left; x < right; ++x) {
                        int source_x = src_x + (x - im->x) * src_w / im->w;
                        const unsigned char *p = bitmap->rgba + 4 * (source_y * bitmap->width + source_x);
                        uint32_t col = ((uint32_t)p[3] << 24) | ((uint32_t)p[0] << 16) |
                                       ((uint32_t)p[1] << 8) | p[2];
                        uint32_t *dst = nh->backbuf + y * nh->win->w + x;
                        *dst = !*dst ? col : nk_harp_blend_px(*dst, col);
                    }
                }
            }
            break;

            default:
                break;
            }
        }
        nh->sync_countdown = 2;
        if (nh->animating)
            nh->force_redraw = 1;
    }

    nk_clear(&nh->ctx);

    if (nh->sync_countdown > 0)
    {
        harp_window_t *win = nh->win;
        if (win->surface_w) {
            for (int row = 0; row < win->h; ++row)
                memcpy(win->buf + (size_t)row * win->surface_w,
                       nh->backbuf + (size_t)row * win->w, (size_t)win->w * sizeof(uint32_t));
        } else {
            memcpy(win->buf, nh->backbuf, harp_frame_pixels(win) * sizeof(uint32_t));
        }
        nh->sync_countdown--;
        nh->need_flush = 1;
    }
}

static inline void nk_harp_flush(nk_harp_t *nh)
{
    if (nh->need_flush)
        harp_flush(nh->win);
}

static void nk_harp_render(nk_harp_t *nh)
{
    nk_harp_render_ex(nh, 0);
}

static void nk_harp_render_full(nk_harp_t *nh)
{
    nk_harp_render_ex(nh, 1);
}

static void nk_harp_copy(nk_handle handle, const char *text, int length)
{
    (void)handle;
    if (length > 0 && length <= HARP_SESSION_CLIPBOARD_BYTES)
        zen_harp_session(HS_CLIPBOARD_WRITE, (uint64_t)text, (uint64_t)length, 0);
}

static void nk_harp_paste(nk_handle handle, struct nk_text_edit *edit)
{
    (void)handle;
    char text[HARP_SESSION_CLIPBOARD_BYTES];
    int length = zen_harp_session(HS_CLIPBOARD_READ, (uint64_t)text, sizeof(text), 0);
    if (length > 0)
        nk_textedit_paste(edit, text, length);
}

static nk_harp_t *nk_harp_init_surface_ex(const char *title, int x, int y, int w, int h,
                                      const char *font_path, bool desktop, int max_w, int max_h)
{
    nk_harp_t *nh = (nk_harp_t *)calloc(1, sizeof(nk_harp_t));
    if (!nh)
        return NULL;

    if (max_w && max_h)
        nh->win = harp_open_layout(title, w, h, max_w, max_h);
    if (!nh->win)
        nh->win = harp_open_surface(title, x, y, w, h, desktop);
    if (!nh->win)
    {
        free(nh);
        return NULL;
    }

    nh->backbuf = (uint32_t *)calloc(harp_frame_pixels(nh->win), sizeof(uint32_t));
    if (!nh->backbuf)
    {
        harp_close(nh->win);
        free(nh);
        return NULL;
    }
    nh->backbuf_cleared = 0;

    nh->font = font_load(font_path);
    if (!nh->font)
    {
        harp_close(nh->win);
        free(nh->backbuf);
        free(nh);
        return NULL;
    }

    nh->font_size = NK_FONT_SIZE;
    g_nh = nh;

    nh->nk_font.userdata = nk_handle_ptr(nh);
    nh->nk_font.height = (float)NK_FONT_SIZE;
    nh->nk_font.width = nk_harp_text_width;

    nk_init_default(&nh->ctx, &nh->nk_font);
    if (nh->win->session) {
        nh->ctx.clip.copy = nk_harp_copy;
        nh->ctx.clip.paste = nk_harp_paste;
    }
    nk_style_default(&nh->ctx);

    struct nk_style *s = &nh->ctx.style;

    s->window.background = NK_COOKIE(COOKIE_BACKGROUND);
    s->window.fixed_background = nk_style_item_color(NK_COOKIE(COOKIE_BACKGROUND));
    s->window.border_color = NK_COOKIE(COOKIE_BORDER);
    s->window.border = 0.0f;
    s->window.rounding = 0.0f;
    s->window.padding = nk_vec2(8, 8);
    s->window.spacing = nk_vec2(6, 6);
    s->window.combo_border_color = NK_COOKIE(COOKIE_BORDER);
    s->window.contextual_border_color = NK_COOKIE(COOKIE_BORDER);
    s->window.menu_border_color = NK_COOKIE(COOKIE_BORDER);
    s->window.group_border_color = NK_COOKIE(COOKIE_BORDER);
    s->window.tooltip_border_color = NK_COOKIE(COOKIE_BORDER);
    s->window.popup_border_color = NK_COOKIE(COOKIE_BORDER);
    s->window.group_padding = nk_vec2(6, 6);

    s->text.color = NK_COOKIE(COOKIE_TEXT);

    s->button.normal = nk_style_item_color(NK_COOKIE(COOKIE_CONTROL));
    s->button.hover = nk_style_item_color(NK_COOKIE(COOKIE_HOVER));
    s->button.active = nk_style_item_color(NK_COOKIE(COOKIE_SELECTED));
    s->button.border_color = NK_COOKIE(COOKIE_BORDER);
    s->button.text_normal = NK_COOKIE(COOKIE_TEXT);
    s->button.text_hover = NK_COOKIE(COOKIE_TEXT);
    s->button.text_active = NK_COOKIE(COOKIE_TEXT);
    s->button.rounding = 6.0f;
    s->button.border = 1.0f;
    s->button.padding = nk_vec2(2, 2);

    s->slider.bar_normal = NK_COOKIE(COOKIE_CONTROL);
    s->slider.bar_hover = NK_COOKIE(COOKIE_CONTROL);
    s->slider.bar_active = NK_COOKIE(COOKIE_ACCENT);
    s->slider.bar_filled = NK_COOKIE(COOKIE_ACCENT);
    s->slider.cursor_normal = nk_style_item_color(NK_COOKIE(COOKIE_TEXT));
    s->slider.cursor_hover = nk_style_item_color(NK_COOKIE(COOKIE_TEXT));
    s->slider.cursor_active = nk_style_item_color(NK_COOKIE(COOKIE_TEXT));
    s->slider.rounding = 8.0f;

    s->progress.normal = nk_style_item_color(NK_COOKIE(COOKIE_CONTROL));
    s->progress.cursor_normal = nk_style_item_color(NK_COOKIE(COOKIE_ACCENT));
    s->progress.cursor_hover = nk_style_item_color(NK_COOKIE(COOKIE_ACCENT_HI));
    s->progress.cursor_active = nk_style_item_color(NK_COOKIE(COOKIE_SELECTED));
    s->progress.rounding = 8.0f;
    s->progress.cursor_rounding = 8.0f;

    s->checkbox.normal = nk_style_item_color(NK_COOKIE(COOKIE_CONTROL));
    s->checkbox.hover = nk_style_item_color(NK_COOKIE(COOKIE_HOVER));
    s->checkbox.active = nk_style_item_color(NK_COOKIE(COOKIE_HOVER));
    s->checkbox.border_color = NK_COOKIE(COOKIE_BORDER);
    s->checkbox.cursor_normal = nk_style_item_color(NK_COOKIE(COOKIE_ACCENT));
    s->checkbox.cursor_hover = nk_style_item_color(NK_COOKIE(COOKIE_ACCENT_HI));
    s->checkbox.text_normal = NK_COOKIE(COOKIE_TEXT);
    s->checkbox.text_hover = NK_COOKIE(COOKIE_TEXT);
    s->checkbox.padding = nk_vec2(2, 2);

    s->option.normal = nk_style_item_color(NK_COOKIE(COOKIE_CONTROL));
    s->option.hover = nk_style_item_color(NK_COOKIE(COOKIE_HOVER));
    s->option.active = nk_style_item_color(NK_COOKIE(COOKIE_HOVER));
    s->option.border_color = NK_COOKIE(COOKIE_BORDER);
    s->option.cursor_normal = nk_style_item_color(NK_COOKIE(COOKIE_ACCENT));
    s->option.cursor_hover = nk_style_item_color(NK_COOKIE(COOKIE_ACCENT_HI));
    s->option.text_normal = NK_COOKIE(COOKIE_TEXT);
    s->option.text_hover = NK_COOKIE(COOKIE_TEXT);
    s->option.padding = nk_vec2(3, 3);

    s->edit.normal = nk_style_item_color(NK_COOKIE(COOKIE_SURFACE));
    s->edit.hover = nk_style_item_color(NK_COOKIE(COOKIE_SURFACE));
    s->edit.active = nk_style_item_color(NK_COOKIE(COOKIE_CANVAS));
    s->edit.border = 1.0f;
    s->edit.border_color = NK_COOKIE(COOKIE_BORDER);
    s->edit.rounding = 6.0f;
    s->edit.padding = nk_vec2(6, 4);
    s->edit.text_normal = NK_COOKIE(COOKIE_TEXT);
    s->edit.text_hover = NK_COOKIE(COOKIE_TEXT);
    s->edit.text_active = NK_COOKIE(COOKIE_TEXT);
    s->edit.selected_normal = NK_COOKIE(COOKIE_SELECTED);
    s->edit.selected_hover = NK_COOKIE(COOKIE_SELECTED);
    s->edit.selected_text_normal = NK_COOKIE(COOKIE_TEXT);
    s->edit.selected_text_hover = NK_COOKIE(COOKIE_TEXT);
    s->edit.cursor_normal = NK_COOKIE(COOKIE_ACCENT_HI);
    s->edit.cursor_hover = NK_COOKIE(COOKIE_ACCENT_HI);

    s->selectable.normal = nk_style_item_color(NK_COOKIE(COOKIE_BACKGROUND));
    s->selectable.hover = nk_style_item_color(NK_COOKIE(COOKIE_CONTROL));
    s->selectable.pressed = nk_style_item_color(NK_COOKIE(COOKIE_HOVER));
    s->selectable.normal_active = nk_style_item_color(NK_COOKIE(COOKIE_SELECTED));
    s->selectable.hover_active = nk_style_item_color(NK_COOKIE(COOKIE_SELECTED));
    s->selectable.pressed_active = nk_style_item_color(NK_COOKIE(COOKIE_SELECTED));
    s->selectable.rounding = 6.0f;
    s->selectable.text_normal = NK_COOKIE(COOKIE_MUTED);
    s->selectable.text_hover = NK_COOKIE(COOKIE_TEXT);
    s->selectable.text_pressed = NK_COOKIE(COOKIE_TEXT);
    s->selectable.text_normal_active = NK_COOKIE(COOKIE_TEXT);
    s->selectable.text_hover_active = NK_COOKIE(COOKIE_TEXT);
    s->selectable.text_pressed_active = NK_COOKIE(COOKIE_TEXT);

    s->combo.normal = nk_style_item_color(NK_COOKIE(COOKIE_CONTROL));
    s->combo.hover = nk_style_item_color(NK_COOKIE(COOKIE_HOVER));
    s->combo.active = nk_style_item_color(NK_COOKIE(COOKIE_HOVER));
    s->combo.border_color = NK_COOKIE(COOKIE_BORDER);
    s->combo.rounding = 6.0f;
    s->combo.content_padding = nk_vec2(6, 4);
    s->combo.label_normal = NK_COOKIE(COOKIE_TEXT);
    s->combo.label_hover = NK_COOKIE(COOKIE_TEXT);
    s->combo.label_active = NK_COOKIE(COOKIE_TEXT);
    s->combo.button = s->button;

    s->scrollh.normal = nk_style_item_hide();
    s->scrollh.hover = nk_style_item_hide();
    s->scrollh.active = nk_style_item_hide();
    s->scrollh.cursor_normal = nk_style_item_color(nk_rgba(255, 255, 255, 60));
    s->scrollh.cursor_hover = nk_style_item_color(nk_rgba(255, 255, 255, 110));
    s->scrollh.cursor_active = nk_style_item_color(nk_rgba(255, 255, 255, 140));
    s->scrollh.rounding = 6.0f;
    s->scrollh.rounding_cursor = 6.0f;
    s->scrollh.border = 0.0f;
    s->scrollh.padding = nk_vec2(2, 2);
    s->scrollv = s->scrollh;

    s->combo.symbol_normal = NK_COOKIE(COOKIE_MUTED);
    s->combo.symbol_hover = NK_COOKIE(COOKIE_TEXT);
    s->combo.symbol_active = NK_COOKIE(COOKIE_TEXT);

    s->window.group_padding = nk_vec2(6, 6);
    s->window.group_border = 1.0f;
    s->window.group_border_color = NK_COOKIE(COOKIE_BORDER);

    s->window.popup_padding = nk_vec2(6, 6);
    s->window.popup_border = 1.0f;
    s->window.combo_padding = nk_vec2(6, 4);
    s->window.combo_border = 1.0f;
    s->window.contextual_padding = nk_vec2(4, 4);
    s->window.contextual_border = 1.0f;
    s->window.menu_padding = nk_vec2(4, 4);
    s->window.menu_border = 1.0f;
    s->window.tooltip_padding = nk_vec2(6, 4);
    s->window.tooltip_border = 1.0f;
    s->window.scrollbar_size = nk_vec2(9, 9);
    s->window.min_row_height_padding = 6.0f;
    s->property.normal = nk_style_item_color(NK_COOKIE(COOKIE_CONTROL));
    s->property.hover = nk_style_item_color(NK_COOKIE(COOKIE_HOVER));
    s->property.active = nk_style_item_color(NK_COOKIE(COOKIE_HOVER));
    s->property.border_color = NK_COOKIE(COOKIE_BORDER);
    s->property.rounding = 6.0f;
    s->property.edit.normal = nk_style_item_color(nk_rgba(0, 0, 0, 0));
    s->property.edit.hover = nk_style_item_color(nk_rgba(0, 0, 0, 0));
    s->property.edit.active = nk_style_item_color(nk_rgba(0, 0, 0, 0));
    s->selectable.padding = nk_vec2(8, 2);

    s->window.header.normal = nk_style_item_color(NK_COOKIE(COOKIE_SURFACE));
    s->window.header.hover = nk_style_item_color(NK_COOKIE(COOKIE_SURFACE));
    s->window.header.active = nk_style_item_color(NK_COOKIE(COOKIE_SURFACE));
    s->window.header.label_normal = NK_COOKIE(COOKIE_TEXT);
    s->window.header.label_hover = NK_COOKIE(COOKIE_TEXT);
    s->window.header.label_active = NK_COOKIE(COOKIE_TEXT);
    s->window.header.padding = nk_vec2(8, 6);
    s->window.header.label_padding = nk_vec2(4, 2);
    s->window.header.close_button = s->button;
    s->window.header.minimize_button = s->button;

    s->contextual_button.normal = nk_style_item_color(NK_COOKIE(COOKIE_SURFACE));
    s->contextual_button.hover = nk_style_item_color(NK_COOKIE(COOKIE_CONTROL));
    s->contextual_button.active = nk_style_item_color(NK_COOKIE(COOKIE_SELECTED));
    s->contextual_button.border_color = NK_COOKIE(COOKIE_BORDER);
    s->contextual_button.text_normal = NK_COOKIE(COOKIE_TEXT);
    s->contextual_button.text_hover = NK_COOKIE(COOKIE_TEXT);
    s->contextual_button.text_active = NK_COOKIE(COOKIE_TEXT);
    s->contextual_button.rounding = 6.0f;
    s->contextual_button.border = 0.0f;
    s->contextual_button.padding = nk_vec2(6, 4);

    s->menu_button = s->contextual_button;

    nh->close_req = 0;
    nh->first_frame = 1;
    return nh;
}

static nk_harp_t *nk_harp_init_surface(const char *title, int x, int y, int w, int h,
                                      const char *font_path, bool desktop)
{
    return nk_harp_init_surface_ex(title, x, y, w, h, font_path, desktop, 0, 0);
}

static nk_harp_t *nk_harp_init(const char *title, int x, int y, int w, int h,
                               const char *font_path)
{
    return nk_harp_init_surface(title, x, y, w, h, font_path, false);
}

static void nk_harp_feed_events(nk_harp_t *nh)
{
    nk_input_begin(&nh->ctx);
    nk_input_key(&nh->ctx, NK_KEY_TEXT_SELECT_ALL, 0);
    nk_input_key(&nh->ctx, NK_KEY_TEXT_LINE_START, 0);
    nk_input_key(&nh->ctx, NK_KEY_TEXT_LINE_END, 0);
    nk_input_key(&nh->ctx, NK_KEY_DEL, 0);
    if (nh->win->session) {
        nk_input_key(&nh->ctx, NK_KEY_COPY, 0);
        nk_input_key(&nh->ctx, NK_KEY_CUT, 0);
        nk_input_key(&nh->ctx, NK_KEY_PASTE, 0);
    }
    nh->had_event = 0;
    nh->scroll_page = 0;
    harp_event_t ev;
    while (harp_poll_event(nh->win, &ev))
    {
        nh->had_event = 1;
        if (ev.type == HARP_EVENT_CLOSE_REQ)
        {
            nh->close_req = 1;
        }
        else if (ev.type == HARP_EVENT_RESIZE && nh->win->surface_w &&
                 ev.w > 0 && ev.h > 0 && ev.w <= nh->win->surface_w && ev.h <= nh->win->surface_h)
        {
            nh->win->w = ev.w;
            nh->win->h = ev.h;
        }
        else if (ev.type == HARP_EVENT_MOUSE_MOVE)
        {
            nk_input_motion(&nh->ctx, ev.x, ev.y);
        }
        else if (ev.type == HARP_EVENT_MOUSE_WHEEL)
        {
            nk_input_scroll(&nh->ctx, nk_vec2(0.0f, (float)ev.value));
        }
        else if (ev.type == HARP_EVENT_MOUSE_BUTTON)
        {
            int down = (ev.value != 0);
            if (ev.code == BTN_LEFT)
                nk_input_button(&nh->ctx, NK_BUTTON_LEFT, ev.x, ev.y, down);
            else if (ev.code == BTN_RIGHT)
                nk_input_button(&nh->ctx, NK_BUTTON_RIGHT, ev.x, ev.y, down);
            else if (ev.code == BTN_MIDDLE)
                nk_input_button(&nh->ctx, NK_BUTTON_MIDDLE, ev.x, ev.y, down);
        }
        else if (ev.type == HARP_EVENT_KEY && ev.value != 0)
        {
            int k = ev.key;
            if (ev.code == KEY_PAGEUP || ev.code == KEY_PAGEDOWN)
                nh->scroll_page += ev.code == KEY_PAGEUP ? -1 : 1;
            else if ((ev.modifiers & HARP_MOD_CTRL) && ev.code == KEY_A)
                nk_input_key(&nh->ctx, NK_KEY_TEXT_SELECT_ALL, 1);
            else if (ev.code == KEY_HOME)
                nk_input_key(&nh->ctx, NK_KEY_TEXT_LINE_START, 1);
            else if (ev.code == KEY_END)
                nk_input_key(&nh->ctx, NK_KEY_TEXT_LINE_END, 1);
            else if (ev.code == KEY_DELETE)
                nk_input_key(&nh->ctx, NK_KEY_DEL, 1);
            else if (nh->win->session && (ev.modifiers & HARP_MOD_CTRL) && ev.code == KEY_C)
                nk_input_key(&nh->ctx, NK_KEY_COPY, 1);
            else if (nh->win->session && (ev.modifiers & HARP_MOD_CTRL) && ev.code == KEY_X)
                nk_input_key(&nh->ctx, NK_KEY_CUT, 1);
            else if (nh->win->session && (ev.modifiers & HARP_MOD_CTRL) && ev.code == KEY_V)
                nk_input_key(&nh->ctx, NK_KEY_PASTE, 1);
            else if (k == '\b')
                nk_input_key(&nh->ctx, NK_KEY_BACKSPACE, 1);
            else if (k == '\n' || k == '\r')
                nk_input_key(&nh->ctx, NK_KEY_ENTER, 1);
            else if (k == KEY_ARROW_LEFT)
                nk_input_key(&nh->ctx, NK_KEY_LEFT, 1);
            else if (k == KEY_ARROW_RIGHT)
                nk_input_key(&nh->ctx, NK_KEY_RIGHT, 1);
            else if (k == KEY_ARROW_UP)
                nk_input_key(&nh->ctx, NK_KEY_UP, 1);
            else if (k == KEY_ARROW_DOWN)
                nk_input_key(&nh->ctx, NK_KEY_DOWN, 1);
            else if (k >= 0x20 && k != 0x7f && k <= 0x10ffff)
                nk_input_unicode(&nh->ctx, (nk_rune)k);
        }
    }
    nk_input_end(&nh->ctx);

    if (!nh->had_event)
    {
        struct timespec idle_ts = {0, 8000000};
        nanosleep(&idle_ts, NULL);
    }
}

static void nk_harp_request_redraw(nk_harp_t *nh)
{
    if (nh)
        nh->force_redraw = 1;
}

static void nk_harp_free(nk_harp_t *nh)
{
    if (!nh)
        return;
    nk_free(&nh->ctx);
    font_free(nh->font);
    harp_close(nh->win);
    free(nh->backbuf);
    free(nh);
    g_nh = NULL;
}
