/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "KisAppleVideoWriter.h"

#import <AVFoundation/AVFoundation.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>

#include <algorithm>
#include <chrono>
#include <limits>
#include <thread>
#include <vector>

namespace
{
constexpr int AudioChunkSize = 1024;
}

struct KisAppleVideoWriter::Private {
    Settings settings;
    std::function<bool()> isCancelled;
    AudioSource audioSource;
    std::vector<int16_t> audioSamples;
    std::string errorMessage;

    AVAssetWriter *writer = nil;
    AVAssetWriterInput *videoInput = nil;
    AVAssetWriterInputPixelBufferAdaptor *adaptor = nil;
    AVAssetWriterInput *audioInput = nil;
    CMAudioFormatDescriptionRef audioFormat = nullptr;
    CVPixelBufferRef frame = nullptr;
    bool frameLocked = false;
    int64_t frameCount = 0;
    int64_t audioSampleCount = 0;
    int64_t audioSampleLimit = std::numeric_limits<int64_t>::max();
    bool audioFinished = false;

    Status fail(Status status, const std::string &operation)
    {
        errorMessage = operation;
        if (writer.error) {
            errorMessage += ": ";
            errorMessage += writer.error.localizedDescription.UTF8String;
            errorMessage += " [" + std::to_string(writer.error.code) + "]";
        }
        return status;
    }

    /// Appends the next audio samples if the writer takes them now.
    Status feedAudio(bool &outFed)
    {
        outFed = false;
        if (!audioInput || audioFinished || !audioInput.readyForMoreMediaData) {
            return Status::Ok;
        }
        const int capacity = int(std::clamp<int64_t>(audioSampleLimit - audioSampleCount, 0, AudioChunkSize));
        const int sampleCount = audioSource && capacity > 0 ? audioSource(audioSamples.data(), capacity) : 0;
        if (sampleCount < 0) {
            return fail(Status::Failed, "audio source");
        }
        outFed = true;
        if (sampleCount == 0) {
            [audioInput markAsFinished];
            audioFinished = true;
            return Status::Ok;
        }
        return appendAudio(sampleCount);
    }

    Status appendAudio(int sampleCount)
    {
        const size_t size = size_t(sampleCount) * size_t(settings.audioChannelCount) * sizeof(int16_t);
        CMBlockBufferRef block = nullptr;
        CMSampleBufferRef buffer = nullptr;
        OSStatus result = CMBlockBufferCreateWithMemoryBlock(kCFAllocatorDefault, nullptr, size, kCFAllocatorDefault,
                                                             nullptr, 0, size, kCMBlockBufferAssureMemoryNowFlag,
                                                             &block);
        if (result == noErr) {
            result = CMBlockBufferReplaceDataBytes(audioSamples.data(), block, 0, size);
        }
        if (result == noErr) {
            result = CMAudioSampleBufferCreateReadyWithPacketDescriptions(
                kCFAllocatorDefault, block, audioFormat, sampleCount,
                CMTimeMake(audioSampleCount, settings.audioSampleRate), nullptr, &buffer);
        }
        const bool appended = result == noErr && [audioInput appendSampleBuffer:buffer];
        if (buffer) {
            CFRelease(buffer);
        }
        if (block) {
            CFRelease(block);
        }
        if (!appended) {
            return fail(Status::Failed, "audio samples");
        }
        audioSampleCount += sampleCount;
        return Status::Ok;
    }

    /// Feeds audio until the condition holds. AVAssetWriter interleaves the
    /// tracks by holding back the one that is ahead, so a thread that waited
    /// for one track without serving the other would wait forever.
    template<typename Condition>
    Status feedAudioUntil(Condition condition, const char *operation)
    {
        while (true) {
            @autoreleasepool {
                if (condition()) {
                    return Status::Ok;
                }
                if (isCancelled && isCancelled()) {
                    return Status::Cancelled;
                }
                if (writer.status != AVAssetWriterStatusWriting) {
                    return fail(Status::Failed, operation);
                }
                bool fed = false;
                const Status status = feedAudio(fed);
                if (status != Status::Ok) {
                    return status;
                }
                if (!fed) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
            }
        }
    }

    void unlockFrame()
    {
        if (frameLocked) {
            CVPixelBufferUnlockBaseAddress(frame, 0);
            frameLocked = false;
        }
    }

    void releaseFrame()
    {
        unlockFrame();
        CVPixelBufferRelease(frame);
        frame = nullptr;
    }
};

KisAppleVideoWriter::KisAppleVideoWriter(const Settings &settings,
                                         std::function<bool()> isCancelled,
                                         AudioSource audioSource)
    : d(new Private)
{
    d->settings = settings;
    d->isCancelled = std::move(isCancelled);
    d->audioSource = std::move(audioSource);
}

KisAppleVideoWriter::~KisAppleVideoWriter()
{
    @autoreleasepool {
        d->releaseFrame();
        if (d->audioFormat) {
            CFRelease(d->audioFormat);
        }
        if (d->writer.status == AVAssetWriterStatusWriting) {
            [d->writer cancelWriting];
        }
    }
}

KisAppleVideoWriter::Status KisAppleVideoWriter::start()
{
    @autoreleasepool {
        const Settings &s = d->settings;
        if (s.width <= 0 || s.height <= 0 || (s.width & 1) || (s.height & 1) || s.framesPerSecond <= 0) {
            return d->fail(Status::UnsupportedVideo, "invalid video size or frame rate");
        }

        NSString *path = [NSString stringWithUTF8String:s.outputPath.c_str()];
        NSError *error = nil;
        d->writer = [[AVAssetWriter alloc] initWithURL:[NSURL fileURLWithPath:path]
                                              fileType:AVFileTypeMPEG4
                                                 error:&error];
        if (!d->writer) {
            d->errorMessage = std::string("AVAssetWriter: ") + error.localizedDescription.UTF8String;
            return Status::Failed;
        }

        // The file names the BT.709 matrix, so players do not have to guess
        // the color conversion from the frame size.
        NSDictionary *videoSettings = @{
            AVVideoCodecKey : AVVideoCodecTypeH264,
            AVVideoWidthKey : @(s.width),
            AVVideoHeightKey : @(s.height),
            AVVideoColorPropertiesKey : @{
                AVVideoColorPrimariesKey : AVVideoColorPrimaries_ITU_R_709_2,
                AVVideoTransferFunctionKey : AVVideoTransferFunction_ITU_R_709_2,
                AVVideoYCbCrMatrixKey : AVVideoYCbCrMatrix_ITU_R_709_2,
            },
            AVVideoCompressionPropertiesKey : @{
                AVVideoAverageBitRateKey : @(s.videoBitrate),
                AVVideoExpectedSourceFrameRateKey : @(s.framesPerSecond),
            },
        };
        if (![d->writer canApplyOutputSettings:videoSettings forMediaType:AVMediaTypeVideo]) {
            return d->fail(Status::UnsupportedVideo, "unsupported H.264 settings");
        }
        d->videoInput = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeVideo
                                                           outputSettings:videoSettings];
        d->videoInput.expectsMediaDataInRealTime = NO;
        NSDictionary *frameAttributes = @{
            (__bridge id)kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_32BGRA),
            (__bridge id)kCVPixelBufferWidthKey : @(s.width),
            (__bridge id)kCVPixelBufferHeightKey : @(s.height),
            (__bridge id)kCVPixelBufferIOSurfacePropertiesKey : @{},
        };
        d->adaptor = [AVAssetWriterInputPixelBufferAdaptor
            assetWriterInputPixelBufferAdaptorWithAssetWriterInput:d->videoInput
                                       sourcePixelBufferAttributes:frameAttributes];
        if (![d->writer canAddInput:d->videoInput]) {
            return d->fail(Status::UnsupportedVideo, "cannot add the video track");
        }
        [d->writer addInput:d->videoInput];

        if (s.audioSampleRate > 0) {
            NSDictionary *audioSettings = @{
                AVFormatIDKey : @(kAudioFormatMPEG4AAC),
                AVSampleRateKey : @(s.audioSampleRate),
                AVNumberOfChannelsKey : @(s.audioChannelCount),
                AVEncoderBitRateKey : @(s.audioBitrate),
            };
            if (![d->writer canApplyOutputSettings:audioSettings forMediaType:AVMediaTypeAudio]) {
                return d->fail(Status::UnsupportedAudio, "unsupported AAC settings");
            }

            AudioStreamBasicDescription description = {};
            description.mSampleRate = s.audioSampleRate;
            description.mFormatID = kAudioFormatLinearPCM;
            description.mFormatFlags = kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked;
            description.mBitsPerChannel = 16;
            description.mChannelsPerFrame = UInt32(s.audioChannelCount);
            description.mFramesPerPacket = 1;
            description.mBytesPerFrame = UInt32(sizeof(int16_t)) * description.mChannelsPerFrame;
            description.mBytesPerPacket = description.mBytesPerFrame;
            if (CMAudioFormatDescriptionCreate(kCFAllocatorDefault, &description, 0, nullptr, 0, nullptr, nullptr,
                                               &d->audioFormat)
                != noErr) {
                return d->fail(Status::UnsupportedAudio, "cannot describe the audio samples");
            }

            d->audioInput = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeAudio
                                                               outputSettings:audioSettings
                                                             sourceFormatHint:d->audioFormat];
            d->audioInput.expectsMediaDataInRealTime = NO;
            if (![d->writer canAddInput:d->audioInput]) {
                return d->fail(Status::UnsupportedAudio, "cannot add the audio track");
            }
            [d->writer addInput:d->audioInput];
            d->audioSamples.resize(size_t(AudioChunkSize) * size_t(s.audioChannelCount));
        }

        if (![d->writer startWriting]) {
            return d->fail(Status::UnsupportedVideo, "startWriting");
        }
        [d->writer startSessionAtSourceTime:kCMTimeZero];
        return Status::Ok;
    }
}

KisAppleVideoWriter::Status KisAppleVideoWriter::beginFrame(Frame &outFrame)
{
    @autoreleasepool {
        d->releaseFrame();
        if (!d->adaptor.pixelBufferPool
            || CVPixelBufferPoolCreatePixelBuffer(kCFAllocatorDefault, d->adaptor.pixelBufferPool, &d->frame)
                != kCVReturnSuccess) {
            return d->fail(Status::Failed, "cannot allocate a video frame");
        }
        // Without these attachments VideoToolbox would convert the values from
        // the default RGB color space; the pixels already have their final
        // values, as in the FFmpeg export of the desktop version.
        CVBufferSetAttachment(d->frame, kCVImageBufferColorPrimariesKey, kCVImageBufferColorPrimaries_ITU_R_709_2,
                              kCVAttachmentMode_ShouldPropagate);
        CVBufferSetAttachment(d->frame, kCVImageBufferTransferFunctionKey,
                              kCVImageBufferTransferFunction_ITU_R_709_2, kCVAttachmentMode_ShouldPropagate);
        if (CVPixelBufferLockBaseAddress(d->frame, 0) != kCVReturnSuccess) {
            return d->fail(Status::Failed, "cannot lock a video frame");
        }
        d->frameLocked = true;
        outFrame.data = static_cast<uint8_t *>(CVPixelBufferGetBaseAddress(d->frame));
        outFrame.bytesPerLine = int(CVPixelBufferGetBytesPerRow(d->frame));
        return Status::Ok;
    }
}

KisAppleVideoWriter::Status KisAppleVideoWriter::commitFrame()
{
    @autoreleasepool {
        d->unlockFrame();
        const Status status = d->feedAudioUntil(
            [this] {
                return d->videoInput.readyForMoreMediaData;
            },
            "video track");
        if (status != Status::Ok) {
            return status;
        }
        if (![d->adaptor appendPixelBuffer:d->frame
                      withPresentationTime:CMTimeMake(d->frameCount, d->settings.framesPerSecond)]) {
            // An encoder that rejects the frame size says so on the first frame.
            return d->fail(d->frameCount == 0 ? Status::UnsupportedVideo : Status::Failed, "video frame");
        }
        ++d->frameCount;
        return Status::Ok;
    }
}

KisAppleVideoWriter::Status KisAppleVideoWriter::finish()
{
    @autoreleasepool {
        d->releaseFrame();
        [d->videoInput markAsFinished];
        d->audioSampleLimit = d->frameCount * d->settings.audioSampleRate / d->settings.framesPerSecond;
        const Status status = d->feedAudioUntil(
            [this] {
                return !d->audioInput || d->audioFinished;
            },
            "audio track");
        if (status != Status::Ok) {
            return status;
        }
        // The end of the session gives the last frame the length of the others.
        [d->writer endSessionAtSourceTime:CMTimeMake(d->frameCount, d->settings.framesPerSecond)];

        dispatch_semaphore_t done = dispatch_semaphore_create(0);
        [d->writer finishWritingWithCompletionHandler:^{
            dispatch_semaphore_signal(done);
        }];
        dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);

        if (d->writer.status != AVAssetWriterStatusCompleted) {
            return d->fail(Status::Failed, "finishWriting");
        }
        return Status::Ok;
    }
}

const std::string &KisAppleVideoWriter::errorMessage() const
{
    return d->errorMessage;
}
