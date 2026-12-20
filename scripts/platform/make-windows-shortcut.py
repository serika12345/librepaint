#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Write a Windows shortcut that starts a program relative to its own folder.

A shortcut stores an absolute target, which a portable ZIP cannot know. The
shortcut written here targets %COMSPEC% and lets it start the program below
the folder the shortcut is opened from, so the extracted folder can live
anywhere. The file follows the Shell Link Binary File Format (MS-SHLLINK):
a header, the item list of the command interpreter, the argument string, and
an environment-variable target block. Windows resolves the environment
variable first; the item list names the usual location as the fallback.
"""

import argparse
import struct
from pathlib import Path

HAS_LINK_TARGET_ID_LIST = 0x00000001
HAS_ARGUMENTS = 0x00000020
IS_UNICODE = 0x00000080
HAS_EXP_STRING = 0x00000200
SHOW_MINIMIZED_NO_ACTIVATE = 7
LINK_CLSID = bytes.fromhex("0114020000000000c000000000000046")
ENVIRONMENT_BLOCK_SIGNATURE = 0xA0000001
TARGET = "%COMSPEC%"
MY_COMPUTER_CLSID = bytes.fromhex("e04fd020ea3a6910a2d808002b30309d")
FILE_ATTRIBUTE_DIRECTORY = 0x10
FILE_ATTRIBUTE_ARCHIVE = 0x20


def _item(body: bytes) -> bytes:
    return struct.pack("<H", len(body) + 2) + body


def _file_item(name: str, directory: bool) -> bytes:
    short_name = name.encode("ascii") + b"\0"
    if len(short_name) % 2:
        short_name += b"\0"
    attributes = FILE_ATTRIBUTE_DIRECTORY if directory else FILE_ATTRIBUTE_ARCHIVE
    # type, unused byte, file size, modification date and time, attributes
    return _item(struct.pack("<BBIHHH", 0x31 if directory else 0x32, 0, 0, 0, 0, attributes) + short_name)


def _command_interpreter_id_list() -> bytes:
    items = (
        _item(b"\x1f\x50" + MY_COMPUTER_CLSID)
        + _item(b"\x2f" + b"C:\\".ljust(22, b"\0"))
        + _file_item("Windows", True)
        + _file_item("System32", True)
        + _file_item("cmd.exe", False)
        + struct.pack("<H", 0)
    )
    return struct.pack("<H", len(items)) + items


def shortcut(program: str, arguments: list[str]) -> bytes:
    command = f'/C start "" "%CD%\\{program}"'
    if arguments:
        command += " " + " ".join(arguments)
    header = struct.pack(
        "<I16sIIQQQIIIHHII",
        0x4C,
        LINK_CLSID,
        HAS_LINK_TARGET_ID_LIST | HAS_ARGUMENTS | IS_UNICODE | HAS_EXP_STRING,
        0,  # file attributes
        0, 0, 0,  # creation, access and write times
        0,  # file size
        0,  # icon index
        SHOW_MINIMIZED_NO_ACTIVATE,
        0,  # hot key
        0, 0, 0,  # reserved
    )
    string_data = struct.pack("<H", len(command)) + command.encode("utf-16-le")
    environment_block = struct.pack(
        "<II260s520s",
        0x314,
        ENVIRONMENT_BLOCK_SIGNATURE,
        TARGET.encode("ascii"),
        TARGET.encode("utf-16-le"),
    )
    terminal_block = struct.pack("<I", 0)
    return header + _command_interpreter_id_list() + string_data + environment_block + terminal_block


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("output", type=Path)
    parser.add_argument("program", help=r"path below the shortcut's folder, e.g. bin\LibrePaint.exe")
    parser.add_argument("arguments", nargs="*")
    options = parser.parse_args()
    options.output.write_bytes(shortcut(options.program, options.arguments))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
