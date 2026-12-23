// Linux video and picture encoding, all compiled into the app (nothing has to be installed): H.264 by minih264, AAC by
// vo-aacenc, the MP4 container by minimp4, PNG/JPEG by stb. Versions are pinned in cmake/modules/capture.cmake.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "linux/capture_linux.h"

// Declarations only: the implementations are C (capture_h264.c, capture_mp4.c, capture_stb.c).
#define H264E_MAX_THREADS 0
#include "minih264e.h"
#include "minimp4.h"
#include "stb_image.h"
#include "stb_image_write.h"

#include "cmnMemory.h"
#include "voAAC.h"

namespace vc::capture::posix {
namespace {

constexpr int kFps = 30;
constexpr int kAacFrame = 1024;  // samples per channel

int write_at(int64_t offset, const void* data, size_t size, void* token) {
    FILE* f = static_cast<FILE*>(token);
    return fseeko(f, (off_t)offset, SEEK_SET) != 0 || std::fwrite(data, 1, size, f) != size;
}

class Mp4Writer : public VideoWriter {
public:
    ~Mp4Writer() override {
        finalize(last_time_ + 1.0 / kFps);  // also when an exception ends the recording: the file stays playable
        if (aac_) api_.Uninit(aac_);
    }

    bool open(const std::filesystem::path& path, int w, int h, bool audio, std::string& error) override {
        w_ = w;
        h_ = h;
        H264E_create_param_t create{};
        create.width = w;
        create.height = h;
        create.gop = kFps * 2;
        create.const_input_flag = 1;  // any even size
        create.vbv_size_bytes = 0;
        int persist = 0, scratch = 0;
        if (H264E_sizeof(&create, &persist, &scratch) != H264E_STATUS_SUCCESS) {
            error = "the video encoder does not take this size";
            return false;
        }
        persist_.resize((size_t)persist + 64);
        scratch_.resize((size_t)scratch + 64);
        if (H264E_init(encoder(), &create) != H264E_STATUS_SUCCESS) {
            error = "the video encoder could not be started";
            return false;
        }
        // Planes start and continue on 16 byte boundaries, as the SIMD code wants.
        stride_y_ = (w + 15) & ~15;
        stride_c_ = ((w / 2) + 15) & ~15;
        rows_ = (h + 15) & ~15;
        planes_.assign((size_t)stride_y_ * rows_ + 2 * (size_t)stride_c_ * (rows_ / 2) + 64, 0);
        bytes_per_frame_ = (int)(std::clamp((long long)w * h * kFps / 10, 2'000'000LL, 20'000'000LL) / 8 / kFps);

        file_ = std::fopen(path.c_str(), "wb");
        if (!file_) { error = "could not open the video file"; return false; }
        mux_ = MP4E_open(0, 0, file_, write_at);
        if (!mux_ || mp4_h26x_write_init(&video_, mux_, w, h, 0) != MP4E_STATUS_OK) {
            error = "could not write the video file";
            return false;
        }
        video_ready_ = true;
        if (audio && !open_audio()) {
            error = "the audio encoder could not be started";
            return false;
        }
        return true;
    }

    bool video(const std::vector<unsigned char>& bgra, double time) override {
        if (!mux_ || bgra.size() < (size_t)w_ * h_ * 4) return false;
        unsigned char* y = aligned(planes_);
        unsigned char* u = y + (size_t)stride_y_ * rows_;
        unsigned char* v = u + (size_t)stride_c_ * (rows_ / 2);
        to_i420(bgra.data(), y, u, v);
        H264E_io_yuv_t frame{{y, u, v}, {stride_y_, stride_c_, stride_c_}};
        H264E_run_param_t run{};
        run.encode_speed = 8;
        run.desired_frame_bytes = bytes_per_frame_;
        run.qp_min = 16;
        run.qp_max = 40;
        unsigned char* data = nullptr;
        int size = 0;
        if (H264E_encode(encoder(), reinterpret_cast<H264E_scratch_t*>(aligned(scratch_)), &run, &frame, &data, &size) !=
            H264E_STATUS_SUCCESS)
            return false;
        // A frame lasts until the next one, so it is written when that one arrives.
        if (!write_pending(time)) return false;
        pending_.assign(data, data + size);
        pending_time_ = last_time_ = time;
        return true;
    }

    bool audio(const std::vector<short>& pcm, long long) override {
        if (!aac_) return true;
        pcm_.insert(pcm_.end(), pcm.begin(), pcm.end());
        size_t used = 0;
        while (pcm_.size() - used >= (size_t)kAacFrame * PcmQueue::kChannels) {
            if (!encode_audio(pcm_.data() + used)) return false;
            used += (size_t)kAacFrame * PcmQueue::kChannels;
        }
        pcm_.erase(pcm_.begin(), pcm_.begin() + (long)used);
        return true;
    }

    bool finalize(double end) override {
        if (!mux_) return true;
        bool ok = write_pending(end);
        if (aac_ && !pcm_.empty()) {
            pcm_.resize((size_t)kAacFrame * PcmQueue::kChannels, 0);
            ok = encode_audio(pcm_.data()) && ok;
            pcm_.clear();
        }
        if (video_ready_) mp4_h26x_write_close(&video_);
        ok = MP4E_close(mux_) == MP4E_STATUS_OK && ok;
        mux_ = nullptr;
        if (file_) ok = std::fclose(file_) == 0 && ok;
        file_ = nullptr;
        return ok;
    }

    int frame_rate() const override { return kFps; }

private:
    static unsigned char* aligned(std::vector<unsigned char>& v) {
        return reinterpret_cast<unsigned char*>((reinterpret_cast<uintptr_t>(v.data()) + 63) & ~(uintptr_t)63);
    }
    H264E_persist_t* encoder() { return reinterpret_cast<H264E_persist_t*>(aligned(persist_)); }

    // BT.601, video range; colour from the average of each 2x2 block.
    void to_i420(const unsigned char* bgra, unsigned char* y, unsigned char* u, unsigned char* v) const {
        for (int row = 0; row < h_; row += 2) {
            const unsigned char* a = bgra + (size_t)row * w_ * 4;
            const unsigned char* b = a + (size_t)w_ * 4;
            unsigned char* ya = y + (size_t)row * stride_y_;
            unsigned char* yb = ya + stride_y_;
            unsigned char* pu = u + (size_t)(row / 2) * stride_c_;
            unsigned char* pv = v + (size_t)(row / 2) * stride_c_;
            for (int col = 0; col < w_; col += 2) {
                int rs = 0, gs = 0, bs = 0;
                auto luma = [&](const unsigned char* p, unsigned char& out) {
                    out = (unsigned char)(((66 * p[2] + 129 * p[1] + 25 * p[0] + 128) >> 8) + 16);
                    bs += p[0];
                    gs += p[1];
                    rs += p[2];
                };
                luma(a + col * 4, ya[col]);
                luma(a + col * 4 + 4, ya[col + 1]);
                luma(b + col * 4, yb[col]);
                luma(b + col * 4 + 4, yb[col + 1]);
                const int r = (rs + 2) / 4, g = (gs + 2) / 4, bl = (bs + 2) / 4;
                pu[col / 2] = (unsigned char)(((-38 * r - 74 * g + 112 * bl + 128) >> 8) + 128);
                pv[col / 2] = (unsigned char)(((112 * r - 94 * g - 18 * bl + 128) >> 8) + 128);
            }
        }
    }

    bool write_pending(double until) {
        if (pending_.empty()) return true;
        const long long from = (long long)(pending_time_ * 90000), to = (long long)(until * 90000);
        // The first frame also covers the moment before it.
        const unsigned duration = (unsigned)std::max<long long>(1, to - (first_ ? 0 : from));
        first_ = false;
        const bool ok = mp4_h26x_write_nal(&video_, pending_.data(), (int)pending_.size(), duration) == MP4E_STATUS_OK;
        pending_.clear();
        return ok;
    }

    bool open_audio() {
        if (voGetAACEncAPI(&api_) != VO_ERR_NONE) return false;
        memory_.Alloc = cmnMemAlloc;
        memory_.Free = cmnMemFree;
        memory_.Set = cmnMemSet;
        memory_.Copy = cmnMemCopy;
        memory_.Check = cmnMemCheck;
        VO_CODEC_INIT_USERDATA user{};
        user.memflag = VO_IMF_USERMEMOPERATOR;
        user.memData = &memory_;
        if (api_.Init(&aac_, VO_AUDIO_CodingAAC, &user) != VO_ERR_NONE) { aac_ = nullptr; return false; }
        AACENC_PARAM param{};
        param.sampleRate = PcmQueue::kRate;
        param.bitRate = 192000;
        param.nChannels = PcmQueue::kChannels;
        param.adtsUsed = 0;
        if (api_.SetParam(aac_, VO_PID_AAC_ENCPARAM, &param) != VO_ERR_NONE) return false;

        MP4E_track_t track{};
        track.object_type_indication = MP4_OBJECT_TYPE_AUDIO_ISO_IEC_14496_3;
        std::memcpy(track.language, "und", 4);
        track.track_media_kind = e_audio;
        track.time_scale = PcmQueue::kRate;
        track.default_duration = kAacFrame;
        track.u.a.channelcount = PcmQueue::kChannels;
        audio_track_ = MP4E_add_track(mux_, &track);
        const unsigned char config[2] = {0x11, 0x90};  // AAC LC, 48 kHz, stereo
        return audio_track_ >= 0 && MP4E_set_dsi(mux_, audio_track_, config, sizeof(config)) == MP4E_STATUS_OK;
    }

    bool encode_audio(short* samples) {
        VO_CODECBUFFER in{};
        in.Buffer = reinterpret_cast<VO_PBYTE>(samples);
        in.Length = kAacFrame * PcmQueue::kChannels * sizeof(short);
        if (api_.SetInputData(aac_, &in) != VO_ERR_NONE) return false;
        unsigned char data[8192];
        VO_CODECBUFFER out{};
        out.Buffer = data;
        out.Length = sizeof(data);
        VO_AUDIO_OUTPUTINFO info{};
        if (api_.GetOutputData(aac_, &out, &info) != VO_ERR_NONE) return false;
        return !out.Length || MP4E_put_sample(mux_, audio_track_, data, (int)out.Length, kAacFrame,
                                              MP4E_SAMPLE_RANDOM_ACCESS) == MP4E_STATUS_OK;
    }

    int w_ = 0, h_ = 0, stride_y_ = 0, stride_c_ = 0, rows_ = 0, bytes_per_frame_ = 0, audio_track_ = -1;
    std::vector<unsigned char> persist_, scratch_, planes_, pending_;
    std::vector<short> pcm_;
    double pending_time_ = 0, last_time_ = 0;
    bool first_ = true, video_ready_ = false;
    FILE* file_ = nullptr;
    MP4E_mux_t* mux_ = nullptr;
    mp4_h26x_writer_t video_{};
    VO_AUDIO_CODECAPI api_{};
    VO_MEM_OPERATOR memory_{};
    VO_HANDLE aac_ = nullptr;
};

std::vector<unsigned char> rgb_of(const Image& img) {
    std::vector<unsigned char> rgb((size_t)img.width * img.height * 3);
    for (size_t i = 0, n = rgb.size() / 3; i < n; ++i) {
        rgb[i * 3] = img.bgra[i * 4 + 2];
        rgb[i * 3 + 1] = img.bgra[i * 4 + 1];
        rgb[i * 3 + 2] = img.bgra[i * 4];
    }
    return rgb;
}

void append(void* context, void* data, int size) {
    auto* out = static_cast<std::vector<unsigned char>*>(context);
    out->insert(out->end(), static_cast<unsigned char*>(data), static_cast<unsigned char*>(data) + size);
}

}  // namespace

std::unique_ptr<VideoWriter> make_writer() { return std::make_unique<Mp4Writer>(); }

bool encode_png(const Image& img, std::vector<unsigned char>& out) {
    out.clear();
    if (img.empty()) return false;
    const auto rgb = rgb_of(img);
    return stbi_write_png_to_func(append, &out, img.width, img.height, 3, rgb.data(), img.width * 3) && !out.empty();
}

bool encode_jpeg(const Image& img, std::vector<unsigned char>& out) {
    out.clear();
    if (img.empty()) return false;
    const auto rgb = rgb_of(img);
    return stbi_write_jpg_to_func(append, &out, img.width, img.height, 3, rgb.data(), 90) && !out.empty();
}

bool decode_png_file(const std::filesystem::path& p, Image& out) {
    int w = 0, h = 0, n = 0;
    unsigned char* rgba = stbi_load(p.c_str(), &w, &h, &n, 4);
    if (!rgba) return false;
    out.width = w;
    out.height = h;
    out.bgra.assign(rgba, rgba + (size_t)w * h * 4);
    for (size_t i = 0; i < out.bgra.size(); i += 4) std::swap(out.bgra[i], out.bgra[i + 2]);
    stbi_image_free(rgba);
    return true;
}

}  // namespace vc::capture::posix
