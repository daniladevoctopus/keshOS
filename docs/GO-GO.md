# Go-Go! for keshOS Cookie

Go-Go! is a freestanding C++ UEFI application for x86-64. It reads the kernel from its EFI System Partition, validates and loads ELF64 segments, zeroes BSS and creates four-level page tables. It supplies the existing kernel boot protocol directly, including the GOP framebuffer, translated UEFI memory map, ACPI RSDP and xAPIC CPU information. The same kernel binary also boots through Limine.

Go-Go! starts secondary xAPIC processors from a low-memory trampoline. After entering long mode they wait for the kernel to provide an entry point. Go-Go! removes the temporary code mappings before entering the kernel and preserves the identity mappings the kernel uses for APIC and HPET registers. Go-Go! obtains a fresh memory map for ExitBootServices and retries with a new key if firmware rejects the first one.

## Run

Launch `start-go-go.bat` from the keshOS workspace on Windows with Ubuntu 24.04 in WSL. The launcher uses `go-go-uefi.raw`, `keshOS.vhd` and `Storage.vhd`. The disk attachments use snapshots. The UEFI variable store is created for each QEMU session. The existing `start-qemu.bat` and `keshOS.iso` still provide the Limine boot path, including Legacy BIOS.

The menu uses Up and Down to select, Enter to activate and Esc to return to the firmware boot manager. A key cancels the countdown. Boot diagnostics reads the configured files and checks the kernel, GOP, ACPI and memory map. UEFI firmware settings appears enabled when the firmware advertises Boot to Firmware UI. Recovery remains disabled until a recovery environment is available.

## Build and configuration

The build uses Clang and LLD with x86-64 PE/COFF support, GNU-EFI headers, NASM, Python with Pillow, mtools and sgdisk. Run `make go-go` from the workspace for a separate boot image. To build against an existing kernel, use:

```sh
make -C boot/go-go KERNEL=/absolute/path/to/kernel.bin
```

The result is `boot/go-go/build/go-go-uefi.raw` with an EFI System Partition containing `/EFI/BOOT/BOOTX64.EFI`, the kernel and `/go-go.conf`. The generated configuration includes the CRC-32 of the kernel for detecting accidental corruption. CRC-32 provides integrity checking against accidental corruption. Secure Boot requires an appropriate signature and firmware trust configuration.

```ini
kernel=/boot/kernel.bin
resolution=1280x720
timeout=3
# module=/boot/example.dat
# cmdline=option=value
```

Use `timeout=0` for manual selection, or a value from 1 to 60 seconds for automatic boot. Go-Go! chooses the closest compatible 32-bit BGR mode offered by GOP. Paths are absolute on the boot volume, and `module=` can be repeated up to eight times. Files configured as modules are loaded and supplied when the kernel advertises the module request. The current Cookie kernel starts userspace from its system disk. It has no module consumer or command-line reader.

To edit the configuration on an existing boot image, extract it, change it and write it back. Keep the generated `kernel_crc32` value when using the same kernel.

```sh
mcopy -i go-go-uefi.raw@@1048576 ::/go-go.conf ./go-go.conf
mcopy -o -i go-go-uefi.raw@@1048576 ./go-go.conf ::/go-go.conf
```

The current kernel requires xAPIC, four-level paging and a BGR framebuffer. The separate Go-Go! image is intended for x86-64 UEFI. Physical-machine compatibility remains unverified.

UEFI interfaces follow the [UEFI specification](https://uefi.org/specs/UEFI/2.10/07_Services_Boot_Services.html). The kernel boot structure definitions retain their [Limine protocol](https://github.com/limine-bootloader/limine-protocol/blob/trunk/PROTOCOL.md) license and authorship. The bitmap font uses the existing ZenOS source.


## QEMU verification

The checks below are historical results from earlier development builds, not 0.1-a8 release verification. See [PROJECT-STATUS.md](PROJECT-STATUS.md) for the current release status.

OVMF booted the original Cookie kernel into Harp with one, two and four vCPUs. A restart from Harp returned to the desktop. A zero-second timeout stayed in the menu. A missing kernel and a byte change to a valid ELF file both returned to the menu with distinct messages. The diagnostics action ran successfully, and the firmware settings action opened the OVMF setup interface.

A separate test kernel validated a configured module's contents, command line, framebuffer, ACPI RSDP, CPU count and the module's reserved memory range.

The comparison used three cold launches per loader with KVM acceleration, two vCPUs, 512 MiB RAM, the same kernel and system disks, and a three-second countdown. The endpoint was the first complete Harp desktop frame at 1280×720.

| Loader | Median | Range |
| --- | ---: | ---: |
| Go-Go! | 7.051 s | 7.035–7.156 s |
| Limine | 8.117 s | 8.095–8.170 s |
