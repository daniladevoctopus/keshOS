# Changelog

## Unreleased

- License original keshOS project code under GPL-3.0-or-later while preserving the original ZenOS MIT license and all third-party licenses.

## 0.1-a8 — 2026-12-14

Project cleanup and public source pre-release.

- Set ELF64 as the native executable format; KEA is reserved for KPM packages.
- Keep keshOS, Go-Go! and KPM as the active project directions.
- Remove archived experiments from the active build.
- Add repository ignore and line-ending rules for local disks, credentials, archives and build output.
- Refresh the project overview, build instructions and release-status documentation.

### Verification status

- `make all` completed in an isolated workspace with LLVM/LLD 20, before the final release-version metadata was changed to 0.1-a8. No rebuild was run after that metadata change.
- QEMU booted that build to Harp's first-account setup screen.
- Account creation and sign-in, desktop use, launching a user ELF64 application, KPM installation of a signed package, and physical hardware were not verified for this release.
- Runtime checks beyond the initial QEMU boot were intentionally skipped. No boot image is attached.
- The public repository is published as a clean source snapshot; the existing development clone and its history remain unchanged.
