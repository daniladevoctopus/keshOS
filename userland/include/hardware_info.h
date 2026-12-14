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

#ifndef KESHOS_HARDWARE_INFO_H
#define KESHOS_HARDWARE_INFO_H

#include <stdint.h>

enum {
    HARDWARE_SUMMARY,
    HARDWARE_PCI,
    HARDWARE_DISK,
    HARDWARE_MODE
};

typedef struct {
    union {
        struct { uint32_t cores, acpi, usb_controllers, usb_disks; } summary;
        struct { uint16_t vendor, device; uint8_t bus, slot, function, class_code, subclass, interface; } pci;
        struct { uint32_t sectors; int32_t volume; } disk;
        struct { uint32_t width, height, depth; } mode;
    };
    char driver[48];
} hardware_info_t;

#endif

/*
 * ──────────────────────────────────────────────
 * End of file
 *
 * Developed by Danila_Dev13
 * SneakDeak Technologies, 2026
 * ──────────────────────────────────────────────
 */
