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

#include "../../include/zhttp.h"

static int accept_response(void *ctx, const zh_res *response)
{
    (void)ctx;
    return response->status != 200;
}

int kpm_fetch(const char *url, zh_sink_fn sink, void *ctx)
{
    zh_url parsed;
    if (zh_parse_url(url, &parsed) < 0 || !parsed.https || parsed.auth[0])
        return -1;
    zh_res response;
    zh_req request = {.method = "GET", .url = url, .sink = sink, .sink_ctx = ctx, .on_head = accept_response};
    int status = zh_fetch(&request, &response);
    if (status == ZH_E_ABORT)
        return response.status;
    if (status != 0) {
        fprintf(stderr, "kpm: %s: %s\n", url, response.err);
        return -1;
    }
    return response.status;
}

int kpm_lock(void)
{
    return socket_create("kpm:transaction");
}

void kpm_unlock(void)
{
    socket_delete("kpm:transaction");
}

/*
 * ──────────────────────────────────────────────
 * End of file
 *
 * Developed by Danila_Dev13
 * SneakDeak Technologies, 2026
 * ──────────────────────────────────────────────
 */
