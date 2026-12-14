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

#ifndef COOKIE_AUDIO_H
#define COOKIE_AUDIO_H

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include "../userlib.h"

#define COOKIE_SOUND_NAME 0x4105
#define COOKIE_SOUND_VOLUME 0x4104
#define COOKIE_SOUND_SET_VOLUME 0x4103
#define COOKIE_SOUND_MUTE 0x4106
#define COOKIE_SOUND_SET_MUTE 0x4107

static inline const char *cookie_audio_device(unsigned output)
{
    return output == 1 ? "/dev/dsp1" : "/dev/dsp";
}

static inline int cookie_audio_ioctl(unsigned output, unsigned operation, void *value)
{
    int fd = open(cookie_audio_device(output), O_WRONLY);
    if (fd < 0)
        return -1;
    int result = zen_ioctl(fd, operation, value);
    close(fd);
    return result;
}

static inline int cookie_audio_preferences_path(const char *home, char *path, size_t size)
{
    char account[64];
    if (!home && zen_account_home(account, sizeof(account)) == 0)
        home = account;
    if (!home || home[0] != '/' || !home[1])
        return -1;
    int length = snprintf(path, size, "%s/.sound-output", home);
    return length < 0 || (size_t)length >= size ? -1 : 0;
}

static inline unsigned cookie_audio_preferred_output(const char *home)
{
    char path[300];
    unsigned output = 0;
    if (!cookie_audio_preferences_path(home, path, sizeof(path)))
    {
        FILE *file = fopen(path, "r");
        if (file)
        {
            output = fgetc(file) == '1';
            fclose(file);
        }
    }
    char name[16];
    return output && cookie_audio_ioctl(output, COOKIE_SOUND_NAME, name) != 0 ? 0 : output;
}

#endif

/*
 * ──────────────────────────────────────────────
 * End of file
 *
 * Developed by Danila_Dev13
 * SneakDeak Technologies, 2026
 * ──────────────────────────────────────────────
 */
