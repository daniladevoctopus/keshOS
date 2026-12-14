/**
 * 
 * @file : harp_wm.c
 * @brief : Harp window manager - Z-order, focus, dirty regions, and dash layout.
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

#include "harp_wm.h"
#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include "harp_anim.h"
#include "harp_draw.h"


window_t windows[MAX_WINDOWS];
int      zstack[MAX_WINDOWS];
int      zcount      = 0;
int      focused_win = -1;
int      desktop_index = -1;
struct harp_desktop_popup desktop_popup;
int      captured_win = -1;
int      drag_win    = -1;
int      drag_start_x, drag_start_y;
int      drag_base_x, drag_base_y;
int      dragging    = 0;
int      dock_idx[MAX_LAUNCH_APPS];
int      dock_count  = 0;
launcher_app_t launcher_apps[MAX_LAUNCH_APPS];
int launcher_app_count = 0;

uint32_t SCR_W, SCR_H;

void wm_init(void)
{
    memset(windows, 0, sizeof(windows));
    zcount = 0;
    focused_win = -1;
    desktop_index = -1;
    desktop_popup = (struct harp_desktop_popup){0};
    drag_win = -1;
    dragging = 0;
}

void z_remove(int i)
{
    for (int j = 0; j < zcount; j++) {
        if (zstack[j] != i) continue;
        for (int k = j; k < zcount - 1; k++)
            zstack[k] = zstack[k + 1];
        zcount--;
        return;
    }
}

void z_raise(int i)
{
    z_remove(i);
    if (zcount < MAX_WINDOWS)
        zstack[zcount++] = i;
}

int z_top(void)
{
    for (int i = zcount - 1; i >= 0; i--)
        if (windows[zstack[i]].active && !windows[zstack[i]].minimized)
            return zstack[i];
    return -1;
}

int send_window_event(window_t *w, const harp_event_t *ev)
{
    if (!w || !w->active || !ev) return -1;
    if (w->session) {
        struct harp_session_event event;
        memcpy(&event, ev, sizeof(event));
        return (int)zen_harp_session(HS_INPUT, w->pid, (uint64_t)&event, 0);
    }
    return w->evsock ? socket_write(w->evsock, ev, sizeof(*ev)) : -1;
}

void mark_window_dirty(window_t *w, int x, int y, int w_dirty, int h_dirty)
{
    if (!w || !w->active || w_dirty <= 0 || h_dirty <= 0)
        return;

    if (x < 0) {
        w_dirty += x;
        x = 0;
    }
    if (y < 0) {
        h_dirty += y;
        y = 0;
    }
    if (x + w_dirty > w->w)
        w_dirty = w->w - x;
    if (y + h_dirty > w->h)
        h_dirty = w->h - y;
    if (w_dirty <= 0 || h_dirty <= 0)
        return;

    if (!w->dirty_valid) {
        w->dirty_valid = 1;
        w->dirty_x = x;
        w->dirty_y = y;
        w->dirty_w = w_dirty;
        w->dirty_h = h_dirty;
        return;
    }

    int x0 = w->dirty_x < x ? w->dirty_x : x;
    int y0 = w->dirty_y < y ? w->dirty_y : y;
    int x1 = w->dirty_x + w->dirty_w;
    int y1 = w->dirty_y + w->dirty_h;
    int nx1 = x + w_dirty;
    int ny1 = y + h_dirty;
    if (nx1 > x1) x1 = nx1;
    if (ny1 > y1) y1 = ny1;
    w->dirty_x = x0;
    w->dirty_y = y0;
    w->dirty_w = x1 - x0;
    w->dirty_h = y1 - y0;
}

void set_focused_window(int idx)
{
    if (idx >= 0 && (!windows[idx].active || windows[idx].minimized))
        idx = -1;
    if (focused_win == idx) return;

    int prev = focused_win;
    focused_win = idx;

    if (captured_win >= 0 && captured_win != idx)
        captured_win = -1;

    if (prev >= 0 && windows[prev].active) {
        harp_event_t ev;
        memset(&ev, 0, sizeof(ev));
        ev.type = HARP_EVENT_BLUR;
        send_window_event(&windows[prev], &ev);
    }
    if (idx >= 0 && windows[idx].active) {
        harp_event_t ev;
        memset(&ev, 0, sizeof(ev));
        ev.type = HARP_EVENT_FOCUS;
        send_window_event(&windows[idx], &ev);
    }
}






void clamp_window(window_t *w)
{
    if (w->w <= 0 || w->h <= 0) return;
    int limit_y = dash_area_top() - (w->h + TITLEBAR_H);
    if (limit_y < 0) limit_y = 0;
    if (w->y > limit_y) w->y = limit_y;
    if (w->y < 0) w->y = 0;
    if (w->x + w->w < 8) w->x = 8 - w->w;
    if (w->x > (int)SCR_W - 8) w->x = (int)SCR_W - 8;
}

void fit_window(window_t *w)
{
    int max_width = (int)SCR_W;
    int max_height = dash_area_top() - TITLEBAR_H;
    if (w->responsive) {
        if (max_width > w->surface_w) max_width = w->surface_w;
        if (max_height > w->surface_h) max_height = w->surface_h;
    }
    if (max_height < 1) max_height = 1;
    if (w->w > max_width) w->w = max_width;
    if (w->h > max_height) w->h = max_height;
    if (w->x < 0) w->x = 0;
    if (w->x > (int)SCR_W - w->w) w->x = (int)SCR_W - w->w;
    clamp_window(w);
}

int win_at(int x, int y)
{
    if (desktop_popup_at(x, y))
        return -1;
    for (int i = zcount - 1; i >= 0; i--) {
        int idx = zstack[i];
        window_t *w = &windows[idx];
        if (!w->active || w->minimized || w->anim_kind) continue;
        if (x >= w->x && x < w->x + w->w &&
            y >= w->y && y < w->y + w->h + TITLEBAR_H)
            return idx;
    }
    return -1;
}

int client_window_at(int x, int y)
{
    if (desktop_popup_at(x, y))
        return desktop_index;
    for (int i = zcount - 1; i >= 0; i--) {
        int idx = zstack[i];
        window_t *w = &windows[idx];
        if (!w->active || w->minimized || w->anim_kind) continue;
        if (x < w->x || x >= w->x + w->w) continue;
        if (y < w->y || y >= w->y + TITLEBAR_H + w->h) continue;
        int cx, cy, width, height;
        window_client_rect(w, &cx, &cy, &width, &height);
        if (x < cx || x >= cx + width || y < cy || y >= cy + height)
            return -1;
        return idx;
    }
    if (desktop_index >= 0 && y >= 0 && y < dash_area_top() && x >= 0 && x < (int)SCR_W)
        return desktop_index;
    return -1;
}

int desktop_popup_at(int x, int y)
{
    return desktop_index >= 0 && x >= desktop_popup.x && x < desktop_popup.x + desktop_popup.w &&
           y >= desktop_popup.y && y < desktop_popup.y + desktop_popup.h;
}

void window_client_rect(const window_t *w, int *x, int *y, int *width, int *height)
{
    *width = w->w;
    *height = w->h;
    if (!w->desktop && !w->responsive && w->surface_w > 0 && w->surface_h > 0) {
        if ((int64_t)w->w * w->surface_h > (int64_t)w->h * w->surface_w)
            *width = w->h * w->surface_w / w->surface_h;
        else
            *height = w->w * w->surface_h / w->surface_w;
    }
    if (*width < 1) *width = 1;
    if (*height < 1) *height = 1;
    *x = w->x + w->ax + (w->w - *width) / 2;
    *y = w->y + w->ay + (w->desktop ? 0 : TITLEBAR_H) + (w->h - *height) / 2;
}

int titlebar_at(int idx, int x, int y)
{
    window_t *w = &windows[idx];
    return (x >= w->x && x < w->x + w->w &&
            y >= w->y && y < w->y + TITLEBAR_H);
}


void send_mouse_event(int idx, uint16_t type, uint16_t code, int32_t value,
                      int x, int y, uint32_t mods)
{
    if (idx < 0 || idx >= MAX_WINDOWS) return;
    window_t *w = &windows[idx];
    if (!w->active || w->minimized) return;
    harp_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.type      = type;
    ev.code      = code;
    ev.value     = value;
    int frame_x, frame_y, width, height;
    window_client_rect(w, &frame_x, &frame_y, &width, &height);
    int rel_x = x - frame_x;
    int rel_y = y - frame_y;
    ev.x = !w->responsive && w->surface_w ? (int32_t)((int64_t)rel_x * w->surface_w / width) : rel_x;
    ev.y = !w->responsive && w->surface_h ? (int32_t)((int64_t)rel_y * w->surface_h / height) : rel_y;
    ev.modifiers = mods;
    send_window_event(w, &ev);
}

void send_mouse_raw_event(int idx, int32_t dx, int32_t dy, uint32_t mods)
{
    if (idx < 0 || idx >= MAX_WINDOWS) return;
    window_t *w = &windows[idx];
    if (!w->active || w->minimized) return;
    if (dx == 0 && dy == 0) return;
    harp_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.type      = HARP_EVENT_MOUSE_RAW_MOVE;
    ev.x         = dx;
    ev.y         = dy;
    ev.modifiers = mods;
    send_window_event(w, &ev);
}

void send_key_event(int idx, uint16_t code, int32_t value, uint32_t mods, int key)
{
    if (idx < 0 || idx >= MAX_WINDOWS) return;
    window_t *w = &windows[idx];
    if (!w->active || w->minimized) return;
    harp_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.type      = HARP_EVENT_KEY;
    ev.code      = code;
    ev.value     = value;
    ev.modifiers = mods;
    ev.key       = key;
    send_window_event(w, &ev);
}

void send_close_req(int idx)
{
    if (idx < 0 || idx >= MAX_WINDOWS) return;
    window_t *w = &windows[idx];
    if (!w->active) return;
    if (w->desktop) {
        free(w->shmbuf);
        memset(w, 0, sizeof(*w));
        desktop_index = -1;
        desktop_popup = (struct harp_desktop_popup){0};
        if (focused_win == idx)
            set_focused_window(z_top());
        damage_all();
        return;
    }
    harp_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = HARP_EVENT_CLOSE_REQ;
    send_window_event(w, &ev);
}

void wm_close_window(int idx)
{
    if (idx < 0 || idx >= MAX_WINDOWS) return;
    window_t *w = &windows[idx];
    if (!w->active) return;
    anim_ghost_spawn(w);
    if (w->session) {
        free(w->shmbuf);
    } else {
        if (w->evsock) socket_close(w->evsock);
        w->evsock = NULL;
        socket_delete(w->evname);
        zen_shm_close(w->shmname);
    }
    w->active  = 0;
    w->dirty_valid = 0;
    w->shmbuf  = NULL;
    if (drag_win == idx) { drag_win = -1; dragging = 0; }
    if (focused_win == idx) focused_win = -1;
    z_remove(idx);
    set_focused_window(z_top());
}





int window_visible(const window_t *w)
{
    return w->active && (!w->minimized || w->anim_kind == ANIM_MIN);
}

int dash_area_top(void)
{
    return (int)SCR_H - DASH_MARGIN - DASH_H;
}

int clock_dash_layout(int *x, int *y, int *w)
{
    if (x) *x = (int)SCR_W - DASH_MARGIN - LEFT_W;
    if (y) *y = dash_area_top();
    if (w) *w = LEFT_W;
    return 1;
}

int tray_item_at(int x, int y)
{
    int left, top;
    clock_dash_layout(&left, &top, NULL);
    int relative = x - left - 4;
    return y >= top && y < top + DASH_H && relative >= 0 && relative < 3 * TRAY_SLOT ?
           relative / TRAY_SLOT : -1;
}

int screenshot_dash_layout(int *x, int *y, int *w)
{
    if (x) *x = (int)SCR_W - DASH_MARGIN - LEFT_W - 38;
    if (y) *y = dash_area_top();
    if (w) *w = 34;
    return 1;
}

int start_dash_layout(int *x, int *y, int *w)
{
    if (x) *x = DASH_MARGIN;
    if (y) *y = dash_area_top();
    if (w) *w = 48;
    return 1;
}

int pinned_visible_count(void)
{
    int start_w, capture_x;
    start_dash_layout(NULL, NULL, &start_w);
    screenshot_dash_layout(&capture_x, NULL, NULL);
    int room = capture_x - DASH_MARGIN - start_w - BTN_W - DASH_GAP * 3 - LAUNCH_PAD * 2;
    int slots = room > 0 ? room / (LAUNCH_ICON + LAUNCH_GAP) : 0;
    return slots < dock_count ? slots : dock_count;
}

int launcher_dash_layout(int *x, int *y, int *w)
{
    int count = pinned_visible_count();
    if (count <= 0) return 0;
    int sx, sw;
    start_dash_layout(&sx, NULL, &sw);
    if (x) *x = sx + sw + DASH_GAP;
    if (y) *y = dash_area_top();
    if (w) *w = LAUNCH_PAD * 2 + count * LAUNCH_ICON + (count - 1) * LAUNCH_GAP;
    return 1;
}

int running_dash_layout(int *x, int *y, int *w, int *visible_count)
{
    int active_count = 0;
    for (int i = 0; i < MAX_WINDOWS; i++)
        if (windows[i].active && !windows[i].desktop) active_count++;
    if (y) *y = dash_area_top();
    int sx = 0, sw = 0, lx = 0, lw = 0;
    start_dash_layout(&sx, NULL, &sw);
    int left_limit = sx + sw + DASH_GAP;
    if (launcher_dash_layout(&lx, NULL, &lw)) left_limit = lx + lw + DASH_GAP;
    int capture_x;
    screenshot_dash_layout(&capture_x, NULL, NULL);
    int right_limit = capture_x - DASH_GAP;
    int available = right_limit - left_limit;
    if (active_count == 0 || available < DASH_PAD * 2 + BTN_MIN_W) {
        if (x) *x = left_limit;
        if (w) *w = 0;
        if (visible_count) *visible_count = 0;
        return 0;
    }
    int usable = available - DASH_PAD * 2;
    int max_visible = (usable + BTN_GAP) / (BTN_MIN_W + BTN_GAP);
    if (max_visible > active_count) max_visible = active_count;
    int step = (usable + BTN_GAP) / max_visible;
    if (step > BTN_W + BTN_GAP) step = BTN_W + BTN_GAP;
    if (x) *x = left_limit;
    if (w) *w = DASH_PAD * 2 + max_visible * step - BTN_GAP;
    if (visible_count) *visible_count = max_visible;
    return 1;
}

int running_dash_window_at_slot(int slot, int visible)
{
    int focused_slot = 0;
    if (slot == visible - 1 && focused_win >= 0 && windows[focused_win].active && !windows[focused_win].desktop) {
        for (int i = 0; i < focused_win; i++)
            if (windows[i].active && !windows[i].desktop) focused_slot++;
        if (focused_slot >= visible) return focused_win;
    }
    for (int i = 0; i < MAX_WINDOWS; i++)
        if (windows[i].active && !windows[i].desktop && slot-- == 0) return i;
    return -1;
}

int running_dash_button_width(int total, int visible)
{
    return (total - DASH_PAD * 2 + BTN_GAP) / visible - BTN_GAP;
}

int dash_btn_at(int x, int y)
{
    int rx = 0, ry = 0, total_w = 0, visible = 0;
    if (!running_dash_layout(&rx, &ry, &total_w, &visible)) return -1;
    if (x < rx + DASH_PAD || x >= rx + total_w - DASH_PAD || y < ry || y >= ry + DASH_H) return -1;
    int width = running_dash_button_width(total_w, visible);
    int step = width + BTN_GAP, offset = x - rx - DASH_PAD;
    if (offset % step >= width) return -1;
    return running_dash_window_at_slot(offset / step, visible);
}

int launcher_btn_at(int x, int y)
{
    int lx = 0, ly = 0, lw = 0;
    if (!launcher_dash_layout(&lx, &ly, &lw)) return -1;
    if (x < lx || x >= lx + lw || y < ly || y >= ly + DASH_H) return -1;
    int ix = lx + LAUNCH_PAD;
    int count = pinned_visible_count();
    for (int k = 0; k < count; k++) {
        if (x >= ix - LAUNCH_GAP / 2 && x < ix + LAUNCH_ICON + LAUNCH_GAP / 2) return dock_idx[k];
        ix += LAUNCH_ICON + LAUNCH_GAP;
    }
    return -1;
}

int screenshot_btn_at(int x, int y)
{
    int sx = 0, sy = 0, sw = 0;
    screenshot_dash_layout(&sx, &sy, &sw);
    return (x >= sx && x < sx + sw && y >= sy && y < sy + DASH_H) ? 0 : -1;
}

int start_btn_at(int x, int y)
{
    int px = 0, py = 0, pw = 0;
    start_dash_layout(&px, &py, &pw);
    return (x >= px && x < px + pw && y >= py && y < py + DASH_H) ? 0 : -1;
}

int close_btn_at(int idx, int x, int y)
{
    window_t *w = &windows[idx];
    int cx = w->x + w->w - 15, cy = w->y + TITLEBAR_H / 2;
    return x >= cx - 10 && x <= cx + 10 && y >= cy - 11 && y <= cy + 11;
}

int min_btn_at(int idx, int x, int y)
{
    window_t *w = &windows[idx];
    int cx = w->x + w->w - 59, cy = w->y + TITLEBAR_H / 2;
    return x >= cx - 10 && x <= cx + 10 && y >= cy - 11 && y <= cy + 11;
}

int max_btn_at(int idx, int x, int y)
{
    window_t *w = &windows[idx];
    int cx = w->x + w->w - 37, cy = w->y + TITLEBAR_H / 2;
    return x >= cx - 10 && x <= cx + 10 && y >= cy - 11 && y <= cy + 11;
}

int resize_corner_at(int idx, int x, int y)
{
    window_t *w = &windows[idx];
    int right = w->x + w->w, bottom = w->y + TITLEBAR_H + w->h;
    return !w->placement && x >= right - 11 && x < right && y >= bottom - 11 && y < bottom;
}

int app_for_title(const char *title)
{
    if (!title || !*title) return -1;
    for (int i = 0; i < launcher_app_count; i++) {
        const char *n = launcher_apps[i].name;
        size_t nl = strlen(n);
        if (!nl) continue;
        size_t k = 0;
        while (k < nl && title[k] && tolower((unsigned char)title[k]) == tolower((unsigned char)n[k])) k++;
        if (k == nl && (title[k] == 0 || title[k] == ' ' || title[k] == '-' || title[k] == ':')) return i;
    }
    return -1;
}
