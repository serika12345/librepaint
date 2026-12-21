# SPDX-FileCopyrightText: 2026 LibrePaint contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Writes the archives that StoredThumbnailArchiveTest reads."""

import os
import zipfile

# Random bytes stand in for the PNG: the reader returns the entry unchanged.
thumbnail = os.urandom(70000) + bytes(30000)
with open("expected.png", "wb") as file:
    file.write(thumbnail)


def archive(name, method, with_thumbnail=True, comment=b""):
    with zipfile.ZipFile(name, "w", method) as zip_file:
        zip_file.writestr("Document.archive", b"bplist00" + bytes(1000))
        if with_thumbnail:
            zip_file.writestr("QuickLook/Thumbnail.png", thumbnail)
        zip_file.writestr("layer/0~0.lz4", os.urandom(5000))
        zip_file.comment = comment


archive("deflated.procreate", zipfile.ZIP_DEFLATED)
archive("stored.procreate", zipfile.ZIP_STORED)
archive("commented.procreate", zipfile.ZIP_DEFLATED, comment=b"x" * 3000)
archive("missing.procreate", zipfile.ZIP_DEFLATED, with_thumbnail=False)
with open("deflated.procreate", "rb") as source, open("truncated.procreate", "wb") as target:
    target.write(source.read()[:-40])
with open("not-an-archive.procreate", "wb") as file:
    file.write(b"plain text, not a ZIP archive")
