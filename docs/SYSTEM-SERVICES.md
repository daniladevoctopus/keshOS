# System Services

## Desktop apps

- **Task Manager** shows PIDs, CPU time sampled over the last interval, and resident user mappings. CPU is expressed as a percentage of one logical CPU. Shared mappings can count toward each process that maps them. Regular accounts see their own processes. End process sends SIGTERM through the kernel's account checks.
- **Notification Center** opens from the bell in the taskbar or the launcher. Scoped applications can include `harp_session.h` and call `harp_notify(title, message)`. The kernel obtains the sender from the calling process and retains the last eight messages per UID. A successful post returns zero. Posts faster than one every 500 ms per account return `-EAGAIN`. History is in memory, available to its account while active, and cleared on sign out.
- **Settings → Network** displays link state, IPv4 address, subnet mask, gateway, DNS servers and DHCP lease status from lwIP. The tray opens this page. Network configuration changes are not available in Settings.
- **Settings → Sound** offers installed AC97 and SB16 outputs, volume, and mute. The selected output is stored in the user's home directory. Volume and mute control the hardware for the current boot. Access to the two playback endpoints is scoped to the active desktop account. The tray shows the selected device's state.
- **Audio Player** uses the existing native audio decoder for PCM WAV and MP3. Shelf associates both extensions with the player. The player also accepts an absolute path and offers Play and Stop.

## QEMU verification

The checks below are historical results from earlier development builds, not 0.1-a8 release verification. See [PROJECT-STATUS.md](PROJECT-STATUS.md) for the current release status.

- Limine booted to Harp at 1280×720 in UEFI and Legacy BIOS with two virtual CPUs and 512 MiB to 1 GiB RAM.
- Task Manager showed 99% for a CPU-bound shell job, reported per-process RAM, and terminated a process owned by the active account. A second account could neither see the first account's notifications nor signal its running Audio Player.
- The emulated Ethernet adapter acquired a DHCP lease with IPv4 address 10.0.2.15 and DNS 10.0.2.3. The guest observed the emulated cable disconnect.
- WAV and MP3 test files played through SB16. QEMU's output recording contained roughly one second of signal for each file. The two playback requests appeared in Notification Center.
- Sound Settings detected AC97 and SB16. Selecting SB16, changing volume to 56%, and muting updated the controls and tray. The selected output survived a guest restart.
- A native Console test got two distinct 256-byte buffers through mlibc. With RDRAND masked in QEMU, the same call returned an error and left its output buffer intact.

## 0.1-a5 release check

The rebuilt Go-Go! UEFI image and Limine BIOS ISO both booted the 0.1-a5 kernel to the Harp greeter in QEMU. On a snapshot of the clean VHD, first-account creation and sign-in reached the desktop. Task Manager, Notification Center, Audio Player, and the network and sound pages opened. The network page reported an active DHCP lease. Both released VHDs contain the new services and exclude the unfinished OpenSSH executables. The updated personal VHD retained the original account database snapshots and home directory.

## Remote access status

The transport checks below validate the kernel TCP path; they are not an OpenSSH implementation or release test.

The Windows and Go-Go! QEMU launchers and the make targets bind TCP forwarding to localhost port 2222 on the host and port 22 in the guest. A disposable QEMU image running a native TCP test exchanged distinct payloads in both directions with a Windows client on port 2222. The guest checks covered IPv4 bind, duplicate bind rejection, listen, poll, accept4, the peer address, TCP reads and writes, SO_REUSEADDR, O_NONBLOCK and close-on-exec flags. The listener was a test program outside the standard image. [QEMU networking options](https://www.qemu.org/docs/master/system/invocation.html#sec-invocation).

OpenSSH remains outside the standard image and is not part of the active 0.1-a8 source release. The kernel entropy API and mlibc ancillary-message behavior remain available to current networking code. Remote login is not part of the active system.
