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

#include "loader.hpp"
#include "logo.hpp"
#include "../../userland/include/keshos_version.h"
#include "../../userland/include/cookie_theme.h"

extern "C" unsigned char font_8x16[256][16];

namespace gogo {

static constexpr uint32_t background = COOKIE_BACKGROUND;
static constexpr uint32_t surface = COOKIE_SURFACE;
static constexpr uint32_t border = COOKIE_BORDER;
static constexpr uint32_t text_color = COOKIE_TEXT;
static constexpr uint32_t muted = COOKIE_MUTED;
static constexpr uint32_t accent = COOKIE_ACCENT;
static constexpr uint32_t selected_color = COOKIE_SELECTED;

static const char *const choices[] = {
    "Boot keshOS Cookie", "Recovery mode", "Boot diagnostics", "UEFI firmware settings"
};

static const char *const descriptions[] = {
    "Start the desktop from the configured kernel.",
    "No recovery environment is installed.",
    "Check the kernel, graphics, ACPI and modules.",
    "Restart directly into the firmware setup."
};

struct Canvas {
    uint32_t *base;
    int width, height, stride;

    void box(int x, int y, int w, int h, uint32_t color) {
        int x0 = x > 0 ? x : 0, y0 = y > 0 ? y : 0;
        int x1 = x + w < width ? x + w : width, y1 = y + h < height ? y + h : height;
        for (int row = y0; row < y1; row++)
            for (int col = x0; col < x1; col++) base[row * stride + col] = color;
    }

    void label(int x, int y, const char *s, uint32_t color, int scale = 1, int limit = 1000) {
        for (; *s && limit > 0; s++, x += 8 * scale, limit--) {
            const auto *glyph = font_8x16[static_cast<unsigned char>(*s)];
            for (int j = 0; j < 16; ++j)
                for (int i = 0; i < 8; ++i)
                    if (glyph[j] & (0x80 >> i)) box(x + i * scale, y + j * scale, scale, scale, color);
        }
    }

    void logo(int x, int y, int size) {
        for (int row = 0; row < size; row++) {
            int dy = y + row;
            if (dy < 0 || dy >= height) continue;
            for (int col = 0; col < size; col++) {
                int dx = x + col;
                if (dx < 0 || dx >= width) continue;
                unsigned at = ((row * logo_size / size) * logo_size + col * logo_size / size) * 4;
                uint32_t alpha = cookie_logo[at + 3];
                uint32_t &dest = base[dy * stride + dx];
                uint32_t result = 0;
                for (unsigned channel = 0; channel < 3; channel++) {
                    unsigned shift = 16 - channel * 8;
                    uint32_t under = (dest >> shift) & 255;
                    uint32_t color = (cookie_logo[at + channel] * alpha + under * (255 - alpha) + 127) / 255;
                    result |= color << shift;
                }
                dest = result;
            }
        }
    }

    void paragraph(int x, int y, int columns, const char *text, uint32_t color) {
        while (*text) {
            char line[128];
            int n = 0, space = -1;
            while (text[n] && n < columns && n < 126) {
                if (text[n] == ' ') space = n;
                ++n;
            }
            if (text[n] && text[n] != ' ' && space > 0) n = space;
            for (int i = 0; i < n; i++) line[i] = text[i];
            line[n] = 0;
            label(x, y, line, color);
            text += n;
            while (*text == ' ') ++text;
            y += 18;
        }
    }
};

static void console_text(const char *s)
{
    CHAR16 buf[160];
    unsigned n = 0;
    while (*s && n + 2 < sizeof(buf) / sizeof(buf[0])) {
        if (*s == '\n') buf[n++] = '\r';
        buf[n++] = static_cast<CHAR16>(*s++);
    }
    buf[n] = 0;
    system->ConOut->OutputString(system->ConOut, buf);
}

static void countdown(char (&out)[32], int seconds)
{
    constexpr char prefix[] = "Automatic boot in ";
    unsigned i = 0;
    for (; prefix[i]; i++) out[i] = prefix[i];
    decimal(out + i, static_cast<unsigned>(seconds));
    while (out[i]) ++i;
    out[i++] = 's';
    out[i] = 0;
}

void screen(unsigned selected, int seconds, const char *message, bool diagnostic)
{
    const auto *mode = graphics ? graphics->Mode : nullptr;
    if (!mode || !mode->Info || !compatible_mode(*mode->Info) || !mode->FrameBufferBase ||
        mode->FrameBufferSize < uint64_t(mode->Info->PixelsPerScanLine) * mode->Info->VerticalResolution * 4) {
        system->ConOut->ClearScreen(system->ConOut);
        console_text("Go-Go!   " KESHOS_NAME " " KESHOS_BUILD_VERSION "\n\n");
        for (unsigned i = 0; i < 4; i++) {
            console_text(i == selected ? "> " : "  ");
            console_text(choices[i]);
            console_text("\n");
        }
        if (seconds >= 0) {
            char line[32];
            countdown(line, seconds);
            console_text(line);
        }
        if (message) { console_text("\n"); console_text(message); }
        return;
    }

    Canvas canvas{reinterpret_cast<uint32_t *>(mode->FrameBufferBase),
                  static_cast<int>(mode->Info->HorizontalResolution),
                  static_cast<int>(mode->Info->VerticalResolution),
                  static_cast<int>(mode->Info->PixelsPerScanLine)};
    int w = canvas.width > 920 ? 860 : canvas.width - 48;
    int h = 418, x = (canvas.width - w) / 2, y = (canvas.height - h) / 2;
    canvas.box(0, 0, canvas.width, canvas.height, background);
    canvas.box(0, 0, canvas.width, 3, accent);
    canvas.box(x, y, w, h, border);
    canvas.box(x + 1, y + 1, w - 2, h - 2, surface);
    canvas.box(x + 26, y + 28, 3, 32, accent);
    canvas.label(x + 42, y + 30, "Go-Go!", text_color, 2);
    canvas.label(x + 42, y + 68, KESHOS_NAME " " KESHOS_BUILD_VERSION "  /  UEFI", muted);
    int logo = canvas.width > 920 ? 84 : 62;
    canvas.logo(x + w - logo - 34, y + 16, logo);
    canvas.box(x + 26, y + 105, w - 52, 1, border);

    bool setup = firmware_settings(false);
    for (unsigned n = 0; n < 4; n++) {
        bool active = n == selected;
        bool enabled = n != 1 && (n != 3 || setup);
        int row = y + 121 + 53 * static_cast<int>(n);
        canvas.box(x + 26, row, w - 52, 48, active ? selected_color : COOKIE_CONTROL);
        if (active) canvas.box(x + 26, row, 3, 48, accent);
        canvas.label(x + 42, row + 6, choices[n], enabled ? text_color : muted);
        const char *description = (n == 3 && !setup) ? "This firmware does not offer Boot to Setup." : descriptions[n];
        canvas.label(x + 42, row + 25, description, muted, 1, (w - 90) / 8);
        if (!enabled && w >= 675) canvas.label(x + w - 111, row + 7, "Disabled", muted);
    }
    canvas.box(x + 26, y + 341, w - 52, 1, border);
    if (message) canvas.paragraph(x + 26, y + 350, (w - 54) / 8, message, diagnostic ? accent : text_color);
    else if (seconds >= 0) {
        char line[32];
        countdown(line, seconds);
        canvas.label(x + 26, y + 354, line, accent);
    }
    canvas.label(x + 26, y + 395, "Up / Down  Select     Enter  Open     Esc  Firmware", muted, 1, (w - 54) / 8);
}

unsigned choose(const char *initial_message, bool auto_boot)
{
    unsigned selected = 0;
    int seconds = auto_boot && config.seconds ? static_cast<int>(config.seconds) : -1;
    EFI_EVENT timer = nullptr;
    if (seconds >= 0) {
        if (EFI_ERROR(services->CreateEvent(EVT_TIMER, TPL_APPLICATION, nullptr, nullptr, &timer))) {
            seconds = -1;
        } else if (EFI_ERROR(services->SetTimer(timer, TimerPeriodic, 10000000))) {
            services->CloseEvent(timer);
            timer = nullptr;
            seconds = -1;
        }
    }

    bool good = initial_message && initial_message[0] == 'C' && initial_message[1] == 'h' &&
                initial_message[2] == 'e';
    screen(selected, seconds, initial_message, good);
    for (;;) {
        EFI_EVENT events[2] = {system->ConIn->WaitForKey, timer};
        UINTN index = 0;
        if (EFI_ERROR(services->WaitForEvent(timer ? 2 : 1, events, &index))) {
            if (timer) services->CloseEvent(timer);
            return 4;
        }
        if (index == 1) {
            if (--seconds == 0) { services->CloseEvent(timer); return 0; }
            screen(selected, seconds, initial_message, good);
            continue;
        }
        EFI_INPUT_KEY key{};
        if (EFI_ERROR(system->ConIn->ReadKeyStroke(system->ConIn, &key))) continue;
        if (timer) {
            services->CloseEvent(timer);
            timer = nullptr;
            seconds = -1;
        }
        if (key.ScanCode == SCAN_UP) selected = (selected + 3) % 4;
        else if (key.ScanCode == SCAN_DOWN) selected = (selected + 1) % 4;
        else if (key.ScanCode == SCAN_ESC) return 4;
        else if (key.UnicodeChar == '\r') return selected;
        screen(selected, seconds, initial_message, good);
    }
}

}

/*
 * ──────────────────────────────────────────────
 * End of file
 *
 * Developed by Danila_Dev13
 * SneakDeak Technologies, 2026
 * ──────────────────────────────────────────────
 */
