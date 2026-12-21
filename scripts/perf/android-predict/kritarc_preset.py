#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Write a brush preset name into the LastPreset keys of a kritarc file.

libs/ui/tool/kis_paintop_box.cc reads the startup preset from the kritarc
key LastPreset_<tablet unique id>. The latency.sh --preset option uses this
script through adb run-as to put the requested preset name into the key for
the stylus device of a run.

The root group keys of kritarc have no section header and appear before the
first [section] line. Existing LastPreset_ keys are replaced where they are;
a missing key for an explicit device id is inserted into the root group.

Usage:
  kritarc_preset.py SOURCE DEST --preset NAME [--id DEVICE_ID]
"""

import argparse
import re
import sys

KEY_RE = re.compile(r"^(LastPreset_[^=\r\n]*)=(.*)$")


def update_preset(text, preset, device_id=None):
    """Return (new_text, count) after writing preset into LastPreset keys."""
    if not preset or "\n" in preset or "\r" in preset:
        raise ValueError("the preset name must be one non-empty line")
    newline = "\r\n" if "\r\n" in text else "\n"
    lines = text.splitlines()
    changed = 0
    if device_id is None:
        output = []
        for line in lines:
            match = KEY_RE.match(line)
            if match:
                output.append("%s=%s" % (match.group(1), preset))
                changed += 1
            else:
                output.append(line)
    else:
        key = "LastPreset_%s" % device_id
        output = []
        replaced = False
        for line in lines:
            match = KEY_RE.match(line)
            if match and match.group(1) == key:
                output.append("%s=%s" % (key, preset))
                changed += 1
                replaced = True
            else:
                output.append(line)
        if not replaced:
            entry = "%s=%s" % (key, preset)
            section = next((index for index, line in enumerate(output)
                            if line.lstrip().startswith("[")), None)
            if section is None:
                if output and output[-1] != "":
                    output.append(entry)
                else:
                    output.append(entry)
            else:
                output.insert(section, entry)
            changed = 1
    result = newline.join(output)
    if text.endswith(("\n", "\r")):
        result += newline
    return result, changed


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("source")
    parser.add_argument("dest")
    parser.add_argument("--preset", required=True)
    parser.add_argument("--id")
    args = parser.parse_args(argv[1:])
    try:
        with open(args.source, encoding="utf-8") as handle:
            text = handle.read()
        result, changed = update_preset(text, args.preset, args.id)
    except (OSError, ValueError) as error:
        print("error: %s" % error, file=sys.stderr)
        return 1
    with open(args.dest, "w", encoding="utf-8", newline="") as handle:
        handle.write(result)
    print(changed)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
