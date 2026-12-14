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

from PIL import Image, ImageOps


def write_icon(source, destination, content_size=86):
    with Image.open(source) as image:
        icon = image.convert("RGBA")
    bounds = icon.getchannel("A").point(lambda alpha: 255 if alpha >= 32 else 0).getbbox()
    if not bounds:
        raise ValueError(f"No visible pixels in {source}")
    icon = ImageOps.contain(icon.crop(bounds), (content_size, content_size), Image.Resampling.LANCZOS)
    output = Image.new("RGBA", (96, 96))
    output.paste(icon, ((96 - icon.width) // 2, (96 - icon.height) // 2))
    output.save(destination, optimize=True)


def main():
    assets, destination = map(Path, sys.argv[1:])
    icons = destination / "icons"
    icons.mkdir(parents=True, exist_ok=True)
    for source, name in (
        ("console", "Console"), ("shelf", "Shelf"), ("settings", "Settings"),
        ("settings", "System_Info"), ("ink", "Ink"), ("typer", "Typer"),
        ("calculator", "Calculator"), ("glance", "Glance"),
        ("package-manager", "Package_Manager"), ("netsurf", "Netsurf"),
    ):
        write_icon(assets / "desktop" / f"{source}.png", icons / f"{name}.png")
    write_icon(assets / "logo" / "keshOS-logo-color.png", icons / "Start_Menu.png", 96)
    write_icon(assets / "logo" / "keshOS-logo-idle.png", icons / "Cookie_Idle.png", 96)
    with Image.open(assets / "desktop" / "wallpaper.png") as image:
        wallpaper = ImageOps.fit(image.convert("RGB"), (1280, 720), Image.Resampling.LANCZOS)
    wallpaper.save(destination / "wallpaper.png", optimize=True)


if __name__ == "__main__":
    main()

# ──────────────────────────────────────────────
# End of file
#
# Developed by Danila_Dev13
# SneakDeak Technologies, 2026
# ──────────────────────────────────────────────
#
