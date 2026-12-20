/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

// Build-host test of the .clip preview reader. The argument names a .clip
// file with a stored preview.

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <vector>

#include "clipstoredpreview.h"

namespace
{
using Bytes = std::vector<unsigned char>;

int readBytes(void *context, uint64_t offset, void *buffer, size_t size)
{
    const Bytes &bytes = *static_cast<const Bytes *>(context);
    if (offset > bytes.size() || size > bytes.size() - offset) {
        return 0;
    }
    std::memcpy(buffer, bytes.data() + offset, size);
    return 1;
}

Bytes previewOf(Bytes file)
{
    size_t size = 0;
    unsigned char *png = clipStoredPreview(readBytes, &file, file.size(), &size);
    Bytes result(png, png + size);
    std::free(png);
    return result;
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

int main(int argc, char **argv)
{
    if (argc != 2) {
        return 2;
    }
    std::ifstream stream(argv[1], std::ios::binary);
    const Bytes file{std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
    expect(!file.empty(), "the test file exists");

    const unsigned char signature[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
    const Bytes png = previewOf(file);
    expect(png.size() > 8 && std::memcmp(png.data(), signature, 8) == 0, "the stored preview is a PNG");

    for (size_t part = 0; part < 32; ++part) {
        const size_t size = file.size() * part / 32;
        expect(previewOf(Bytes(file.begin(), file.begin() + size)).empty(), "a truncated file gives nothing");
    }
    // Damage one byte at a time: the reader may find a preview or not, and
    // stays inside its buffers. The build runs this with the sanitizers.
    for (size_t position = 0; position < file.size(); position += 97) {
        Bytes damaged = file;
        damaged[position] ^= 0xff;
        (void)previewOf(damaged);
    }
    const char text[] = "plain text, not a .clip file";
    expect(previewOf(Bytes(text, text + sizeof(text))).empty(), "another file gives nothing");
    if (failures == 0) {
        std::printf("ClipStoredPreviewTest: all cases passed\n");
    }
    return failures == 0 ? 0 : 1;
}
