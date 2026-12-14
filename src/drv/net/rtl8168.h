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

#ifndef KESHOS_RTL8168_H
#define KESHOS_RTL8168_H

#include <stddef.h>
#include <stdint.h>

int rtl8168_init(void);
void rtl8168_get_mac_address(uint8_t mac[6]);
uint32_t rtl8168_link_up(void);
int rtl8168_send_packet(void *data, size_t length);
int rtl8168_receive_packet(void *data, size_t capacity);

#endif

/*
 * ──────────────────────────────────────────────
 * End of file
 *
 * Developed by Danila_Dev13
 * SneakDeak Technologies, 2026
 * ──────────────────────────────────────────────
 */
