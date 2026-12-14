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

#define COOKIE_LOCALE_DEFINE
#include "../../include/cookie_locale.h"
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/wait.h>
#include <unistd.h>

#include "nk_harp.h"

#define WIDTH 744
#define HEIGHT 500
#define MAX_PACKAGES 256
#define OUTPUT_CAP 65536

typedef enum { IDLE, LIST, SEARCH, SYNC, INSTALL, UPDATE, REMOVE } operation_t;

typedef struct {
    char name[48], installed[32], available[32], description[160];
} package_t;

static package_t rows[MAX_PACKAGES];
static int row_count;
static char selected[48], query[96], status[220] = "Reading installed packages...";
static int query_len, confirm_remove;
static char output[OUTPUT_CAP];
static size_t output_size;
static int pipe_fd = -1;
static pid_t child;
static operation_t operation;

static package_t *package(const char *name, int create)
{
    for (int i = 0; i < row_count; i++)
        if (!strcmp(rows[i].name, name)) return &rows[i];
    if (!create || row_count >= MAX_PACKAGES) return NULL;
    package_t *entry = &rows[row_count++];
    *entry = (package_t){0};
    snprintf(entry->name, sizeof(entry->name), "%s", name);
    return entry;
}

static int launch(operation_t next, const char *name)
{
    static const char *commands[] = {"", "list", "search", "sync", "install", "update", "remove"};
    int channel[2];
    if (pipe(channel) == -1) {
        snprintf(status, sizeof(status), cookie_tr("Could not create an output pipe."));
        return 0;
    }
    child = fork();
    if (child == 0) {
        close(channel[0]);
        if (dup2(channel[1], STDOUT_FILENO) < 0 || dup2(channel[1], STDERR_FILENO) < 0)
            _exit(126);
        close(channel[1]);
        char *argv[] = {"/bin/kpm", (char *)commands[next], (char *)name, NULL};
        execv(argv[0], argv);
        _exit(127);
    }
    close(channel[1]);
    if (child < 0) {
        close(channel[0]);
        snprintf(status, sizeof(status), cookie_tr("Could not start kpm."));
        return 0;
    }
    pipe_fd = channel[0];
    output_size = 0;
    output[0] = 0;
    operation = next;
    return 1;
}

static void drain_output(void)
{
    char bytes[1024];
    struct pollfd ready = {pipe_fd, POLLIN, 0};
    while (poll(&ready, 1, 0) > 0 && (ready.revents & POLLIN)) {
        ssize_t used = read(pipe_fd, bytes, sizeof(bytes));
        if (used <= 0) break;
        size_t copy = (size_t)used;
        if (copy > sizeof(output) - 1 - output_size) copy = sizeof(output) - 1 - output_size;
        memcpy(output + output_size, bytes, copy);
        output_size += copy;
        output[output_size] = 0;
    }
}

static void read_rows(operation_t finished)
{
    char *context;
    for (char *line = strtok_r(output, "\n", &context); line; line = strtok_r(NULL, "\n", &context)) {
        char name[48], version[32];
        int split = 0;
        if (sscanf(line, "%47s %31s%n", name, version, &split) != 2) continue;
        if (finished == SEARCH && strncmp(line + split, " - ", 3)) continue;
        package_t *entry = package(name, 1);
        if (!entry) continue;
        if (finished == LIST) snprintf(entry->installed, sizeof(entry->installed), "%s", version);
        else {
            snprintf(entry->available, sizeof(entry->available), "%s", version);
            snprintf(entry->description, sizeof(entry->description), "%s", line + split + 3);
        }
    }
}

static void show_result(const char *fallback)
{
    size_t count = strcspn(output, "\r\n");
    if (count) snprintf(status, sizeof(status), "%.*s", (int)count, output);
    else snprintf(status, sizeof(status), "%s", fallback);
}

static void poll_kpm(nk_harp_t *window)
{
    if (operation == IDLE) return;
    drain_output();
    int result;
    pid_t ended = waitpid(child, &result, WNOHANG);
    if (!ended || (ended < 0 && errno == EINTR)) return;
    drain_output();
    close(pipe_fd);
    operation_t finished = operation;
    operation = IDLE;
    int success = ended == child && WIFEXITED(result) && WEXITSTATUS(result) == 0;
    if (finished == LIST || finished == SEARCH) {
        if (success) {
            read_rows(finished);
            if (finished == SEARCH && !status[0])
                snprintf(status, sizeof(status), cookie_tr("%d packages listed."), row_count);
        } else if (!status[0] || finished == LIST) {
            show_result("Could not read packages.");
        }
        if (finished == LIST) launch(SEARCH, "");
    } else {
        show_result(success ? "Done." : "Operation failed.");
        if (success) {
            row_count = 0;
            launch(LIST, NULL);
        }
    }
    nk_harp_request_redraw(window);
}

static void run_action(operation_t command, const char *name, const char *message)
{
    if (geteuid() != 0 && command >= SYNC) {
        static const unsigned actions[] = {[SYNC] = HS_KPM_SYNC, [INSTALL] = HS_KPM_INSTALL,
                                           [UPDATE] = HS_KPM_UPDATE, [REMOVE] = HS_KPM_REMOVE};
        struct harp_admin_request request = {.action = actions[command]};
        if (name)
            snprintf(request.target, sizeof(request.target), "%s", name);
        int result = zen_harp_session(HS_REQUEST_ADMIN, (uint64_t)&request, 0, 0);
        snprintf(status, sizeof(status), "%s", result == 0 ?
            "Authorize the operation in Harp, then refresh the package list." :
            "Could not request administrator authorization.");
        return;
    }
    if (launch(command, name)) snprintf(status, sizeof(status), "%s", message);
}

static int matches(const char *text, const char *needle)
{
    size_t length = strlen(needle);
    if (!length) return 1;
    for (; *text; text++)
        if (!strncasecmp(text, needle, length)) return 1;
    return 0;
}

static int update_available(const package_t *entry)
{
    unsigned current[3], latest[3];
    if (sscanf(entry->installed, "%u.%u.%u", &current[0], &current[1], &current[2]) != 3 ||
        sscanf(entry->available, "%u.%u.%u", &latest[0], &latest[1], &latest[2]) != 3)
        return 0;
    for (int i = 0; i < 3; i++)
        if (current[i] != latest[i]) return latest[i] > current[i];
    return 0;
}

static void render(nk_harp_t *window)
{
    struct nk_context *ctx = &window->ctx;
    int idle = operation == IDLE;
    char previous[sizeof(query)];
    memcpy(previous, query, sizeof(previous));
    nk_layout_row_template_begin(ctx, 36);
    nk_layout_row_template_push_dynamic(ctx);
    nk_layout_row_template_push_static(ctx, 112);
    nk_layout_row_template_push_static(ctx, 160);
    nk_layout_row_template_end(ctx);
    nk_edit_string(ctx, NK_EDIT_FIELD, query, &query_len, sizeof(query) - 1, nk_filter_default);
    query[query_len] = 0;
    if (strcmp(previous, query)) {
        selected[0] = 0;
        if (confirm_remove) status[0] = 0;
        confirm_remove = 0;
    }
    if (nk_button_label(ctx, cookie_tr("Refresh list")) && idle && launch(LIST, NULL)) {
        row_count = 0;
        selected[0] = 0;
        status[0] = 0;
    }
    if (nk_button_label(ctx, cookie_tr("Sync repository")) && idle)
        run_action(SYNC, NULL, "Checking the signed repository...");

    nk_layout_row_dynamic(ctx, 22, 1);
    nk_label_colored(ctx, cookie_tr("Filter by package name or description"), NK_TEXT_LEFT, NK_COOKIE(COOKIE_MUTED));
    nk_layout_row_dynamic(ctx, 260, 1);
    if (nk_group_begin(ctx, "packages", NK_WINDOW_BORDER)) {
        int shown = 0;
        for (int i = 0; i < row_count; i++) {
            const package_t *entry = &rows[i];
            if (!matches(entry->name, query) && !matches(entry->description, query)) continue;
            shown++;
            char label[124];
            snprintf(label, sizeof(label), "%s    %s%s%s", entry->name,
                     entry->installed[0] ? "Installed " : "Available ",
                     entry->installed[0] ? entry->installed : entry->available,
                     update_available(entry) ? "  |  Update available" : "");
            nk_layout_row_dynamic(ctx, 32, 1);
            nk_bool active = !strcmp(selected, entry->name);
            if (nk_selectable_label(ctx, label, NK_TEXT_LEFT, &active) && idle) {
                snprintf(selected, sizeof(selected), "%s", active ? entry->name : "");
                confirm_remove = 0;
            }
        }
        if (!shown) {
            nk_layout_row_dynamic(ctx, 30, 1);
            nk_label(ctx, query[0] ? cookie_tr("No matching packages.") :
                     cookie_tr(idle ? "Sync the repository to see available packages." : "Loading packages..."), NK_TEXT_LEFT);
        }
        nk_group_end(ctx);
    }

    package_t *entry = package(selected, 0);
    nk_layout_row_dynamic(ctx, 25, 1);
    nk_label(ctx, entry && entry->description[0] ? entry->description : cookie_tr("Select a package to see its actions."), NK_TEXT_LEFT);
    nk_layout_row_dynamic(ctx, 34, 4);
    if (nk_button_label(ctx, cookie_tr("Install")) && idle && entry && !entry->installed[0] && entry->available[0])
        run_action(INSTALL, entry->name, "Verifying and installing package...");
    if (nk_button_label(ctx, cookie_tr("Update")) && idle && entry && entry->installed[0] && entry->available[0])
        run_action(UPDATE, entry->name, "Checking for an update...");
    if (nk_button_label(ctx, cookie_tr("Update all")) && idle)
        run_action(UPDATE, NULL, "Checking installed packages...");
    if (nk_button_label(ctx, confirm_remove ? cookie_tr("Confirm removal") : cookie_tr("Remove")) && idle && entry && entry->installed[0]) {
        if (confirm_remove) {
            run_action(REMOVE, entry->name, "Removing package...");
            confirm_remove = 0;
        } else {
            snprintf(status, sizeof(status), cookie_tr("Remove %s? Select Confirm removal to continue."), entry->name);
            confirm_remove = 1;
        }
    }
    nk_layout_row_dynamic(ctx, 24, 1);
    nk_label_colored(ctx, status, NK_TEXT_LEFT, NK_COOKIE(COOKIE_ACCENT_HI));
}

int main(void)
{
    cookie_locale_init();
    nk_harp_t *window = nk_harp_init(cookie_tr("Package Manager"), 110, 62, WIDTH, HEIGHT, "/lib/fonts/default.ttf");
    if (!window) return 1;
    status[0] = 0;
    launch(LIST, NULL);
    while (!window->close_req || operation != IDLE) {
        nk_harp_feed_events(window);
        poll_kpm(window);
        if (window->close_req && operation != IDLE) continue;
        if (nk_begin(&window->ctx, "Packages", nk_rect(0, 0, WIDTH, HEIGHT), NK_WINDOW_NO_SCROLLBAR))
            render(window);
        nk_end(&window->ctx);
        nk_harp_render(window);
        nk_harp_flush(window);
    }
    nk_harp_free(window);
    return 0;
}

/*
 * ──────────────────────────────────────────────
 * End of file
 *
 * Developed by Danila_Dev13
 * SneakDeak Technologies, 2026
 * ──────────────────────────────────────────────
 */
