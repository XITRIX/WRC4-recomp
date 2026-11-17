#include "wmv_decoder.h"
#include "stdio_input.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/mem.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}
#include <algorithm>
#include <cmath>
#include <deque>
#include <limits>
#include <new>
#include <utility>

namespace wrc4::media {
namespace {
bool failure(std::string& error, const char* operation, int code) {
    char text[AV_ERROR_MAX_STRING_SIZE]{};
    av_strerror(code, text, sizeof text);
    error = std::string(operation) + ": " + text;
    return false;
}
bool invalid(std::string& error, const char* message) {
    error = message;
    return false;
}
}

struct Decoder::Impl {
    struct Track {
        int index = -1;
        AVCodecContext* codec = nullptr;
        double next_pts = 0;
    } video, audio;
    AVFormatContext* format = nullptr;
    detail::StdioInput input;
    AVIOContext* io = nullptr;
    AVPacket* packet = nullptr;
    AVFrame* raw = nullptr;
    SwsContext* scaler = nullptr;
    SwrContext* resampler = nullptr;
    AVChannelLayout audio_layout{};
    int audio_rate = 0, audio_format = -1;
    std::deque<Frame> ready;
    size_t ready_bytes = 0;
    bool flushed = false, failed = false;
    int w = 0, h = 0;
    double seconds = 0;

    // ASF packet interleaving and codec delay can put audio hundreds of ms
    // ahead of video in decode order. A caller pacing that order would wait
    // on future audio before it could even discover the overdue video.
    // Keep one decoded head from each active track and merge by presentation
    // timestamp. Bound lookahead when a track ends early or has a long gap;
    // every frame is still returned, including the final codec/resampler tail.
    bool needs_lookahead() const {
        if (ready.empty()) return true;
        if (ready_bytes >= 32u * 1024u * 1024u || ready.size() >= 128) return false;
        bool have_video = !video.codec, have_audio = !audio.codec;
        for (const auto& frame : ready) {
            if (frame.kind == Frame::Video) have_video = true;
            else have_audio = true;
        }
        return !have_video || !have_audio;
    }
    void enqueue(Frame frame) {
        ready_bytes += frame.pixels.size() + frame.samples.size() * sizeof(float);
        ready.push_back(std::move(frame));
    }

    ~Impl() {
        avcodec_free_context(&video.codec);
        avcodec_free_context(&audio.codec);
        sws_freeContext(scaler);
        swr_free(&resampler);
        av_channel_layout_uninit(&audio_layout);
        av_frame_free(&raw);
        av_packet_free(&packet);
        avformat_close_input(&format);
        if (io) {
            // libavformat may replace the original probe buffer. Free the
            // current buffer, not the pointer passed to avio_alloc_context.
            av_freep(&io->buffer);
            avio_context_free(&io);
        }
        // input closes its owned FILE after the demuxer and AVIO are gone.
    }
    double timestamp(const Track& track, const AVFrame* frame) const {
        const int64_t value = frame->best_effort_timestamp;
        if (value == AV_NOPTS_VALUE) return track.next_pts;
        return value * av_q2d(format->streams[track.index]->time_base);
    }
    bool output_video(std::string& error) {
        if (raw->width <= 0 || raw->height <= 0 || raw->width > 16384 ||
            raw->height > 16384 || uint64_t(raw->width) * raw->height > 67108864)
            return invalid(error, "invalid or excessive video dimensions");
        scaler = sws_getCachedContext(scaler, raw->width, raw->height,
            static_cast<AVPixelFormat>(raw->format), raw->width, raw->height,
            AV_PIX_FMT_BGRA, SWS_BILINEAR, nullptr, nullptr, nullptr);
        if (!scaler) return failure(error, "create BGRA converter", AVERROR(ENOMEM));
        Frame frame;
        frame.kind = Frame::Video;
        frame.pts = timestamp(video, raw);
        frame.width = raw->width;
        frame.height = raw->height;
        const AVStream* stream = format->streams[video.index];
        frame.duration = raw->duration > 0 ? raw->duration * av_q2d(stream->time_base) : 0;
        if (!(frame.duration > 0)) {
            const AVRational fps = av_guess_frame_rate(format, format->streams[video.index], raw);
            if (fps.num > 0 && fps.den > 0) frame.duration = av_q2d(av_inv_q(fps));
        }
        frame.pixels.resize(size_t(frame.width) * frame.height * 4);
        uint8_t* destination[4] = {frame.pixels.data(), nullptr, nullptr, nullptr};
        int stride[4] = {frame.width * 4, 0, 0, 0};
        const int rows = sws_scale(scaler, raw->data, raw->linesize, 0, raw->height, destination, stride);
        if (rows != raw->height) return invalid(error, "incomplete BGRA conversion");
        w = frame.width;
        h = frame.height;
        video.next_pts = frame.pts + frame.duration;
        enqueue(std::move(frame));
        return true;
    }
    bool configure_audio(std::string& error) {
        if (raw->sample_rate <= 0 || raw->ch_layout.nb_channels <= 0 || raw->nb_samples < 0)
            return invalid(error, "invalid decoded audio format");
        if (resampler && audio_rate == raw->sample_rate && audio_format == raw->format &&
            av_channel_layout_compare(&audio_layout, &raw->ch_layout) == 0) return true;
        // Preserve delayed samples before a midstream format change.
        if (resampler && !flush_audio(error)) return false;
        swr_free(&resampler);
        av_channel_layout_uninit(&audio_layout);
        AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
        int rc = swr_alloc_set_opts2(&resampler, &stereo, AV_SAMPLE_FMT_FLT, 48000,
            &raw->ch_layout, static_cast<AVSampleFormat>(raw->format), raw->sample_rate, 0, nullptr);
        if (rc < 0) return failure(error, "create stereo converter", rc);
        rc = swr_init(resampler);
        if (rc < 0) return failure(error, "initialize stereo converter", rc);
        rc = av_channel_layout_copy(&audio_layout, &raw->ch_layout);
        if (rc < 0) return failure(error, "copy channel layout", rc);
        audio_rate = raw->sample_rate;
        audio_format = raw->format;
        return true;
    }
    bool append_audio(const uint8_t** source, int samples, double pts, std::string& error) {
        const int64_t delayed = swr_get_delay(resampler, audio_rate);
        const int64_t capacity = av_rescale_rnd(delayed + samples, 48000, audio_rate, AV_ROUND_UP);
        if (capacity < 0 || capacity > 48000 * 60)
            return invalid(error, "excessive converted audio buffer");
        if (!capacity) return true;
        Frame frame;
        frame.kind = Frame::Audio;
        frame.pts = pts;
        frame.samples.resize(size_t(capacity) * 2);
        uint8_t* destination[1] = {reinterpret_cast<uint8_t*>(frame.samples.data())};
        const int count = swr_convert(resampler, destination, int(capacity), source, samples);
        if (count < 0) return failure(error, "convert stereo audio", count);
        if (!count) return true;
        frame.samples.resize(size_t(count) * 2);
        frame.duration = double(count) / 48000;
        audio.next_pts = frame.pts + frame.duration;
        enqueue(std::move(frame));
        return true;
    }
    bool output_audio(std::string& error) {
        if (!configure_audio(error)) return false;
        const double pts = timestamp(audio, raw) - double(swr_get_delay(resampler, audio_rate)) / audio_rate;
        return append_audio(const_cast<const uint8_t**>(raw->extended_data), raw->nb_samples, pts, error);
    }
    bool flush_audio(std::string& error) {
        if (!resampler) return true;
        // swr_convert(NULL) may leave a sub-sample filter tail; stop when no
        // output is produced instead of assuming its delay reaches zero.
        for (unsigned attempts = 0; attempts < 32; ++attempts) {
            const size_t before = ready.size();
            if (!append_audio(nullptr, 0, audio.next_pts, error)) return false;
            if (before == ready.size()) return true;
        }
        return invalid(error, "audio converter did not finish draining");
    }
    bool receive(Track& track, std::string& error) {
        for (;;) {
            const int rc = avcodec_receive_frame(track.codec, raw);
            if (rc == AVERROR(EAGAIN) || rc == AVERROR_EOF) return true;
            if (rc < 0) return failure(error, "decode media frame", rc);
            const bool ok = &track == &video ? output_video(error) : output_audio(error);
            av_frame_unref(raw);
            if (!ok) return false;
        }
    }
    bool send(Track& track, const AVPacket* input, std::string& error) {
        int rc = avcodec_send_packet(track.codec, input);
        if (rc == AVERROR(EAGAIN)) {
            if (!receive(track, error)) return false;
            rc = avcodec_send_packet(track.codec, input);
        }
        if (rc < 0 && rc != AVERROR_EOF) return failure(error, "submit media packet", rc);
        return receive(track, error);
    }
    bool open_track(Track& track, int index, std::string& error) {
        const AVCodecParameters* parameters = format->streams[index]->codecpar;
        const AVCodec* codec = avcodec_find_decoder(parameters->codec_id);
        if (!codec) return failure(error, "find media decoder", AVERROR_DECODER_NOT_FOUND);
        track.codec = avcodec_alloc_context3(codec);
        if (!track.codec) return failure(error, "allocate media decoder", AVERROR(ENOMEM));
        int rc = avcodec_parameters_to_context(track.codec, parameters);
        if (rc < 0) return failure(error, "read media codec parameters", rc);
        track.codec->thread_count = 2;
        rc = avcodec_open2(track.codec, codec, nullptr);
        if (rc < 0) return failure(error, "open media decoder", rc);
        track.index = index;
        return true;
    }
};

Decoder::Decoder() = default;
Decoder::~Decoder() = default;
Decoder::Decoder(Decoder&&) noexcept = default;
Decoder& Decoder::operator=(Decoder&&) noexcept = default;

bool Decoder::open(std::string path, std::string& error) {
    error.clear();
    impl_.reset();
    try {
        auto state = std::make_unique<Impl>();
        if (path.find('\0') != std::string::npos)
            return invalid(error, "invalid media path");
        errno = 0;
        std::FILE* file = std::fopen(path.c_str(), "rb");
        if (!file) return failure(error, "open media file", AVERROR(errno ? errno : EIO));
        state->input.reset(file);
        state->format = avformat_alloc_context();
        if (!state->format) return failure(error, "allocate media input", AVERROR(ENOMEM));
        constexpr int input_buffer_size = 32768;
        auto* buffer = static_cast<uint8_t*>(av_malloc(input_buffer_size));
        if (!buffer) return failure(error, "allocate media input buffer", AVERROR(ENOMEM));
        state->io = avio_alloc_context(buffer, input_buffer_size, 0, &state->input,
            detail::StdioInput::read, nullptr, detail::StdioInput::seek);
        if (!state->io) {
            av_free(buffer);
            return failure(error, "allocate media I/O", AVERROR(ENOMEM));
        }
        state->format->pb = state->io;
        state->format->flags |= AVFMT_FLAG_CUSTOM_IO;
        // Probe the already-open file. Passing a native devoptab pathname as a
        // URL makes FFmpeg interpret its device prefix as an unknown protocol.
        int rc = avformat_open_input(&state->format, nullptr, nullptr, nullptr);
        if (rc < 0) return failure(error, "open media input", rc);
        rc = avformat_find_stream_info(state->format, nullptr);
        if (rc < 0) return failure(error, "read media streams", rc);
        for (unsigned i = 0; i < state->format->nb_streams; ++i) {
            auto* parameters = state->format->streams[i]->codecpar;
            if (parameters->codec_type == AVMEDIA_TYPE_VIDEO && state->video.index < 0) {
                if (!state->open_track(state->video, int(i), error)) return false;
                state->w = parameters->width;
                state->h = parameters->height;
            } else if (parameters->codec_type == AVMEDIA_TYPE_AUDIO && state->audio.index < 0) {
                if (!state->open_track(state->audio, int(i), error)) return false;
            }
        }
        if (state->video.index < 0 && state->audio.index < 0)
            return invalid(error, "input has no supported audio or video stream");
        if (state->format->duration != AV_NOPTS_VALUE)
            state->seconds = double(state->format->duration) / AV_TIME_BASE;
        state->packet = av_packet_alloc();
        state->raw = av_frame_alloc();
        if (!state->packet || !state->raw) return failure(error, "allocate media buffers", AVERROR(ENOMEM));
        impl_ = std::move(state);
        return true;
    } catch (const std::bad_alloc&) { return failure(error, "allocate media storage", AVERROR(ENOMEM)); }
}

bool Decoder::next(Frame& frame, std::string& error) {
    error.clear();
    if (!impl_) return invalid(error, "media input is not open");
    auto& state = *impl_;
    if (state.failed) return invalid(error, "decoder failed; reopen or seek before reading");
    try {
        while (!state.flushed && state.needs_lookahead()) {
            const int rc = av_read_frame(state.format, state.packet);
            if (rc == AVERROR_EOF) {
                state.flushed = true;
                if ((state.video.codec && !state.send(state.video, nullptr, error)) ||
                    (state.audio.codec && !state.send(state.audio, nullptr, error)) || !state.flush_audio(error)) {
                    state.failed = true;
                    return false;
                }
            } else if (rc < 0) {
                state.failed = true;
                return failure(error, "read media packet", rc);
            } else {
                Impl::Track* track = state.packet->stream_index == state.video.index ? &state.video :
                    state.packet->stream_index == state.audio.index ? &state.audio : nullptr;
                const bool ok = !track || state.send(*track, state.packet, error);
                av_packet_unref(state.packet);
                if (!ok) { state.failed = true; return false; }
            }
        }
        if (state.ready.empty()) return false;
        const auto first = std::min_element(state.ready.begin(), state.ready.end(),
            [](const Frame& a, const Frame& b) { return a.pts < b.pts; });
        state.ready_bytes -= first->pixels.size() + first->samples.size() * sizeof(float);
        frame = std::move(*first);
        state.ready.erase(first);
        return true;
    } catch (const std::bad_alloc&) {
        state.failed = true;
        return failure(error, "allocate decoded frame", AVERROR(ENOMEM));
    }
}

bool Decoder::seek(double seconds, std::string& error) {
    error.clear();
    if (!impl_) return invalid(error, "media input is not open");
    if (!std::isfinite(seconds) || seconds < 0 || seconds > double(INT64_MAX / AV_TIME_BASE))
        return invalid(error, "invalid media seek time");
    auto& state = *impl_;
    const int64_t target = int64_t(seconds * AV_TIME_BASE);
    const int rc = avformat_seek_file(state.format, -1, INT64_MIN, target, INT64_MAX, AVSEEK_FLAG_BACKWARD);
    if (rc < 0) return failure(error, "seek media input", rc);
    if (state.video.codec) avcodec_flush_buffers(state.video.codec);
    if (state.audio.codec) avcodec_flush_buffers(state.audio.codec);
    swr_free(&state.resampler);
    av_channel_layout_uninit(&state.audio_layout);
    state.audio_rate = 0;
    state.audio_format = -1;
    av_packet_unref(state.packet);
    av_frame_unref(state.raw);
    state.ready.clear();
    state.ready_bytes = 0;
    state.video.next_pts = state.audio.next_pts = seconds;
    state.flushed = state.failed = false;
    // A keyframe seek can return earlier frames. Their original timestamps are
    // retained so the graph can discard preroll against its requested position.
    return true;
}
int Decoder::width() const noexcept { return impl_ ? impl_->w : 0; }
int Decoder::height() const noexcept { return impl_ ? impl_->h : 0; }
double Decoder::duration() const noexcept { return impl_ ? impl_->seconds : 0; }
bool Decoder::has_audio() const noexcept { return impl_ && impl_->audio.index >= 0; }
} // namespace wrc4::media
