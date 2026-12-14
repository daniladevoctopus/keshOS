# keshOS — Cookie
# ──────────────────────────────────────────────
# Author: Danila_Dev13
# Email: dansensey13@gmail.com
# Contact: daniladev13@gmail.com
#
# Copyright (c) 2026 SneakDeak Technologies
# ──────────────────────────────────────────────
#

from pathlib import Path
import sys

from PIL import Image


logo = Image.open(sys.argv[1]).convert("RGBA").resize((96, 96), Image.Resampling.LANCZOS)
pixels = logo.tobytes()
with Path(sys.argv[2]).open("w", encoding="ascii") as output:
    output.write("constexpr unsigned logo_size = 96;\n")
    output.write("constexpr unsigned char cookie_logo[] = {\n")
    for index in range(0, len(pixels), 24):
        output.write("    " + ", ".join(str(value) for value in pixels[index:index + 24]) + ",\n")
    output.write("};\n")

# ──────────────────────────────────────────────
# End of file
#
# Developed by Danila_Dev13
# SneakDeak Technologies, 2026
# ──────────────────────────────────────────────
#
