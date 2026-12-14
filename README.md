# keshOS

**Native by default. Compatible by choice.**

An independent x86-64 operating system with its own bootloader, package manager and graphical desktop.

![keshOS logo](assets/logo/keshOS-logo-idle.png)

## Overview

keshOS Cookie is an experimental operating system built around a native kernel, ELF64 applications and the Harp desktop. Go-Go! provides an independent UEFI boot path, while Limine remains available for BIOS and UEFI booting.

POSIX and mlibc are current system dependencies. Linux ABI and Wine compatibility are future possibilities, not features of this release.

## Screenshots

No desktop screenshots are published for 0.1-a8. The release build reached Harp's first-account setup in QEMU; account sign-in and the desktop session were not verified for this release.

## Features

- x86-64 kernel with SMP support and device drivers.
- ELF64 is the native executable format.
- Harp graphical desktop and local-account session management.
- FAT32 storage and the existing POSIX/mlibc environment.
- Network support built on lwIP and BearSSL.
- KPM verifies signed package metadata and KEA packages.

Hardware acceleration, a Linux ABI, Wine, and physical-machine compatibility are not claimed for 0.1-a8.

## Architecture

The kernel provides memory management, scheduling, system calls, filesystems and device drivers. User applications are ELF64 programs built against the current mlibc sysroot. Harp provides the graphical session; privileged account and package operations are handled by system services.

KEA is a package container used by KPM. It is not an executable format.

## Go-Go! Bootloader

Go-Go! is a native x86-64 UEFI bootloader. It loads and validates the kernel's ELF64 image and passes firmware-provided graphics, memory-map and ACPI information through the existing kernel boot protocol. Limine remains supported for BIOS and UEFI boot paths.

See [docs/GO-GO.md](docs/GO-GO.md) for build and configuration details.

## KPM Package Manager

KPM installs packages from signed repositories. It verifies the signed index, package signatures and package hashes before committing a package transaction. KEA stores a package manifest and its files; packages do not contain install scripts.

See [docs/KPM.md](docs/KPM.md) for the repository format, trust model and command reference.

## Building from source

The build is developed for Ubuntu 24.04 under Linux or WSL. Use Clang/LLD 20 or later for the current mlibc build.

```sh
make deps
make all
```

`make deps` reports required tools and libraries. The build downloads pinned upstream sources where needed and generates local images and build artifacts; those outputs are excluded from Git.

## Running in a virtual machine

After building, use Limine with QEMU:

```sh
make qemu
```

For UEFI, provide an OVMF firmware image:

```sh
make qemu-uefi OVMF=/path/to/OVMF.fd
```

On Windows with Ubuntu 24.04 in WSL, `start-go-go.bat` launches the Go-Go! UEFI path. QEMU and firmware availability depend on the host environment.

## Roadmap

See [ROADMAP.md](ROADMAP.md) for the current sequence of planned releases. Later graphics, Mesa/OpenGL, desktop acceleration and application-port work is not included in 0.1-a8.

## Project status

An isolated source build completed with LLVM/LLD 20 before the final release-version metadata was changed to 0.1-a8; no rebuild was run after that metadata change. QEMU booted that build to Harp's first-account setup screen. Per the release decision, no further runtime testing was performed: account authentication, desktop use, launching a user ELF64 application and installing a signed package through KPM remain unverified for this release. No boot image is attached.

See [docs/PROJECT-STATUS.md](docs/PROJECT-STATUS.md) for the verification details and known limits.

## Credits and licensing

Unless a file says otherwise, original keshOS project code is licensed under GPL-3.0-or-later. keshOS is based on ZenOS; its original MIT license and the `Copyright (c) 2026 Rishies2010` notice are preserved in [LICENSES/ZenOS-MIT.txt](LICENSES/ZenOS-MIT.txt). Third-party components retain their own licenses.

The project is maintained by Danila_Dev13 at SneakDeak Technologies. See [LICENSE](LICENSE), [LICENSES/ZenOS-MIT.txt](LICENSES/ZenOS-MIT.txt) and [docs/CREDITS.md](docs/CREDITS.md) for license and attribution details.
