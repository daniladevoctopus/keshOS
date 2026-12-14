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

#ifndef KESHOS_HARP_SESSION_H
#define KESHOS_HARP_SESSION_H

#include <stdint.h>

#define HARP_SESSION_CALL 120
#define HARP_SESSION_WINDOWS 16
#define HARP_SESSION_LIMIT 1920
#define HARP_SESSION_BYTES (4U * 1920U * 1080U)
#define HARP_SESSION_CLIPBOARD_BYTES 4096
#define HARP_TITLEBAR_HEIGHT 34
#define HARP_DASH_HEIGHT 42
#define HARP_DASH_MARGIN 8

enum harp_session_op {
    HS_BIND,
    HS_ACTIVATE,
    HS_CONNECT,
    HS_SEND,
    HS_FRAME,
    HS_EVENT,
    HS_NEXT,
    HS_PIXELS,
    HS_INPUT,
    HS_DISCONNECT,
    HS_REQUEST_ADMIN,
    HS_SUSPEND_INPUT,
    HS_CLIPBOARD_WRITE,
    HS_CLIPBOARD_READ,
    HS_CONNECT_DESKTOP,
    HS_DESKTOP_POPUP,
    HS_NOTIFY_POST,
    HS_NOTIFY_READ,
    HS_NOTIFY_CLEAR,
    HS_CONNECT_LAYOUT
};

enum harp_session_message {
    HS_OPEN = 1,
    HS_DIRTY,
    HS_CLOSE,
    HS_TITLE,
    HS_CAPTURE,
    HS_ADMIN,
    HS_DESKTOP_OPEN,
    HS_POPUP,
    HS_LAYOUT_OPEN
};

enum harp_admin_action {
    HS_KPM_SYNC = 1,
    HS_KPM_INSTALL,
    HS_KPM_UPDATE,
    HS_KPM_REMOVE,
    HS_ACCOUNTS
};

struct harp_admin_request {
    uint32_t action;
    char target[64];
};

struct harp_session_packet {
    uint32_t type;
    uint32_t pid;
    int32_t x, y, w, h;
    char title[64];
};

struct harp_session_event {
    uint16_t type, code;
    int32_t value, x, y;
    uint32_t modifiers;
    int32_t key, w, h;
};

#define HARP_NOTIFICATION_HISTORY 8

struct harp_notification {
    char title[48];
    char message[128];
    char sender[32];
};

static inline long harp_notification_call(unsigned operation, void *data)
{
    register unsigned long number __asm__("rax") = HARP_SESSION_CALL;
    __asm__ volatile("syscall" : "+a"(number) : "D"((unsigned long)operation), "S"(data)
                     : "rcx", "r11", "memory");
    return (long)number;
}

static inline int harp_notify(const char *title, const char *message)
{
    struct harp_notification note = {{0}, {0}, {0}};
    if (!title || !*title || !message)
        return -22;
    for (unsigned i = 0; i < sizeof(note.title) - 1 && title[i]; ++i)
        note.title[i] = title[i];
    for (unsigned i = 0; i < sizeof(note.message) - 1 && message[i]; ++i)
        note.message[i] = message[i];
    return (int)harp_notification_call(HS_NOTIFY_POST, &note);
}

struct harp_desktop_popup {
    int32_t x, y, w, h;
};

#endif

/*
 * ──────────────────────────────────────────────
 * End of file
 *
 * Developed by Danila_Dev13
 * SneakDeak Technologies, 2026
 * ──────────────────────────────────────────────
 */
