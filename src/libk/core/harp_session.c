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

#include "harp_session.h"
#include "mem.h"
#include "string.h"
#include "../spinlock.h"

#define INPUT_COUNT 64

struct surface {
    uint64_t pid;
    uint32_t uid;
    struct harp_session_packet description;
    uint32_t *pixels;
    uint32_t bytes;
    struct harp_session_event input[INPUT_COUNT];
    unsigned read, count;
    int closed, announce, dirty, capture, retitle;
    struct harp_admin_request admin;
    struct harp_desktop_popup popup;
    int popup_changed;
};

static struct surface surfaces[HARP_SESSION_WINDOWS];
static spinlock_t transport_lock;
static uint64_t compositor;
static uint32_t active_uid;
static int input_suspended;
static unsigned cursor;
static struct {
    uint32_t uid, length;
    char text[HARP_SESSION_CLIPBOARD_BYTES];
} clipboard[32];

static struct notification_history {
    uint32_t uid;
    unsigned next, count;
    uint64_t last_post;
    struct harp_notification entries[HARP_NOTIFICATION_HISTORY];
} notifications[32];

static int accessible(task_t *task, uint64_t address, uint64_t size, int write)
{
    if (!size || address < USER_SPACE_START || address >= USER_SPACE_END ||
        size > USER_SPACE_END - address)
        return 0;
    uint64_t last = (address + size - 1) & ~(uint64_t)(PAGE_SIZE - 1);
    for (uint64_t page = address & ~(uint64_t)(PAGE_SIZE - 1); page <= last; page += PAGE_SIZE)
        if (!user_page_accessible(task->pml4, page, write))
            return 0;
    return 1;
}

static struct surface *find(uint64_t pid)
{
    for (unsigned i = 0; i < HARP_SESSION_WINDOWS; ++i)
        if (surfaces[i].pid == pid)
            return &surfaces[i];
    return NULL;
}

static void clear(struct surface *surface)
{
    if (surface->pixels)
        kfree(surface->pixels);
    memset(surface, 0, sizeof(*surface));
}

static void disconnect(struct surface *surface)
{
    if (!surface || surface->closed)
        return;
    if (surface->announce) {
        clear(surface);
        return;
    }
    kfree(surface->pixels);
    surface->pixels = NULL;
    surface->closed = 1;
    surface->count = 0;
}

static int connect(task_t *task, uint64_t packet, unsigned op)
{
    if (!compositor || find(task->pid) || !accessible(task, packet, sizeof(struct harp_session_packet), 0))
        return -1;
    struct harp_session_packet source = *(const struct harp_session_packet *)packet;
    if (source.w <= 0 || source.h <= 0 || source.w > HARP_SESSION_LIMIT ||
        source.h > HARP_SESSION_LIMIT || source.x < -HARP_SESSION_LIMIT || source.x > HARP_SESSION_LIMIT ||
        source.y < -HARP_SESSION_LIMIT || source.y > HARP_SESSION_LIMIT)
        return -1;
    int desktop = op == HS_CONNECT_DESKTOP;
    if (op == HS_CONNECT_LAYOUT &&
        (source.x < 1 || source.y < 1 || source.x > source.w || source.y > source.h))
        return -1;
    uint32_t bytes = (uint32_t)source.w * (uint32_t)source.h * sizeof(uint32_t);
    if (bytes > HARP_SESSION_BYTES || get_free_memory() < bytes + 24 * 1024 * 1024)
        return -1;
    if (desktop) {
        if (strcmp(task->name, "/bin/shelf") || task->uid != active_uid)
            return -1;
        for (unsigned i = 0; i < HARP_SESSION_WINDOWS; ++i)
            if (surfaces[i].uid == task->uid && !surfaces[i].closed &&
                surfaces[i].description.type == HS_DESKTOP_OPEN)
                return -1;
    }
    for (unsigned i = 0; i < HARP_SESSION_WINDOWS; ++i) {
        struct surface *surface = &surfaces[i];
        if (surface->pid)
            continue;
        surface->pixels = kmalloc(bytes);
        if (!surface->pixels)
            return -1;
        memset(surface->pixels, 0, bytes);
        source.title[sizeof(source.title) - 1] = 0;
        source.pid = task->pid;
        source.type = desktop ? HS_DESKTOP_OPEN : op == HS_CONNECT_LAYOUT ? HS_LAYOUT_OPEN : HS_OPEN;
        surface->description = source;
        surface->bytes = bytes;
        surface->uid = task->uid;
        surface->pid = task->pid;
        surface->announce = 1;
        return 0;
    }
    return -1;
}

static int next(task_t *task, uint64_t output)
{
    if (!active_uid || !accessible(task, output, sizeof(struct harp_session_packet), 1))
        return 0;
    for (unsigned offset = 0; offset < HARP_SESSION_WINDOWS; ++offset) {
        unsigned i = (cursor + offset) % HARP_SESSION_WINDOWS;
        struct surface *surface = &surfaces[i];
        if (!surface->pid || surface->uid != active_uid)
            continue;
        struct harp_session_packet reply = surface->description;
        if (surface->closed) {
            reply.type = HS_CLOSE;
            clear(surface);
        } else if (surface->announce) {
            surface->announce = 0;
        } else if (surface->retitle) {
            reply.type = HS_TITLE;
            surface->retitle = 0;
        } else if (surface->capture) {
            reply.type = HS_CAPTURE;
            reply.x = surface->capture > 0;
            surface->capture = 0;
        } else if (surface->admin.action) {
            reply.type = HS_ADMIN;
            reply.x = surface->admin.action;
            memcpy(reply.title, surface->admin.target, sizeof(reply.title));
            surface->admin.action = 0;
        } else if (surface->popup_changed) {
            reply.type = HS_POPUP;
            reply.x = surface->popup.x;
            reply.y = surface->popup.y;
            reply.w = surface->popup.w;
            reply.h = surface->popup.h;
            surface->popup_changed = 0;
        } else if (surface->dirty) {
            reply.type = HS_DIRTY;
            surface->dirty = 0;
        } else {
            continue;
        }
        cursor = (i + 1) % HARP_SESSION_WINDOWS;
        *(struct harp_session_packet *)output = reply;
        return 1;
    }
    return 0;
}

static void clean_notification_text(char *text, unsigned length)
{
    text[length - 1] = 0;
    for (unsigned i = 0; text[i]; ++i)
        if ((unsigned char)text[i] < 32 || (unsigned char)text[i] > 126)
            text[i] = ' ';
}

static int notification(task_t *task, uint64_t op, uint64_t buffer)
{
    struct notification_history *history = NULL, *available = NULL;
    for (unsigned i = 0; i < sizeof(notifications) / sizeof(notifications[0]); ++i)
    {
        if (notifications[i].uid == task->uid)
            history = &notifications[i];
        else if (!notifications[i].uid && !available)
            available = &notifications[i];
    }
    if (op == HS_NOTIFY_POST)
    {
        if (!accessible(task, buffer, sizeof(struct harp_notification), 0))
            return -14;
        struct harp_notification entry = *(const struct harp_notification *)buffer;
        if (!entry.title[0])
            return -22;
        if (!history)
            history = available;
        if (!history)
            return -28;
        uint64_t now = sched_now_ticks();
        if (history->uid && now - history->last_post < SCHED_HZ / 2)
            return -11;
        clean_notification_text(entry.title, sizeof(entry.title));
        clean_notification_text(entry.message, sizeof(entry.message));
        memset(entry.sender, 0, sizeof(entry.sender));
        const char *sender = task->name;
        if (!strncmp(sender, "/bin/", 5))
            sender += 5;
        strncpy(entry.sender, sender, sizeof(entry.sender) - 1);
        clean_notification_text(entry.sender, sizeof(entry.sender));
        history->entries[history->next] = entry;
        history->next = (history->next + 1) % HARP_NOTIFICATION_HISTORY;
        if (history->count < HARP_NOTIFICATION_HISTORY)
            ++history->count;
        history->uid = task->uid;
        history->last_post = now;
        return 0;
    }
    if (task->uid != active_uid || input_suspended)
        return -1;
    if (op == HS_NOTIFY_CLEAR)
    {
        if (history)
        {
            history->next = history->count = 0;
            memset(history->entries, 0, sizeof(history->entries));
        }
        return 0;
    }
    if (!accessible(task, buffer, sizeof(notifications[0].entries), 1))
        return -14;
    if (!history)
        return 0;
    for (unsigned i = 0; i < history->count; ++i)
    {
        unsigned slot = (history->next + HARP_NOTIFICATION_HISTORY - 1 - i) % HARP_NOTIFICATION_HISTORY;
        ((struct harp_notification *)buffer)[i] = history->entries[slot];
    }
    return history->count;
}

static int client(task_t *task, uint64_t op, uint64_t a, uint64_t b)
{
    if (op == HS_NOTIFY_POST || op == HS_NOTIFY_READ || op == HS_NOTIFY_CLEAR)
        return notification(task, op, a);
    if (op == HS_CONNECT || op == HS_CONNECT_DESKTOP || op == HS_CONNECT_LAYOUT)
        return connect(task, a, op);
    struct surface *surface = find(task->pid);
    if (!surface || surface->closed)
        return -1;
    switch (op) {
    case HS_DESKTOP_POPUP: {
        if (surface->description.type != HS_DESKTOP_OPEN || surface->uid != active_uid ||
            !accessible(task, a, sizeof(struct harp_desktop_popup), 0))
            return -1;
        struct harp_desktop_popup popup = *(const struct harp_desktop_popup *)a;
        if (popup.w < 0 || popup.w > 480 || popup.h < 0 || popup.h > 420 ||
            popup.x < 0 || popup.y < 0 || popup.x > surface->description.w - popup.w ||
            popup.y > surface->description.h - popup.h)
            return -1;
        surface->popup = popup;
        surface->popup_changed = 1;
        return 0;
    }
    case HS_CLIPBOARD_READ: case HS_CLIPBOARD_WRITE: {
        if (task->uid != active_uid || input_suspended || b > HARP_SESSION_CLIPBOARD_BYTES ||
            !accessible(task, a, b, op == HS_CLIPBOARD_READ))
            return -1;
        unsigned slot = 32, empty = 32;
        for (unsigned i = 0; i < 32; ++i) {
            if (clipboard[i].uid == task->uid) {
                slot = i;
                break;
            }
            if (!clipboard[i].uid && empty == 32)
                empty = i;
        }
        if (op == HS_CLIPBOARD_READ) {
            if (slot == 32)
                return 0;
            uint32_t used = clipboard[slot].length < b ? clipboard[slot].length : b;
            memcpy((void *)a, clipboard[slot].text, used);
            return used;
        }
        if (slot == 32)
            slot = empty;
        if (slot == 32)
            return -1;
        clipboard[slot].uid = task->uid;
        clipboard[slot].length = b;
        memcpy(clipboard[slot].text, (const void *)a, b);
        return b;
    }
    case HS_DISCONNECT:
        disconnect(surface);
        return 0;
    case HS_REQUEST_ADMIN: {
        if (surface->uid != active_uid || surface->admin.action ||
            !accessible(task, a, sizeof(struct harp_admin_request), 0))
            return -1;
        struct harp_admin_request request = *(const struct harp_admin_request *)a;
        if (request.action == HS_ACCOUNTS) {
            if (strcmp(task->name, "/bin/settings"))
                return -1;
        } else if (request.action < HS_KPM_SYNC || request.action > HS_KPM_REMOVE ||
                   strcmp(task->name, "/bin/package_manager")) {
            return -1;
        }
        request.target[sizeof(request.target) - 1] = 0;
        surface->admin = request;
        return 0;
    }
    case HS_FRAME:
        if (b != surface->bytes || !accessible(task, a, b, 0))
            return -1;
        memcpy(surface->pixels, (const void *)a, b);
        surface->dirty = 1;
        return 0;
    case HS_SEND:
        if (b == HS_CAPTURE) {
            surface->capture = a ? 1 : -1;
            return 0;
        }
        if (b != HS_TITLE || !accessible(task, a, sizeof(surface->description.title), 0))
            return -1;
        memcpy(surface->description.title, (const void *)a, sizeof(surface->description.title));
        surface->description.title[sizeof(surface->description.title) - 1] = 0;
        surface->retitle = 1;
        return 0;
    case HS_EVENT:
        if (!surface->count || input_suspended || surface->uid != active_uid)
            return 0;
        if (!accessible(task, a, sizeof(struct harp_session_event), 1))
            return -1;
        *(struct harp_session_event *)a = surface->input[surface->read];
        surface->read = (surface->read + 1) % INPUT_COUNT;
        --surface->count;
        return 1;
    default:
        return -1;
    }
}

static int server(task_t *task, uint64_t op, uint64_t a, uint64_t b, uint64_t c)
{
    if (op == HS_SUSPEND_INPUT) {
        input_suspended = a != 0;
        for (unsigned i = 0; i < HARP_SESSION_WINDOWS; ++i) {
            surfaces[i].count = 0;
            surfaces[i].read = 0;
        }
        return 0;
    }
    if (op == HS_ACTIVATE && a <= UINT32_MAX) {
        input_suspended = 0;
        for (unsigned i = 0; i < HARP_SESSION_WINDOWS; ++i) {
            if (surfaces[i].closed) {
                clear(&surfaces[i]);
                continue;
            }
            if (surfaces[i].pid && surfaces[i].uid == a)
                surfaces[i].announce = 1;
            surfaces[i].count = 0;
            surfaces[i].read = 0;
            surfaces[i].capture = 0;
            surfaces[i].admin.action = 0;
            surfaces[i].popup_changed = 0;
        }
        active_uid = a;
        return 0;
    }
    if (op == HS_NEXT)
        return next(task, a);
    struct surface *surface = find(a);
    if (!surface || surface->closed || surface->uid != active_uid)
        return -1;
    if (op == HS_PIXELS && c == surface->bytes && accessible(task, b, c, 1)) {
        memcpy((void *)b, surface->pixels, c);
        return 0;
    }
    if (op == HS_INPUT && !input_suspended && surface->count < INPUT_COUNT &&
        accessible(task, b, sizeof(struct harp_session_event), 0)) {
        unsigned slot = (surface->read + surface->count) % INPUT_COUNT;
        surface->input[slot] = *(const struct harp_session_event *)b;
        ++surface->count;
        return 0;
    }
    return -1;
}

uint64_t harp_session_dispatch(task_t *task, uint64_t op, uint64_t a, uint64_t b, uint64_t c)
{
    if (!task)
        return -1;
    if (op == HS_CONNECT_DESKTOP && !sched_is_session_child(task))
        return -1;
    int binding = op == HS_BIND && !task->uid && !strcmp(task->name, "/bin/harp") &&
                  sched_is_boot_child(task);
    uint64_t flags = spinlock_acquire_irqsave(&transport_lock);
    int result = -1;
    if (binding && (!compositor || compositor == task->pid)) {
        compositor = task->pid;
        result = 0;
    } else if (task->uid) {
        result = client(task, op, a, b);
    } else if (compositor == task->pid) {
        result = server(task, op, a, b, c);
    }
    spinlock_release_irqrestore(&transport_lock, flags);
    return result;
}

int harp_session_has_input(uint32_t uid)
{
    uint64_t flags = spinlock_acquire_irqsave(&transport_lock);
    int allowed = uid && uid == active_uid && !input_suspended;
    spinlock_release_irqrestore(&transport_lock, flags);
    return allowed;
}

void harp_session_cleanup(uint64_t pid)
{
    uint64_t flags = spinlock_acquire_irqsave(&transport_lock);
    if (pid == compositor) {
        for (unsigned i = 0; i < HARP_SESSION_WINDOWS; ++i)
            clear(&surfaces[i]);
        compositor = 0;
        active_uid = 0;
        memset(clipboard, 0, sizeof(clipboard));
        memset(notifications, 0, sizeof(notifications));
    } else {
        disconnect(find(pid));
    }
    spinlock_release_irqrestore(&transport_lock, flags);
}

void harp_session_clear_account(uint32_t uid)
{
    uint64_t flags = spinlock_acquire_irqsave(&transport_lock);
    for (unsigned i = 0; i < 32; ++i)
        if (clipboard[i].uid == uid)
            memset(&clipboard[i], 0, sizeof(clipboard[i]));
    for (unsigned i = 0; i < sizeof(notifications) / sizeof(notifications[0]); ++i)
        if (notifications[i].uid == uid)
            memset(&notifications[i], 0, sizeof(notifications[i]));
    for (unsigned i = 0; i < HARP_SESSION_WINDOWS; ++i)
        if (surfaces[i].uid == uid)
            clear(&surfaces[i]);
    spinlock_release_irqrestore(&transport_lock, flags);
}

/*
 * ──────────────────────────────────────────────
 * End of file
 *
 * Developed by Danila_Dev13
 * SneakDeak Technologies, 2026
 * ──────────────────────────────────────────────
 */
