#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check and publish an issue body that states only the current state.

The performance issue body says where the work stands now. Events and
measurement details go to issue comments, and decisions go to
docs/perf/DECISIONS.md. A table cell that grows with dated sentences is
rejected before the body is published.

  issue_body.py check FILE
  issue_body.py publish --issue N --base BASE FILE [--repo OWNER/NAME]
  issue_body.py hook

`publish` refuses when the live body differs from BASE, the copy fetched
before editing, so a concurrent edit is never overwritten. `hook` is a
Claude Code PreToolUse hook: it reads the tool call as JSON on stdin and
denies a shell command that writes an issue body without `publish`.
"""

import argparse
import json
import re
import subprocess
import sys

MAX_CELL_CHARS = 300
MAX_CELL_DATES = 1
MAX_BODY_CHARS = 20000
DATE = re.compile(r"(?<!\d)20\d\d-\d\d-\d\d(?!\d)")
SEPARATOR = re.compile(r":?-{3,}:?")

ISSUE_EDIT = re.compile(r"\bgh\s+issue\s+edit\b")
BODY_FLAG = re.compile(r"(?:^|\s)(?:--body(?:-file)?|-b|-F)(?:[\s=]|$)")
API_ISSUE = re.compile(r"\bgh\s+api\b.*\bissues/\d+")
API_BODY = re.compile(r"(?:^|\s)(?:(?:-f|-F|--field|--raw-field)[\s=]body=|--input(?:[\s=]|$))")


def table_cells(text):
    """Yield (line number, cell text) for every cell of every Markdown table."""
    for number, line in enumerate(text.splitlines(), 1):
        stripped = line.strip()
        if not (stripped.startswith("|") and stripped.endswith("|") and len(stripped) > 1):
            continue
        cells = [cell.strip() for cell in stripped[1:-1].split("|")]
        if all(SEPARATOR.fullmatch(cell) for cell in cells if cell):
            continue
        for cell in cells:
            yield number, cell


def problems(text):
    """Return one message per limit the body exceeds."""
    found = []
    if len(text) > MAX_BODY_CHARS:
        found.append(f"body: {len(text)} characters, limit {MAX_BODY_CHARS}")
    for number, cell in table_cells(text):
        if len(cell) > MAX_CELL_CHARS:
            found.append(f"line {number}: cell of {len(cell)} characters, "
                         f"limit {MAX_CELL_CHARS}: {cell[:40]}")
        dates = len(DATE.findall(cell))
        if dates > MAX_CELL_DATES:
            found.append(f"line {number}: cell with {dates} dates, "
                         f"limit {MAX_CELL_DATES}: {cell[:40]}")
    return found


def writes_issue_body(command):
    """True when a shell command writes an issue body directly."""
    if ISSUE_EDIT.search(command) and BODY_FLAG.search(command):
        return True
    if API_ISSUE.search(command) and API_BODY.search(command):
        return True
    return False


def read(path):
    with open(path, encoding="utf-8") as handle:
        return handle.read()


def live_body(issue, repo):
    command = ["gh", "issue", "view", str(issue), "--json", "body", "--jq", ".body"]
    if repo:
        command += ["--repo", repo]
    output = subprocess.run(command, check=True, capture_output=True, text=True).stdout
    return output[:-1] if output.endswith("\n") else output


def strip_final_newline(text):
    return text[:-1] if text.endswith("\n") else text


def check(path):
    found = problems(read(path))
    for message in found:
        print(message, file=sys.stderr)
    return 1 if found else 0


def publish(args):
    if check(args.file):
        return 1
    base = strip_final_newline(read(args.base))
    if live_body(args.issue, args.repo) != base:
        print("error: the live body differs from the base; fetch it again and redo the edit",
              file=sys.stderr)
        return 1
    command = ["gh", "issue", "edit", str(args.issue), "--body-file", args.file]
    if args.repo:
        command += ["--repo", args.repo]
    return subprocess.run(command, check=False).returncode


def hook(stdin):
    try:
        call = json.load(stdin)
    except json.JSONDecodeError:
        return 0
    command = (call.get("tool_input") or {}).get("command") or ""
    if call.get("tool_name") != "Bash" or not writes_issue_body(command):
        return 0
    reason = ("Write issue bodies with scripts/perf/issue_body.py publish. It checks that "
              "the body keeps only the current state and that no one edited it meanwhile.")
    print(json.dumps({"hookSpecificOutput": {
        "hookEventName": "PreToolUse",
        "permissionDecision": "deny",
        "permissionDecisionReason": reason,
    }}))
    return 0


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = parser.add_subparsers(dest="action", required=True)
    check_parser = sub.add_parser("check")
    check_parser.add_argument("file")
    publish_parser = sub.add_parser("publish")
    publish_parser.add_argument("--issue", required=True, type=int)
    publish_parser.add_argument("--base", required=True)
    publish_parser.add_argument("--repo")
    publish_parser.add_argument("file")
    sub.add_parser("hook")
    args = parser.parse_args(argv)
    if args.action == "check":
        return check(args.file)
    if args.action == "publish":
        return publish(args)
    return hook(sys.stdin)


if __name__ == "__main__":
    sys.exit(main())
