# AGENTS.md

Guide for contributors and coding agents working in the LibrePaint repository.
`docs/architecture/README.md` describes module boundaries and runtime paths, and
`docs/architecture/DEVELOPMENT.md` covers setup, builds, testing, benchmarking,
and packaging across all target platforms. Both manuals are written in Japanese.

## Development Environment

Nix provides the toolchain and dependencies, and `direnv` loads the `test`
development shell together with `scripts/` on `PATH`:

```sh
build-incremental native build [target]
build-incremental windows build
run-test <target> [ctest-regex]
verify-quick
verify
```

Processes that do not inherit the `direnv` environment can run commands through
`./scripts/run-shared-test-env <command>`. Avoid wrapping routine edits, builds,
or tests in `nix develop`, because evaluating a local flake copies the current
source state into the Nix store. When editing Nix expressions, keep build inputs
narrow and separate dependency builds from application bundling so local changes
reuse the binary cache.

To prevent large workspace trees from being copied into `/nix/store`:

- `build/`, `.cache/`, `logs/`, and `build-ios/` at the repository root must
  remain symlinks into `$LIBREPAINT_STATE_ROOT`. `.envrc` creates them via
  `scripts/ensure-state-links.py`, and `--migrate` moves existing directories.
- Never reference this repository as a `path:` flake or pass a non-remote
  reference to `builtins.getFlake`. `scripts/nix-guard/nix` and
  `scripts/check-store-hygiene.py` reject those calls and verify workspace
  hygiene during incremental builds, `verify-quick`, and `verify`.
- If you use additional Git worktrees, create them outside the repository with
  `scripts/new-worktree.py` so state links and the worktree ledger are
  configured for hygiene checks, and clean up unused worktrees with
  `scripts/worktree-gc.py`.

## Architecture and Implementation

Keep each change focused on a single responsibility within the boundaries
defined in `docs/architecture/README.md` and
`docs/architecture/package-boundaries.json`. Prefer direct dependencies on
concrete owning modules; introduce an abstraction only when there are multiple
production implementations, a required test seam, or a dependency cycle that
relocating code cannot resolve.

Before making broad design decisions on the document model, undo history,
crash recovery, numerical precision, file formats, extension boundaries, or
threading, check how established raster and image editors handle the problem.
Avoid building guarantees beyond common practice unless measurements show they
are needed.

Implement behavior in the application when the application can provide it,
instead of patching Qt or another dependency. A dependency patch rebuilds that
dependency and every derivation that uses it outside the binary cache; patch a
dependency only when no application-side implementation exists, and state that
reason next to the patch.

Differences from upstream Krita in dependencies, their versions and patches,
build options, and packaged files must not remove a feature that upstream
provides or let a defect occur that upstream's patches or options prevent.
A difference that only adds features LibrePaint does not use is acceptable
when its license is compatible. Features that upstream's master branch has
removed do not count as removed.

Annotate temporary compatibility code with its removal condition. When a change
relies on a performance or design compromise, such as a fixed constant standing
in for an OS-reported or measured value, a workaround, or a deferred structural
fix, add a `TODO(perf):` comment at the code stating what is compromised, the
intended design, and the condition for revisiting it.

## Testing and Verification

Add or update a focused contract test for behavioral changes. Link contract
tests directly to the module under test rather than broad application or UI
targets, and split test suites instead of growing a single test file past
roughly 2,000 lines.

Tests check observable behavior: run the code or build and inspect its result.
Do not write tests that match the text of source files, scripts, or Nix
expressions; that pin exact generated lines, tool invocation sets, or file
lists that change with upstream versions; that repeat a failure that a later
step of the same build or of `verify` already reports; or that only check that
removed code or steps stay absent.

Checks fall into two groups. Package checks confirm that the distributed
application works and that its licensing is correct. Place them on the final
package of each platform. A locally built dependency may also check a
functional or licensing property of its own output that is impractical to
inspect in the final package, such as its enabled codec set. Build-principle
checks protect the build structure: nix-guard and store hygiene, the source
allowlist in `nix/build-source.json`, binary cache reuse, the match between
the incremental and Nix configurations, and the rebuild boundaries between the
compile, package, dependency, and development-shell derivations.

In both groups, add a check only when you can name the defect it detects and
no configure, build, link, or later `verify` step already fails on that
defect; state the defect in one line next to the check. A missing or renamed
file in an intermediate derivation fails the build of its consumer, so do not
check for it again. Compare values that depend on the build environment, such
as CMake options, the feature summary, and generated macros. Do not pin values
that follow from the source tree or from upstream versions, such as target
names, install destinations, exact sets of rebuilt derivations, counts, or
tool build numbers. The required-file list of a final package names only files
that the application loads by name at run time. After fixing a defect that
reached a package, add at most one check on the final package, and only when
the defect would recur without any build failure. Keep package check scripts
short enough to review by reading, and do not add test suites for them.

Run `run-test` for the affected targets, and run `verify-quick` when changing
package boundaries, public headers, plugin metadata, CMake files, or build
scripts. Run the full `verify` suite before proposing changes for `develop`,
which serves as the integration branch while `master` tracks releases. If a
flaky test must be quarantined, record its reproduction and removal conditions
in an issue.

## Drawing Performance

Low latency from pen input to displayed pixels is a primary quality goal, and
changes must preserve existing latency improvements. Before working on input,
canvas presentation, or stroke performance, read `docs/perf/CHARTER.md` for the
project requirements maintained by the maintainers and Issue #108 for current
status and baselines. Measure performance changes before and after on the same
device and input trajectory using the harnesses documented in
`docs/architecture/DEVELOPMENT.md`.

Record non-trivial design and performance decisions as single-line entries in
`docs/perf/DECISIONS.md` with the date, decision, reason, and affected metric.
Record benchmark outputs and progress events in Issue #108 comments rather than
in `DECISIONS.md`. The Issue #108 body tracks only the current state; update it
with `scripts/perf/issue_body.py publish --issue 108 --base <fetched> <edited>`
to prevent concurrent overwrites and oversized table cells.

## Responding to Reports

Before proposing a change for a reported problem, confirm on a device or in the
code whether the existing feature works for the reported operation. When it
works and the cause lies with the reporter, such as their operation, file name,
or download path, reply to the reporter with guidance and leave the application
unchanged. Propose changes only for defects confirmed on a device or in the
code, and present unconfirmed items as investigation steps. Before recommending
a new feature, check whether an existing feature already covers the need.
Maintainers treat every recommendation as work to implement, so decide each
recommendation yourself. When asking another agent for a judgment, ask first
whether any change is needed, and check its proposal against these rules before
adopting it.

## Documentation

Update `docs/architecture/DEVELOPMENT.md` whenever setup, build, verification,
or release procedures change. Edit `docs/architecture/*.d2` rather than
generated SVGs for architecture diagrams, and regenerate the SVGs with
`scripts/docs/render-architecture.sh`. Keep machine-specific paths, host
inventories, and credential locations out of issues and tracked documents.
