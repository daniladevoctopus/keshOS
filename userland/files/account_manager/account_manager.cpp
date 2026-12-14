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

#include "store.hpp"

using namespace accounts;

static int error(const char *message)
{
    fprintf(stderr, "account-manager: %s\n", message);
    return 1;
}

static bool set_password(Record &entry)
{
    char password[password_capacity] = {}, repeat[password_capacity] = {};
    bool valid_input = password_line("New password: ", password) &&
                       password_line("Confirm password: ", repeat) &&
                       strlen(password) >= 12 && !strcmp(password, repeat);
    if (valid_input)
        valid_input = hardware_random(entry.salt);
    if (valid_input)
        derive(password, entry.salt, entry.password_hash);
    wipe(password, sizeof(password));
    wipe(repeat, sizeof(repeat));
    return valid_input;
}

static int create(Store &store, const char *name, bool admin)
{
    if (!store.admin_count() && !admin)
        return error("Create the first account as an administrator.");
    Record record = {};
    record.admin = admin;
    strcpy(record.name, name);
    strcpy(record.display, name);
    if (!set_password(record))
        return error("Passwords must match, contain at least 12 bytes, and have a hardware entropy source.");
    const char *failure = commit_new(store, record);
    return failure ? error(failure) : 0;
}

static int usage()
{
    fputs("Usage: account-manager list | create USER admin|standard | passwd USER | display USER NAME | avatar USER PNG|- | role USER admin|standard | remove USER\n", stderr);
    return 2;
}

static uint32_t png_integer(const uint8_t *bytes)
{
    return (uint32_t(bytes[0]) << 24) | (uint32_t(bytes[1]) << 16) |
           (uint32_t(bytes[2]) << 8) | bytes[3];
}

static bool copy_avatar(Record &entry, const char *source, uint32_t generation)
{
    if (!strcmp(source, "-")) {
        entry.avatar_generation = 0;
        return true;
    }
    if (generation == UINT32_MAX)
        return false;
    int input = open(source, O_RDONLY);
    if (input < 0)
        return false;
    struct stat info;
    uint8_t header[33];
    const uint8_t png_prefix[] = {137, 80, 78, 71, 13, 10, 26, 10, 0, 0, 0, 13, 'I', 'H', 'D', 'R'};
    if (fstat(input, &info) != 0 || !S_ISREG(info.st_mode) ||
        info.st_size < sizeof(header) || info.st_size > 4 * 1024 * 1024 ||
        !transfer(input, header, sizeof(header), false) || memcmp(header, png_prefix, sizeof(png_prefix)) ||
        !png_integer(header + 16) || png_integer(header + 16) > 2048 ||
        !png_integer(header + 20) || png_integer(header + 20) > 2048) {
        close(input);
        return false;
    }

    entry.avatar_generation = generation + 1;
    char path[64];
    avatar_path(entry, path);
    int output = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    bool ok = output >= 0 && transfer(output, header, sizeof(header), true);
    char buffer[4096];
    for (size_t left = size_t(info.st_size) - sizeof(header); ok && left;) {
        size_t count = left < sizeof(buffer) ? left : sizeof(buffer);
        ok = transfer(input, buffer, count, false) && transfer(output, buffer, count, true);
        left -= count;
    }
    close(input);
    if (output >= 0) {
        if (ok)
            ok = fsync(output) == 0;
        if (close(output) != 0)
            ok = false;
        if (!ok)
            unlink(path);
    }
    return ok;
}

extern "C" int main(int argc, char **argv)
{
    if (geteuid() != 0)
        return error("Administrator privileges are required.");
    if (argc < 2)
        return usage();
    const char *command = argv[1];
    Store store;
    if (argc == 2 && !strcmp(command, "list")) {
        if (!store.load())
            return error("Account database is unavailable or damaged.");
        for (const Record &entry : store.data.records) {
            if (!entry.uid)
                continue;
            char path[64];
            avatar_path(entry, path);
            printf("%s\t%u\t%s\t%s\t%s\n", entry.name, entry.uid,
                   entry.admin ? "admin" : "standard", entry.display, path);
        }
        return 0;
    }
    bool uses_role = !strcmp(command, "create") || !strcmp(command, "role");
    bool changing_display = !strcmp(command, "display");
    bool changing_avatar = !strcmp(command, "avatar");
    bool removing = !strcmp(command, "remove");
    bool changing_password = !strcmp(command, "passwd");
    if ((!uses_role && !changing_display && !changing_avatar && !removing && !changing_password) ||
        argc != (uses_role || changing_display || changing_avatar ? 4 : 3) || !login_name(argv[2]))
        return usage();
    bool admin = uses_role && !strcmp(argv[3], "admin");
    if (uses_role && !admin && strcmp(argv[3], "standard"))
        return usage();
    if (changing_display && !display_name(argv[3]))
        return error("Display names must contain 1 to 63 printable ASCII characters.");

    WriteLock lock;
    if (!lock.acquire() || !store.load())
        return error("Unable to lock or load the account database.");
    if (!strcmp(command, "create"))
        return create(store, argv[2], admin);
    Record *entry = store.find(argv[2]);
    if (!entry)
        return error("Account not found.");
    if (entry->admin && (removing || (uses_role && !admin)) && store.admin_count() == 1)
        return error("At least one administrator is required.");
    if (removing)
        *entry = {};
    else if (uses_role)
        entry->admin = admin;
    else if (changing_display)
        strcpy(entry->display, argv[3]);
    else if (changing_avatar) {
        if (!copy_avatar(*entry, argv[3], store.data.generation))
            return error("Avatar must be a readable PNG up to 2048 by 2048 pixels and 4 MiB.");
    }
    else if (!set_password(*entry))
        return error("Passwords must match, contain at least 12 bytes, and have a hardware entropy source.");
    if (!store.save())
        return error("Account state could not be committed.");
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
