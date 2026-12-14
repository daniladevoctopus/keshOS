#!/usr/bin/env bash
# keshOS — Cookie
# ──────────────────────────────────────────────
# Author: Danila_Dev13
# Email: dansensey13@gmail.com
# Contact: daniladev13@gmail.com
#
# Copyright (c) 2026 SneakDeak Technologies
# ──────────────────────────────────────────────

set -euo pipefail

if (( $# != 3 )); then
    printf 'Usage: %s GO_GO_RAW CLEAN_SYSTEM_VHD OUTPUT_RAW\n' "$0" >&2
    exit 2
fi

loader=$1
system=$2
output=$3
if [[ ! -f "$loader" || ! -f "$system" || -e "$output" || -L "$output" ]]; then
    printf 'Expected two input images and a new output file.\n' >&2
    exit 1
fi

stage=$(mktemp -d -- "$(dirname -- "$output")/.hardware-image.XXXXXXXX")
trap 'rm -f -- "$stage/uefi.raw" "$stage/system.raw"; rmdir -- "$stage"' EXIT
esp_start=2048
esp_sectors=126976
system_start=131072

qemu-img convert -f vpc -O raw "$system" "$stage/system.raw"
bytes=$(stat -c %s "$stage/system.raw")
if (( bytes == 0 || bytes % 512 )); then
    printf 'The system image is not aligned to 512-byte sectors.\n' >&2
    exit 1
fi
system_end=$((system_start + bytes / 512 - 1))
truncate -s "$(((system_end + 2049) * 512))" "$stage/uefi.raw"
sgdisk --clear \
    --new="1:$esp_start:$((esp_start + esp_sectors - 1))" --typecode=1:ef00 --change-name=1:GO-GO \
    --new="2:$system_start:$system_end" --typecode=2:0700 --change-name=2:KESHOS "$stage/uefi.raw"
dd if="$loader" of="$stage/uefi.raw" bs=512 skip="$esp_start" seek="$esp_start" \
    count="$esp_sectors" conv=notrunc status=none
dd if="$stage/system.raw" of="$stage/uefi.raw" bs=512 seek="$system_start" conv=notrunc,sparse status=none
sgdisk --verify "$stage/uefi.raw"
ln -T -- "$stage/uefi.raw" "$output"
printf '%s\n' "$output"

# ──────────────────────────────────────────────
# End of file
#
# Developed by Danila_Dev13
# SneakDeak Technologies, 2026
# ──────────────────────────────────────────────
