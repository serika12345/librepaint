# Bundled .clip reader

LibrePaint imports CLIP STUDIO PAINT `.clip` files using sources from
`clipparse`. The files listed below are taken from the pinned upstream commit.
`clipfile.cpp` includes the bounds checks from
`0001-Check-the-bounds-of-untrusted-files.patch`: upstream reads chunk lengths,
element counts, and layer links without validation, whereas the patch rejects
offsets and sizes that exceed the file or decoded block. All other files are
unmodified copies.

The import plugin compiles `clipfile.cpp` and `clipcomposite.cpp` against the
project's zlib and SQLite dependencies, omitting clipparse's CMake files,
bundled SQLite copy, and command-line tools. The contract test also compiles
`clipwrite.cpp` and `clipencode.cpp` to generate synthetic `.clip` fixtures.

| Directory | Upstream | Commit | License | Files |
| --- | --- | --- | --- | --- |
| `clipparse` | https://github.com/wamsoft/clipparse | `322a273c0e059d1dee9132af78289efa12a59522` | MIT, `clipparse/LICENSE` | `clipparse/clipbase.h`, `clipparse/clipfile.h`, `clipparse/clipfile.cpp`, `clipparse/clipcomposite.cpp`, `clipparse/clipwrite.h`, `clipparse/clipwrite.cpp`, `clipparse/clipencode.h`, `clipparse/clipencode.cpp` |

The test fixture `tests/data/emptyimage.clip` is copied from
`samples/emptyimage.clip` at the same commit.

To update clipparse, replace the listed files from the new upstream commit,
reapply `0001-Check-the-bounds-of-untrusted-files.patch`, and update the commit
hash in the table above.
