"""Builds the small USB drive the gadget shows while it is in demo mode.

The drive is a read-only FAT12 volume named USAGEBUDDY holding:

    Install Usage Buddy (Mac).command    the Mac installer (mac-helper/install.sh)
    Install Usage Buddy (Windows).cmd    starts the Windows installer below
    windows-installer.ps1                windows-helper/install.ps1, hidden
    Read Me.txt                   what to do
    Project Notes.md              AGENTS.md: how the project works, for a
                                  person or an AI assistant continuing it
    Source Code.zip               this whole project

This script packs those into src/installer_disk.h, which is compiled into
the firmware of the `tdisplay-s3-usbdrive` build.

A computer never runs anything from the drive by itself (Windows turned
AutoRun off for USB drives long ago, and macOS never had it): the owner
double-clicks the installer for their system.

PlatformIO runs it before every build of that environment, so the drive
always carries the current mac-helper/install.sh and windows-helper/install.ps1.
It also runs by hand:

    python3 scripts/make_disk.py
"""
import io
import os
import struct
import zipfile

try:
    Import("env")  # noqa: F821  (provided by PlatformIO when run as a build script)
    PROJECT_DIR = env["PROJECT_DIR"]  # noqa: F821
except NameError:
    PROJECT_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

REPO_DIR = os.path.normpath(os.path.join(PROJECT_DIR, ".."))
INSTALLER = os.path.join(REPO_DIR, "mac-helper", "install.sh")
WINDOWS_INSTALLER = os.path.join(REPO_DIR, "windows-helper", "install.ps1")
NOTES = os.path.join(REPO_DIR, "AGENTS.md")
OUTPUT = os.path.join(PROJECT_DIR, "src", "installer_disk.h")

# If the project lives online (for example a GitHub repository), put its
# address here and the Read Me on the drive will point to it.
PROJECT_URL = "https://github.com/halbi94/lilygo-ai-usage-display"

VOLUME_LABEL = "USAGEBUDDY"
INSTALLER_NAME = "Install Usage Buddy (Mac).command"
WINDOWS_LAUNCHER_NAME = "Install Usage Buddy (Windows).cmd"
WINDOWS_SCRIPT_NAME = "windows-installer.ps1"
# Double-clicking a .ps1 file opens it in Notepad, so the drive offers a .cmd
# that runs it. The .ps1 itself is hidden to keep the drive tidy. The
# PowerShell script waits for Enter at the end by itself, and "exit /b" on the
# same line keeps cmd from reading this file again once the drive is gone.
WINDOWS_LAUNCHER = (
    "@echo off\r\n"
    "rem Usage Buddy installer for Windows: runs " + WINDOWS_SCRIPT_NAME + ",\r\n"
    "rem a hidden file next to this one, with PowerShell.\r\n"
    'powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0' + WINDOWS_SCRIPT_NAME
    + '" & exit /b\r\n'
)
README_NAME = "Read Me.txt"
NOTES_NAME = "Project Notes.md"
SOURCE_NAME = "Source Code.zip"
README_TEXT = """Usage Buddy
===========

On a Mac:

  1. Double-click "Install Usage Buddy (Mac).command" on this drive.
  2. If the Mac asks whether Terminal may use a removable volume, click OK.
  3. When it asks whether UsageBuddy may use Bluetooth, click Allow.

  It may ask to install Apple's Command Line Tools first; if it does, let
  that finish and double-click the installer again.

On a Windows 10 or 11 PC:

  1. Double-click "Install Usage Buddy (Windows).cmd" on this drive.
  2. If the PC has no Python yet, the installer adds it. That takes a
     few minutes.
  3. Make sure Bluetooth is on (Settings > Bluetooth & devices).

About a minute later the gadget shows your own Claude and OpenAI usage
instead of the sample numbers.

The installer needs Claude Code and/or Codex to be signed in on this
computer.

This drive only appears while the gadget is showing sample numbers. Once
it is linked to a computer it is gone (on Windows after the gadget next
restarts). To bring it back, hold both buttons for four seconds (that also
unlinks the gadget).

Want to change how it looks or what it shows?

"Source Code.zip" is the complete project: the gadget's firmware and the Mac
and Windows helpers. "Project Notes.md" explains how it fits together. Unzip the source,
open the folder with an AI coding assistant, and point it at that file
(it is also in the zip as AGENTS.md).
"""

SECTOR = 512
TOTAL_SECTORS = 2048  # a 1 MB drive; only the used part takes up firmware space
RESERVED = 1
FATS = 2
ROOT_ENTRIES = 64
ROOT_SECTORS = ROOT_ENTRIES * 32 // SECTOR
FAT_DATE = ((2026 - 1980) << 9) | (12 << 5) | 10
FAT_TIME = 12 << 11


def fat_sectors():
    size = 1
    while True:
        clusters = TOTAL_SECTORS - RESERVED - FATS * size - ROOT_SECTORS
        if (clusters + 2) * 3 // 2 + 1 <= size * SECTOR:
            return size, clusters
        size += 1


def short_name(long_name, index):
    """An 8.3 alias such as INSTAL~1COM for a long file name."""
    base, _, ext = long_name.rpartition(".")
    clean = lambda s: "".join(c for c in s.upper() if c.isalnum())
    return ("%s~%d" % (clean(base)[:6], index)).ljust(8).encode("ascii") + clean(ext)[:3].ljust(3).encode("ascii")


def lfn_checksum(short):
    total = 0
    for byte in short:
        total = (((total & 1) << 7) + (total >> 1) + byte) & 0xFF
    return total


READ_ONLY, HIDDEN, ARCHIVE = 0x01, 0x02, 0x20


def dir_entries(long_name, short, first_cluster, size, attributes=READ_ONLY | ARCHIVE):
    """The long-name entries followed by the 8.3 entry for one file."""
    units = [ord(c) for c in long_name]
    if len(units) % 13:  # a name that fills its last entry exactly has no terminator
        units.append(0)
    while len(units) % 13:
        units.append(0xFFFF)
    pieces = [units[i:i + 13] for i in range(0, len(units), 13)]
    checksum = lfn_checksum(short)
    out = b""
    for number in range(len(pieces), 0, -1):
        chars = struct.pack("<13H", *pieces[number - 1])
        order = number | (0x40 if number == len(pieces) else 0)
        out += struct.pack("<B10sBBB12sH4s", order, chars[0:10], 0x0F, 0, checksum, chars[10:22], 0, chars[22:26])
    out += struct.pack("<11sBBBHHHHHHHI", short, attributes, 0, 0, FAT_TIME, FAT_DATE, FAT_DATE, 0,
                       FAT_TIME, FAT_DATE, first_cluster, size)
    return out


def build_image(files):
    """files: list of (long name, bytes[, attributes]). Returns the used part of the image."""
    fat_size, clusters = fat_sectors()
    assert clusters < 4085, "too big for FAT12"

    boot = bytearray(SECTOR)
    boot[0:3] = b"\xEB\x3C\x90"
    boot[3:11] = b"MSDOS5.0"
    struct.pack_into("<HBHBHHBHHHII", boot, 11, SECTOR, 1, RESERVED, FATS, ROOT_ENTRIES,
                     TOTAL_SECTORS, 0xF8, fat_size, 32, 2, 0, 0)
    struct.pack_into("<BBBI11s8s", boot, 36, 0x80, 0, 0x29, 0x55424459,
                     VOLUME_LABEL.ljust(11).encode("ascii"), b"FAT12   ")
    boot[510:512] = b"\x55\xAA"

    fat = [0xFF8, 0xFFF] + [0] * clusters
    root = struct.pack("<11sBBBHHHHHHHI", VOLUME_LABEL.ljust(11).encode("ascii"), 0x08, 0, 0,
                       FAT_TIME, FAT_DATE, FAT_DATE, 0, FAT_TIME, FAT_DATE, 0, 0)
    data = b""
    next_cluster = 2
    for index, (name, content, *extra) in enumerate(files, start=1):
        count = max(1, (len(content) + SECTOR - 1) // SECTOR)
        assert next_cluster + count <= clusters + 2, "the files do not fit on the drive"
        for c in range(next_cluster, next_cluster + count):
            fat[c] = c + 1 if c < next_cluster + count - 1 else 0xFFF
        root += dir_entries(name, short_name(name, index), next_cluster, len(content), *extra)
        data += content.ljust(count * SECTOR, b"\0")
        next_cluster += count
    assert len(root) <= ROOT_ENTRIES * 32

    packed = bytearray(fat_size * SECTOR)
    for i in range(0, len(fat), 2):
        a = fat[i]
        b = fat[i + 1] if i + 1 < len(fat) else 0
        packed[i * 3 // 2:i * 3 // 2 + 3] = bytes([a & 0xFF, (a >> 8) | ((b & 0x0F) << 4), b >> 4])

    return bytes(boot) + bytes(packed) * FATS + root.ljust(ROOT_SECTORS * SECTOR, b"\0") + data


SKIP_DIRS = {".git", ".pio", ".vscode", "__pycache__", "out"}
SKIP_FILES = {"installer_disk.h", ".DS_Store"}


def source_zip():
    """The whole project as a zip. Same input gives the same bytes."""
    paths = []
    for folder, dirs, files in os.walk(REPO_DIR):
        dirs[:] = sorted(d for d in dirs if d not in SKIP_DIRS)
        for name in sorted(files):
            if name not in SKIP_FILES and not name.endswith(".pyc"):
                paths.append(os.path.join(folder, name))
    buffer = io.BytesIO()
    with zipfile.ZipFile(buffer, "w", zipfile.ZIP_DEFLATED) as archive:
        for path in paths:
            inside = "usage-buddy/" + os.path.relpath(path, REPO_DIR).replace(os.sep, "/")
            info = zipfile.ZipInfo(inside, date_time=(2026, 12, 10, 12, 0, 0))
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = (0o755 if path.endswith((".sh", ".py")) else 0o644) << 16
            with open(path, "rb") as f:
                archive.writestr(info, f.read())
    return buffer.getvalue()


def main():
    with open(INSTALLER, "rb") as f:
        installer = f.read()
    with open(WINDOWS_INSTALLER, "rb") as f:
        windows_installer = f.read()
    with open(NOTES, "rb") as f:
        notes = f.read()
    readme = README_TEXT
    if PROJECT_URL:
        readme += "\nThe project is also online: %s\n" % PROJECT_URL
    image = build_image([
        (INSTALLER_NAME, installer),
        (WINDOWS_LAUNCHER_NAME, WINDOWS_LAUNCHER.encode("ascii")),
        (WINDOWS_SCRIPT_NAME, windows_installer, READ_ONLY | HIDDEN | ARCHIVE),
        (README_NAME, readme.replace("\n", "\r\n").encode("ascii")),
        (NOTES_NAME, notes),
        (SOURCE_NAME, source_zip()),
    ])

    lines = [
        "// Generated by scripts/make_disk.py from mac-helper/install.sh and windows-helper/install.ps1. Do not edit.",
        "#pragma once",
        "#include <stdint.h>",
        "",
        "#define DISK_SECTOR_SIZE %d" % SECTOR,
        "#define DISK_TOTAL_SECTORS %d" % TOTAL_SECTORS,
        "#define DISK_USED_BYTES %d  // everything past this reads as zeros" % len(image),
        "",
        "static const uint8_t DISK_IMAGE[DISK_USED_BYTES] = {",
    ]
    for i in range(0, len(image), 20):
        lines.append("  " + ",".join("%d" % b for b in image[i:i + 20]) + ",")
    lines.append("};")
    text = "\n".join(lines) + "\n"

    old = None
    if os.path.exists(OUTPUT):
        with open(OUTPUT) as f:
            old = f.read()
    if text != old:
        with open(OUTPUT, "w") as f:
            f.write(text)
        print("make_disk: wrote %s (%d bytes of drive data)" % (os.path.relpath(OUTPUT, PROJECT_DIR), len(image)))


main()
