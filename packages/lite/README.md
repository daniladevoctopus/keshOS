# Lite for keshOS Cookie

This native port uses [rxi/lite v1.11](https://github.com/rxi/lite/tree/91c43dc01ef3b33f526f200054337aacb7e3a1a1) and preserves the upstream MIT license. The original Lua editor, plug-ins, and CPU rasterizer run on the existing keshOS Lua runtime and Harp window surfaces.

Run `make -C packages/lite` after building the keshOS userspace sysroot. The KEA payload installs `lite.elf` as `/bin/lite` and the `data` directory as `/usr/share/lite/data`. Launch with `lite [file | directory]`. With no argument, Lite uses the Storage volume when present.

The port supports opening, editing, saving, and multiple documents. The clipboard is local to the Lite process. Harp supplies a fixed-size window and its system pointer.

The bundled Roboto and Roboto Mono fonts identify the Apache License 2.0 in their metadata. The bundled icons font retains its original Fontello authorship metadata.
