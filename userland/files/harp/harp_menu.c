/**
 * 
 * @file : harp_menu.c
 * @brief : Harp app menu - custom frosted panel with app grid, analog clock and power controls.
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
#include "../../include/cookie_locale.h"
#include "../../include/kesh_utf8.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "harp_menu.h"
#include "harp_draw.h"
#include "harp_anim.h"
#include "harp_wm.h"
#include "../../include/cookie_theme.h"
#include "../../userlib.h"

#define MENU_PAD 16
#define ROW_H 36
#define ROW_CONTENT_H 32
#define APP_ICON_SIZE 26
#define SIDE_W 154
#define PANEL_R 10
#define POWER_TOP 206

typedef struct {
    int x, y, w, h;
    int list_x, list_y, list_w, list_h;
    int side_x;
} layout_t;

typedef struct {
    int x, y, w, h;
} menu_box_t;

static int opened;
static int session_mode;
static int first_row;
static int selected;
static int hovered;
static int confirmed_power;
static int launch_request = -1;
static int online;
static unsigned poll_tick;
static char query[48];
static int matches[MAX_LAUNCH_APPS];
static int match_count;

static layout_t menu_layout(void)
{
    int bottom = dash_area_top() - 8;
    int w = (int)SCR_W - DASH_MARGIN * 2;
    if (w > 520) w = 520;
    int h = bottom - 12;
    if (h > 456) h = 456;
    int x = DASH_MARGIN, y = bottom - h;
    int side_x = x + w - MENU_PAD - SIDE_W;
    return (layout_t){x, y, w, h, x + MENU_PAD, y + 114,
                      side_x - x - MENU_PAD * 2, h - 128, side_x};
}

static int contains(menu_box_t b, int x, int y)
{
    return x >= b.x && y >= b.y && x < b.x + b.w && y < b.y + b.h;
}

static menu_box_t shortcut(const layout_t *l, int action)
{
    int y;
    if (action == MENU_SETTINGS) y = 38;
    else if (action == MENU_ABOUT) y = 76;
    else if (action == MENU_LOCK) y = 114;
    else if (action == MENU_SWITCH_USER) y = 150;
    else if (action == MENU_SIGN_OUT) y = 186;
    else if (action == MENU_SHUTDOWN) y = POWER_TOP + (session_mode ? 24 : 0);
    else y = POWER_TOP + (session_mode ? 24 : 0) + 38;
    return (menu_box_t){l->side_x, l->y + y, SIDE_W, 32};
}

void menu_set_session_mode(int enabled) { session_mode = enabled; }

static int visible_rows(const layout_t *l)
{
    int rows = l->list_h / ROW_H;
    return rows > 0 ? rows : 1;
}

static void redraw_menu(void)
{
    layout_t l = menu_layout();
    damage_rect(l.x - 1, l.y - 1, l.w + 2, l.h + 2);
}

static int includes_query(const char *text)
{
    if (!query[0])
        return 1;
    while (*text) {
        const char *candidate = text;
        const char *match = query;
        while (*match && *candidate &&
               kesh_utf8_lower(kesh_utf8_next(&candidate)) == kesh_utf8_lower(kesh_utf8_next(&match))) {
            if (!*match)
                return 1;
        }
        kesh_utf8_next(&text);
    }
    return 0;
}

static void filter_apps(void)
{
    match_count = 0;
    for (int i = 0; i < launcher_app_count; i++) {
        const launcher_app_t *app = &launcher_apps[i];
        const char *basename = strrchr(app->path, '/');
        if (includes_query(app->name) || includes_query(cookie_tr(app->name)) || includes_query(app->label) ||
            includes_query(basename ? basename + 1 : app->path))
            matches[match_count++] = i;
    }
    first_row = 0;
    selected = query[0] && match_count ? 0 : -1;
    hovered = MENU_NONE;
}

void menu_reload_apps(void)
{
    if (!opened) return;
    filter_apps();
    redraw_menu();
}

static void damage_start(void)
{
    int x, y, w;
    start_dash_layout(&x, &y, &w);
    damage_rect(x, y, w, DASH_H);
}

int menu_is_open(void) { return opened; }
int menu_is_visible(void) { return opened; }

void menu_open(void)
{
    if (opened) return;
    opened = 1;
    query[0] = 0;
    confirmed_power = MENU_NONE;
    launch_request = -1;
    filter_apps();
    redraw_menu();
    damage_start();
}

void menu_close(void)
{
    if (!opened) return;
    opened = 0;
    redraw_menu();
    damage_start();
}

void menu_toggle(void)
{
    if (opened) menu_close();
    else menu_open();
}

void menu_scroll_by(int notches)
{
    if (!opened) return;
    layout_t l = menu_layout();
    int max = match_count - visible_rows(&l);
    first_row -= notches * 2;
    if (first_row > max) first_row = max;
    if (first_row < 0) first_row = 0;
    hovered = MENU_NONE;
    redraw_menu();
}

void menu_key(int key)
{
    if (!opened) return;
    if (key == KEY_ARROW_UP || key == KEY_ARROW_DOWN) {
        if (!match_count) return;
        selected += key == KEY_ARROW_UP ? -1 : 1;
        if (selected < 0) selected = 0;
        if (selected >= match_count) selected = match_count - 1;
        layout_t l = menu_layout();
        int rows = visible_rows(&l);
        if (selected < first_row) first_row = selected;
        if (selected >= first_row + rows) first_row = selected - rows + 1;
        confirmed_power = MENU_NONE;
        redraw_menu();
        return;
    }
    size_t n = strlen(query);
    if (key == '\n' || key == '\r') {
        if (selected >= 0 && selected < match_count)
            launch_request = matches[selected];
        return;
    }
    if ((key == '\b' || key == 127) && n)
        kesh_utf8_backspace(query);
    else if (key < 32 || key == 127 || !kesh_utf8_append(query, sizeof(query), key))
        return;
    filter_apps();
    confirmed_power = MENU_NONE;
    redraw_menu();
}

int menu_take_launch(void)
{
    int result = launch_request;
    launch_request = -1;
    return result;
}

static int menu_item_at(const layout_t *l, int x, int y)
{
    static const int shortcuts[] = {MENU_SETTINGS, MENU_ABOUT, MENU_SHUTDOWN, MENU_RESTART,
                                    MENU_LOCK, MENU_SWITCH_USER, MENU_SIGN_OUT};
    for (unsigned i = 0; i < sizeof(shortcuts) / sizeof(shortcuts[0]); i++)
        if ((session_mode || shortcuts[i] < MENU_LOCK) && contains(shortcut(l, shortcuts[i]), x, y))
            return shortcuts[i];
    menu_box_t list = {l->list_x, l->list_y, l->list_w, visible_rows(l) * ROW_H};
    if (contains(list, x, y)) {
        int row = first_row + (y - l->list_y) / ROW_H;
        if (row < match_count) return -row - 1;
    }
    return MENU_NONE;
}

int menu_app_at(int x, int y)
{
    if (!opened)
        return -1;
    layout_t bounds = menu_layout();
    int item = menu_item_at(&bounds, x, y);
    return item < 0 ? matches[-item - 1] : -1;
}

void menu_hover(int x, int y)
{
    if (!opened) return;
    layout_t l = menu_layout();
    int target = menu_item_at(&l, x, y);
    if (target != hovered) {
        hovered = target;
        redraw_menu();
    }
}

int menu_click(int x, int y, int *app_idx)
{
    if (!opened) return MENU_NONE;
    layout_t l = menu_layout();
    if (!contains((menu_box_t){l.x, l.y, l.w, l.h}, x, y)) return MENU_OUTSIDE;
    int action = menu_item_at(&l, x, y);
    if (action == MENU_SHUTDOWN || action == MENU_RESTART) {
        if (confirmed_power == action) return action;
        confirmed_power = action;
        redraw_menu();
        return MENU_INSIDE;
    }
    if (confirmed_power != MENU_NONE) {
        confirmed_power = MENU_NONE;
        redraw_menu();
    }
    if (action < 0) {
        *app_idx = matches[-action - 1];
        return MENU_LAUNCH;
    }
    if (action == MENU_SETTINGS || action == MENU_ABOUT || action >= MENU_LOCK) return action;
    return MENU_INSIDE;
}

int menu_network_online(void) { return online; }

void menu_tick_second(void)
{
    if (poll_tick++ % 3 != 0) return;
    zen_powerinfo_t info = {0};
    int connected = zen_powerinfo(&info) == 0 && (info.flags & ZEN_POWER_NET);
    if (connected != online) {
        online = connected;
        if (opened) redraw_menu();
    }
}

static void menu_label(int x, int y, int h, int size, uint32_t color, const char *text)
{
    bb_text_at(x, text_baseline(y, h, size), size, color, text);
}

static void draw_shortcut(const layout_t *l, int action, const char *label, const img_t *icon)
{
    menu_box_t b = shortcut(l, action);
    int pending = action == confirmed_power;
    uint32_t fill = pending ? COOKIE_DANGER : hovered == action ? COOKIE_HOVER : COOKIE_CONTROL;
    bb_rrect_a(b.x, b.y, b.w, b.h, 6, COOKIE_OPAQUE(fill), ROUND_ALL);
    if (icon) img_blit_mask(icon, b.x + 10, b.y + (b.h - 16) / 2, 16, COOKIE_ACCENT, 255);
    menu_label(b.x + (icon ? 34 : 10), b.y, b.h, 13, COOKIE_TEXT, label);
}

static void draw_app_list(const layout_t *l)
{
    int rows = visible_rows(l);
    for (int i = first_row; i < match_count && i < first_row + rows; i++) {
        int x = l->list_x, y = l->list_y + (i - first_row) * ROW_H + (ROW_H - ROW_CONTENT_H) / 2;
        int ix = x + 6, iy = y + (ROW_CONTENT_H - APP_ICON_SIZE) / 2;
        launcher_app_t *app = &launcher_apps[matches[i]];
        if (i == selected || hovered == -i - 1)
            bb_rrect_a(x, y, l->list_w, ROW_CONTENT_H, 6,
                       COOKIE_OPAQUE(i == selected ? COOKIE_SELECTED : COOKIE_HOVER), ROUND_ALL);
        if (app->icon_menu) img_blit((const img_t *)app->icon_menu, ix, iy, APP_ICON_SIZE, 255);
        else {
            bb_rrect_a(ix, iy, APP_ICON_SIZE, APP_ICON_SIZE, 6, COOKIE_OPAQUE(app->color), ROUND_ALL);
            menu_label(ix + (APP_ICON_SIZE - text_w_sz(app->label, 10)) / 2,
                       iy, APP_ICON_SIZE, 10, COOKIE_TEXT, app->label);
        }
        char display[64];
        fit_text(display, sizeof(display), cookie_tr(app->name), l->list_w - 55, 14);
        menu_label(x + 42, y, ROW_CONTENT_H, 14, COOKIE_TEXT, display);
    }
    if (!match_count)
        menu_label(l->list_x + 6, l->list_y + 6, 26, 14, COOKIE_MUTED, cookie_tr("No matching applications"));
    if (match_count > rows) {
        int h = rows * ROW_H;
        int thumb = h * rows / match_count;
        if (thumb < 12) thumb = 12;
        int y = l->list_y + first_row * (h - thumb) / (match_count - rows);
        bb_rrect_a(l->list_x + l->list_w - 3, y, 3, thumb, 1, COOKIE_OPAQUE(COOKIE_ACCENT), ROUND_ALL);
    }
}

void menu_draw(void)
{
    if (!opened) return;
    layout_t l = menu_layout();
    if (!clip_hit(l.x, l.y, l.w, l.h)) return;
    bb_rrect_a(l.x, l.y, l.w, l.h, PANEL_R, COOKIE_OPAQUE(COOKIE_SURFACE), ROUND_ALL);
    bb_rrect_ring(l.x, l.y, l.w, l.h, PANEL_R, COOKIE_OPAQUE(COOKIE_BORDER));
    menu_label(l.list_x, l.y + 13, 24, 20, COOKIE_TEXT, cookie_tr("Applications"));
    bb_rrect_a(l.list_x, l.y + 49, l.list_w, 36, 6, COOKIE_OPAQUE(COOKIE_CANVAS), ROUND_ALL);
    bb_rrect_ring(l.list_x, l.y + 49, l.list_w, 36, 6, COOKIE_OPAQUE(query[0] ? COOKIE_ACCENT : COOKIE_BORDER));
    bb_ring_a(l.list_x + 16, l.y + 65, 4.5f, 1.3f, COOKIE_OPAQUE(COOKIE_MUTED));
    bb_line_a(l.list_x + 19, l.y + 68, l.list_x + 23, l.y + 72, 1.3f, COOKIE_OPAQUE(COOKIE_MUTED));
    char search[64];
    fit_text(search, sizeof(search), query[0] ? query : cookie_tr("Type to search"), l.list_w - 45, 14);
    menu_label(l.list_x + 32, l.y + 49, 36, 14, query[0] ? COOKIE_TEXT : COOKIE_MUTED, search);
    menu_label(l.list_x + 4, l.y + 90, 18, 11, COOKIE_MUTED, query[0] ? cookie_tr("Search results") : cookie_tr("All applications"));

    bb_rect_a(l.side_x - 8, l.y + 16, 1, l.h - 32, COOKIE_OPAQUE(COOKIE_BORDER));
    menu_label(l.side_x + 3, l.y + 12, 20, 11, COOKIE_ACCENT, cookie_tr("SYSTEM"));
    draw_shortcut(&l, MENU_SETTINGS, cookie_tr("Settings"), NULL);
    draw_shortcut(&l, MENU_ABOUT, cookie_tr("About this system"), NULL);
    bb_circle_a(l.side_x + 8, l.y + 132, 3.0f, COOKIE_OPAQUE(online ? COOKIE_ACCENT : COOKIE_MUTED));
    menu_label(l.side_x + 20, l.y + 122, 20, 13, COOKIE_MUTED, online ? cookie_tr("Network online") : cookie_tr("Network offline"));
    menu_label(l.side_x + 3, l.y + POWER_TOP - 25, 20, 11, COOKIE_ACCENT, cookie_tr("POWER"));
    if (session_mode) {
        draw_shortcut(&l, MENU_LOCK, cookie_tr("Lock"), NULL);
        draw_shortcut(&l, MENU_SWITCH_USER, cookie_tr("Switch user"), NULL);
        draw_shortcut(&l, MENU_SIGN_OUT, cookie_tr("Sign out"), NULL);
    }
    draw_shortcut(&l, MENU_SHUTDOWN, confirmed_power == MENU_SHUTDOWN ? cookie_tr("Confirm shut down") : cookie_tr("Shut down"), draw_icon_power());
    draw_shortcut(&l, MENU_RESTART, confirmed_power == MENU_RESTART ? cookie_tr("Confirm restart") : cookie_tr("Restart"), draw_icon_restart());
    draw_app_list(&l);
}
