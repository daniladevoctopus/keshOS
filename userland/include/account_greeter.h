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

#ifndef KESHOS_ACCOUNT_GREETER_H
#define KESHOS_ACCOUNT_GREETER_H

#include <stdint.h>

#define GREETER_ACCOUNT_MAX 32
#define GREETER_PASSWORD_MAX 129
#define SESSION_END_ACCOUNT_CALL 121
#define GREETER_AVATAR_EDGE 96

enum greeter_operation {
    GREETER_LIST = 1,
    GREETER_VERIFY,
    GREETER_CREATE_FIRST,
    GREETER_START_PROGRAM,
    GREETER_PAUSE_SESSION,
    GREETER_SIGN_OUT,
    GREETER_KPM,
    GREETER_KPM_STATUS,
    GREETER_ACCOUNTS_OPEN,
    GREETER_ACCOUNTS_CHANGE,
    GREETER_ACCOUNTS_CLOSE,
    GREETER_START_DESKTOP
};

enum greeter_account_change {
    GREETER_ADD_ACCOUNT = 1,
    GREETER_REMOVE_ACCOUNT,
    GREETER_CHANGE_ROLE,
    GREETER_CHANGE_DISPLAY,
    GREETER_CHANGE_PASSWORD,
    GREETER_RESET_AVATAR,
    GREETER_IMPORT_AVATAR
};

struct greeter_request {
    uint32_t operation;
    char name[32];
    char password[GREETER_PASSWORD_MAX];
    char launch_path[128];
    char launch_args[96];
    uint32_t action;
};

struct greeter_identity {
    uint32_t uid;
    uint32_t admin;
    uint32_t avatar_generation;
    char name[32];
    char display[64];
};

struct greeter_reply {
    uint32_t ok;
    uint32_t count;
    uint32_t uid;
    char message[112];
    struct greeter_identity accounts[GREETER_ACCOUNT_MAX];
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
