# Bundled .clip reader

The reader of CLIP STUDIO PAINT `.clip` files comes from clipparse. The files
below come from the upstream commit. `clipfile.cpp` carries the changes of
`0001-Check-the-bounds-of-untrusted-files.patch`: upstream reads lengths,
counts and layer links from the file without checking them, and the patch
refuses values that leave the file or the decoded block. The other files are
unchanged copies. The plugin builds `clipfile.cpp` and `clipcomposite.cpp`
with the zlib and SQLite libraries of the build; clipparse's own CMake files, its copy of SQLite and its tools are
left out. The contract test also builds `clipwrite.cpp` and `clipencode.cpp`
to write its test files.

| Directory | Upstream | Commit | License | Files |
| --- | --- | --- | --- | --- |
| `clipparse` | https://github.com/wamsoft/clipparse | `322a273c0e059d1dee9132af78289efa12a59522` | MIT, `clipparse/LICENSE` | `clipparse/clipbase.h`, `clipparse/clipfile.h`, `clipparse/clipfile.cpp`, `clipparse/clipcomposite.cpp`, `clipparse/clipwrite.h`, `clipparse/clipwrite.cpp`, `clipparse/clipencode.h`, `clipparse/clipencode.cpp` |

The test file `tests/data/emptyimage.clip` is `samples/emptyimage.clip` of
the same commit.

To update the library, replace the listed files with the files of the new
commit, apply the patch and update the commit in this table.
