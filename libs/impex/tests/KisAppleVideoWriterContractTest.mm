/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

// Encodes short videos and reads them back through AVAssetReader. The program
// needs only the Xcode command line; packaging/ios/scripts/check-video-writer.sh
// builds it and runs it on the iPadOS simulator.

#include "KisAppleVideoWriter.h"

#import <AVFoundation/AVFoundation.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <vector>

namespace
{
using Status = KisAppleVideoWriter::Status;

constexpr int Width = 320;
constexpr int Height = 240;
constexpr int Rate = 24;
constexpr int SampleRate = 44100;

#define CHECK(condition)                                                                                               \
    do {                                                                                                               \
        if (!(condition)) {                                                                                            \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __func__, __LINE__, #condition);                                  \
            std::exit(1);                                                                                              \
        }                                                                                                              \
    } while (0)

#define CHECK_OK(writer, call)                                                                                         \
    do {                                                                                                               \
        if ((writer).call != Status::Ok) {                                                                             \
            std::fprintf(stderr, "FAIL %s:%d: %s: %s\n", __func__, __LINE__, #call,                                    \
                         (writer).errorMessage().c_str());                                                             \
            std::exit(1);                                                                                              \
        }                                                                                                              \
    } while (0)

std::string newPath()
{
    NSString *name = [NSUUID.UUID.UUIDString stringByAppendingString:@".mp4"];
    return [NSTemporaryDirectory() stringByAppendingPathComponent:name].UTF8String;
}

KisAppleVideoWriter::Settings settingsFor(const std::string &path, bool audio)
{
    KisAppleVideoWriter::Settings settings;
    settings.outputPath = path;
    settings.width = Width;
    settings.height = Height;
    settings.framesPerSecond = Rate;
    settings.videoBitrate = 2000000;
    if (audio) {
        settings.audioSampleRate = SampleRate;
        settings.audioChannelCount = 2;
        settings.audioBitrate = 128000;
    }
    return settings;
}

void fill(const KisAppleVideoWriter::Frame &frame, uint8_t blue, uint8_t green, uint8_t red)
{
    for (int y = 0; y < Height; ++y) {
        uint8_t *pixel = frame.data + y * frame.bytesPerLine;
        for (int x = 0; x < Width; ++x, pixel += 4) {
            pixel[0] = blue;
            pixel[1] = green;
            pixel[2] = red;
            pixel[3] = 255;
        }
    }
}

struct DecodedFrame {
    double time;
    uint8_t blue;
    uint8_t green;
    uint8_t red;
};

NSArray<AVAssetTrack *> *tracksOf(AVAsset *asset, AVMediaType type)
{
    __block NSArray<AVAssetTrack *> *result = nil;
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    [asset loadTracksWithMediaType:type
                 completionHandler:^(NSArray<AVAssetTrack *> *tracks, NSError *) {
                     result = tracks;
                     dispatch_semaphore_signal(done);
                 }];
    dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
    return result;
}

std::vector<DecodedFrame> decodeVideo(AVAsset *asset, AVAssetTrack *track)
{
    AVAssetReader *reader = [AVAssetReader assetReaderWithAsset:asset error:nil];
    AVAssetReaderTrackOutput *output = [AVAssetReaderTrackOutput
        assetReaderTrackOutputWithTrack:track
                         outputSettings:@{
                             (__bridge id)kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_32BGRA)
                         }];
    [reader addOutput:output];
    CHECK([reader startReading]);

    std::vector<DecodedFrame> frames;
    while (CMSampleBufferRef sample = [output copyNextSampleBuffer]) {
        if (CVPixelBufferRef image = CMSampleBufferGetImageBuffer(sample)) {
            CVPixelBufferLockBaseAddress(image, kCVPixelBufferLock_ReadOnly);
            const uint8_t *center = static_cast<const uint8_t *>(CVPixelBufferGetBaseAddress(image))
                + (Height / 2) * CVPixelBufferGetBytesPerRow(image) + (Width / 2) * 4;
            frames.push_back({CMTimeGetSeconds(CMSampleBufferGetPresentationTimeStamp(sample)), center[0], center[1],
                              center[2]});
            CVPixelBufferUnlockBaseAddress(image, kCVPixelBufferLock_ReadOnly);
        }
        CFRelease(sample);
    }
    CHECK(reader.status == AVAssetReaderStatusCompleted);
    return frames;
}

int64_t decodeAudioSamples(AVAsset *asset, AVAssetTrack *track, double &outPeak)
{
    AVAssetReader *reader = [AVAssetReader assetReaderWithAsset:asset error:nil];
    AVAssetReaderTrackOutput *output =
        [AVAssetReaderTrackOutput assetReaderTrackOutputWithTrack:track
                                                   outputSettings:@{
                                                       AVFormatIDKey : @(kAudioFormatLinearPCM),
                                                       AVLinearPCMBitDepthKey : @16,
                                                       AVLinearPCMIsFloatKey : @NO,
                                                       AVLinearPCMIsBigEndianKey : @NO,
                                                       AVLinearPCMIsNonInterleaved : @NO,
                                                   }];
    [reader addOutput:output];
    CHECK([reader startReading]);

    int64_t count = 0;
    outPeak = 0;
    while (CMSampleBufferRef sample = [output copyNextSampleBuffer]) {
        count += CMSampleBufferGetNumSamples(sample);
        if (CMBlockBufferRef block = CMSampleBufferGetDataBuffer(sample)) {
            std::vector<int16_t> values(CMBlockBufferGetDataLength(block) / sizeof(int16_t));
            CMBlockBufferCopyDataBytes(block, 0, values.size() * sizeof(int16_t), values.data());
            for (int16_t value : values) {
                outPeak = std::fmax(outPeak, std::fabs(double(value)));
            }
        }
        CFRelease(sample);
    }
    CHECK(reader.status == AVAssetReaderStatusCompleted);
    return count;
}

/// Writes a 440 Hz tone of the given length in samples.
struct Tone {
    int64_t length;
    int64_t position = 0;

    int operator()(int16_t *samples, int capacity)
    {
        const int count = int(std::min<int64_t>(capacity, length - position));
        for (int i = 0; i < count; ++i, ++position) {
            samples[i * 2] = samples[i * 2 + 1] =
                int16_t(12000 * std::sin(2 * M_PI * 440 * double(position) / SampleRate));
        }
        return count;
    }
};

bool near(int actual, int expected)
{
    return std::abs(actual - expected) <= 12;
}

AVAsset *assetAt(const std::string &path)
{
    return [AVURLAsset assetWithURL:[NSURL fileURLWithPath:[NSString stringWithUTF8String:path.c_str()]]];
}

/// Two seconds of red, green and blue with a tone: size, codec, frame count,
/// frame times, colors and the audio length survive the round trip.
void testVideoWithAudio()
{
    const std::string path = newPath();
    KisAppleVideoWriter writer(settingsFor(path, true), nullptr, Tone{2 * SampleRate});
    CHECK_OK(writer, start());

    const uint8_t colors[3][3] = {{20, 20, 220}, {20, 200, 20}, {220, 20, 20}};
    for (int i = 0; i < 2 * Rate; ++i) {
        KisAppleVideoWriter::Frame frame;
        CHECK_OK(writer, beginFrame(frame));
        CHECK(frame.bytesPerLine >= Width * 4);
        // Half a second of red, half a second of green, then blue.
        const uint8_t *color = colors[std::min(i / (Rate / 2), 2)];
        fill(frame, color[0], color[1], color[2]);
        CHECK_OK(writer, commitFrame());
    }
    CHECK_OK(writer, finish());

    AVAsset *asset = assetAt(path);
    NSArray<AVAssetTrack *> *videoTracks = tracksOf(asset, AVMediaTypeVideo);
    NSArray<AVAssetTrack *> *audioTracks = tracksOf(asset, AVMediaTypeAudio);
    CHECK(videoTracks.count == 1);
    CHECK(audioTracks.count == 1);
    AVAssetTrack *video = videoTracks.firstObject;
    CHECK(int(video.naturalSize.width) == Width && int(video.naturalSize.height) == Height);
    CHECK(CMFormatDescriptionGetMediaSubType((__bridge CMFormatDescriptionRef)video.formatDescriptions.firstObject)
          == kCMVideoCodecType_H264);
    CHECK(CMFormatDescriptionGetMediaSubType(
              (__bridge CMFormatDescriptionRef)audioTracks.firstObject.formatDescriptions.firstObject)
          == kAudioFormatMPEG4AAC);
    CHECK(std::fabs(CMTimeGetSeconds(video.timeRange.duration) - 2.0) < 0.001);

    const std::vector<DecodedFrame> frames = decodeVideo(asset, video);
    CHECK(frames.size() == 2 * Rate);
    for (size_t i = 0; i < frames.size(); ++i) {
        CHECK(std::fabs(frames[i].time - double(i) / Rate) < 0.001);
    }
    const size_t probes[3] = {6, 18, 40};
    for (int i = 0; i < 3; ++i) {
        const DecodedFrame &frame = frames[probes[i]];
        std::printf("color %d: %d %d %d\n", i, frame.blue, frame.green, frame.red);
        CHECK(near(frame.blue, colors[i][0]) && near(frame.green, colors[i][1]) && near(frame.red, colors[i][2]));
    }

    double peak = 0;
    const int64_t decodedSamples = decodeAudioSamples(asset, audioTracks.firstObject, peak);
    std::printf("audio samples: %lld, peak %.0f\n", decodedSamples, peak);
    CHECK(std::llabs(decodedSamples - 2 * SampleRate) <= 2048);
    CHECK(peak > 9000);
}

/// A frame committed repeatedly is held, and an audio track that ends early
/// does not stop a longer video.
void testHeldFramesOutlastAudio()
{
    const std::string path = newPath();
    KisAppleVideoWriter writer(settingsFor(path, true), nullptr, Tone{SampleRate});
    CHECK_OK(writer, start());

    KisAppleVideoWriter::Frame frame;
    CHECK_OK(writer, beginFrame(frame));
    fill(frame, 128, 128, 128);
    constexpr int FrameCount = 20 * Rate;
    for (int i = 0; i < FrameCount; ++i) {
        CHECK_OK(writer, commitFrame());
    }
    CHECK_OK(writer, finish());

    AVAsset *asset = assetAt(path);
    AVAssetTrack *video = tracksOf(asset, AVMediaTypeVideo).firstObject;
    CHECK(decodeVideo(asset, video).size() == size_t(FrameCount));
    CHECK(std::fabs(CMTimeGetSeconds(video.timeRange.duration) - 20.0) < 0.001);
}

/// Audio that does not end by itself stops with the video.
void testEndlessAudioEndsWithVideo()
{
    const std::string path = newPath();
    KisAppleVideoWriter writer(settingsFor(path, true), nullptr, Tone{std::numeric_limits<int64_t>::max()});
    CHECK_OK(writer, start());
    KisAppleVideoWriter::Frame frame;
    CHECK_OK(writer, beginFrame(frame));
    fill(frame, 40, 80, 120);
    for (int i = 0; i < 3 * Rate; ++i) {
        CHECK_OK(writer, commitFrame());
    }
    CHECK_OK(writer, finish());

    AVAsset *asset = assetAt(path);
    const double videoLength =
        CMTimeGetSeconds(tracksOf(asset, AVMediaTypeVideo).firstObject.timeRange.duration);
    const double audioLength =
        CMTimeGetSeconds(tracksOf(asset, AVMediaTypeAudio).firstObject.timeRange.duration);
    std::printf("endless audio: video %.3f s, audio %.3f s\n", videoLength, audioLength);
    CHECK(std::fabs(videoLength - 3.0) < 0.001);
    CHECK(std::fabs(audioLength - 3.0) < 0.05);
}

void testVideoWithoutAudio()
{
    const std::string path = newPath();
    KisAppleVideoWriter writer(settingsFor(path, false), nullptr);
    CHECK_OK(writer, start());
    KisAppleVideoWriter::Frame frame;
    CHECK_OK(writer, beginFrame(frame));
    fill(frame, 0, 0, 0);
    CHECK_OK(writer, commitFrame());
    CHECK_OK(writer, finish());

    AVAsset *asset = assetAt(path);
    CHECK(tracksOf(asset, AVMediaTypeAudio).count == 0);
    CHECK(decodeVideo(asset, tracksOf(asset, AVMediaTypeVideo).firstObject).size() == 1);
}

/// Odd sizes and unwritable destinations are reported, not written.
void testRejectedSettings()
{
    KisAppleVideoWriter::Settings odd = settingsFor(newPath(), false);
    odd.width = Width + 1;
    KisAppleVideoWriter oddWriter(odd, nullptr);
    CHECK(oddWriter.start() == Status::UnsupportedVideo);
    CHECK(!oddWriter.errorMessage().empty());

    KisAppleVideoWriter unwritable(settingsFor("/nonexistent/video.mp4", false), nullptr);
    CHECK(unwritable.start() != Status::Ok);
    CHECK(!unwritable.errorMessage().empty());
}

/// An error of the audio source and a cancelled export end the encoding.
void testInterruptedExport()
{
    bool cancelled = false;
    KisAppleVideoWriter writer(
        settingsFor(newPath(), true),
        [&] {
            return cancelled;
        },
        Tone{SampleRate});
    CHECK_OK(writer, start());
    KisAppleVideoWriter::Frame frame;
    CHECK_OK(writer, beginFrame(frame));
    fill(frame, 10, 20, 30);
    cancelled = true;
    Status status = Status::Ok;
    for (int i = 0; i < 100000 && status == Status::Ok; ++i) {
        status = writer.commitFrame();
    }
    if (status == Status::Ok) {
        status = writer.finish();
    }
    CHECK(status == Status::Cancelled);

    KisAppleVideoWriter broken(settingsFor(newPath(), true), nullptr, [](int16_t *, int) {
        return -1;
    });
    CHECK_OK(broken, start());
    CHECK_OK(broken, beginFrame(frame));
    status = broken.commitFrame();
    CHECK((status == Status::Ok ? broken.finish() : status) == Status::Failed);
}
}

int main()
{
    @autoreleasepool {
        testVideoWithAudio();
        testHeldFramesOutlastAudio();
        testEndlessAudioEndsWithVideo();
        testVideoWithoutAudio();
        testRejectedSettings();
        testInterruptedExport();
    }
    std::puts("PASS");
    return 0;
}
