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

#pragma once

#define __STDC_VERSION__ 199901L
#include <efi.h>
#undef __STDC_VERSION__
#include <stdint.h>
#include <stddef.h>
#include "../../src/libk/limine.h"

namespace gogo {

constexpr uint64_t direct_base = 0xffff800000000000ull;
constexpr uint64_t page_size = 4096;
constexpr unsigned max_modules = 8;
constexpr unsigned max_cpus = 16;

struct Blob {
    void *data;
    UINTN size;
};

struct Config {
    char kernel[128] = "/boot/kernel.bin";
    char command[128] = "";
    char modules[max_modules][128] = {};
    unsigned count = 0;
    unsigned seconds = 3;
    unsigned width = 1280;
    unsigned height = 720;
    uint32_t kernel_crc = 0;
    bool check_crc = false;
};

extern EFI_SYSTEM_TABLE *system;
extern EFI_BOOT_SERVICES *services;
extern EFI_HANDLE image;
extern EFI_FILE_PROTOCOL *volume;
extern EFI_GRAPHICS_OUTPUT_PROTOCOL *graphics;
extern EFI_LOADED_IMAGE_PROTOCOL *loaded;
extern Config config;

void serial(const char *text);
void decimal(char *out, uint64_t value);
EFI_STATUS read_file(const char *path, UINTN limit, Blob &file);
const char *file_error(EFI_STATUS status, bool kernel);
void release(Blob &file);
const void *acpi_root();
bool compatible_mode(const EFI_GRAPHICS_OUTPUT_MODE_INFORMATION &info);
bool firmware_settings(bool request);
void mode_setup();
void screen(unsigned selected, int seconds, const char *message, bool diagnostic = false);
unsigned choose(const char *initial_message, bool auto_boot);
const char *diagnose();
const char *boot();

template<typename T> T *direct(T *pointer)
{
    return reinterpret_cast<T *>(reinterpret_cast<uint64_t>(pointer) + direct_base);
}

}

extern "C" [[noreturn]] void enter_kernel(uint64_t root, uint64_t stack, void *context, uint64_t entry);
extern "C" [[noreturn]] void jump_to_kernel(uint64_t stack, uint64_t entry);
extern "C" const uint8_t ap_image_start[], ap_image_end[];

/*
 * ──────────────────────────────────────────────
 * End of file
 *
 * Developed by Danila_Dev13
 * SneakDeak Technologies, 2026
 * ──────────────────────────────────────────────
 */
