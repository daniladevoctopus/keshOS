# Hardware & Drivers in 0.1-a6

Settings → Device Manager shows the logical CPU count, ACPI state, detected PCI devices and bound drivers, USB controllers and storage, mounted volumes, the current framebuffer and the compatible modes supplied by the bootloader. GOP modes are selected at boot through go-go.conf. Settings displays the modes without changing them.

- SATA AHCI and NVMe support 512-byte logical sectors, synchronous reads and writes, and cache flushes. Existing IDE and ATAPI paths remain available. The AHCI path handles SATA disks, while optical drives still use the IDE/ATAPI path. The NVMe path handles conventional NVM namespaces without protection metadata. [Intel AHCI 1.3.1](https://www.intel.co.jp/content/www/jp/ja/io/serial-ata/serial-ata-ahci-spec-rev1-3-1.html) · [NVMe controller registers](https://learn.microsoft.com/en-us/windows/win32/api/nvme/ns-nvme-nvme_controller_registers).
- xHCI supports the existing USB keyboard and mouse plus boot-attached USB Mass Storage using Bulk-Only Transport and 512-byte sectors. Startup can select a system volume on USB. USB hubs, UAS and mounting newly plugged storage are outside this implementation.
- Intel E1000 is the first supported Ethernet adapter when present. An experimental polled driver covers PCI 10EC:8168 with the early RTL8168B/RTL8111B MAC revision 0x380. Other revisions stay unbound. The local QEMU did not provide an RTL8168 model, and physical Ethernet hardware has not been verified. [Realtek MAC revision table](https://github.com/torvalds/linux/blob/master/drivers/net/ethernet/realtek/r8169_main.c).

## QEMU checks

- Q35 with four virtual CPUs mounted SATA AHCI, NVMe and USB storage together. The guest wrote, flushed and reread a 12 KiB test file on each volume. E1000 acquired a DHCP lease.
- The combined GPT image booted from QEMU USB storage in OVMF through Go-Go!, with the USB disk as the system volume. USB keyboard and mouse worked during account creation and in Settings. Device Manager showed four CPUs, ACPI, xHCI, the USB system disk and the GOP mode list. QEMU displayed 1280×720 by default and 1024×768 with that resolution selected in go-go.conf.
- Limine booted with an IDE system disk in Legacy BIOS, and the same read/write/flush check passed on IDE. Restart from the greeter returned to the greeter. Shut down from the greeter powered off QEMU.

## Images

The standard Limine ISO, Go-Go! loader and clean VHD remain separate. The combined keshOS-hardware-0.1-a6.raw image contains a Go-Go! EFI System Partition and a clean system FAT partition. It is intended for physical UEFI testing with Secure Boot disabled. No physical hardware was tested for this release. The build script takes a Go-Go! raw image and a clean VHD and creates a new output file.

```sh
bash tools/build-hardware-image.sh go-go-uefi.raw keshOS-clean-0.1-a6.vhd keshOS-hardware-0.1-a6.raw
```
