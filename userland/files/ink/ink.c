#define COOKIE_LOCALE_DEFINE
#include "../../include/cookie_locale.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include "../../userlib.h"
#include "nk_harp.h"

#define WIN_W     656
#define WIN_H     548
#define CANVAS_W  620
#define CANVAS_H  440

static uint32_t canvas[CANVAS_H][CANVAS_W];
static uint32_t cur_color = COOKIE_TEXT;
static float    brush = 5.0f;

static const uint32_t palette[8] = {
    0xF1EBE3, 0x19191B, 0xCD7069, 0x719BC7,
    0x90AE81, 0xE9B377, 0xAE8CAD, 0xB87557
};

static inline uint32_t blend_rgb(uint32_t dst, uint32_t src_rgb, int a)
{
    if (a <= 0) return dst;
    if (a >= 255) return 0xFF000000u | src_rgb;
    uint32_t dr = (dst >> 16) & 0xFF, dg = (dst >> 8) & 0xFF, db = dst & 0xFF;
    uint32_t sr = (src_rgb >> 16) & 0xFF, sg = (src_rgb >> 8) & 0xFF, sb = src_rgb & 0xFF;
    uint32_t r = (sr * (uint32_t)a + dr * (uint32_t)(255 - a)) / 255;
    uint32_t g = (sg * (uint32_t)a + dg * (uint32_t)(255 - a)) / 255;
    uint32_t b = (sb * (uint32_t)a + db * (uint32_t)(255 - a)) / 255;
    return 0xFF000000u | (r << 16) | (g << 8) | b;
}

static void paint_dab(float cx, float cy)
{
    float edge0 = brush - 1.0f;
    float edge1 = brush + 0.75f;
    int ix0 = (int)(cx - edge1) - 1, ix1 = (int)(cx + edge1) + 1;
    int iy0 = (int)(cy - edge1) - 1, iy1 = (int)(cy + edge1) + 1;
    for (int y = iy0; y <= iy1; y++) {
        if (y < 0 || y >= CANVAS_H) continue;
        for (int x = ix0; x <= ix1; x++) {
            if (x < 0 || x >= CANVAS_W) continue;
            float dx = (float)x + 0.5f - cx, dy = (float)y + 0.5f - cy;
            float d = sqrtf(dx * dx + dy * dy);
            if (d >= edge1) continue;
            float t = d <= edge0 ? 1.0f : 1.0f - (d - edge0) / (edge1 - edge0);
            t = t * t * (3.0f - 2.0f * t);
            canvas[y][x] = blend_rgb(canvas[y][x], cur_color, (int)(t * 255.0f));
        }
    }
}

static void paint_stroke(float x0, float y0, float x1, float y1)
{
    float dx = x1 - x0, dy = y1 - y0;
    float dist = sqrtf(dx * dx + dy * dy);
    int steps = (int)(dist / (brush * 0.33f)) + 1;
    for (int i = 0; i <= steps; i++) {
        float t = (float)i / (float)steps;
        paint_dab(x0 + dx * t, y0 + dy * t);
    }
}

int main(int argc, char **argv)
{
    cookie_locale_init();
    (void)argc; (void)argv;
	if (!harp_online()) {
        fprintf(stderr, "%s: WM unreachable.\n", argv[0]);
		return -1;
	}

    float prev_x = 0, prev_y = 0;
    int   was_down = 0;
    const uint32_t bg_col = COOKIE_OPAQUE(COOKIE_CANVAS);
    struct nk_rect canvas_area = {0};

    nk_harp_t *nh = nk_harp_init(cookie_tr("Ink"), 90, 60, WIN_W, WIN_H,
                                  "/lib/fonts/default.ttf");
    if (!nh) return 1;

    for (int y = 0; y < CANVAS_H; y++)
        for (int x = 0; x < CANVAS_W; x++)
            canvas[y][x] = bg_col;

    while (!nh->close_req) {
        nk_harp_feed_events(nh);

        if (nk_begin(&nh->ctx, "Ink",
            nk_rect(0, 0, WIN_W, WIN_H),
            NK_WINDOW_BORDER | NK_WINDOW_NO_SCROLLBAR)) {

            nk_layout_row_begin(&nh->ctx, NK_STATIC, 26, 9);
            for (int i = 0; i < 8; i++) {
                nk_layout_row_push(&nh->ctx, 26);
                struct nk_color c;
                c.a = 255;
                c.r = (palette[i] >> 16) & 0xFF;
                c.g = (palette[i] >> 8) & 0xFF;
                c.b = palette[i] & 0xFF;
                struct nk_style_button swatch = nh->ctx.style.button;
                swatch.normal = swatch.hover = swatch.active = nk_style_item_color(c);
                swatch.text_normal = swatch.text_hover = swatch.text_active =
                    NK_COOKIE(i == 1 ? COOKIE_TEXT : COOKIE_CANVAS);
                if (nk_button_label_styled(&nh->ctx, &swatch, cur_color == palette[i] ? "*" : ""))
                    cur_color = palette[i];
            }
            nk_layout_row_push(&nh->ctx, 80);
            if (nk_button_label(&nh->ctx, cookie_tr("Clear"))) {
                for (int y = 0; y < CANVAS_H; y++)
                    for (int x = 0; x < CANVAS_W; x++)
                        canvas[y][x] = bg_col;
                nk_harp_request_redraw(nh);
            }
            nk_layout_row_end(&nh->ctx);

            nk_layout_row_dynamic(&nh->ctx, 24, 3);
            if (nk_option_label(&nh->ctx, cookie_tr("Small"), brush == 2.5f))  brush = 2.5f;
            if (nk_option_label(&nh->ctx, cookie_tr("Medium"), brush == 5.0f)) brush = 5.0f;
            if (nk_option_label(&nh->ctx, cookie_tr("Large"), brush == 9.0f))  brush = 9.0f;

            nk_layout_row_dynamic(&nh->ctx, 4, 1);
            nk_spacing(&nh->ctx, 1);

            nk_layout_row_static(&nh->ctx, CANVAS_H, CANVAS_W, 1);
            if (nk_widget(&canvas_area, &nh->ctx) != NK_WIDGET_INVALID) {
                struct nk_rect frame = nk_rect(canvas_area.x - 1, canvas_area.y - 1,
                                               canvas_area.w + 2, canvas_area.h + 2);
                nk_stroke_rect(nk_window_get_canvas(&nh->ctx), frame, 0, 1, NK_COOKIE(COOKIE_BORDER));
            }
        }
        nk_end(&nh->ctx);

        if (nk_input_is_mouse_down(&nh->ctx.input, NK_BUTTON_LEFT) && nh->win->focused &&
            nk_input_is_mouse_hovering_rect(&nh->ctx.input, canvas_area)) {
            float mx = nh->ctx.input.mouse.pos.x - canvas_area.x;
            float my = nh->ctx.input.mouse.pos.y - canvas_area.y;
            if (!was_down || mx != prev_x || my != prev_y) {
                if (was_down)
                    paint_stroke(prev_x, prev_y, mx, my);
                else
                    paint_dab(mx, my);
                nk_harp_request_redraw(nh);
                prev_x = mx;
                prev_y = my;
            }
            was_down = 1;
        } else {
            was_down = 0;
        }

        nk_harp_render(nh);

        if (nh->need_flush && canvas_area.w >= CANVAS_W &&
            canvas_area.x >= 0 && canvas_area.x + CANVAS_W <= nh->win->w &&
            canvas_area.y >= 0 && canvas_area.y + CANVAS_H <= nh->win->h) {
            for (int y = 0; y < CANVAS_H; y++) {
                uint32_t *dst = nh->win->buf + ((int)canvas_area.y + y) * nh->win->w + (int)canvas_area.x;
                memcpy(dst, canvas[y], CANVAS_W * sizeof(uint32_t));
            }
        }

        nk_harp_flush(nh);
    }
    nk_harp_free(nh);
    return 0;
}