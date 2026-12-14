# keshOS Cookie 0.1-a8 project status

0.1-a8 is a source pre-release. It does not claim that the remaining runtime acceptance checks passed.

## Checks completed

- `make all` completed in an isolated workspace using LLVM/LLD 20, before the final release-version metadata was changed to 0.1-a8.
- No rebuild was run after the release-version metadata change.
- The resulting image booted in QEMU to Harp's first-account setup screen.

## Checks not performed for this release

- Creating an account, signing in, or using the desktop.
- Launching a user ELF64 application from an account session.
- Installing a signed package through KPM.
- Physical-machine or hardware-compatibility testing.

Runtime checks beyond the initial QEMU boot were intentionally skipped for this publication. Earlier release-specific test notes in this repository describe those earlier builds only; they are not evidence of 0.1-a8 runtime verification.

No disk image is included with the 0.1-a8 release. The temporary validation images are not publication artifacts.

The public repository starts from a clean source snapshot so local disk-image and development-artifact history is not transferred. The existing development clone and its remote history are left unchanged.
