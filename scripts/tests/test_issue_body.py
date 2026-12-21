# SPDX-License-Identifier: GPL-3.0-or-later
"""Contract of scripts/perf/issue_body.py.

The performance issue body keeps only the current state. A cell that grows
with dated sentences, and a shell command that writes an issue body without
the check, are rejected (2026-12-15).
"""

import importlib.util
import io
import json
import os
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SPEC = importlib.util.spec_from_file_location(
    "issue_body", os.path.join(ROOT, "scripts", "perf", "issue_body.py"))
ib = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(ib)


def table(*rows):
    lines = ["| 段階 | 現状 |", "| --- | --- |"]
    lines += [f"| {a} | {b} |" for a, b in rows]
    return "\n".join(lines) + "\n"


def hook_output(command, tool="Bash"):
    out = io.StringIO()
    stdin = io.StringIO(json.dumps({"tool_name": tool, "tool_input": {"command": command}}))
    import contextlib
    with contextlib.redirect_stdout(out):
        ib.hook(stdin)
    return out.getvalue()


class BodyCheckTest(unittest.TestCase):
    def test_a_short_current_state_passes(self):
        self.assertEqual(ib.problems(table(("修正", "2026-12-15に着手した。"))), [])

    def test_a_cell_over_the_length_limit_is_rejected(self):
        found = ib.problems(table(("修正", "あ" * (ib.MAX_CELL_CHARS + 1))))
        self.assertEqual(len(found), 1)
        self.assertIn("characters", found[0])

    def test_a_cell_with_two_dates_is_rejected(self):
        found = ib.problems(table(("修正", "2026-12-14に測った。2026-12-15に直した。")))
        self.assertEqual(len(found), 1)
        self.assertIn("2 dates", found[0])

    def test_a_date_between_japanese_characters_is_counted(self):
        self.assertEqual(len(ib.DATE.findall("日2026-12-15に")), 1)

    def test_the_separator_row_and_text_outside_tables_are_not_cells(self):
        text = "2026-12-14と2026-12-15の段落。\n" + table(("修正", "済み"))
        self.assertEqual(ib.problems(text), [])

    def test_a_body_over_the_size_limit_is_rejected(self):
        found = ib.problems("あ" * (ib.MAX_BODY_CHARS + 1))
        self.assertEqual(len(found), 1)


class HookTest(unittest.TestCase):
    def test_a_direct_body_edit_is_denied(self):
        for command in ("gh issue edit 108 --body-file body.md",
                        "cd repo && gh issue edit 108 -F body.md",
                        "gh api -X PATCH repos/o/r/issues/108 -f body=@body.md"):
            output = hook_output(command)
            self.assertIn('"deny"', output, command)

    def test_publish_and_reads_are_allowed(self):
        for command in ("python3 scripts/perf/issue_body.py publish --issue 108 --base a.md b.md",
                        "gh issue view 108 --json body",
                        "gh issue edit 108 --add-label perf",
                        "gh issue comment 108 --body-file note.md"):
            self.assertEqual(hook_output(command), "", command)

    def test_other_tools_are_ignored(self):
        self.assertEqual(hook_output("gh issue edit 108 --body-file b.md", tool="Write"), "")


if __name__ == "__main__":
    unittest.main()
