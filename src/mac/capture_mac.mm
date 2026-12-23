// macOS screen capture (ScreenCaptureKit), video files (AVFoundation), pictures (ImageIO) and OCR (Vision). All of them
// are part of macOS. Needs the Screen Recording permission; system audio needs macOS 13.
#import <AppKit/AppKit.h>
#import <AVFoundation/AVFoundation.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <ImageIO/ImageIO.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>
#import <Vision/Vision.h>

#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <thread>

#include "posix/capture_backend.h"

namespace vc::capture::posix {
namespace {

constexpr const char* kNoPermission =
    "VoiceController is not allowed to see the screen yet. Open System Settings > Privacy & Security > Screen & System "
    "Audio Recording, enable VoiceController, then restart the app.";

bool wait_for(dispatch_semaphore_t s, int seconds) {
    return dispatch_semaphore_wait(s, dispatch_time(DISPATCH_TIME_NOW, (int64_t)seconds * NSEC_PER_SEC)) == 0;
}

std::string text_of(NSString* s) { return s ? std::string(s.UTF8String) : std::string(); }

// Pixels per point of a display.
double display_scale(uint32_t display) {
    double scale = 1;
    if (CGDisplayModeRef mode = CGDisplayCopyDisplayMode(display)) {
        const double points = (double)CGDisplayModeGetWidth(mode);
        if (points > 0) scale = (double)CGDisplayModeGetPixelWidth(mode) / points;
        CGDisplayModeRelease(mode);
    }
    return scale;
}

// The CGImage points into `img`, which must outlive it.
CGImageRef make_cgimage(const Image& img) {
    CGDataProviderRef data = CGDataProviderCreateWithData(nullptr, img.bgra.data(), img.bgra.size(), nullptr);
    CGColorSpaceRef colors = CGColorSpaceCreateDeviceRGB();
    CGImageRef out = CGImageCreate(img.width, img.height, 8, 32, (size_t)img.width * 4, colors,
                                   (CGBitmapInfo)kCGBitmapByteOrder32Little | (CGBitmapInfo)kCGImageAlphaNoneSkipFirst, data,
                                   nullptr, false, kCGRenderingIntentDefault);
    CGColorSpaceRelease(colors);
    CGDataProviderRelease(data);
    return out;
}

bool encode_image(const Image& img, CFStringRef type, std::vector<unsigned char>& out) {
    out.clear();
    if (img.empty()) return false;
    @autoreleasepool {
        CGImageRef image = make_cgimage(img);
        if (!image) return false;
        NSMutableData* data = [NSMutableData data];
        CGImageDestinationRef dest = CGImageDestinationCreateWithData((__bridge CFMutableDataRef)data, type, 1, nullptr);
        bool ok = false;
        if (dest) {
            CGImageDestinationAddImage(dest, image, nullptr);
            ok = CGImageDestinationFinalize(dest);
            CFRelease(dest);
        }
        CGImageRelease(image);
        if (ok) {
            const auto* bytes = static_cast<const unsigned char*>(data.bytes);
            out.assign(bytes, bytes + data.length);
        }
        return ok && !out.empty();
    }
}

// What the stream callbacks write and the recorder reads.
struct StreamData {
    std::mutex mu;
    Image latest;
    bool fresh = false;
    std::atomic<bool> stopped{false};
    AudioStream* audio = nullptr;  // guarded by mu
};

}  // namespace
}  // namespace vc::capture::posix

API_AVAILABLE(macos(12.3))
@interface VCStreamOutput : NSObject <SCStreamOutput, SCStreamDelegate> {
@public
    std::shared_ptr<vc::capture::posix::StreamData> data;
}
@end

@implementation VCStreamOutput

- (void)stream:(SCStream*)stream didOutputSampleBuffer:(CMSampleBufferRef)sample ofType:(SCStreamOutputType)type {
    using namespace vc::capture::posix;
    if (!data || !CMSampleBufferIsValid(sample)) return;
    if (type == SCStreamOutputTypeScreen) {
        NSArray* attachments = (__bridge NSArray*)CMSampleBufferGetSampleAttachmentsArray(sample, false);
        NSNumber* status = attachments.count ? attachments[0][SCStreamFrameInfoStatus] : nil;
        if (status && status.integerValue != SCFrameStatusComplete) return;  // idle or blank: nothing new
        CVImageBufferRef pixels = CMSampleBufferGetImageBuffer(sample);
        if (!pixels || CVPixelBufferLockBaseAddress(pixels, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess) return;
        const int w = (int)CVPixelBufferGetWidth(pixels), h = (int)CVPixelBufferGetHeight(pixels);
        const size_t stride = CVPixelBufferGetBytesPerRow(pixels);
        const auto* base = static_cast<const unsigned char*>(CVPixelBufferGetBaseAddress(pixels));
        if (base && w > 0 && h > 0) {
            std::lock_guard<std::mutex> lk(data->mu);
            data->latest.width = w;
            data->latest.height = h;
            data->latest.bgra.resize((size_t)w * h * 4);
            for (int y = 0; y < h; ++y) std::memcpy(&data->latest.bgra[(size_t)y * w * 4], base + (size_t)y * stride, (size_t)w * 4);
            data->fresh = true;
        }
        CVPixelBufferUnlockBaseAddress(pixels, kCVPixelBufferLock_ReadOnly);
        return;
    }
    // Sound: 48 kHz float, one buffer per channel.
    size_t size = 0;
    if (CMSampleBufferGetAudioBufferListWithRetainedBlockBuffer(sample, &size, nullptr, 0, nullptr, nullptr, 0, nullptr) !=
        noErr)
        return;
    std::vector<unsigned char> storage(size);
    auto* list = reinterpret_cast<AudioBufferList*>(storage.data());
    CMBlockBufferRef block = nullptr;
    if (CMSampleBufferGetAudioBufferListWithRetainedBlockBuffer(sample, nullptr, list, size, nullptr, nullptr, 0, &block) !=
        noErr)
        return;
    if (list->mNumberBuffers > 0 && list->mBuffers[0].mData) {
        const bool planar = list->mNumberBuffers > 1;
        const size_t channels = planar ? 1 : std::max<UInt32>(list->mBuffers[0].mNumberChannels, 1);
        const size_t frames = list->mBuffers[0].mDataByteSize / (sizeof(float) * channels);
        std::vector<short> pcm(frames * 2);
        for (size_t i = 0; i < frames; ++i)
            for (size_t c = 0; c < 2; ++c) {
                const auto& b = list->mBuffers[planar && c < list->mNumberBuffers ? c : 0];
                const float* f = static_cast<const float*>(b.mData);
                const float v = planar ? f[i] : f[i * channels + std::min(c, channels - 1)];
                pcm[i * 2 + c] = (short)std::clamp(v * 32767.f, -32768.f, 32767.f);
            }
        std::lock_guard<std::mutex> lk(data->mu);
        if (data->audio) data->audio->queue.push(pcm.data(), pcm.size());
    }
    if (block) CFRelease(block);
}

- (void)stream:(SCStream*)stream didStopWithError:(NSError*)error {
    if (data) data->stopped = true;
}

@end

namespace vc::capture::posix {
namespace {

class API_AVAILABLE(macos(12.3)) SckSource : public FrameSource {
public:
    ~SckSource() override {
        if (data_) {
            std::lock_guard<std::mutex> lk(data_->mu);
            data_->audio = nullptr;
        }
        if (stream_) {
            dispatch_semaphore_t done = dispatch_semaphore_create(0);
            [stream_ stopCaptureWithCompletionHandler:^(NSError*) { dispatch_semaphore_signal(done); }];
            wait_for(done, 5);
        }
    }

    bool open(const Target& t, bool cursor, AudioStream* audio, std::string& error) {
        @autoreleasepool {
            __block SCShareableContent* content = nil;
            __block NSError* failure = nil;
            dispatch_semaphore_t done = dispatch_semaphore_create(0);
            [SCShareableContent getShareableContentExcludingDesktopWindows:NO
                                                       onScreenWindowsOnly:YES
                                                         completionHandler:^(SCShareableContent* c, NSError* e) {
                                                             content = c;
                                                             failure = e;
                                                             dispatch_semaphore_signal(done);
                                                         }];
            if (!wait_for(done, 10) || !content) {
                error = failure ? text_of(failure.localizedDescription) : std::string(kNoPermission);
                return false;
            }
            SCContentFilter* filter = nil;
            SCStreamConfiguration* config = [[SCStreamConfiguration alloc] init];
            double width = t.area.w, height = t.area.h;  // points
            if (t.kind == Target::Kind::Window) {
                for (SCWindow* w in content.windows)
                    if (w.windowID == (CGWindowID)t.window) {
                        filter = [[SCContentFilter alloc] initWithDesktopIndependentWindow:w];
                        width = w.frame.size.width;
                        height = w.frame.size.height;
                    }
                if (!filter) { error = "the window is minimized or closed"; return false; }
            } else {
                SCDisplay* display = nil;
                for (SCDisplay* d in content.displays)
                    if (d.displayID == t.display) display = d;
                if (!display) { error = "that monitor is not available"; return false; }
                // The app's own cards and recording indicator stay out of the picture.
                NSMutableArray<SCRunningApplication*>* own = [NSMutableArray array];
                for (SCRunningApplication* a in content.applications)
                    if (a.processID == getpid()) [own addObject:a];
                filter = [[SCContentFilter alloc] initWithDisplay:display excludingApplications:own exceptingWindows:@[]];
                if (t.kind == Target::Kind::Region) {
                    const CGRect bounds = CGDisplayBounds(t.display);
                    config.sourceRect = CGRectMake(t.area.x - bounds.origin.x, t.area.y - bounds.origin.y, t.area.w, t.area.h);
                }
            }
            const double scale = display_scale(t.display);
            config.width = (size_t)std::max(1.0, width * scale);
            config.height = (size_t)std::max(1.0, height * scale);
            config.pixelFormat = kCVPixelFormatType_32BGRA;
            config.showsCursor = cursor;
            config.minimumFrameInterval = CMTimeMake(1, 30);
            config.queueDepth = 5;
            if (audio) {
                if (@available(macOS 13.0, *)) {
                    config.capturesAudio = YES;
                    config.sampleRate = PcmQueue::kRate;
                    config.channelCount = PcmQueue::kChannels;
                }
            }
            data_ = std::make_shared<StreamData>();
            data_->audio = audio;
            output_ = [[VCStreamOutput alloc] init];
            output_->data = data_;
            stream_ = [[SCStream alloc] initWithFilter:filter configuration:config delegate:output_];
            queue_ = dispatch_queue_create("voicecontroller.capture", DISPATCH_QUEUE_SERIAL);
            NSError* add = nil;
            if (![stream_ addStreamOutput:output_ type:SCStreamOutputTypeScreen sampleHandlerQueue:queue_ error:&add]) {
                error = text_of(add.localizedDescription);
                return false;
            }
            if (audio) {
                if (@available(macOS 13.0, *))
                    [stream_ addStreamOutput:output_ type:SCStreamOutputTypeAudio sampleHandlerQueue:queue_ error:nil];
            }
            dispatch_semaphore_t started = dispatch_semaphore_create(0);
            __block NSError* start_error = nil;
            [stream_ startCaptureWithCompletionHandler:^(NSError* e) {
                start_error = e;
                dispatch_semaphore_signal(started);
            }];
            if (!wait_for(started, 10) || start_error) {
                error = start_error ? text_of(start_error.localizedDescription) : "the screen capture did not start";
                return false;
            }
            return true;
        }
    }

    bool poll(Image& out) override {
        if (!data_) return false;
        std::lock_guard<std::mutex> lk(data_->mu);
        if (!data_->fresh) return false;
        out = data_->latest;
        data_->fresh = false;
        return true;
    }

    bool gone() override { return data_ && data_->stopped; }

private:
    std::shared_ptr<StreamData> data_;
    VCStreamOutput* output_ = nil;
    SCStream* stream_ = nil;
    dispatch_queue_t queue_ = nil;
};

class AvWriter : public VideoWriter {
public:
    ~AvWriter() override { finalize(last_time_ + 1.0 / 30); }  // also when an exception ends the recording

    bool open(const std::filesystem::path& path, int w, int h, bool audio, std::string& error) override {
        @autoreleasepool {
            NSString* file = [NSString stringWithUTF8String:path.c_str()];
            [NSFileManager.defaultManager removeItemAtPath:file error:nil];  // the empty file that reserved the name
            NSError* e = nil;
            writer_ = [[AVAssetWriter alloc] initWithURL:[NSURL fileURLWithPath:file] fileType:AVFileTypeMPEG4 error:&e];
            if (!writer_) {
                error = text_of(e.localizedDescription);
                return false;
            }
            w_ = w;
            h_ = h;
            const long long bitrate = std::clamp((long long)w * h * 30 / 10, 2'000'000LL, 20'000'000LL);
            video_ = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeVideo outputSettings:@{
                AVVideoCodecKey : AVVideoCodecTypeH264,
                AVVideoWidthKey : @(w),
                AVVideoHeightKey : @(h),
                AVVideoCompressionPropertiesKey : @{AVVideoAverageBitRateKey : @(bitrate)},
            }];
            video_.expectsMediaDataInRealTime = YES;
            adaptor_ = [AVAssetWriterInputPixelBufferAdaptor assetWriterInputPixelBufferAdaptorWithAssetWriterInput:video_
                sourcePixelBufferAttributes:@{
                    (NSString*)kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_32BGRA),
                    (NSString*)kCVPixelBufferWidthKey : @(w),
                    (NSString*)kCVPixelBufferHeightKey : @(h),
                }];
            [writer_ addInput:video_];
            if (audio) {
                audio_ = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeAudio outputSettings:@{
                    AVFormatIDKey : @(kAudioFormatMPEG4AAC),
                    AVSampleRateKey : @(PcmQueue::kRate),
                    AVNumberOfChannelsKey : @(PcmQueue::kChannels),
                    AVEncoderBitRateKey : @192000,
                }];
                audio_.expectsMediaDataInRealTime = YES;
                [writer_ addInput:audio_];
                AudioStreamBasicDescription asbd{};
                asbd.mSampleRate = PcmQueue::kRate;
                asbd.mFormatID = kAudioFormatLinearPCM;
                asbd.mFormatFlags = kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked;
                asbd.mChannelsPerFrame = PcmQueue::kChannels;
                asbd.mBitsPerChannel = 16;
                asbd.mFramesPerPacket = 1;
                asbd.mBytesPerFrame = asbd.mBytesPerPacket = PcmQueue::kChannels * sizeof(short);
                CMAudioFormatDescriptionCreate(kCFAllocatorDefault, &asbd, 0, nullptr, 0, nullptr, nullptr, &format_);
            }
            if (![writer_ startWriting]) {
                error = text_of(writer_.error.localizedDescription);
                writer_ = nil;
                return false;
            }
            [writer_ startSessionAtSourceTime:kCMTimeZero];
            return true;
        }
    }

    bool video(const std::vector<unsigned char>& bgra, double time) override {
        if (!writer_ || writer_.status != AVAssetWriterStatusWriting) return false;
        last_time_ = time;
        if (!ready(video_)) return true;  // a dropped frame: the one before stays on screen longer
        @autoreleasepool {
            CVPixelBufferRef pixels = nullptr;
            if (!adaptor_.pixelBufferPool ||
                CVPixelBufferPoolCreatePixelBuffer(kCFAllocatorDefault, adaptor_.pixelBufferPool, &pixels) != kCVReturnSuccess)
                return false;
            CVPixelBufferLockBaseAddress(pixels, 0);
            auto* base = static_cast<unsigned char*>(CVPixelBufferGetBaseAddress(pixels));
            const size_t stride = CVPixelBufferGetBytesPerRow(pixels);
            for (int y = 0; y < h_; ++y) std::memcpy(base + (size_t)y * stride, &bgra[(size_t)y * w_ * 4], (size_t)w_ * 4);
            CVPixelBufferUnlockBaseAddress(pixels, 0);
            const CMTime at = first_ ? kCMTimeZero : CMTimeMake((int64_t)(time * 90000), 90000);
            first_ = false;
            const BOOL ok = [adaptor_ appendPixelBuffer:pixels withPresentationTime:at];
            CVPixelBufferRelease(pixels);
            return ok;
        }
    }

    bool audio(const std::vector<short>& pcm, long long first_frame) override {
        if (!audio_ || pcm.empty()) return true;
        if (writer_.status != AVAssetWriterStatusWriting) return false;
        if (!ready(audio_)) return true;
        const size_t bytes = pcm.size() * sizeof(short);
        CMBlockBufferRef block = nullptr;
        if (CMBlockBufferCreateWithMemoryBlock(kCFAllocatorDefault, nullptr, bytes, kCFAllocatorDefault, nullptr, 0, bytes,
                                               kCMBlockBufferAssureMemoryNowFlag, &block) != noErr)
            return false;
        CMBlockBufferReplaceDataBytes(pcm.data(), block, 0, bytes);
        CMSampleBufferRef sample = nullptr;
        const OSStatus s = CMAudioSampleBufferCreateReadyWithPacketDescriptions(
            kCFAllocatorDefault, block, format_, (CMItemCount)(pcm.size() / PcmQueue::kChannels),
            CMTimeMake(first_frame, PcmQueue::kRate), nullptr, &sample);
        BOOL ok = NO;
        if (s == noErr) {
            ok = [audio_ appendSampleBuffer:sample];
            CFRelease(sample);
        }
        CFRelease(block);
        return ok;
    }

    bool finalize(double end) override {
        bool ok = true;
        if (writer_) {
            ok = false;
            if (writer_.status == AVAssetWriterStatusWriting) {
                [video_ markAsFinished];
                [audio_ markAsFinished];
                [writer_ endSessionAtSourceTime:CMTimeMake((int64_t)(end * 90000), 90000)];
                dispatch_semaphore_t done = dispatch_semaphore_create(0);
                [writer_ finishWritingWithCompletionHandler:^{ dispatch_semaphore_signal(done); }];
                ok = wait_for(done, 30) && writer_.status == AVAssetWriterStatusCompleted;
            }
            writer_ = nil;
        }
        if (format_) CFRelease(format_);
        format_ = nullptr;
        return ok;
    }

private:
    static bool ready(AVAssetWriterInput* input) {
        for (int i = 0; i < 50 && !input.readyForMoreMediaData; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(2));
        return input.readyForMoreMediaData;
    }

    AVAssetWriter* writer_ = nil;
    AVAssetWriterInput* video_ = nil;
    AVAssetWriterInput* audio_ = nil;
    AVAssetWriterInputPixelBufferAdaptor* adaptor_ = nil;
    CMAudioFormatDescriptionRef format_ = nullptr;
    int w_ = 0, h_ = 0;
    double last_time_ = 0;
    bool first_ = true;
};

// Normal application windows, front to back. Titles need the Screen Recording permission.
std::vector<Window> list_windows() {
    std::vector<Window> out;
    @autoreleasepool {
        NSArray* info = CFBridgingRelease(CGWindowListCopyWindowInfo(
            kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements, kCGNullWindowID));
        for (NSDictionary* d in info) {
            if ([d[(NSString*)kCGWindowLayer] intValue] != 0) continue;
            CGRect r;
            if (!CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)d[(NSString*)kCGWindowBounds], &r)) continue;
            if (r.size.width < 40 || r.size.height < 40) continue;
            Window w;
            w.id = [d[(NSString*)kCGWindowNumber] unsignedIntValue];
            w.pid = [d[(NSString*)kCGWindowOwnerPID] intValue];
            if (w.pid == getpid()) continue;
            w.process = text_of(d[(NSString*)kCGWindowOwnerName]);
            w.title = text_of(d[(NSString*)kCGWindowName]);
            w.r = {(int)r.origin.x, (int)r.origin.y, (int)r.size.width, (int)r.size.height};
            out.push_back(std::move(w));
        }
    }
    return out;
}

}  // namespace

bool available(bool, std::string& error) {
    if (@available(macOS 12.3, *)) {
        if (CGPreflightScreenCaptureAccess()) return true;
        CGRequestScreenCaptureAccess();  // macOS asks once and lists the app in System Settings
        error = kNoPermission;
        return false;
    }
    error = "screen capture needs macOS 12.3 or later";
    return false;
}

bool uses_system_picker() { return false; }

std::vector<Monitor> monitors() {
    CGDirectDisplayID ids[16];
    uint32_t n = 0;
    std::vector<Monitor> out;
    if (CGGetActiveDisplayList(16, ids, &n) != kCGErrorSuccess) return out;
    for (uint32_t i = 0; i < n; ++i) {
        const CGRect r = CGDisplayBounds(ids[i]);
        out.push_back({{(int)r.origin.x, (int)r.origin.y, (int)r.size.width, (int)r.size.height},
                       CGDisplayIsMain(ids[i]) != 0, ids[i]});
    }
    return out;
}

bool active_window(Window& out) {
    @autoreleasepool {
        const pid_t front = NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier;
        for (auto& w : list_windows())
            if (w.pid == front) {
                out = std::move(w);
                return true;
            }
    }
    return false;
}

std::vector<Window> windows() { return list_windows(); }

Source open_source(const Target& t, const SourceOptions& o) {
    Source s;
    if (@available(macOS 12.3, *)) {
        std::unique_ptr<AudioStream> audio;
        if (o.system_audio) {
            if (@available(macOS 13.0, *)) audio = std::make_unique<AudioStream>();
            else s.note = "system audio (needs macOS 13)";
        }
        auto frames = std::make_unique<SckSource>();
        if (!frames->open(t, o.cursor, audio.get(), s.error)) return s;
        s.frames = std::move(frames);
        s.system_audio = std::move(audio);
        return s;
    }
    s.error = "screen capture needs macOS 12.3 or later";
    return s;
}

bool grab_still(const Target& t, Image& out, std::string& error, const std::atomic<bool>* cancel) {
    SourceOptions o;
    o.cursor = false;
    Source s = open_source(t, o);
    if (!s.frames) {
        error = s.error;
        return false;
    }
    for (int waited = 0; waited < 5000 && !s.frames->gone() && !(cancel && cancel->load()); waited += 10) {
        if (s.frames->poll(out)) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    error = "no picture arrived from the screen";
    return false;
}

std::unique_ptr<VideoWriter> make_writer() { return std::make_unique<AvWriter>(); }

bool encode_png(const Image& img, std::vector<unsigned char>& out) { return encode_image(img, CFSTR("public.png"), out); }
bool encode_jpeg(const Image& img, std::vector<unsigned char>& out) { return encode_image(img, CFSTR("public.jpeg"), out); }

bool ocr(const Image& img, std::vector<tools::screen::Line>& lines, std::string& error) {
    lines.clear();
    if (img.empty()) {
        error = "nothing was captured";
        return false;
    }
    @autoreleasepool {
        CGImageRef image = make_cgimage(img);
        if (!image) {
            error = "the picture could not be read";
            return false;
        }
        VNRecognizeTextRequest* request = [[VNRecognizeTextRequest alloc] init];
        request.recognitionLevel = VNRequestTextRecognitionLevelAccurate;
        request.usesLanguageCorrection = YES;
        if (@available(macOS 13.0, *)) request.automaticallyDetectsLanguage = YES;
        VNImageRequestHandler* handler = [[VNImageRequestHandler alloc] initWithCGImage:image options:@{}];
        NSError* e = nil;
        const BOOL ok = [handler performRequests:@[ request ] error:&e];
        CGImageRelease(image);
        if (!ok) {
            error = "OCR failed: " + text_of(e.localizedDescription);
            return false;
        }
        NSCharacterSet* spaces = NSCharacterSet.whitespaceAndNewlineCharacterSet;
        for (VNRecognizedTextObservation* o in request.results) {
            VNRecognizedText* best = [o topCandidates:1].firstObject;
            if (!best) continue;
            NSString* s = best.string;
            tools::screen::Line line;
            NSUInteger from = 0;
            for (NSUInteger i = 0; i <= s.length; ++i) {
                if (i < s.length && ![spaces characterIsMember:[s characterAtIndex:i]]) continue;
                if (i > from) {
                    const NSRange range = NSMakeRange(from, i - from);
                    VNRectangleObservation* box = [best boundingBoxForRange:range error:nil];
                    const CGRect r = box ? box.boundingBox : o.boundingBox;  // 0..1, from the bottom left
                    line.push_back({text_of([s substringWithRange:range]), r.origin.x * img.width,
                                    (1 - r.origin.y - r.size.height) * img.height, r.size.width * img.width,
                                    r.size.height * img.height});
                }
                from = i + 1;
            }
            if (!line.empty()) lines.push_back(std::move(line));
        }
    }
    return true;
}

std::filesystem::path user_dir(bool video) {
    @autoreleasepool {
        NSArray<NSString*>* dirs =
            NSSearchPathForDirectoriesInDomains(video ? NSMoviesDirectory : NSPicturesDirectory, NSUserDomainMask, YES);
        return dirs.count ? std::filesystem::path(dirs[0].fileSystemRepresentation) : std::filesystem::path();
    }
}

bool open_file(const std::filesystem::path& p, std::string& error) {
    @autoreleasepool {
        if ([NSWorkspace.sharedWorkspace openURL:[NSURL fileURLWithPath:[NSString stringWithUTF8String:p.c_str()]]]) return true;
        error = "no program opens it";
        return false;
    }
}

bool copy_png(const std::vector<unsigned char>& png) {
    @autoreleasepool {
        NSPasteboard* board = NSPasteboard.generalPasteboard;
        [board clearContents];
        return [board setData:[NSData dataWithBytes:png.data() length:png.size()] forType:NSPasteboardTypePNG];
    }
}

}  // namespace vc::capture::posix
