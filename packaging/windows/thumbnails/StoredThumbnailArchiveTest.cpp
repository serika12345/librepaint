/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

// Build-host test of the ZIP entry reader. make_test_archives.py writes the
// archives; each case below names the archive, the entry and the expected
// result.

#include <cstdio>
#include <fstream>
#include <iterator>

#include "StoredThumbnailArchive.h"

namespace
{
std::vector<unsigned char> readFile(const std::string &path)
{
    std::ifstream file(path, std::ios::binary);
    return std::vector<unsigned char>(std::istreambuf_iterator<char>(file), {});
}

std::vector<unsigned char> entryOf(const std::string &path, const std::string &name)
{
    const std::vector<unsigned char> archive = readFile(path);
    const librepaint::ArchiveReader read = [&archive](uint64_t offset, void *buffer, size_t size) {
        if (offset + size > archive.size()) {
            return false;
        }
        std::memcpy(buffer, archive.data() + offset, size);
        return true;
    };
    return librepaint::readArchiveEntry(read, archive.size(), name);
}

int failures = 0;

void expect(bool condition, const char *what)
{
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++failures;
    }
}
} // namespace

int main()
{
    const std::vector<unsigned char> expected = readFile("expected.png");
    expect(!expected.empty(), "the expected thumbnail exists");
    expect(entryOf("deflated.procreate", "QuickLook/Thumbnail.png") == expected,
           "a deflated thumbnail is read");
    expect(entryOf("stored.procreate", "QuickLook/Thumbnail.png") == expected,
           "a stored thumbnail is read");
    expect(entryOf("commented.procreate", "QuickLook/Thumbnail.png") == expected,
           "an archive comment does not hide the directory");
    expect(entryOf("missing.procreate", "QuickLook/Thumbnail.png").empty(),
           "an archive without a thumbnail gives nothing");
    expect(entryOf("truncated.procreate", "QuickLook/Thumbnail.png").empty(),
           "a truncated archive gives nothing");
    expect(entryOf("not-an-archive.procreate", "QuickLook/Thumbnail.png").empty(),
           "a file that is not an archive gives nothing");
    if (failures == 0) {
        std::printf("StoredThumbnailArchiveTest: all cases passed\n");
    }
    return failures == 0 ? 0 : 1;
}
