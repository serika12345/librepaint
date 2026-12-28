#!/usr/bin/env python3
"""Write and check the entitlements of the main executable of the IPA.

The IPA carries no real signing identity, so installers re-sign it. TrollStore
keeps the entitlements of an executable that has them. Without them it signs
with `application-identifier` `TROLLTROLL.*`, which does not match the bundle
ID, and the Files picker then hands no file to the application (#139). The
entitlements below are TrollStore's fallback with the bundle ID in place of
`*`. AltStore and SideStore sign with the entitlements of their provisioning
profile, and LiveContainer does not apply them.
"""

import argparse
import pathlib
import plistlib
import struct
import sys
import zipfile

TEAM = "TROLLTROLL"


def write(app, output):
    bundle_id = plistlib.loads((app / "Info.plist").read_bytes())["CFBundleIdentifier"]
    entitlements = {
        "application-identifier": f"{TEAM}.{bundle_id}",
        "com.apple.developer.team-identifier": TEAM,
        "get-task-allow": True,
        "keychain-access-groups": [f"{TEAM}.{bundle_id}", "com.apple.token"],
    }
    output.write_bytes(plistlib.dumps(entitlements))
    # The signature takes the bundle ID as its identifier.
    print(bundle_id)


def signed_entitlements(macho):
    """The XML entitlements in the embedded signature of a thin 64-bit Mach-O."""
    magic, _, _, _, ncmds = struct.unpack_from("<5I", macho)
    if magic != 0xFEEDFACF:
        sys.exit(f"error: not a thin 64-bit Mach-O (magic {magic:#x})")
    offset = 32
    for _ in range(ncmds):
        command, size = struct.unpack_from("<2I", macho, offset)
        if command == 0x1D:  # LC_CODE_SIGNATURE
            (blob,) = struct.unpack_from("<I", macho, offset + 8)
            (count,) = struct.unpack_from(">I", macho, blob + 8)
            for index in range(count):
                _, start = struct.unpack_from(">2I", macho, blob + 12 + 8 * index)
                kind, length = struct.unpack_from(">2I", macho, blob + start)
                if kind == 0xFADE7171:
                    return plistlib.loads(macho[blob + start + 8 : blob + start + length])
        offset += size
    return {}


def check(ipa):
    with zipfile.ZipFile(ipa) as archive:
        (plist_name,) = [
            name for name in archive.namelist()
            if name.count("/") == 2 and name.endswith(".app/Info.plist")
        ]
        info = plistlib.loads(archive.read(plist_name))
        app = plist_name.removesuffix("Info.plist")
        macho = archive.read(app + info["CFBundleExecutable"])
    expected = f"{TEAM}.{info['CFBundleIdentifier']}"
    actual = signed_entitlements(macho).get("application-identifier")
    if actual != expected:
        sys.exit(f"error: application-identifier of the IPA is {actual!r}, expected {expected!r}")


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = parser.add_subparsers(dest="command", required=True)
    write_parser = sub.add_parser(
        "write", help="write the entitlements for a staged NAME.app and print its bundle ID"
    )
    write_parser.add_argument("app", type=pathlib.Path)
    write_parser.add_argument("output", type=pathlib.Path)
    check_parser = sub.add_parser("check-ipa", help="check the main executable of an IPA")
    check_parser.add_argument("ipa", type=pathlib.Path)
    args = parser.parse_args()
    if args.command == "write":
        write(args.app, args.output)
    else:
        check(args.ipa)


if __name__ == "__main__":
    main()
