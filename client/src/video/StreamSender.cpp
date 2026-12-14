#include "app/TrNoop.h"
#include "StreamSender.h"

#include "Protocol.h"
#include "Packetizer.h"
#include "platform/Platform.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>

#ifdef _WIN32
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <d3d11.h>
#endif

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/buffer.h>
#include <libavutil/hwcontext.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libswscale/swscale.h>
#ifdef _WIN32
#include <libavutil/hwcontext_d3d11va.h>
#endif
}

namespace {

struct EncoderCandidate {
    const char* ffName;
    const char* key;
};

std::vector<EncoderCandidate> encoderOrder(const std::string& pref) {
    std::vector<EncoderCandidate> all = {
#if defined(_WIN32)
        {"h264_nvenc", "nvenc"}, {"h264_amf", "amf"}, {"h264_qsv", "qsv"}, {"h264_mf", "mf"},
#elif defined(__APPLE__)
        {"h264_videotoolbox", "videotoolbox"},
#else
        {"h264_nvenc", "nvenc"},
#endif
        {"libx264", "x264"}, {"libopenh264", "openh264"},
    };
    if (pref.empty() || pref == "auto") return all;
    std::vector<EncoderCandidate> out;
    for (auto& c : all)
        if (pref == c.key) out.push_back(c);
    for (auto& c : all)
        if (pref != c.key) out.push_back(c); // if the chosen one cannot be opened fall back to others
    return out;
}

void applyEncoderOptions(AVCodecContext* ctx, const char* name, int fps, AVDictionary** o) {
    const std::string n = name;
    if (n == "h264_nvenc") {
        av_dict_set(o, "preset", "p2", 0);      // fast
        av_dict_set(o, "tune", "ll", 0);        // low latency
        av_dict_set(o, "rc", "cbr", 0);
        av_dict_set(o, "zerolatency", "1", 0);
        av_dict_set(o, "delay", "0", 0);
        av_dict_set(o, "forced-idr", "1", 0);
        av_dict_set(o, "profile", "high", 0);
        av_dict_set(o, "spatial-aq", "1", 0);   // text sharpness in screen content
    } else if (n == "h264_amf") {
        av_dict_set(o, "usage", "ultralowlatency", 0);
        av_dict_set(o, "rc", "cbr", 0);
        av_dict_set(o, "quality", "speed", 0);
        av_dict_set(o, "forced_idr", "1", 0);   // the requested I frame must be an IDR (else AMF ignores it; the viewer cannot decode)
        av_dict_set(o, "profile", "high", 0);
    } else if (n == "h264_qsv") {
        av_dict_set(o, "preset", "veryfast", 0);
        av_dict_set(o, "async_depth", "1", 0);
        av_dict_set(o, "forced_idr", "1", 0);
        av_dict_set(o, "look_ahead", "0", 0);
        av_dict_set(o, "profile", "high", 0);
    } else if (n == "h264_mf") {
        av_dict_set(o, "rate_control", "cbr", 0);
        av_dict_set(o, "scenario", "display_remoting", 0);
        av_dict_set(o, "hw_encoding", "1", 0);
    } else if (n == "h264_videotoolbox") {
        av_dict_set(o, "realtime", "1", 0);
        av_dict_set(o, "allow_sw", "0", 0);
    } else if (n == "libx264") {
        const bool heavy = ctx->width * ctx->height * fps >= 1920 * 1080 * 50;
        av_dict_set(o, "preset", heavy ? "superfast" : "veryfast", 0);
        av_dict_set(o, "tune", "zerolatency", 0);
        av_dict_set(o, "profile", "high", 0);
        ctx->thread_count = 0; // otomatik (zerolatency => slice threads)
    } else if (n == "libopenh264") {
        av_dict_set(o, "rc_mode", "bitrate", 0);
        av_dict_set(o, "allow_skip_frames", "0", 0);
    }
}

AVCodecContext* openEncoder(const AVCodec* codec, int w, int h, int fps, int kbps, AVPixelFormat pf,
                            AVBufferRef* hwFrames = nullptr) {
    AVCodecContext* ctx = avcodec_alloc_context3(codec);
    if (!ctx) return nullptr;
    if (hwFrames) ctx->hw_frames_ctx = av_buffer_ref(hwFrames);   // pf = hardware format (AV_PIX_FMT_D3D11)
    ctx->width = w;
    ctx->height = h;
    ctx->time_base = AVRational{1, fps};
    ctx->framerate = AVRational{fps, 1};
    ctx->pix_fmt = pf;
    ctx->bit_rate = int64_t(kbps) * 1000;
    ctx->rc_max_rate = ctx->bit_rate;
    ctx->rc_buffer_size = int(ctx->bit_rate * 3 / fps); // ≈3 frame VBV: constant, low latency
    ctx->gop_size = fps * 10;  // keyframes mostly on demand
    ctx->max_b_frames = 0;
    ctx->flags |= AV_CODEC_FLAG_LOW_DELAY;
    ctx->color_range = AVCOL_RANGE_MPEG;
    ctx->colorspace = AVCOL_SPC_BT709;
    ctx->color_primaries = AVCOL_PRI_BT709;
    ctx->color_trc = AVCOL_TRC_BT709;

    AVDictionary* opts = nullptr;
    applyEncoderOptions(ctx, codec->name, fps, &opts);
    const int r = avcodec_open2(ctx, codec, &opts);
    av_dict_free(&opts);
    if (r < 0) {
        avcodec_free_context(&ctx);
        return nullptr;
    }
    videometrics::live().encoders.fetch_add(1, std::memory_order_relaxed);
    return ctx;
}

void noopFree(void*, uint8_t*) {}

} // namespace

// -----------------------------------------------------------------------------
struct StreamSender::Impl {
    std::unique_ptr<ScreenCapturer> capturer;
    AVCodecContext* enc = nullptr;
    std::vector<EncoderCandidate> candidates;
    size_t candidateIdx = 0;
    AVPixelFormat pixFmt = AV_PIX_FMT_NV12;

    // converter
    SwsContext* sws = nullptr;
    int swsSrcW = 0, swsSrcH = 0;
    AVPixelFormat swsSrcFmt = AV_PIX_FMT_NONE;

    std::vector<AVFrame*> pool;
    AVFrame* last = nullptr;
    // GPU path: D3D11 device wrapping the capture device + NV12 texture array pool (the encoder reads on the same device)
    AVBufferRef* hwDevice = nullptr;
    AVBufferRef* hwFrames = nullptr;
    bool gpu = false;
    AVPacket* pkt = nullptr;
    int64_t pts = 0;
    int consecutiveErrors = 0;

    // istatistik
    uint64_t statWindowStartUs = 0;
    int statFrames = 0;
    uint64_t statBytes = 0;
    double encodeMsAcc = 0;

    Impl() { videometrics::live().senders.fetch_add(1, std::memory_order_relaxed); }
    ~Impl() {
        auto& lv = videometrics::live();
        if (sws) sws_freeContext(sws);
        lv.encoderFrames.fetch_sub(int64_t(pool.size()), std::memory_order_relaxed);
        for (auto* f : pool) av_frame_free(&f);
        if (last) av_frame_free(&last);
        if (pkt) av_packet_free(&pkt);
        if (enc) {
            avcodec_free_context(&enc);
            lv.encoders.fetch_sub(1, std::memory_order_relaxed);
        }
        if (hwFrames) av_buffer_unref(&hwFrames);   // GPU path setup: wrap the capturer's D3D11 device into FFmpeg, allocate the NV12 texture array pool.
        if (hwDevice) av_buffer_unref(&hwDevice);
        lv.senders.fetch_sub(1, std::memory_order_relaxed);
    }

    // GPU path setup: wrap the capturer's D3D11 device into FFmpeg, allocate the NV12 texture array pool.
    bool setupGpuFrames(void* device, int w, int h) {
#ifdef _WIN32
        if (!device) return false;
        hwDevice = av_hwdevice_ctx_alloc(AV_HWDEVICE_TYPE_D3D11VA);
        if (!hwDevice) return false;
        auto* dc = reinterpret_cast<AVHWDeviceContext*>(hwDevice->data);
        auto* d3d = static_cast<AVD3D11VADeviceContext*>(dc->hwctx);
        d3d->device = static_cast<ID3D11Device*>(device);
        d3d->device->AddRef();   // Released when the FFmpeg device context is freed
        if (av_hwdevice_ctx_init(hwDevice) < 0) {
            av_buffer_unref(&hwDevice);
            return false;
        }
        hwFrames = av_hwframe_ctx_alloc(hwDevice);
        if (!hwFrames) {
            av_buffer_unref(&hwDevice);
            return false;
        }
        auto* fc = reinterpret_cast<AVHWFramesContext*>(hwFrames->data);
        fc->format = AV_PIX_FMT_D3D11;
        fc->sw_format = AV_PIX_FMT_NV12;
        fc->width = w;
        fc->height = h;
        // Dynamic pool (initial_pool_size = 0): each frame a separate single slice texture. The RTX 5070 Ti driver creates an NV12 +
        // RENDER_TARGET texture array with at most 2 slices (12 slices E_INVALIDARG). AVBufferPool reuses released
        // textures: no allocation per frame after warmup, NVENC registration cached by texture pointer.
        // The number of textures in flight is structurally bounded: mailbox 1 + last frame 1 + NVENC surfaces
        // + 1 being captured; extra guard: the capturer opens output views for at most 16 distinct textures (more skips the frame).
        fc->initial_pool_size = 0;
        static_cast<AVD3D11VAFramesContext*>(fc->hwctx)->BindFlags = D3D11_BIND_RENDER_TARGET;   // VideoProcessor output
        if (av_hwframe_ctx_init(hwFrames) < 0) {
            av_buffer_unref(&hwFrames);
            av_buffer_unref(&hwDevice);
            return false;
        }
        return true;
#else
        (void)device; (void)w; (void)h;
        return false;
#endif
    }

    AVFrame* freeFrame(int w, int h) {
        for (auto* f : pool)
            if (av_frame_is_writable(f)) return f;
        if (pool.size() >= 8) return nullptr;
        AVFrame* f = av_frame_alloc();
        videometrics::live().encoderFrames.fetch_add(1, std::memory_order_relaxed);
        f->format = pixFmt;
        f->width = w;
        f->height = h;
        if (av_frame_get_buffer(f, 64) < 0) {
            av_frame_free(&f);
            return nullptr;
        }
        pool.push_back(f);
        return f;
    }

    bool convert(const RawFrame& in, AVFrame* out) {
        const AVPixelFormat srcFmt = in.format == RawPixelFormat::NV12 ? AV_PIX_FMT_NV12 : AV_PIX_FMT_BGRA;
        // Fast path: the GPU already produced NV12 at the target size
        if (srcFmt == AV_PIX_FMT_NV12 && pixFmt == AV_PIX_FMT_NV12 && in.width == out->width &&
            in.height == out->height) {
            av_image_copy_plane(out->data[0], out->linesize[0], in.data[0], in.stride[0], in.width, in.height);
            av_image_copy_plane(out->data[1], out->linesize[1], in.data[1], in.stride[1], in.width, in.height / 2);
            return true;
        }
        if (!sws || swsSrcW != in.width || swsSrcH != in.height || swsSrcFmt != srcFmt) {
            if (sws) sws_freeContext(sws);
            sws = sws_alloc_context();
            const bool scaling = in.width != out->width || in.height != out->height;
            av_opt_set_int(sws, "srcw", in.width, 0);
            av_opt_set_int(sws, "srch", in.height, 0);
            av_opt_set_int(sws, "src_format", srcFmt, 0);
            av_opt_set_int(sws, "dstw", out->width, 0);
            av_opt_set_int(sws, "dsth", out->height, 0);
            av_opt_set_int(sws, "dst_format", pixFmt, 0);
            av_opt_set_int(sws, "sws_flags", scaling ? SWS_BILINEAR : SWS_POINT, 0);
            av_opt_set_int(sws, "threads", 0, 0); // automatic: one slice per core
            if (sws_init_context(sws, nullptr, nullptr) < 0) {
                sws_freeContext(sws);
                sws = nullptr;
                return false;
            }
            const bool srcRgb = srcFmt == AV_PIX_FMT_BGRA;
            sws_setColorspaceDetails(sws, sws_getCoefficients(srcRgb ? SWS_CS_DEFAULT : SWS_CS_ITU709), srcRgb ? 1 : 0,
                                     sws_getCoefficients(SWS_CS_ITU709), 0, 0, 1 << 16, 1 << 16);
            swsSrcW = in.width;
            swsSrcH = in.height;
            swsSrcFmt = srcFmt;
        }
        // Wrap the raw data without copy (sws_scale_frame uses the multithreaded path)
        AVFrame* src = av_frame_alloc();
        src->format = srcFmt;
        src->width = in.width;
        src->height = in.height;
        const int planes = srcFmt == AV_PIX_FMT_NV12 ? 2 : 1;
        for (int i = 0; i < planes; ++i) {
            src->data[i] = const_cast<uint8_t*>(in.data[i]);
            src->linesize[i] = in.stride[i];
            const size_t sz = size_t(in.stride[i]) * (i == 0 ? in.height : in.height / 2);
            src->buf[i] = av_buffer_create(src->data[i], sz, noopFree, nullptr, AV_BUFFER_FLAG_READONLY);
        }
        const int r = sws_scale_frame(sws, out, src);
        av_frame_free(&src);
        return r >= 0;
    }
};

// -----------------------------------------------------------------------------
StreamSender::StreamSender() = default;

StreamSender::~StreamSender() { stop(); }

std::vector<std::string> StreamSender::availableEncoders() {
    std::vector<std::string> out{"auto"};
    for (const auto& c : encoderOrder("auto"))
        if (avcodec_find_encoder_by_name(c.ffName)) out.emplace_back(c.key);
    return out;
}

bool StreamSender::start(const Config& cfg, uint32_t userId, PacketSink sink, ErrorSink onError, std::string* err) {
    stop();
    cfg_ = cfg;
    cfg_.fps = std::clamp(cfg.fps, 5, 144);
    fps_ = cfg_.fps;
    maxKbps_ = targetKbps_ = encKbps_ = cfg.bitrateKbps;
    encFps_ = cfg_.fps;
    ceilKbps_ = ceilFps_ = 0;   // new stream: the old Adaptive Engine ceiling is invalid
    fatalTokens_ = 0;                    // the Self-Healing token is specific to a stream
    fatalRecoveries_ = 0;
    injectEncErr_ = 0;
    pendingBitrate_ = pendingFps_ = 0;   // an unapplied change from the previous stream does not carry to the new encoder
    {
        std::lock_guard lk(fbMutex_);
        feedback_.clear();
        lastWorst_ = 0;
        qlast_ = quality::Output{};
        lastFeedbackAgeMs_ = -1;
        lastPacerWaitMs_ = 0;
        lastSentKbps_ = 0;
    }
    qc_.setMode(quality::Mode(std::clamp(qmode_.load(), 0, 2)));
    qc_.reset(cfg.bitrateKbps);
    paceWaitMaxUs_ = 0;
    userId_ = userId;
    sink_ = std::move(sink);
    onError_ = std::move(onError);
    d = std::make_unique<Impl>();

    computeTargetSize(cfg.source.width, cfg.source.height, cfg.targetHeight, outW_, outH_);
    if (outW_ < 16 || outH_ < 16) {
        if (err) *err = QT_TRANSLATE_NOOP("Engine", "Geçersiz kaynak boyutu");
        return false;
    }

    d->capturer = createCapturer(cfg.source);
    if (!d->capturer) {
        if (err) *err = QT_TRANSLATE_NOOP("Engine", "Bu platformda ekran yakalama desteklenmiyor");
        return false;
    }
    if (!d->capturer->start(cfg.source, outW_, outH_, cfg.drawCursor, err)) return false;

    // Encoder: the first that opens in preference order
    d->candidates = encoderOrder(cfg.encoder);
    for (d->candidateIdx = 0; d->candidateIdx < d->candidates.size(); ++d->candidateIdx) {
        const AVCodec* codec = avcodec_find_encoder_by_name(d->candidates[d->candidateIdx].ffName);
        if (!codec) continue;
#ifdef _WIN32
        // Experimental GPU path: NVENC only (D3D11 input verified); if it cannot be set up fall to the CPU path below
        if (cfg.gpuEncode && std::strcmp(codec->name, "h264_nvenc") == 0 &&
            d->setupGpuFrames(d->capturer->gpuDevice(), outW_, outH_)) {
            d->enc = openEncoder(codec, outW_, outH_, cfg_.fps, cfg.bitrateKbps, AV_PIX_FMT_D3D11, d->hwFrames);
            if (d->enc) {
                d->gpu = true;
                d->pixFmt = AV_PIX_FMT_NV12;
                break;
            }
            av_buffer_unref(&d->hwFrames);
            av_buffer_unref(&d->hwDevice);
        }
#endif
        for (AVPixelFormat pf : {AV_PIX_FMT_NV12, AV_PIX_FMT_YUV420P}) {
            d->enc = openEncoder(codec, outW_, outH_, cfg_.fps, cfg.bitrateKbps, pf);
            if (d->enc) {
                d->pixFmt = pf;
                break;
            }
        }
        if (d->enc) break;
    }
    if (!d->enc) {
        d->capturer->stop();
        if (err) *err = QT_TRANSLATE_NOOP("Engine", "Kullanılabilir H.264 kodlayıcı bulunamadı");
        return false;
    }
    d->pkt = av_packet_alloc();
    pktBuf_.resize(proto::kMaxUdpPacket);
    {
        std::lock_guard lk(statsMutex_);
        stats_ = {};
        stats_.width = outW_;
        stats_.height = outH_;
        stats_.encoder = d->enc->codec->name;
        stats_.capture = d->capturer->backendName();
        stats_.gpuPath = d->gpu;
    }

    keyRequested_ = true;
    lastKeyUs_ = 0;
    // Measurement only (V-10): TELSIZ_MIN_IDR_MS changes the IDR rate limit; else 250 ms
    {
        const char* e = std::getenv("TELSIZ_MIN_IDR_MS");
        minKeyUs_ = e && *e ? uint64_t(std::max(0, std::atoi(e))) * 1000 : kMinKeyIntervalUs;
    }
    if (!mediaActive_) {
        platform::beginMediaActivity();   // P-01: pacer/yakalama 1 ms zamanlama
        mediaActive_ = true;
    }
    running_ = true;
    fecK_ = 0;
    paceKbps_ = std::max(12000, cfg.bitrateKbps * 5 / 2);
    if (paceRing_.size() != kPaceSlots) paceRing_.resize(kPaceSlots);   // once; kept across restarts
    paceHead_ = paceCount_ = 0;
    paceThread_ = std::thread(&StreamSender::pacerLoop, this);
    encodeThread_ = std::thread(&StreamSender::encodeLoop, this);
    captureThread_ = std::thread(&StreamSender::captureLoop, this);
    return true;
}

void StreamSender::stop() {
    ceilKbps_ = ceilFps_ = 0;
    running_ = false;
    mailCv_.notify_all();
    if (captureThread_.joinable()) captureThread_.join();
    if (encodeThread_.joinable()) encodeThread_.join();
    paceCv_.notify_all();
    if (paceThread_.joinable()) paceThread_.join();
    {
        std::lock_guard lk(paceMutex_);
        paceHead_ = paceCount_ = 0;
    }
    {
        std::lock_guard lk(mailMutex_);
        if (mail_) av_frame_free(&mail_);
    }
    if (d && d->capturer) d->capturer->stop();
    d.reset();
    if (mediaActive_) {
        platform::endMediaActivity();
        mediaActive_ = false;
    }
}

StreamSender::Stats StreamSender::stats() const {
    std::lock_guard lk(statsMutex_);
    return stats_;
}

void StreamSender::submit(AVFrame* f) {
    std::lock_guard lk(mailMutex_);
    if (mail_) { // the encoder could not keep up: drop the old frame so delay does not pile up
        av_frame_free(&mail_);
        metrics_.mailboxDropped.add(1);
    }
    mail_ = f;
    mailCv_.notify_one();
}

void StreamSender::captureLoop() {
    platform::setCurrentThreadName("telsiz-capture");
    platform::setCurrentThreadPriority(platform::ThreadPriority::AboveNormal);

    uint64_t next = platform::monotonicUs();
    uint64_t lastSubmit = 0, lastFresh = 0;
    RawFrame raw;

    while (running_.load()) {
        const uint64_t intervalUs = 1'000'000ull / uint64_t(std::max(1, fps_.load()));
        uint64_t now = platform::monotonicUs();
        if (now < next) {
            std::this_thread::sleep_for(std::chrono::microseconds(next - now));
            now = platform::monotonicUs();
        }
        next = std::max(next + intervalUs, now); // sapma birikmesin

        AVFrame* gpuFrame = nullptr;
        int r;
        uint32_t syncWaitUs = 0;
        if (d->gpu) {
            gpuFrame = av_frame_alloc();
            if (!gpuFrame || av_hwframe_get_buffer(d->hwFrames, gpuFrame, 0) < 0) {
                av_frame_free(&gpuFrame);   // pool full (the encoder holds all textures): skip the frame
                metrics_.poolExhausted.add(1);
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                continue;
            }
            raw.acquiredUs = 0;
            r = d->capturer->captureGpu(gpuFrame->data[0], int(reinterpret_cast<intptr_t>(gpuFrame->data[1])),
                                        raw.acquiredUs, syncWaitUs, int(intervalUs / 1000) + 1);
            if (r != 1) av_frame_free(&gpuFrame);
            if (r == -2) {   // this frame could not be written to the GPU (not expected): skip
                metrics_.captureErrors.add(1);
                continue;
            }
        } else {
            r = d->capturer->capture(raw, int(intervalUs / 1000) + 1);
        }
        if (!running_.load()) {
            av_frame_free(&gpuFrame);
            break;
        }
        if (r < 0) {
            if (onError_) onError_(QT_TRANSLATE_NOOP("Engine", "Yayın kaynağı kayboldu"));
            running_ = false;
            mailCv_.notify_all();
            break;
        }

        now = platform::monotonicUs();
        if (r == 0) {
            metrics_.framesStatic.add(1);
            // Still screen: the last frame is still sent periodically and on keyframe requests
            // (so new viewers get a picture at once)
            if (d->last && (keyRequested_.load() || now - lastSubmit > 500'000)) {
                AVFrame* again = av_frame_clone(d->last);
                if (again) again->opaque = nullptr;   // resend: capture delay is not measured
                submit(again);
                metrics_.framesResent.add(1);
                lastSubmit = now;
            }
            continue;
        }
        if (gpuFrame) {
            if (raw.acquiredUs) metrics_.captureProcUs.record(now > raw.acquiredUs ? now - raw.acquiredUs : 0);
            metrics_.gpuSyncUs.record(syncWaitUs);
            metrics_.gpuFrames.add(1);
            gpuFrame->opaque = reinterpret_cast<void*>(uintptr_t(raw.acquiredUs ? raw.acquiredUs : now));
            if (d->last) av_frame_free(&d->last);
            d->last = av_frame_clone(gpuFrame);   // reference: the texture does not return to the pool until released
            submit(gpuFrame);
            metrics_.convertUs.record(0);
            metrics_.framesCaptured.add(1);
            if (lastFresh) metrics_.submitIntervalUs.record(now - lastFresh);
            lastFresh = now;
            lastSubmit = now;
            continue;
        }
        if (raw.acquiredUs) {
            metrics_.captureProcUs.record(now > raw.acquiredUs ? now - raw.acquiredUs : 0);
            metrics_.mapWaitUs.record(raw.mapWaitUs);
        }
        if (raw.format == RawPixelFormat::NV12)
            metrics_.readbackBytes.add(uint64_t(raw.stride[0]) * uint64_t(raw.height) * 3 / 2);
        else
            metrics_.readbackBytes.add(uint64_t(raw.stride[0]) * uint64_t(raw.height));

        AVFrame* f = d->freeFrame(outW_, outH_);
        if (!f) { // havuz dolu: kare atla
            metrics_.poolExhausted.add(1);
            continue;
        }
        if (!d->convert(raw, f)) {
            metrics_.captureErrors.add(1);
            continue;
        }
        const uint64_t converted = platform::monotonicUs();
        metrics_.convertUs.record(converted - now);
        metrics_.uploadBytes.add(uint64_t(f->linesize[0]) * uint64_t(f->height) * 3 / 2);
        f->opaque = reinterpret_cast<void*>(uintptr_t(raw.acquiredUs ? raw.acquiredUs : now));
        if (d->last) av_frame_free(&d->last);
        d->last = av_frame_clone(f);
        submit(av_frame_clone(f));
        metrics_.framesCaptured.add(1);
        if (lastFresh) metrics_.submitIntervalUs.record(converted - lastFresh);
        lastFresh = converted;
        lastSubmit = now;
    }
}

void StreamSender::encodeLoop() {
    platform::setCurrentThreadName("telsiz-encode");
    platform::setCurrentThreadPriority(platform::ThreadPriority::High);
    d->statWindowStartUs = platform::monotonicUs();

    while (true) {
        AVFrame* f = nullptr;
        {
            std::unique_lock lk(mailMutex_);
            mailCv_.wait(lk, [&] { return mail_ != nullptr || !running_.load(); });
            if (!running_.load()) break;
            f = mail_;
            mail_ = nullptr;
        }

        // Bitrate / fps change at run time (adaptive quality)
        const int br = pendingBitrate_.exchange(0);
        const int nf = pendingFps_.exchange(0);
        if (nf > 0 && nf != encFps_) {
            if (reopenEncoder(br > 0 ? br : encKbps_, nf)) {
                encFps_ = nf;
                if (br > 0) encKbps_ = br;
            }
        } else if (br > 0 && br != encKbps_) {
            const std::string name = d->enc->codec->name;
            if (name == "libx264" || name == "h264_nvenc") {
                // these encoders switch to the new bitrate at once without a keyframe
                d->enc->bit_rate = int64_t(br) * 1000;
                d->enc->rc_max_rate = d->enc->bit_rate;
                d->enc->rc_buffer_size = int(d->enc->bit_rate * 3 / encFps_);
                encKbps_ = br;
            } else if (reopenEncoder(br, encFps_)) {
                encKbps_ = br;
            }
        }

        f->pts = d->pts++;
        // Forced IDR rate limit: requests (from every viewer, every 300 ms on loss; on pacer overflow) could produce an IDR on
        // every frame -> IDRs exceed the pacer rate, queue/delay grows, new loss creates new requests
        // (a self-feeding loop). A request in between is not dropped: it is served when the interval has passed.
        const uint64_t keyNow = platform::monotonicUs();
        bool key = false;
        if (keyRequested_.load() && (lastKeyUs_ == 0 || keyNow - lastKeyUs_ >= minKeyUs_)) {
            key = keyRequested_.exchange(false);
            if (key) lastKeyUs_ = keyNow;
        } else if (keyRequested_.load()) {
            metrics_.keyDeferred.add(1);
        }
        f->pict_type = key ? AV_PICTURE_TYPE_I : AV_PICTURE_TYPE_NONE;
#ifdef AV_FRAME_FLAG_KEY
        if (key) f->flags |= AV_FRAME_FLAG_KEY;
        else f->flags &= ~AV_FRAME_FLAG_KEY;
#endif

        const uint64_t t0 = platform::monotonicUs();
        const uint64_t capturedUs = uint64_t(reinterpret_cast<uintptr_t>(f->opaque));
        // Test: injected fatal encoder error (drives the real error path)
        const bool injected = injectEncErr_.load(std::memory_order_relaxed) > 0 && injectEncErr_.fetch_sub(1) > 0;
        int r = injected ? AVERROR(EIO) : avcodec_send_frame(d->enc, f);
        av_frame_free(&f);
        if (r < 0) {
            metrics_.encodeErrors.add(1);
            if (++d->consecutiveErrors > 10) {
                // Self-Healing (Active-experimental): if the GUI prepared a token, reopen the encoder once in place with the SAME
                // parameters; without a token the old behaviour (the stream ends).
                int tok = fatalTokens_.load();
                if (tok > 0 && fatalTokens_.compare_exchange_strong(tok, tok - 1) && reopenEncoder(encKbps_, encFps_)) {
                    d->consecutiveErrors = 0;
                    fatalRecoveries_.fetch_add(1, std::memory_order_relaxed);
                    continue;
                }
                if (onError_) onError_(QT_TRANSLATE_NOOP("Engine", "Video kodlayıcı hatası"));
                running_ = false;
                break;
            }
            keyRequested_ = true;
            continue;
        }
        d->consecutiveErrors = 0;
        bool produced = false;
        while ((r = avcodec_receive_packet(d->enc, d->pkt)) >= 0) {
            const bool pktKey = (d->pkt->flags & AV_PKT_FLAG_KEY) != 0;
            sendEncoded(d->pkt->data, size_t(d->pkt->size), pktKey);
            d->statBytes += uint64_t(d->pkt->size);
            metrics_.encodedBytes.add(uint64_t(d->pkt->size));
            if (pktKey) metrics_.keyframes.add(1);
            produced = true;
            av_packet_unref(d->pkt);
        }
        const uint64_t t1 = platform::monotonicUs();
        metrics_.encodeUs.record(t1 - t0);
        metrics_.framesEncoded.add(1);
        // low latency encoders take 1 frame and give 1 packet: the time belongs to this frame
        if (produced && capturedUs && t1 > capturedUs) metrics_.captureToSendUs.record(t1 - capturedUs);
        d->encodeMsAcc += double(t1 - t0) / 1000.0;
        ++d->statFrames;

        if (t1 - d->statWindowStartUs >= 1'000'000) {
            const double secs = double(t1 - d->statWindowStartUs) / 1e6;
            std::lock_guard lk(statsMutex_);
            stats_.fps = d->statFrames / secs;
            stats_.kbps = double(d->statBytes) * 8.0 / 1000.0 / secs;
            stats_.encodeMs = d->statFrames ? d->encodeMsAcc / d->statFrames : 0;
            d->statFrames = 0;
            d->statBytes = 0;
            d->encodeMsAcc = 0;
            d->statWindowStartUs = t1;
        }
    }
    running_ = false;
    mailCv_.notify_all();
}

bool StreamSender::reopenEncoder(int kbps, int fps) {
    AVCodecContext* n = d->gpu ? openEncoder(d->enc->codec, outW_, outH_, fps, kbps, AV_PIX_FMT_D3D11, d->hwFrames)
                               : openEncoder(d->enc->codec, outW_, outH_, fps, kbps, d->pixFmt);
    if (!n) return false;
    avcodec_free_context(&d->enc);
    videometrics::live().encoders.fetch_sub(1, std::memory_order_relaxed);
    d->enc = n;
    d->pts = 0;
    keyRequested_ = true;
    lastKeyUs_ = 0;   // the first frame of the new encoder must be an IDR anyway
    metrics_.encoderReopens.add(1);
    return true;
}

void StreamSender::onViewerFeedback(uint32_t viewerId, int lossPermille, int rxKbps, int raw, int qdelay) {
    std::lock_guard lk(fbMutex_);
    feedback_[viewerId] = {lossPermille, rxKbps, raw, qdelay, std::chrono::steady_clock::now()};
}

bool StreamSender::adaptTick() {
    // called about every 1 s
    if (!running_.load()) return false;
    const auto now = std::chrono::steady_clock::now();
    int worst = 0, worstRaw = 0, worstDelay = 0;
    // The sender's OWN pacer wait is not network delay: ptsMs is stamped before the pacer, so it mixes into the queue delay
    // the viewer measures. The largest wait in the window is subtracted (docs/MEDIA_QUALITY_EXPERIENCE_PLAN.md §A).
    const int pacerWaitMs = int(paceWaitMaxUs_.exchange(0, std::memory_order_relaxed) / 1000);
    int sentKbps = 0;
    {
        std::lock_guard lk(statsMutex_);
        sentKbps = int(stats_.kbps);
    }
    quality::Input qin;
    qin.nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
    qin.userKbps = maxKbps_;
    qin.sentKbps = sentKbps;
    int oldestMs = -1;
    {
        std::lock_guard lk(fbMutex_);
        for (auto it = feedback_.begin(); it != feedback_.end();) {
            const auto ageMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - it->second.at).count();
            if (ageMs > 10000) it = feedback_.erase(it);   // too old: drop completely
            else {
                quality::Sample s;
                s.viewer = it->first;
                s.lossPermille = std::max(0, it->second.loss);
                s.rxKbps = it->second.kbps;
                s.rawPermille = it->second.raw;
                s.queueDelayMs = std::max(0, it->second.qdelay - pacerWaitMs);
                s.ageMs = ageMs;
                qin.samples.push_back(s);
                if (ageMs <= quality::Controller::kMaxAgeMs) {   // only valid samples enter diagnostics/FEC
                    worst = std::max(worst, it->second.loss);
                    worstRaw = std::max(worstRaw, it->second.raw);
                    worstDelay = std::max(worstDelay, it->second.qdelay);
                    oldestMs = std::max(oldestMs, int(ageMs));
                }
                ++it;
            }
        }
        lastWorst_ = worst;
        lastQueueDelay_ = worstDelay;
        lastFeedbackAgeMs_ = oldestMs;
        lastPacerWaitMs_ = pacerWaitMs;
        lastSentKbps_ = sentKbps;
    }

    // FEC strength by raw loss (before recovery); load: K=10 -> 10%, K=4 -> 25%
    int k = 0;
    if (worstRaw >= 60) k = 4;
    else if (worstRaw >= 25) k = 6;
    else if (worstRaw >= 6) k = 10;
    fecK_ = k;

    const int prevKbps = targetKbps_;
    const int prevFps = fps_.load();
    int target = targetKbps_;
    // Bitrate decision: quality::Controller (mode: Quality First / Constant / Balanced). Thresholds and reasons: QualityController.h
    {
        qc_.setMode(quality::Mode(std::clamp(qmode_.load(), 0, 2)));
        qc_.sync(targetKbps_);   // the applied target (Adaptive Engine ceiling included) is the decision base
        const quality::Output qo = qc_.step(qin);
        target = qo.targetKbps;
        std::lock_guard lk(fbMutex_);
        qlast_ = qo;
    }
    // The Adaptive Engine ceiling is only an upper limit; the network algorithm works unchanged inside it (ceiling 0 = no effect)
    const int ceilK = ceilKbps_.load();
    const int effMax = ceilK > 0 ? std::clamp(ceilK, std::min(700, maxKbps_), maxKbps_) : maxKbps_;
    target = std::clamp(target, std::min(700, effMax), effMax);
    if (std::abs(target - targetKbps_) * 25 >= targetKbps_) {   // change larger than 4%
        targetKbps_ = target;
        setBitrate(target);
    }
    // Pacer rate 2.5 times the target; floor 12 Mbps: keyframe size depends on resolution, not on the target; at a low target
    // a 6 Mbps pacer held a 4K IDR ~1.4 s (delay + overflow + new IDR request) and made a self-feeding loop.
    paceKbps_ = std::max(12000, targetKbps_ * 5 / 2);
    // If the bitrate dropped a lot 60 -> 30 fps (more bits per frame = sharper picture)
    // absolute thresholds: a 40 Mbps capped stream going down to 18 Mbps must not drop to 30 fps
    const int fpsDown = std::min(maxKbps_ * 45 / 100, 4000), fpsUp = std::min(maxKbps_ * 75 / 100, 6000);
    const int ceilF = ceilFps_.load();
    if (ceilF > 0 && ceilF < cfg_.fps) {   // Adaptive Engine FPS ceiling: existing encoder reopen + IDR path
        if (fps_ != ceilF) {
            fps_ = ceilF;
            pendingFps_ = ceilF;
        }
    } else if (cfg_.fps > 30) {
        if (fps_ == cfg_.fps && targetKbps_ < fpsDown) {
            fps_ = 30;
            pendingFps_ = 30;
        } else if (fps_ < cfg_.fps && targetKbps_ > fpsUp) {
            fps_ = cfg_.fps;
            pendingFps_ = cfg_.fps;
        }
    }
    return prevKbps != targetKbps_ || prevFps != fps_.load();
}

StreamSender::Quality StreamSender::quality() const {
    Quality q;
    q.kbps = targetKbps_;
    q.fps = fps_.load();
    // say "quality lowered" only for drops the viewer would notice (40→30 Mbps is still a very good picture)
    q.degraded = (targetKbps_ < maxKbps_ * 9 / 10 && (targetKbps_ < 8000 || targetKbps_ < maxKbps_ / 2)) || q.fps < cfg_.fps;
    std::lock_guard lk(fbMutex_);
    q.worstLossPermille = lastWorst_;
    q.queueDelayMs = lastQueueDelay_;
    q.fecK = fecK_.load();
    q.ceilKbps = ceilKbps_.load();
    q.ceilFps = ceilFps_.load();
    q.policyLimited = q.ceilKbps > 0 || q.ceilFps > 0;
    q.userKbps = maxKbps_;
    q.sentKbps = lastSentKbps_;
    q.reason = int(qlast_.reason);
    q.mode = qmode_.load();
    q.insufficient = qlast_.insufficient;
    q.weakViewers = qlast_.weakViewers;
    q.validViewers = qlast_.validViewers;
    q.feedbackAgeMs = lastFeedbackAgeMs_;
    q.pacerWaitMs = lastPacerWaitMs_;
    return q;
}

void StreamSender::enqueue(const uint8_t* p, size_t n) {
    std::lock_guard lk(paceMutex_);
    if (paceCount_ == paceRing_.size()) {
        // the pacer is far behind the network rate (≥ kPaceSlots packets queued): drop the new packet, the receiver recovers
        // the broken frame with a keyframe; delay and memory do not grow without bound
        metrics_.pacerOverflow.add(1);
        keyRequested_ = true;
        return;
    }
    PacedPkt& q = paceRing_[(paceHead_ + paceCount_) % paceRing_.size()];
    ++paceCount_;
    q.len = uint16_t(n);
    q.enqUs = platform::monotonicUs();
    std::memcpy(q.data, p, n);
}

void StreamSender::sendEncoded(const uint8_t* data, size_t size, bool key) {
    if (!sink_ || size == 0) return;
    const uint32_t frameId = ++frameId_;
    const uint32_t ptsMs = uint32_t(platform::monotonicUs() / 1000);
    // FEC: keyframes are always protected (the costliest frame to lose); the rest by measured loss
    int k = fecK_.load();
    if (key) k = k ? std::min(k, 8) : 10;
    packetizeFrame(data, size, key, frameId, ptsMs, userId_, k, [this](const uint8_t* p, size_t n) { enqueue(p, n); });
    paceCv_.notify_one();
}

// Token bucket pacer: rate ≈ 2.5 × target bitrate, burst ≈ 24 packets (normal P frames pass without waiting)
void StreamSender::pacerLoop() {
    platform::setCurrentThreadName("telsiz-pacer");
    platform::setCurrentThreadPriority(platform::ThreadPriority::High);
    using clk = std::chrono::steady_clock;
    const double burst = 24.0 * proto::kMaxUdpPacket;
    double tokens = burst;
    auto last = clk::now();
    const size_t cap = paceRing_.size();
    while (running_.load()) {
        size_t first = 0, n = 0;
        {
            std::unique_lock lk(paceMutex_);
            paceCv_.wait_for(lk, std::chrono::milliseconds(50), [&] { return paceCount_ > 0 || !running_.load(); });
            if (!running_.load()) break;
            if (paceCount_ == 0) continue;
            metrics_.pacerQueueMax.max(paceCount_);
            const auto now = clk::now();
            const double rate = double(paceKbps_.load()) * 1000.0 / 8.0;   // bayt/sn
            tokens = std::min(burst, tokens + std::chrono::duration<double>(now - last).count() * rate);
            last = now;
            first = paceHead_;
            while (n < paceCount_ && n < 32 && tokens >= paceRing_[(first + n) % cap].len) {
                tokens -= paceRing_[(first + n) % cap].len;
                ++n;
            }
            if (n == 0) {
                const double need = double(paceRing_[first].len) - tokens;
                const auto waitUs = std::max<int64_t>(200, int64_t(need / rate * 1e6));
                lk.unlock();
                std::this_thread::sleep_for(std::chrono::microseconds(waitUs));
                continue;
            }
        }
        // slots [first, first+n) are still counted: the producer cannot write them -> lock free, copy free send
        const uint64_t sendUs = platform::monotonicUs();
        for (size_t i = 0; i < n; ++i) {
            const PacedPkt& b = paceRing_[(first + i) % cap];
            sink_(b.data, b.len);
            const uint64_t waitUs = sendUs > b.enqUs ? sendUs - b.enqUs : 0;
            metrics_.paceDelayUs.record(waitUs);
            if (waitUs > paceWaitMaxUs_.load(std::memory_order_relaxed)) paceWaitMaxUs_.store(waitUs, std::memory_order_relaxed);
            metrics_.bytesSent.add(b.len);
        }
        metrics_.packetsSent.add(n);
        std::lock_guard lk(paceMutex_);
        paceHead_ = (paceHead_ + n) % cap;
        paceCount_ -= n;
    }
}
