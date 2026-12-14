# Desktop Functionality

Harp starts the desktop as a Shelf surface in the signed-in account. The default workspace keeps the Cookie wallpaper, logo and PNG icons. Shelf owns file operations and PNG decoding. Harp handles window placement and input. The kernel admits the desktop surface through the account's existing isolated display channel.

## Desktop and Shelf

- The desktop displays files and folders from `~/Desktop`. Double-click opens an item. Right-click shows file actions or desktop actions. New shortcuts accept an application name from `/bin` or a path in the account's home directory.
- Drag from empty space to select a range. Drag selected items to another grid cell to reposition them, or drop them onto a folder to move them there. In Shelf, drop onto a folder row to move the selection. Scroll to page through a larger desktop.
- Use Ctrl+A, Ctrl+C, Ctrl+X, Ctrl+V, F2 and Delete. Shelf and the desktop share a file clipboard inside the account. **Set default app** associates the selected file's extension with an installed program.
- Delete moves an item into `~/.Trash`. Open Trash to restore the original path or delete permanently. Restore uses a distinct name if the original name is occupied. If the original parent has been removed, restore leaves the item in Trash.

## Windows and personalization

- Drag the bottom-right corner to resize. Use the title bar controls to minimize, maximize or restore. Drag a title bar to the top or side edge to snap.
- Super+Up maximizes. Super+Left and Super+Right snap. Super+Down restores or minimizes. Super+D toggles the desktop. Alt+F4 closes the focused window.
- Right-click a launcher entry or taskbar icon to pin or unpin it. Pins, icon placement, file associations, wallpaper and Trash are stored in the account's home directory.
- Set a PNG wallpaper from Settings or from an image's desktop menu. The selected file is copied into the account. Accounts can import a PNG from the active account's home directory after administrator authorization. The privileged login screen reads fixed-size pixel data prepared by an unprivileged process.

## Compatibility

- Harp preserves the proportions of existing application surfaces when resizing. Applications using the fixed-size API keep their original layout.
- File drops work on the desktop and within a Shelf window. Use cut and paste to move a selection between windows.
- Packages that include a [Harp launch entry](KPM.md#kea-package-bytes) appear in launcher search after installation. Previously published packages need that entry and an account-aware build of the application.

## QEMU validation

The results below are from earlier development builds, not 0.1-a8 release verification. See [PROJECT-STATUS.md](PROJECT-STATUS.md) for the current release status.

- Booted 0.1-a4 with Limine in UEFI and Legacy BIOS and with Go-Go! in UEFI at 1280×720. The About page displayed 0.1-a4 and the correct display dimensions.
- Created files and folders, repositioned an icon, copied a file, renamed a copy, cut and pasted it into a folder, and restored a deleted file from Trash. Exercised resizing, maximize, restore and snap.
- Installed a signed test package from a local repository. Its launcher entry appeared in search and opened the application under the user session.
- Switched between two accounts and restarted the guest. The wallpaper, imported avatar, icon layout, pins and files persisted. Console in the second account could not read the first account's files or pins.
