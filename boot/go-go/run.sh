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

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
disk=${1:-"$root/go-go-uefi.raw"}
code=${OVMF_CODE:-/usr/share/OVMF/OVMF_CODE_4M.fd}
template=${OVMF_VARS:-/usr/share/OVMF/OVMF_VARS_4M.fd}

for file in "$disk" "$root/keshOS.vhd" "$root/Storage.vhd" "$code" "$template"; do
    if [[ ! -f "$file" ]]; then
        printf 'Missing file: %s\n' "$file" >&2
        exit 1
    fi
done

state=$(mktemp -d)
trap 'if [[ -f "$state/vars.fd" ]]; then unlink "$state/vars.fd"; fi; rmdir "$state"' EXIT
cp -- "$template" "$state/vars.fd"

export PULSE_SERVER=${PULSE_SERVER:-unix:/mnt/wslg/PulseServer}
qemu-system-x86_64 -name 'Go-Go! / keshOS Cookie' -machine "pc,accel=${GO_GO_ACCEL:-kvm:tcg},pcspk-audiodev=snd0" \
    -cpu max -m 3072M -smp 2 -display gtk,gl=off -serial stdio \
    -drive "if=pflash,format=raw,readonly=on,file=$code" \
    -drive "if=pflash,format=raw,file=$state/vars.fd" \
    -drive "file=$root/keshOS.vhd,format=vpc,if=ide,index=0" \
    -drive "file=$root/Storage.vhd,format=vpc,if=ide,index=1,snapshot=on" \
    -drive "file=$disk,format=raw,if=none,id=gogo,snapshot=on" \
    -device ide-hd,drive=gogo,bus=ide.1,unit=0,bootindex=1 \
    -audiodev pa,id=snd0 -device sb16,audiodev=snd0 \
    -netdev user,id=net0,hostfwd=tcp:127.0.0.1:2222-:22 -device e1000,netdev=net0 \
    -device qemu-xhci,id=xhci -device usb-kbd,bus=xhci.0 -device usb-mouse,bus=xhci.0

# ──────────────────────────────────────────────
# End of file
#
# Developed by Danila_Dev13
# SneakDeak Technologies, 2026
# ──────────────────────────────────────────────
#
