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

#ifndef KESHOS_KERNEL_HARP_SESSION_H
#define KESHOS_KERNEL_HARP_SESSION_H

#include "../../../userland/include/harp_session.h"
#include "../../kernel/sched.h"

uint64_t harp_session_dispatch(task_t *task, uint64_t op, uint64_t a, uint64_t b, uint64_t c);
void harp_session_cleanup(uint64_t pid);
int harp_session_has_input(uint32_t uid);
void harp_session_clear_account(uint32_t uid);

#endif

/*
 * ──────────────────────────────────────────────
 * End of file
 *
 * Developed by Danila_Dev13
 * SneakDeak Technologies, 2026
 * ──────────────────────────────────────────────
 */
