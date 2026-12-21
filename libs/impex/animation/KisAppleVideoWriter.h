/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef KISAPPLEVIDEOWRITER
#define KISAPPLEVIDEOWRITER

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

/// Writes an MP4 file with H.264 video and AAC audio through AVAssetWriter.
///
/// The class has no Qt dependency, so its contract test builds with the Xcode
/// command line alone and runs on the iPadOS simulator.
class KisAppleVideoWriter
{
public:
    enum class Status {
        Ok,
        Cancelled,
        UnsupportedVideo,
        UnsupportedAudio,
        Failed,
    };

    struct Settings {
        std::string outputPath;
        int width = 0;
        int height = 0;
        int framesPerSecond = 0;
        int videoBitrate = 0;
        /// 0 writes a file without an audio track.
        int audioSampleRate = 0;
        int audioChannelCount = 0;
        int audioBitrate = 0;
    };

    /// One opaque frame in BGRA byte order.
    struct Frame {
        uint8_t *data = nullptr;
        int bytesPerLine = 0;
    };

    /// Fills interleaved 16 bit samples and returns how many it wrote, counting
    /// each channel once: 0 at the end of the audio, less than 0 on an error.
    /// The audio track ends with the video, so a source may be endless.
    using AudioSource = std::function<int(int16_t *samples, int capacity)>;

    KisAppleVideoWriter(const Settings &settings, std::function<bool()> isCancelled, AudioSource audioSource = {});
    /// Stops the writer unless finish() succeeded; the caller owns the file.
    ~KisAppleVideoWriter();

    KisAppleVideoWriter(const KisAppleVideoWriter &) = delete;
    KisAppleVideoWriter &operator=(const KisAppleVideoWriter &) = delete;

    Status start();

    /// Gives the caller a new frame to fill. Every call to commitFrame()
    /// appends that frame once more, so a held frame is filled only once.
    Status beginFrame(Frame &outFrame);
    Status commitFrame();

    /// Writes the remaining audio and waits until the file is complete on disk.
    Status finish();

    const std::string &errorMessage() const;

private:
    struct Private;
    std::unique_ptr<Private> d;
};

#endif
