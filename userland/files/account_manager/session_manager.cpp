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
#include "../../include/account_greeter.h"
#include "../../userlib.h"
#include <stdlib.h>
#include <sys/wait.h>
#include <time.h>
#include <poll.h>
#include <strings.h>

constexpr uint64_t spawn_account = 118;

static int failure(const char *message)
{
    fprintf(stderr, "session-manager: %s\n", message);
    return 1;
}

static const char *greeter_create(const greeter_request &request)
{
    accounts::WriteLock lock;
    accounts::Store store;
    if (!lock.acquire() || !store.load())
        return "Account storage is unavailable.";
    if (store.active >= 0)
        return "The first account already exists.";
    if (!accounts::login_name(request.name))
        return "Use a lowercase name starting with a letter.";
    if (strlen(request.password) < 12)
        return "Use at least 12 characters for the password.";
    accounts::Record entry = {};
    entry.admin = 1;
    strcpy(entry.name, request.name);
    strcpy(entry.display, request.name);
    if (!accounts::hardware_random(entry.salt))
        return "Secure random data is unavailable.";
    accounts::derive(request.password, entry.salt, entry.password_hash);
    const char *error = accounts::commit_new(store, entry);
    accounts::wipe(&entry, sizeof(entry));
    return error;
}

static int start_program(const greeter_request &request, uint32_t uid, const char *name)
{
    char path[sizeof(request.launch_path)], arguments[sizeof(request.launch_args)];
    memcpy(path, request.launch_path, sizeof(path));
    memcpy(arguments, request.launch_args, sizeof(arguments));
    if (!memchr(path, 0, sizeof(path)) || !memchr(arguments, 0, sizeof(arguments)) ||
        strncmp(path, "/bin/", 5) || !path[5] || path[5] == '.' ||
        strpbrk(path + 5, "/\\:~ ") || !uid)
        return -1;
    char *argv[18] = {path};
    int argc = 1;
    char *save = nullptr;
    for (char *token = strtok_r(arguments, " \t", &save); token && argc < 17;
         token = strtok_r(nullptr, " \t", &save))
        argv[argc++] = token;
    return static_cast<int>(_sc_ret(_syscall5(spawn_account, reinterpret_cast<uint64_t>(path), argc,
        reinterpret_cast<uint64_t>(argv), uid, reinterpret_cast<uint64_t>(name))));
}

static int start_kpm(const greeter_request &request)
{
    char path[] = "/bin/kpm";
    char target[sizeof(request.launch_path)];
    memcpy(target, request.launch_path, sizeof(target));
    if (!memchr(target, 0, sizeof(target)) || target[0] == '-')
        return -1;
    for (const char *c = target; *c; ++c)
        if (!((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '-' || *c == '_'))
            return -1;
    char sync[] = "sync", install[] = "install", update[] = "update", remove[] = "remove";
    char *command;
    switch (request.action) {
    case HS_KPM_SYNC: if (*target) return -1; command = sync; break;
    case HS_KPM_INSTALL: if (!*target) return -1; command = install; break;
    case HS_KPM_UPDATE: command = update; break;
    case HS_KPM_REMOVE: if (!*target) return -1; command = remove; break;
    default: return -1;
    }
    char *argv[] = {path, command, *target ? target : nullptr, nullptr};
    return zen_spawn(path, argv);
}

static bool import_avatar(const char *source, const char *operator_name, uint32_t operator_uid,
                          uint32_t target_uid, uint32_t generation, char (&dest)[80])
{
    char home[40], scratch[88];
    static unsigned serial;
    snprintf(home, sizeof(home), "/home/%s/", operator_name);
    size_t length = strnlen(source, 128);
    if (length < 5 || length >= 128 || strncmp(source, home, strlen(home)) ||
        strcasecmp(source + length - 4, ".png"))
        return false;
    snprintf(scratch, sizeof(scratch), "%s.avatar-%u-%u", home, (unsigned)getpid(), ++serial);
    char shelf[] = "/bin/shelf", command[] = "--prepare-avatar";
    char *argv[] = {shelf, command, const_cast<char *>(source), scratch, nullptr};
    int pid = static_cast<int>(_sc_ret(_syscall5(spawn_account, reinterpret_cast<uint64_t>(shelf), 4,
        reinterpret_cast<uint64_t>(argv), operator_uid, reinterpret_cast<uint64_t>(operator_name))));
    int status;
    if (pid < 0 || waitpid(pid, &status, 0) != pid || !WIFEXITED(status) || WEXITSTATUS(status)) {
        unlink(scratch);
        return false;
    }
    uint8_t pixels[GREETER_AVATAR_EDGE * GREETER_AVATAR_EDGE * 4];
    int fd = open(scratch, O_RDONLY);
    char extra;
    bool ok = fd >= 0 && accounts::transfer(fd, pixels, sizeof(pixels), false) && read(fd, &extra, 1) == 0;
    if (fd >= 0)
        close(fd);
    unlink(scratch);
    if (!ok)
        return false;
    snprintf(dest, sizeof(dest), "/etc/keshos/avatar-%u-%u.rgba", target_uid, generation);
    fd = open(dest, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0)
        return false;
    ok = accounts::transfer(fd, pixels, sizeof(pixels), true) && fsync(fd) == 0;
    if (close(fd))
        ok = false;
    if (!ok)
        unlink(dest);
    return ok;
}

static const char *change_account(const greeter_request &request, uint32_t active_uid, const char *active_name)
{
    if (!accounts::login_name(request.name))
        return "Enter a valid lowercase account name.";
    accounts::WriteLock lock;
    accounts::Store store;
    if (!lock.acquire() || !store.load())
        return "The account database is unavailable.";
    accounts::Record *entry = store.find(request.name);
    accounts::Record created = {};
    uint32_t removed_uid = 0;
    char imported[80] = {};
    if (request.action == GREETER_ADD_ACCOUNT) {
        if (entry)
            return "The account already exists.";
        entry = &created;
        strcpy(entry->name, request.name);
        strcpy(entry->display, request.name);
    } else if (!entry) {
        return "Account not found.";
    }
    switch (request.action) {
    case GREETER_ADD_ACCOUNT: case GREETER_CHANGE_PASSWORD:
        if (strlen(request.password) < 12)
            return "Use at least 12 characters for the password.";
        if (!accounts::hardware_random(entry->salt))
            return "Secure random data is unavailable.";
        accounts::derive(request.password, entry->salt, entry->password_hash);
        if (request.action == GREETER_ADD_ACCOUNT) {
            const char *result = accounts::commit_new(store, created);
            accounts::wipe(&created, sizeof(created));
            return result;
        }
        break;
    case GREETER_REMOVE_ACCOUNT:
    case GREETER_CHANGE_ROLE:
        if (entry->admin && store.admin_count() == 1)
            return "At least one administrator is required.";
        if (request.action == GREETER_REMOVE_ACCOUNT) {
            if (entry->uid == active_uid)
                return "Sign out of this account before removing it.";
            removed_uid = entry->uid;
            *entry = {};
        } else {
            entry->admin = !entry->admin;
        }
        break;
    case GREETER_CHANGE_DISPLAY:
        if (!memchr(request.launch_path, 0, sizeof(request.launch_path)) ||
            !accounts::display_name(request.launch_path))
            return "Enter a display name of 1 to 63 characters.";
        strcpy(entry->display, request.launch_path);
        break;
    case GREETER_RESET_AVATAR:
        entry->avatar_generation = 0;
        break;
    case GREETER_IMPORT_AVATAR:
        if (store.data.generation == UINT32_MAX ||
            !import_avatar(request.launch_path, active_name, active_uid, entry->uid,
                           store.data.generation + 1, imported))
            return "Choose a readable PNG within your home folder.";
        entry->avatar_generation = store.data.generation + 1;
        break;
    default:
        return "Unknown account operation.";
    }
    if (!store.save()) {
        if (imported[0])
            unlink(imported);
        return "The account change could not be saved.";
    }
    if (removed_uid)
        _syscall1(SESSION_END_ACCOUNT_CALL, removed_uid);
    return nullptr;
}

static int serve_greeter(const char *input_fd, const char *output_fd)
{
    char *input_end, *output_end;
    long input = strtol(input_fd, &input_end, 10);
    long output = strtol(output_fd, &output_end, 10);
    const int descriptor_limit = 128;
    if (*input_end || *output_end || input < 3 || input >= descriptor_limit ||
        output < 3 || output >= descriptor_limit || input == output)
        return 1;
    for (int fd = 0; fd < descriptor_limit; ++fd)
        if (fd != input && fd != output)
            close(fd);
    if (zen_fd_noinherit(input) != 0 || zen_fd_noinherit(output) != 0)
        return 1;

    greeter_request request;
    unsigned failures = 0;
    time_t expires = 0;
    uint32_t active_uid = 0;
    char active_name[32] = {};
    int children[64] = {};
    struct { uint32_t uid; int pid; } desktops[GREETER_ACCOUNT_MAX] = {};
    int package_job = 0;
    int package_status = -1;
    int accounts_open = 0;
    for (;;) {
        for (auto &child : children)
            if (child && waitpid(child, nullptr, WNOHANG) == child)
                child = 0;
        for (auto &desktop : desktops)
            if (desktop.pid && waitpid(desktop.pid, nullptr, WNOHANG) == desktop.pid)
                desktop = {};
        if (package_job) {
            int result;
            if (waitpid(package_job, &result, WNOHANG) == package_job) {
                package_job = 0;
                package_status = WIFEXITED(result) && WEXITSTATUS(result) == 0;
            }
        }
        pollfd available = {static_cast<int>(input), POLLIN, 0};
        int ready = poll(&available, 1, 200);
        if (!ready || (ready < 0 && errno == EINTR))
            continue;
        if (ready < 0 || !accounts::transfer(input, &request, sizeof(request), false))
            break;
        greeter_reply reply = {};
        if (!memchr(request.name, '\0', sizeof(request.name)) ||
            !memchr(request.password, '\0', sizeof(request.password))) {
            strcpy(reply.message, "Invalid request.");
        } else if (request.operation == GREETER_CREATE_FIRST) {
            const char *error = greeter_create(request);
            reply.ok = !error;
            strcpy(reply.message, error ? error : "Account created. Sign in with your password.");
        } else if (request.operation == GREETER_PAUSE_SESSION || request.operation == GREETER_SIGN_OUT) {
            if (request.operation == GREETER_SIGN_OUT && active_uid)
                _syscall1(SESSION_END_ACCOUNT_CALL, active_uid);
            active_uid = 0;
            accounts_open = 0;
            active_name[0] = 0;
            reply.ok = 1;
        } else if (request.operation == GREETER_ACCOUNTS_CLOSE) {
            accounts_open = 0;
            reply.ok = 1;
        } else if (request.operation == GREETER_KPM_STATUS && active_uid) {
            strcpy(reply.message, package_job ? "The package service is working." :
                   package_status > 0 ? "Package operation completed." :
                   package_status == 0 ? "Package operation failed." : "No recent package operation.");
            reply.ok = 1;
        } else if (request.operation == GREETER_ACCOUNTS_CHANGE) {
            const char *error = active_uid && accounts_open
                ? change_account(request, active_uid, active_name) : "Administrator authorization is required.";
            reply.ok = !error;
            strcpy(reply.message, error ? error : "Account changes saved.");
        } else if (request.operation == GREETER_START_DESKTOP && active_uid) {
            bool running = false;
            for (const auto &desktop : desktops)
                running |= desktop.uid == active_uid;
            if (running) {
                reply.ok = 1;
            } else {
                strcpy(request.launch_path, "/bin/shelf");
                strcpy(request.launch_args, "--desktop");
                for (auto &desktop : desktops) {
                    if (desktop.uid)
                        continue;
                    int pid = start_program(request, active_uid, active_name);
                    if (pid > 0) {
                        desktop = {active_uid, pid};
                        reply.ok = 1;
                    }
                    break;
                }
            }
        } else if (request.operation == GREETER_START_PROGRAM) {
            for (auto &child : children) {
                if (child)
                    continue;
                int pid = start_program(request, active_uid, active_name);
                if (pid > 0) {
                    child = pid;
                    reply.ok = 1;
                }
                break;
            }
        } else {
            accounts::Store store;
            if (!store.load()) {
                strcpy(reply.message, "Account storage is unavailable.");
            } else if (request.operation == GREETER_LIST) {
                for (const accounts::Record &entry : store.data.records) {
                    if (!entry.uid)
                        continue;
                    auto &item = reply.accounts[reply.count++];
                    item.uid = entry.uid;
                    item.admin = entry.admin;
                    item.avatar_generation = entry.avatar_generation;
                    strcpy(item.name, entry.name);
                    strcpy(item.display, entry.display);
                }
                reply.ok = 1;
            } else if (request.operation == GREETER_VERIFY || request.operation == GREETER_KPM ||
                       request.operation == GREETER_ACCOUNTS_OPEN) {
                timespec now = {};
                int package = request.operation == GREETER_KPM;
                int change = request.operation == GREETER_ACCOUNTS_OPEN;
                const accounts::Record *record = store.find(request.name);
                if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) {
                    strcpy(reply.message, "The authentication clock is unavailable.");
                } else if (failures >= 5 && now.tv_sec < expires) {
                    strcpy(reply.message, "Too many attempts. Try again in 30 seconds.");
                } else if (accounts::password_matches(store, request.name, request.password) &&
                           (!(package || change) || (active_uid && record && record->admin))) {
                    failures = 0;
                    if (package) {
                        if (package_job) {
                            strcpy(reply.message, "A package operation is already running.");
                        } else {
                            int pid = start_kpm(request);
                            if (pid > 0) {
                                package_job = pid;
                                package_status = -1;
                                reply.ok = 1;
                                strcpy(reply.message, "Authorized. The package service is working.");
                            } else {
                                strcpy(reply.message, "The package operation could not be started.");
                            }
                        }
                    } else if (change) {
                        accounts_open = 1;
                        reply.ok = 1;
                    } else {
                        reply.uid = record->uid;
                        active_uid = reply.uid;
                        strcpy(active_name, request.name);
                        reply.ok = 1;
                    }
                } else {
                    if (!failures || now.tv_sec >= expires) {
                        failures = 0;
                        expires = now.tv_sec + 30;
                    }
                    if (++failures == 5)
                        expires = now.tv_sec + 30;
                    zen_sleep_ms(500);
                    strcpy(reply.message, failures == 5 ?
                        "Too many attempts. Try again in 30 seconds." : "Incorrect name or password.");
                }
            }
        }
        accounts::wipe(&request, sizeof(request));
        if (!accounts::transfer(output, &reply, sizeof(reply), true))
            return 1;
    }
    accounts::wipe(&request, sizeof(request));
    return 0;
}

extern "C" int main(int argc, char **argv)
{
    if (argc == 4 && !strcmp(argv[1], "--greeter-service")) {
        if (geteuid() != 0)
            return failure("This command requires a trusted supervisor.");
        return serve_greeter(argv[2], argv[3]);
    }
    if (argc < 4 || strcmp(argv[1], "run") || !accounts::login_name(argv[2]) ||
        argv[3][0] != '/' || argc > 64)
        return failure("Usage: session-manager run USER /path/to/native-program [arguments]");
    if (geteuid() != 0)
        return failure("This command requires a trusted supervisor.");

    accounts::Store store;
    if (!store.load())
        return failure("Account database is unavailable or damaged.");
    if (!accounts::authenticate(store, argv[2]))
        return failure("Authentication failed.");

    const accounts::Record *account = store.find(argv[2]);
    const uint32_t uid = account->uid;
    accounts::wipe(&store.data, sizeof(store.data));
    int child = static_cast<int>(_sc_ret(_syscall5(spawn_account, reinterpret_cast<uint64_t>(argv[3]),
                                  argc - 3, reinterpret_cast<uint64_t>(argv + 3), uid,
                                  reinterpret_cast<uint64_t>(argv[2]))));
    if (child < 0)
        return failure("Unable to launch the account process.");
    int status;
    pid_t result;
    do {
        result = waitpid(child, &status, 0);
    } while (result < 0 && errno == EINTR);
    if (result != child)
        return failure("Unable to collect the account process.");
    return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}

/*
 * ──────────────────────────────────────────────
 * End of file
 *
 * Developed by Danila_Dev13
 * SneakDeak Technologies, 2026
 * ──────────────────────────────────────────────
 */
