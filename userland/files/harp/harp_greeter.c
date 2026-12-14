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

#include "../../include/kesh_utf8.h"
#include "../../include/cookie_locale.h"
#include "harp_draw.h"
#include "harp_input.h"
#include "harp_proto.h"
#include "../../include/account_greeter.h"
#include "../../include/cookie_theme.h"
#include "../../userlib.h"

#include <errno.h>
#include <linux/input.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

enum field { FIELD_NAME, FIELD_PASSWORD, FIELD_CONFIRM };
typedef struct { int x, y, w, h; } box_t;

static int request_fd = -1, reply_fd = -1;
static int available, enrolling, selected, greeter_dirty = 1;
static enum field focus = FIELD_PASSWORD;
static char name[32], password[GREETER_PASSWORD_MAX], confirmation[GREETER_PASSWORD_MAX];
static uint32_t authenticated_uid, locked_uid;
static char authenticated_name[32];
static unsigned admin_action, admin_phase, edit_action;
static int admin_done;
static char admin_target[64], edit_text[128];
static box_t admin_buttons[7], admin_cancel;
static char notice[112];
static struct greeter_reply identity;
static box_t card, fields[3], action, previous, next, power, reboot;

static void clear_secret(char *p, size_t size)
{
    volatile char *out = p;
    while (size--)
        *out++ = 0;
}

static int send_all(int fd, void *buffer, size_t size, int sending)
{
    char *ptr = buffer;
    while (size) {
        ssize_t count = sending ? write(fd, ptr, size) : read(fd, ptr, size);
        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0)
            return 0;
        ptr += count;
        size -= (size_t)count;
    }
    return 1;
}

static int start_service(void)
{
    int requests[2], replies[2];
    if (pipe(requests) < 0)
        return 0;
    if (pipe(replies) < 0) {
        close(requests[0]);
        close(requests[1]);
        return 0;
    }
    char input[16], output[16];
    snprintf(input, sizeof(input), "%d", requests[0]);
    snprintf(output, sizeof(output), "%d", replies[1]);
    char *argv[] = {"/bin/session-manager", "--greeter-service", input, output, NULL};
    int pid = zen_spawn(argv[0], argv);
    close(requests[0]);
    close(replies[1]);
    if (pid < 0) {
        close(requests[1]);
        close(replies[0]);
        return 0;
    }
    request_fd = requests[1];
    reply_fd = replies[0];
    return 1;
}

static int contact(uint32_t operation, const char *account, const char *secret, struct greeter_reply *reply)
{
    struct greeter_request request = {.operation = operation};
    if (account)
        snprintf(request.name, sizeof(request.name), "%s", account);
    if (secret)
        snprintf(request.password, sizeof(request.password), "%s", secret);
    int sent = request_fd >= 0 && send_all(request_fd, &request, sizeof(request), 1);
    clear_secret(request.password, sizeof(request.password));
    if (sent && send_all(reply_fd, reply, sizeof(*reply), 0))
        return 1;
    available = 0;
    snprintf(notice, sizeof(notice), "%s", cookie_tr("Account service unavailable."));
    return 0;
}

static int admin_contact(unsigned operation, unsigned action_code, const char *account, const char *secret,
                         const char *value, struct greeter_reply *reply)
{
    struct greeter_request request = {.operation = operation, .action = action_code};
    if (account)
        snprintf(request.name, sizeof(request.name), "%s", account);
    if (secret)
        snprintf(request.password, sizeof(request.password), "%s", secret);
    if (value)
        snprintf(request.launch_path, sizeof(request.launch_path), "%s", value);
    int sent = request_fd >= 0 && send_all(request_fd, &request, sizeof(request), 1);
    clear_secret(request.password, sizeof(request.password));
    if (sent && send_all(reply_fd, reply, sizeof(*reply), 0))
        return 1;
    snprintf(notice, sizeof(notice), "%s", cookie_tr("Account service unavailable."));
    return 0;
}

int harp_session_request(unsigned operation, const char *path, const char *arguments)
{
    struct greeter_request request = {.operation = operation};
    struct greeter_reply reply;
    if (path)
        snprintf(request.launch_path, sizeof(request.launch_path), "%s", path);
    if (arguments)
        snprintf(request.launch_args, sizeof(request.launch_args), "%s", arguments);
    return request_fd >= 0 && send_all(request_fd, &request, sizeof(request), 1) &&
        send_all(reply_fd, &reply, sizeof(reply), 0) && reply.ok;
}

static void load_identities(void)
{
    if (contact(GREETER_LIST, NULL, NULL, &identity) && identity.ok &&
        identity.count <= GREETER_ACCOUNT_MAX) {
        if (admin_action && !admin_phase) {
            unsigned admins = 0;
            for (unsigned i = 0; i < identity.count; ++i)
                if (identity.accounts[i].admin)
                    identity.accounts[admins++] = identity.accounts[i];
            identity.count = admins;
        }
        available = 1;
        enrolling = identity.count == 0;
        focus = enrolling ? FIELD_NAME : FIELD_PASSWORD;
        if (selected >= (int)identity.count)
            selected = 0;
        if (locked_uid) {
            for (unsigned i = 0; i < identity.count; ++i) {
                if (identity.accounts[i].uid == locked_uid) {
                    selected = i;
                    return;
                }
            }
            available = 0;
            snprintf(notice, sizeof(notice), "%s", cookie_tr("The locked account is unavailable."));
        }
    } else {
        available = 0;
        if (identity.message[0])
            snprintf(notice, sizeof(notice), "%s", identity.message);
    }
}

static void submit(void)
{
    if (!available)
        return;
    struct greeter_reply reply = {0};
    if (enrolling) {
        if (focus != FIELD_CONFIRM) {
            focus++;
            greeter_dirty = 1;
            return;
        }
        if (strcmp(password, confirmation)) {
            snprintf(notice, sizeof(notice), "%s", cookie_tr("The passwords do not match."));
            clear_secret(confirmation, sizeof(confirmation));
            greeter_dirty = 1;
            return;
        }
        if (contact(GREETER_CREATE_FIRST, name, password, &reply)) {
            if (reply.ok)
                load_identities();
            if (!reply.ok || available)
                snprintf(notice, sizeof(notice), "%s", reply.message);
        }
    } else if (contact(GREETER_VERIFY, identity.accounts[selected].name, password, &reply)) {
        if (reply.ok && (!locked_uid || locked_uid == reply.uid)) {
            authenticated_uid = reply.uid;
            snprintf(authenticated_name, sizeof(authenticated_name), "%s", identity.accounts[selected].name);
            zen_log("harp: local account verified by session service", 4, 0);
        } else
            snprintf(notice, sizeof(notice), "%s", reply.message);
    }
    clear_secret(password, sizeof(password));
    clear_secret(confirmation, sizeof(confirmation));
    greeter_dirty = 1;
}

static void change_account(int step)
{
    if (!locked_uid && !enrolling && identity.count > 1) {
        selected = (selected + step + (int)identity.count) % (int)identity.count;
        clear_secret(password, sizeof(password));
        notice[0] = 0;
        greeter_dirty = 1;
    }
}

static void admin_submit(void)
{
    struct greeter_reply reply = {0};
    if (!admin_phase) {
        if (!identity.count)
            return;
        unsigned operation = admin_action == HS_ACCOUNTS ? GREETER_ACCOUNTS_OPEN : GREETER_KPM;
        if (admin_contact(operation, admin_action, identity.accounts[selected].name, password,
                          admin_target, &reply)) {
            snprintf(notice, sizeof(notice), "%s", reply.message);
            if (reply.ok) {
                admin_phase = admin_action == HS_ACCOUNTS ? 1 : 2;
                if (admin_phase == 1)
                    load_identities();
            }
        }
    } else if (admin_phase == 1 && edit_action) {
        if (edit_action == GREETER_ADD_ACCOUNT && focus == FIELD_NAME) {
            focus = FIELD_PASSWORD;
            greeter_dirty = 1;
            return;
        }
        const char *target = edit_action == GREETER_ADD_ACCOUNT ? edit_text : identity.accounts[selected].name;
        if (admin_contact(GREETER_ACCOUNTS_CHANGE, edit_action, target, password, edit_text, &reply)) {
            snprintf(notice, sizeof(notice), "%s", reply.message);
            if (reply.ok) {
                edit_action = 0;
                edit_text[0] = 0;
                load_identities();
            }
        }
    } else if (admin_phase == 2) {
        admin_done = 1;
    }
    clear_secret(password, sizeof(password));
    greeter_dirty = 1;
}

static void admin_key(uint16_t code, int symbol)
{
    if (code == KEY_ESC) {
        if (edit_action) {
            edit_action = 0;
            clear_secret(password, sizeof(password));
        } else {
            admin_done = 1;
        }
    } else if (code == KEY_ENTER || code == KEY_KPENTER) {
        admin_submit();
    } else if ((code == KEY_LEFT || code == KEY_RIGHT) && !edit_action) {
        change_account(code == KEY_LEFT ? -1 : 1);
    } else if (code == KEY_TAB && edit_action == GREETER_ADD_ACCOUNT) {
        focus = focus == FIELD_NAME ? FIELD_PASSWORD : FIELD_NAME;
    } else {
        int text = edit_action == GREETER_CHANGE_DISPLAY || edit_action == GREETER_IMPORT_AVATAR ||
                   (edit_action == GREETER_ADD_ACCOUNT && focus == FIELD_NAME);
        char *field = text ? edit_text : password;
        size_t capacity = text ? sizeof(edit_text) : sizeof(password);
        if (code == KEY_BACKSPACE)
            kesh_utf8_backspace(field);
        else if (!(input_modifiers() & (HARP_MOD_CTRL | HARP_MOD_ALT)) && symbol >= 32 &&
                 symbol != 127 && (symbol <= 126 || focus != FIELD_NAME ||
                                   edit_action == GREETER_CHANGE_DISPLAY))
            kesh_utf8_append(field, capacity, symbol);
    }
    greeter_dirty = 1;
}

static void on_greeter_key(uint16_t code, int symbol)
{
    if (!code) {
        greeter_dirty = 1;
        return;
    }
    if (admin_action) {
        admin_key(code, symbol);
        return;
    }
    if (!available || authenticated_uid)
        return;
    if (code == KEY_ENTER || code == KEY_KPENTER) {
        submit();
        return;
    }
    if (!enrolling && (code == KEY_LEFT || code == KEY_RIGHT)) {
        change_account(code == KEY_LEFT ? -1 : 1);
        return;
    }
    if (code == KEY_TAB && enrolling) {
        focus = (focus + 1) % 3;
        greeter_dirty = 1;
        return;
    }
    if (code == KEY_ESC) {
        clear_secret(password, sizeof(password));
        clear_secret(confirmation, sizeof(confirmation));
        notice[0] = 0;
        greeter_dirty = 1;
        return;
    }
    char *field = focus == FIELD_NAME ? name : focus == FIELD_PASSWORD ? password : confirmation;
    size_t capacity = focus == FIELD_NAME ? sizeof(name) : sizeof(password);
    if (code == KEY_BACKSPACE)
        kesh_utf8_backspace(field);
    else if (!(input_modifiers() & (HARP_MOD_CTRL | HARP_MOD_ALT)) &&
             symbol >= 32 && symbol != 127 && (focus != FIELD_NAME || symbol <= 126))
        kesh_utf8_append(field, capacity, symbol);
    greeter_dirty = 1;
}

static int inside(box_t b, int x, int y)
{
    return x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h;
}

static void click(int x, int y)
{
    if (admin_action) {
        if (inside(admin_cancel, x, y))
            admin_key(KEY_ESC, 0);
        else if (!edit_action && inside(previous, x, y))
            change_account(-1);
        else if (!edit_action && inside(next, x, y))
            change_account(1);
        else if (inside(action, x, y))
            admin_submit();
        else if (edit_action == GREETER_ADD_ACCOUNT && inside(fields[FIELD_NAME], x, y))
            focus = FIELD_NAME;
        else if (edit_action == GREETER_ADD_ACCOUNT && inside(fields[FIELD_PASSWORD], x, y))
            focus = FIELD_PASSWORD;
        else if (admin_phase == 1 && !edit_action) {
            for (unsigned i = 0; i < sizeof(admin_buttons) / sizeof(admin_buttons[0]); ++i) {
                if (!inside(admin_buttons[i], x, y))
                    continue;
                edit_action = i + 1;
                notice[0] = edit_text[0] = 0;
                focus = edit_action == GREETER_ADD_ACCOUNT || edit_action == GREETER_CHANGE_DISPLAY ||
                        edit_action == GREETER_IMPORT_AVATAR
                    ? FIELD_NAME : FIELD_PASSWORD;
                clear_secret(password, sizeof(password));
                break;
            }
        }
        greeter_dirty = 1;
        return;
    }
    if (inside(power, x, y))
        zen_shutdown();
    if (inside(reboot, x, y))
        zen_reboot();
    if (!available)
        return;
    if (!enrolling) {
        if (inside(previous, x, y)) change_account(-1);
        if (inside(next, x, y)) change_account(1);
    }
    for (int i = enrolling ? FIELD_NAME : FIELD_PASSWORD; i <= (enrolling ? FIELD_CONFIRM : FIELD_PASSWORD); ++i)
        if (inside(fields[i], x, y))
            focus = i;
    if (inside(action, x, y)) {
        if (enrolling)
            focus = FIELD_CONFIRM;
        submit();
    }
    greeter_dirty = 1;
}

static void centered(box_t b, int size, uint32_t color, const char *text)
{
    char visible[112];
    fit_text(visible, sizeof(visible), text, b.w - 4, size);
    bb_text_at(b.x + (b.w - text_w_sz(visible, size)) / 2,
               text_baseline(b.y, b.h, size), size, color, visible);
}

static void shape(box_t b, int radius, uint32_t fill, uint32_t line)
{
    bb_rrect_a(b.x, b.y, b.w, b.h, radius, COOKIE_OPAQUE(fill), ROUND_ALL);
    bb_rrect_ring(b.x, b.y, b.w, b.h, radius, COOKIE_OPAQUE(line));
}

static void button(box_t b, const char *label, int primary)
{
    int hover = inside(b, (int)input_ptr_x(), (int)input_ptr_y());
    shape(b, 8, primary ? (hover ? COOKIE_ACCENT_HI : COOKIE_ACCENT) :
                         (hover ? COOKIE_HOVER : COOKIE_CONTROL), COOKIE_BORDER);
    centered(b, 13, primary ? COOKIE_CANVAS : COOKIE_TEXT, label);
}

static void field_box(enum field which, const char *label, const char *value)
{
    box_t b = fields[which];
    shape(b, 7, COOKIE_CANVAS, focus == which ? COOKIE_ACCENT : COOKIE_BORDER);
    char visible[GREETER_PASSWORD_MAX] = {0};
    if (which == FIELD_NAME)
        snprintf(visible, sizeof(visible), "%s", value);
    else
        memset(visible, '*', strlen(value));
    char clipped[GREETER_PASSWORD_MAX];
    fit_text(clipped, sizeof(clipped), visible[0] ? visible : label, b.w - 28, 14);
    bb_text_at(b.x + 12, text_baseline(b.y, b.h, 14), 14,
               visible[0] ? COOKIE_TEXT : COOKIE_MUTED, clipped);
    clear_secret(visible, sizeof(visible));
}

static void paint_admin(void)
{
    int x = ((int)SCR_W - 456) / 2;
    int height = admin_phase == 1 ? 374 : 334;
    int y = ((int)SCR_H - height) / 2;
    int buttons = y + height - 74;
    shape((box_t){x, y, 456, height}, 14, COOKIE_SURFACE, COOKIE_BORDER);
    centered((box_t){x + 18, y + 12, 420, 38}, 22, COOKIE_TEXT,
             cookie_tr(admin_phase == 1 ? "Accounts" : "Administrator authorization"));
    action = (box_t){0};
    previous = next = (box_t){0};
    admin_cancel = (box_t){x + 25, buttons, 112, 36};
    button(admin_cancel, edit_action ? cookie_tr("Back") : admin_phase ? cookie_tr("Done") : cookie_tr("Cancel"), 0);
    if (admin_phase == 2) {
        centered((box_t){x + 25, y + 80, 406, 34}, 16, COOKIE_TEXT, cookie_tr("Package operation authorized"));
    } else if (!edit_action && identity.count) {
        previous = (box_t){x + 25, y + 96, 34, 30};
        next = (box_t){x + 397, y + 96, 34, 30};
        if (identity.count > 1) {
            button(previous, "<", 0);
            button(next, ">", 0);
        }
        const struct greeter_identity *account = &identity.accounts[selected];
        centered((box_t){x + 66, y + 94, 324, 34}, 16, COOKIE_TEXT, account->display);
        if (!admin_phase) {
            static const char *const titles[] = {"", "Refresh signed repository", "Install package",
                "Update packages", "Remove package", "Manage local accounts"};
            char detail[104];
            snprintf(detail, sizeof(detail), "%s%s%s", cookie_tr(titles[admin_action]), admin_target[0] ? "  /  " : "", admin_target);
            centered((box_t){x + 18, y + 53, 420, 29}, 13, COOKIE_MUTED, detail);
            fields[FIELD_PASSWORD] = (box_t){x + 25, y + 146, 406, 42};
            field_box(FIELD_PASSWORD, cookie_tr("Administrator password"), password);
            action = (box_t){x + 278, buttons, 153, 36};
            button(action, cookie_tr("Authorize"), 1);
        } else {
            centered((box_t){x + 62, y + 64, 332, 26}, 13, COOKIE_MUTED,
                     cookie_tr(account->admin ? "Administrator" : "Standard user"));
            static const char *const labels[] = {"Add user", "Remove user", "Change account type",
                "Change display name", "Change password", "Reset avatar", "Import PNG avatar"};
            for (unsigned i = 0; i < sizeof(labels) / sizeof(labels[0]); ++i) {
                admin_buttons[i] = (box_t){x + 25 + (int)(i % 2) * 207, y + 132 + (int)(i / 2) * 38, 199, 33};
                button(admin_buttons[i], cookie_tr(labels[i]), 0);
            }
        }
    } else if (edit_action) {
        static const char *const edits[] = {"", "Add a standard user", "Remove this account?",
            "Change this account type?", "Change display name", "Change password",
            "Reset to the default avatar?", "Import a PNG avatar"};
        centered((box_t){x + 25, y + 65, 406, 40}, 16, COOKIE_TEXT, cookie_tr(edits[edit_action]));
        fields[FIELD_NAME] = (box_t){x + 25, y + 116, 406, 39};
        fields[FIELD_PASSWORD] = (box_t){x + 25, y + 167, 406, 39};
        if (edit_action == GREETER_ADD_ACCOUNT || edit_action == GREETER_CHANGE_DISPLAY)
            field_box(FIELD_NAME, edit_action == GREETER_ADD_ACCOUNT ? cookie_tr("User name") : cookie_tr("Display name"), edit_text);
        else if (edit_action == GREETER_IMPORT_AVATAR)
            field_box(FIELD_NAME, cookie_tr("PNG path in your home folder"), edit_text);
        if (edit_action == GREETER_ADD_ACCOUNT || edit_action == GREETER_CHANGE_PASSWORD)
            field_box(FIELD_PASSWORD, cookie_tr("New password"), password);
        action = (box_t){x + 278, buttons, 153, 36};
        button(action, cookie_tr("Apply change"), 1);
    }
    centered((box_t){x + 12, y + height - 36, 432, 28}, 12, COOKIE_MUTED, cookie_tr(notice));
}

static const img_t *personal_avatar(const struct greeter_identity *account, const img_t *default_avatar)
{
    static uint32_t cached_uid, cached_generation;
    static uint32_t pixels[GREETER_AVATAR_EDGE * GREETER_AVATAR_EDGE];
    static img_t image = {.w = GREETER_AVATAR_EDGE, .h = GREETER_AVATAR_EDGE, .px = pixels};
    static int loaded;
    if (!account->avatar_generation)
        return default_avatar;
    if (cached_uid == account->uid && cached_generation == account->avatar_generation)
        return loaded ? &image : default_avatar;
    cached_uid = account->uid;
    cached_generation = account->avatar_generation;
    char path[80];
    snprintf(path, sizeof(path), "/etc/keshos/avatar-%u-%u.rgba", cached_uid, cached_generation);
    FILE *fp = fopen(path, "rb");
    uint8_t source[GREETER_AVATAR_EDGE * GREETER_AVATAR_EDGE * 4];
    loaded = fp && fread(source, 1, sizeof(source), fp) == sizeof(source) && fgetc(fp) == EOF;
    if (fp)
        fclose(fp);
    if (!loaded)
        return default_avatar;
    int edge = GREETER_AVATAR_EDGE;
    for (int y = 0; y < edge; ++y) {
        for (int x = 0; x < edge; ++x) {
            int index = y * edge + x;
            int dx = 2 * x + 1 - edge, dy = 2 * y + 1 - edge;
            const uint8_t *p = source + 4 * index;
            uint32_t a = dx * dx + dy * dy < edge * edge ? p[3] : 0;
            pixels[index] = (a << 24) | ((p[0] * a / 255) << 16) | ((p[1] * a / 255) << 8) | (p[2] * a / 255);
        }
    }
    return &image;
}

static void paint(uint32_t *pixels, const uint32_t *background, img_t *avatar, time_t now)
{
    size_t count = (size_t)SCR_W * SCR_H;
    if (background) {
        memcpy(pixels, background, count * sizeof(*pixels));
        bb_rect_a(0, 0, SCR_W, SCR_H, 0x76000000);
    } else {
        bb_rect_a(0, 0, SCR_W, SCR_H, COOKIE_OPAQUE(COOKIE_BACKGROUND));
    }

    if (admin_action) {
        paint_admin();
        return;
    }

    int width = SCR_W >= 490 ? 432 : (int)SCR_W - 32;
    int compact = SCR_H < 630;
    int height = compact ? 320 : 386;
    card = (box_t){((int)SCR_W - width) / 2, ((int)SCR_H - height) / 2 + (compact ? 34 : 49), width, height};
    int x = card.x, y = card.y, inset = 31, inner = width - 2 * inset;
    int icon = compact ? 56 : 78;
    int top = y + (compact ? 15 : 23);
    int base = top + icon;
    int row = compact ? 32 : 38;

    char clock[32], date[96];
    struct tm tm;
    if (localtime_r(&now, &tm)) {
        strftime(clock, sizeof(clock), "%H:%M", &tm);
        char day[24], month[24];
        strftime(day, sizeof(day), "%A", &tm);
        strftime(month, sizeof(month), "%B", &tm);
        if (cookie_locale_get() == COOKIE_EN)
            snprintf(date, sizeof(date), "%s, %s %02d", day, month, tm.tm_mday);
        else
            snprintf(date, sizeof(date), "%s, %d %s", cookie_tr(day), tm.tm_mday, cookie_tr(month));
    } else {
        snprintf(clock, sizeof(clock), "--:--");
        date[0] = '\0';
    }
    centered((box_t){x, y - 111, width, 68}, compact ? 40 : 54, COOKIE_TEXT, clock);
    centered((box_t){x, y - 44, width, 24}, 15, COOKIE_ACCENT, date);

    bb_shadow(x, y, width, height, 16, 24, 7, 185);
    shape(card, 15, COOKIE_SURFACE, COOKIE_BORDER);
    if (avatar) {
        const img_t *shown = available && !enrolling ? personal_avatar(&identity.accounts[selected], avatar) : avatar;
        img_blit(shown, x + (width - icon) / 2, top, icon, 255);
    }

    const char *title = !available ? cookie_tr("Local sign-in") :
                        enrolling ? cookie_tr("Create your account") : identity.accounts[selected].display;
    centered((box_t){x + inset, base + 6, inner, 30}, compact ? 18 : 22, COOKIE_TEXT, title);

    if (available && enrolling) {
        centered((box_t){x + inset, base + 37, inner, 20}, 12, COOKIE_MUTED, cookie_tr("First local administrator"));
        fields[FIELD_NAME] = (box_t){x + inset, base + 65, inner, row};
        fields[FIELD_PASSWORD] = (box_t){x + inset, base + 70 + row, inner, row};
        fields[FIELD_CONFIRM] = (box_t){x + inset, base + 75 + 2 * row, inner, row};
        field_box(FIELD_NAME, cookie_tr("Username"), name);
        field_box(FIELD_PASSWORD, cookie_tr("Password"), password);
        field_box(FIELD_CONFIRM, cookie_tr("Confirm password"), confirmation);
    } else if (available) {
        previous = (box_t){x + inset, base + 36, 35, 28};
        next = (box_t){x + width - inset - 35, base + 36, 35, 28};
        char count_label[52];
        if (locked_uid)
            snprintf(count_label, sizeof(count_label), cookie_tr("Session locked"));
        else
            snprintf(count_label, sizeof(count_label), cookie_tr("%s  (%d of %u)"),
                     identity.accounts[selected].name, selected + 1, identity.count);
        centered((box_t){x + inset + 37, base + 36, inner - 74, 28}, 13, COOKIE_MUTED, count_label);
        if (!locked_uid && identity.count > 1) {
            button(previous, "<", 0);
            button(next, ">", 0);
        }
        fields[FIELD_PASSWORD] = (box_t){x + inset, base + 79, inner, row + 3};
        field_box(FIELD_PASSWORD, cookie_tr("Password"), password);
    }

    action = (box_t){x + inset, y + height - (compact ? 70 : 78), inner, 36};
    if (available)
        button(action, enrolling ? cookie_tr("Create account") : locked_uid ? cookie_tr("Unlock") : cookie_tr("Sign in"), 1);
    centered((box_t){x + 13, y + height - 33, width - 26, 24}, 12, COOKIE_MUTED, cookie_tr(notice));

    power = (box_t){(int)SCR_W - 251, (int)SCR_H - 47, 106, 32};
    reboot = (box_t){(int)SCR_W - 137, (int)SCR_H - 47, 120, 32};
    button(power, cookie_tr("Shut down"), 0);
    button(reboot, cookie_tr("Restart"), 0);
    char layout[40];
    snprintf(layout, sizeof(layout), "Ctrl+Alt+Space  %s", input_layout_code());
    centered((box_t){16, (int)SCR_H - 47, 170, 32}, 12, COOKIE_MUTED, layout);
}

static void run_screen(const fb_info_t *fb, uint32_t *pixels, const uint32_t *background, img_t *avatar)
{
    int desktop_language = cookie_locale_get();
    if (!admin_action)
        input_reset_layout();
    input_set_greeter_sink(on_greeter_key);
    time_t last = 0;
    time_t status_tick = 0;
    uint8_t buttons = input_ptr_btn();
    while (admin_action ? !admin_done : !authenticated_uid) {
        time_t now = time(NULL);
        if (admin_action != HS_ACCOUNTS && admin_phase == 2 && now != status_tick) {
            struct greeter_reply reply = {0};
            if (contact(GREETER_KPM_STATUS, NULL, NULL, &reply) && reply.ok) {
                snprintf(notice, sizeof(notice), "%s", reply.message);
                greeter_dirty = 1;
            }
            status_tick = now;
        }
        if (greeter_dirty || now / 60 != last / 60) {
            if (!admin_action)
                cookie_locale_set(available && !enrolling
                    ? cookie_locale_for_account(identity.accounts[selected].name) : COOKIE_EN);
            paint(pixels, background, avatar, now);
            cookie_locale_set(desktop_language);
            dirty_all();
            push_to_fb((uint32_t *)(uintptr_t)fb->addr, input_ptr_x(), input_ptr_y(), fb->pitch);
            last = now;
            greeter_dirty = 0;
        }
        input_wait(250);
        input_pump_keyboard();
        if (input_pump_mouse())
            greeter_dirty = 1;
        uint8_t current = input_ptr_btn();
        if ((current & 1) && !(buttons & 1))
            click((int)input_ptr_x(), (int)input_ptr_y());
        buttons = current;
    }
    input_consume_wheel();
    input_set_greeter_sink(NULL);
}

void harp_admin_dialog(const fb_info_t *fb, uint32_t *pixels, const uint32_t *background,
                       unsigned operation, const char *target)
{
    if (operation < HS_KPM_SYNC || operation > HS_ACCOUNTS)
        return;
    admin_action = operation;
    admin_phase = edit_action = 0;
    admin_done = 0;
    locked_uid = 0;
    notice[0] = 0;
    snprintf(admin_target, sizeof(admin_target), "%s", target ? target : "");
    greeter_dirty = 1;
    load_identities();
    run_screen(fb, pixels, background, NULL);
    if (admin_action == HS_ACCOUNTS)
        harp_session_request(GREETER_ACCOUNTS_CLOSE, NULL, NULL);
    clear_secret(password, sizeof(password));
    admin_action = admin_phase = edit_action = 0;
}

const char *harp_session_name(void)
{
    return authenticated_name;
}

uint32_t harp_run_greeter(const fb_info_t *fb, uint32_t *pixels, const uint32_t *background, uint32_t lock)
{
    if (SCR_W < 480 || SCR_H < 480)
        return 0;
    static img_t *avatar;
    if (!avatar)
        avatar = img_load_png("/etc/keshos/default-avatar.png", 104, 104);
    locked_uid = lock;
    authenticated_uid = 0;
    notice[0] = 0;
    greeter_dirty = 1;
    if (request_fd >= 0 || start_service())
        load_identities();
    else
        snprintf(notice, sizeof(notice), "%s", cookie_tr("Account service unavailable."));
    zen_log("harp: local greeter ready", 4, 0);
    run_screen(fb, pixels, background, avatar);
    return authenticated_uid;
}

/*
 * ──────────────────────────────────────────────
 * End of file
 *
 * Developed by Danila_Dev13
 * SneakDeak Technologies, 2026
 * ──────────────────────────────────────────────
 */
