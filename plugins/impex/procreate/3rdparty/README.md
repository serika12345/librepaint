# Bundled decompressors

The tiles of a `.procreate` file are compressed with LZO1X in `.chunk` entries
and with LZ4 blocks in `.lz4` entries. The sources below are copied unchanged
from their upstream releases.

| Directory | Upstream | Version | License | Files |
| --- | --- | --- | --- | --- |
| `lz4` | https://github.com/lz4/lz4 | 1.10.0 | BSD-2-Clause, `lz4/LICENSE` | `lib/lz4.c`, `lib/lz4.h` |
| `minilzo` | https://www.oberhumer.com/opensource/lzo/ | 2.10 | GPL-2.0-or-later, `minilzo/COPYING` | `minilzo/minilzo.c`, `minilzo/minilzo.h`, `include/lzo/lzoconf.h`, `include/lzo/lzodefs.h` |

To update a library, replace the listed files with the files of the new
release and update the version in this table.
