#define COOKIE_LOCALE_DEFINE
#include "../../include/cookie_locale.h"
#include "../../include/keshos_version.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>
#include <sys/sysinfo.h>
#include "../../userlib.h"
#include "nk_harp.h"
#include "harp_session.h"
#include "cookie_audio.h"
#include <sys/wait.h>
#include <strings.h>

#define WIN_W 390
#define WIN_H 248

static int task_manager(void)
{
    const int width = 570, height = 420;
    enum { rows = 8 };
    zen_process_info_t process[rows] = {0}, previous[rows] = {0};
    int count = 0, old_count = 0, offset = 0;
    uint64_t selected = 0, sampled = 0, interval = 0;
    const char *status = "Select a process to end it.";
    struct sysinfo memory = {0};
    nk_harp_t *nh = nk_harp_init(cookie_tr("Task Manager"), 155, 95, width, height,
                                "/lib/fonts/default.ttf");
    if (!nh)
        return 1;
    struct nk_context *ctx = &nh->ctx;

    while (!nh->close_req)
    {
        nk_harp_feed_events(nh);
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        uint64_t ms = (uint64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
        if (!sampled || ms - sampled >= 1000)
        {
            interval = sampled ? ms - sampled : 0;
            sampled = ms;
            old_count = count > 0 ? count : 0;
            memcpy(previous, process, old_count * sizeof(*process));
            count = zen_process_info(process, rows, offset);
            sysinfo(&memory);
            nk_harp_request_redraw(nh);
        }
        if (nk_begin(ctx, "Task Manager", nk_rect(0, 0, width, height),
                     NK_WINDOW_BORDER | NK_WINDOW_NO_SCROLLBAR))
        {
            unsigned long long used = (unsigned long long)(memory.totalram - memory.freeram) * memory.mem_unit;
            unsigned long long total = (unsigned long long)memory.totalram * memory.mem_unit;
            char summary[96];
            snprintf(summary, sizeof(summary), "System RAM  %llu / %llu MiB      Processes %d-%d",
                     used >> 20, total >> 20, count > 0 ? offset + 1 : 0,
                     count > 0 ? offset + count : 0);
            nk_layout_row_dynamic(ctx, 34, 1);
            nk_label(ctx, count < 0 ? cookie_tr("Process information unavailable") : summary, NK_TEXT_LEFT);
            const float columns[] = {0.48f, 0.15f, 0.16f, 0.21f};
            nk_layout_row(ctx, NK_DYNAMIC, 24, 4, columns);
            nk_label(ctx, cookie_tr("Process"), NK_TEXT_LEFT);
            nk_label(ctx, "PID", NK_TEXT_RIGHT);
            nk_label(ctx, cookie_tr("CPU"), NK_TEXT_RIGHT);
            nk_label(ctx, cookie_tr("RAM"), NK_TEXT_RIGHT);
            int selected_visible = 0;
            for (int i = 0; i < count; ++i)
            {
                const zen_process_info_t *entry = &process[i];
                char label[64];
                int active = selected == entry->pid;
                if (nk_selectable_label(ctx, entry->name, NK_TEXT_LEFT, &active))
                    selected = active ? entry->pid : 0;
                if (selected == entry->pid)
                    selected_visible = 1;
                snprintf(label, sizeof(label), "%llu", (unsigned long long)entry->pid);
                nk_label(ctx, label, NK_TEXT_RIGHT);
                strcpy(label, "-");
                for (int j = 0; interval && j < old_count; ++j)
                    if (previous[j].pid == entry->pid && previous[j].cpu_ms <= entry->cpu_ms)
                    {
                        unsigned long long pct = (entry->cpu_ms - previous[j].cpu_ms) * 100 / interval;
                        snprintf(label, sizeof(label), "%llu%%", pct);
                        break;
                    }
                nk_label(ctx, label, NK_TEXT_RIGHT);
                snprintf(label, sizeof(label), "%llu KiB", (unsigned long long)entry->resident_bytes >> 10);
                nk_label(ctx, label, NK_TEXT_RIGHT);
            }
            nk_layout_row_dynamic(ctx, 30, 3);
            if (nk_button_label(ctx, cookie_tr("Previous")) && offset >= rows)
            {
                offset -= rows;
                sampled = selected = 0;
            }
            if (nk_button_label(ctx, cookie_tr("Next")) && count == rows)
            {
                offset += rows;
                sampled = selected = 0;
            }
            if (nk_button_label(ctx, cookie_tr("End process")))
            {
                if (!selected || !selected_visible || selected == (uint64_t)getpid())
                    status = "Select another process first.";
                else if (kill((pid_t)selected, SIGTERM) == 0)
                    status = "Termination requested.";
                else
                    status = "Permission denied or the process has exited.";
             }
            nk_layout_row_dynamic(ctx, 25, 1);
            nk_label(ctx, status, NK_TEXT_LEFT);
        }
        nk_end(ctx);
        nk_harp_render(nh);
        nk_harp_flush(nh);
        zen_sleep_ms(20);
    }
    nk_harp_free(nh);
    return 0;
}

static int notification_center(void)
{
    const int width = 470, height = 408;
    struct harp_notification notes[HARP_NOTIFICATION_HISTORY];
    int count = 0;
    time_t last = -1;
    nk_harp_t *nh = nk_harp_init(cookie_tr("Notification Center"), 680, 90, width, height,
                                "/lib/fonts/default.ttf");
    if (!nh)
        return 1;
    struct nk_context *ctx = &nh->ctx;
    while (!nh->close_req)
    {
        nk_harp_feed_events(nh);
        time_t now = time(NULL);
        if (last != now)
        {
            last = now;
            count = (int)harp_notification_call(HS_NOTIFY_READ, notes);
            nk_harp_request_redraw(nh);
        }
        if (nk_begin(ctx, "Notification Center", nk_rect(0, 0, width, height), NK_WINDOW_BORDER))
        {
            nk_layout_row_dynamic(ctx, 32, 2);
            nk_label(ctx, cookie_tr("Recent notifications"), NK_TEXT_LEFT);
            if (nk_button_label(ctx, cookie_tr("Clear all")) &&
                !harp_notification_call(HS_NOTIFY_CLEAR, NULL))
                count = 0;
            nk_layout_row_dynamic(ctx, 30, 1);
            if (!count)
                nk_label(ctx, cookie_tr("You're all caught up."), NK_TEXT_LEFT);
            else if (count < 0)
                nk_label(ctx, cookie_tr("This session is unavailable."), NK_TEXT_LEFT);
            for (int i = 0; i < count; ++i)
            {
                nk_layout_row_dynamic(ctx, 24, 2);
                nk_label(ctx, notes[i].title, NK_TEXT_LEFT);
                nk_label(ctx, notes[i].sender, NK_TEXT_RIGHT);
                nk_layout_row_dynamic(ctx, 49, 1);
                nk_label_wrap(ctx, notes[i].message);
            }
        }
        nk_end(ctx);
        nk_harp_render(nh);
        nk_harp_flush(nh);
        zen_sleep_ms(20);
    }
    nk_harp_free(nh);
    return 0;
}

static int audio_player(const char *file)
{
    const int width = 490, height = 208;
    char path[300] = "";
    if (file && strlen(file) < sizeof(path))
        strcpy(path, file);
    pid_t playing = 0;
    const char *status = "Choose a WAV or MP3 file from Shelf, or enter its path.";
    nk_harp_t *nh = nk_harp_init(cookie_tr("Audio Player"), 235, 135, width, height,
                                "/lib/fonts/default.ttf");
    if (!nh)
        return 1;
    struct nk_context *ctx = &nh->ctx;
    while (!nh->close_req)
    {
        nk_harp_feed_events(nh);
        int result;
        if (playing && waitpid(playing, &result, WNOHANG) == playing)
        {
            status = WIFEXITED(result) && WEXITSTATUS(result) == 0 ?
                     "Playback ended." : "Playback stopped or failed.";
            playing = 0;
            nk_harp_request_redraw(nh);
        }
        if (nk_begin(ctx, "Audio Player", nk_rect(0, 0, width, height),
                     NK_WINDOW_BORDER | NK_WINDOW_NO_SCROLLBAR))
        {
            nk_layout_row_dynamic(ctx, 26, 1);
            nk_label(ctx, cookie_tr("Audio file"), NK_TEXT_LEFT);
            nk_layout_row_dynamic(ctx, 32, 1);
            nk_edit_string_zero_terminated(ctx, NK_EDIT_FIELD, path, sizeof(path), nk_filter_default);
            nk_layout_row_dynamic(ctx, 32, 2);
            if (nk_button_label(ctx, cookie_tr("Play")) && !playing)
            {
                const char *extension = strrchr(path, '.');
                const char *type = extension && !strcasecmp(extension, ".wav") ? "wav" :
                                   extension && !strcasecmp(extension, ".mp3") ? "mp3" : NULL;
                if (!type || path[0] != '/' || access(path, R_OK))
                    status = "Enter an accessible absolute WAV or MP3 path.";
                else
                {
                    char *args[] = {"/bin/audioctl", "-q", "-d",
                        (char *)cookie_audio_device(cookie_audio_preferred_output(geteuid() ? NULL : getenv("HOME"))), "-t",
                        (char *)type, path, NULL};
                    int pid = zen_spawn("/bin/audioctl", args);
                    if (pid > 0)
                    {
                        playing = pid;
                        status = "Playing";
                        const char *name = strrchr(path, '/');
                        harp_notify("Audio Player", name ? name + 1 : path);
                    }
                    else
                        status = "Could not start playback.";
                }
            }
            if (nk_button_label(ctx, cookie_tr("Stop")) && playing)
                kill(playing, SIGTERM);
            nk_layout_row_dynamic(ctx, 44, 1);
            nk_label_wrap(ctx, status);
        }
        nk_end(ctx);
        nk_harp_render(nh);
        nk_harp_flush(nh);
        zen_sleep_ms(20);
    }
    if (playing)
        kill(playing, SIGTERM);
    nk_harp_free(nh);
    return 0;
}

int main(int argc, char **argv)
{
    cookie_locale_init();
	if (!harp_online()) {
        fprintf(stderr, "%s: WM unreachable.\n", argv[0]);
		return -1;
	}
    const char *name = strrchr(argv[0], '/');
    name = name ? name + 1 : argv[0];
    if (!strcmp(name, "task_manager"))
        return task_manager();
    if (!strcmp(name, "notification_center"))
        return notification_center();
    if (!strcmp(name, "audio_player"))
        return audio_player(argc > 1 ? argv[1] : NULL);
    utsname_t u;
    memset(&u, 0, sizeof(u));
    uname(&u);

    fb_info_t fb;
    memset(&fb, 0, sizeof(fb));
    zen_display_info(&fb);

    char line_res[64];
    snprintf(line_res, sizeof(line_res), "%llu x %llu, %u bpp",
             (unsigned long long)fb.width, (unsigned long long)fb.height, fb.bpp);

    nk_harp_t *nh = nk_harp_init("System Info - " KESHOS_NAME, 140, 90, WIN_W, WIN_H,
                                  "/lib/fonts/default.ttf");
    if (!nh) return 1;

    while (!nh->close_req) {
        nk_harp_feed_events(nh);

        if (nk_begin(&nh->ctx, "System Info",
            nk_rect(0, 0, WIN_W, WIN_H),
            NK_WINDOW_BORDER | NK_WINDOW_NO_SCROLLBAR)) {

            nk_layout_row_dynamic(&nh->ctx, 22, 2);
            nk_label(&nh->ctx, cookie_tr("System"), NK_TEXT_LEFT);
            nk_label(&nh->ctx, KESHOS_PUBLIC_NAME, NK_TEXT_LEFT);

            nk_layout_row_dynamic(&nh->ctx, 22, 2);
            nk_label(&nh->ctx, cookie_tr("Host name"), NK_TEXT_LEFT);
            nk_label(&nh->ctx, u.nodename, NK_TEXT_LEFT);

            nk_layout_row_dynamic(&nh->ctx, 22, 2);
            nk_label(&nh->ctx, cookie_tr("Developer"), NK_TEXT_LEFT);
            nk_label(&nh->ctx, KESHOS_DEVELOPER, NK_TEXT_LEFT);

            nk_layout_row_dynamic(&nh->ctx, 22, 2);
            nk_label(&nh->ctx, cookie_tr("Organization"), NK_TEXT_LEFT);
            nk_label(&nh->ctx, KESHOS_ORGANIZATION, NK_TEXT_LEFT);

            nk_layout_row_dynamic(&nh->ctx, 22, 2);
            nk_label(&nh->ctx, cookie_tr("Language"), NK_TEXT_LEFT);
            nk_label(&nh->ctx, cookie_language_names[cookie_locale_get()], NK_TEXT_LEFT);

            nk_layout_row_dynamic(&nh->ctx, 22, 2);
            nk_label(&nh->ctx, cookie_tr("Build"), NK_TEXT_LEFT);
            nk_label(&nh->ctx, u.version, NK_TEXT_LEFT);

            nk_layout_row_dynamic(&nh->ctx, 22, 2);
            nk_label(&nh->ctx, cookie_tr("Machine"), NK_TEXT_LEFT);
            nk_label(&nh->ctx, u.machine, NK_TEXT_LEFT);

            nk_layout_row_dynamic(&nh->ctx, 22, 2);
            nk_label(&nh->ctx, cookie_tr("Display"), NK_TEXT_LEFT);
            nk_label(&nh->ctx, line_res, NK_TEXT_LEFT);
        }
        nk_end(&nh->ctx);

        nk_harp_render(nh);
        nk_harp_flush(nh);
        zen_sleep_ms(20);
    }
    nk_harp_free(nh);
    return 0;
}
