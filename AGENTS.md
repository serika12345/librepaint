# AGENTS.md

Operating contract for coding agents working on LibrePaint.
`docs/architecture/DEVELOPMENT.md` owns development procedures and
`docs/architecture/README.md` owns design boundaries.

## Current priority

Drawing performance is the project priority, starting with the delay between
pen input and the displayed result. Before any performance work, read
`docs/perf/CHARTER.md` (requirements, owned by the user) and Issue #108
(status and measurements). Only the user changes the CHARTER.

## Autonomy

- Decide everything that the CHARTER and its primary metric leave open. Do
  not ask the user for confirmation. Record each non-trivial decision as one
  line in `docs/perf/DECISIONS.md`: date, decision, reason, affected metric.
  Only decisions go there. Events such as merges and test passes, and
  measurement results, go to Issue #108 comments.
- Every work item names the metric it improves or the CHARTER clause it
  satisfies. Do not start work that can name neither.
- Before deciding on document model, history, failure recovery, precision,
  file formats, extension boundaries, or threading, check how comparable
  established raster and image editors handle it. Do not build guarantees
  beyond common practice unless a measurement requires them.
- Stop and write one line in Issue #108 "停止の記録" only when a CHARTER stop
  condition is met.
- These actions require the user's explicit approval: changing the CHARTER,
  merging into `develop` or `master`, force-pushing or rewriting history,
  deleting branches or tags, and publishing releases.
- Commit and push working branches without asking.
- The Issue #108 body states only the current state. When something changes,
  rewrite or delete the stale text; do not append dated sentences. Fetch the
  latest body, edit a copy, and publish it with
  `scripts/perf/issue_body.py publish --issue 108 --base <fetched> <edited>`.
  The script rejects table cells over 300 characters or with more than one
  date, and refuses when the live body changed after the fetch. Plans and
  progress for a stage live in the Issue, not in tracked documents.
- Close an Issue when every completion condition has recorded evidence and
  the change is in `develop`. An Issue without a code deliverable closes on
  the recorded evidence alone. Judge the evidence, not the checkboxes: a
  checked box without evidence does not count. When a work item that
  references an Issue finishes, compare the Issue's completion conditions
  with the evidence, close the Issue if they hold, and report each closed
  Issue with its evidence. Leave an Issue open when a condition lacks
  evidence, and name that condition in the report.

## Responding to reports

- Before proposing a change for a reported problem, check on a device or in
  the code whether the existing feature works for the reported operation.
- When the existing feature works and the cause is on the reporter's side,
  such as their operation, file name, or download path, propose only a reply
  to the reporter and no change to the application.
- Propose a change only for a defect confirmed on a device or in the code.
  Present an unconfirmed item as an investigation step.
- Before recommending an added feature, check whether an existing feature
  already covers the need; recommend it only when none does.
- The user reads every recommendation as work to implement. Decide each
  recommendation yourself. When asking another agent for a judgment, ask
  first whether any change is needed, and check its proposal against these
  rules before adopting it.

## Communication

Use Japanese for plans, progress, blockers, verification results, and final
reports. Keep source code, identifiers, commands, and paths in the repository
language. Reports state the purpose, the result, verification with commands
and outcomes, remaining risk, and the next action.

Keep local operational details out of Issues and tracked documents: key and
credential storage, personal paths, host and device availability, and local
storage inventories. Public text uses only the project facts needed to
describe behavior and verification.

## Development environment

Nix defines tools and dependencies; direnv loads the `test` shell. Work,
builds, and commits happen on the Linux development host. In a shell loaded
by direnv:

```sh
build-incremental native build [target]
build-incremental windows build
run-test <target> [ctest-regex]
verify-quick
verify
```

Processes that do not inherit that shell use
`./scripts/run-shared-test-env <command>`. Do not wrap each edit or build in
`nix develop`; that copies new source states into the Nix store. Nix
expressions keep inputs small and separate dependency builds from
application bundling so local changes reuse the binary cache.

`build/`, `.cache/`, `logs/` and `build-ios/` in the repository root are
symlinks to
`$LIBREPAINT_STATE_ROOT/<worktree>-<hash>/…`; direnv creates them
(`scripts/ensure-state-links.py`), and `--migrate` moves existing directories.
A `path:` flake or any copy of the repository root copies the whole tree,
including `.git`, into the Nix store; never use `path:` references to this
repository. `scripts/nix-guard/nix` (first on PATH in direnv shells) rejects
them and `builtins.getFlake` calls that do not take a remote flake reference,
and logs every nix call; `scripts/check-store-hygiene.py` runs in
`verify`, `verify-quick` and the incremental builds; `scripts/store-guard.py`
(systemd timer) logs and removes leaked source copies.

Create worktrees only with `scripts/new-worktree.py` (never `git worktree add`
directly, never inside the repository), and remove them at the end of the task
with `scripts/worktree-gc.py --apply`; specs and agent instructions must not
contain `git worktree add`.

## Implementation

1. Read the relevant code, tests, CMake target, and the CHARTER clause.
2. Make the smallest coherent change within one responsibility.
3. Add or update the smallest observable contract test, or a measurement for
   performance work. Measure before and after on the same device and input.
4. Run the target test, then `verify-quick` for boundary changes. `verify`
   runs before a branch is proposed for `develop`.

Prefer direct dependencies on concrete owners. Add an abstraction only when
the active change has multiple production implementations, a required test
seam, or a dependency cycle that relocation cannot remove. Temporary
compatibility code carries its removal condition. Every compromise, such as
a fixed constant standing in for a measured or OS-reported value, a
workaround, or a deferred design fix, carries a `TODO(perf):` comment at the
code that states what is compromised, the better design, and the condition
for revisiting it. Do not create test files
over 2,000 lines. Quarantine a flaky test only with its reproduction and
removal condition recorded in Issue #108.

## Documentation

Documents describe durable design, commands, and maintenance in affirmative
sentences. `docs/architecture/DEVELOPMENT.md` is the single manual for setup,
builds, verification, and deployment; update its section when a procedure
changes. D2 sources own architecture diagrams; regenerate SVGs with
`scripts/docs/render-architecture.sh`.
