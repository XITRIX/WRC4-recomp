// Manual integration test: pass locally owned WMV paths; no media fixture is
// stored in the repository. Link against the production decoder and FFmpeg.
#include "../../shims/video/wmv_decoder.h"
extern "C" {
#include <libavformat/avformat.h>
}
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <utility>
#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
static unsigned descriptor_count() {
    unsigned count = 0;
    const long limit = std::min<long>(sysconf(_SC_OPEN_MAX), 65536);
    for (int fd = 0; fd < limit; ++fd) if (fcntl(fd, F_GETFD) != -1) ++count;
    return count;
}
#endif

using namespace wrc4::media;
static void compare_paths(const std::string& original, const std::string& device_path,
                          const std::string& malformed) {
    // Reproduce the old production call's exact failure against this same
    // FFmpeg build, before testing the replacement file-backed callbacks.
    AVFormatContext* implicit = nullptr;
    assert(avformat_open_input(&implicit, device_path.c_str(), nullptr, nullptr) ==
           AVERROR_PROTOCOL_NOT_FOUND);
    avformat_close_input(&implicit);
    Decoder first, second;
    std::string error;
    assert(first.open(original, error) && error.empty());
    assert(second.open(device_path, error) && error.empty());
    assert(first.width() == second.width() && first.height() == second.height());
    assert(first.duration() == second.duration() && first.has_audio() == second.has_audio());
    for (double time : {-1.0, first.duration() / 2, 0.0}) {
        if (time >= 0) {
            assert(first.seek(time, error) && error.empty());
            assert(second.seek(time, error) && error.empty());
        }
        for (unsigned i = 0; i < 16; ++i) {
            Frame a, b;
            const bool have_a = first.next(a, error); assert(error.empty());
            const bool have_b = second.next(b, error); assert(error.empty());
            assert(have_a == have_b);
            if (!have_a) break;
            assert(a.kind == b.kind && a.pts == b.pts && a.duration == b.duration);
            assert(a.width == b.width && a.height == b.height);
            assert(a.pixels == b.pixels && a.samples.size() == b.samples.size());
            assert(a.samples.empty() || std::memcmp(a.samples.data(), b.samples.data(),
                                                   a.samples.size() * sizeof(float)) == 0);
        }
    }
    // Reset/probe failures must close the old file and custom AVIO as well.
#ifndef _WIN32
    const unsigned descriptors = descriptor_count();
#endif
    for (unsigned i = 0; i < 24; ++i) {
        assert(!second.open(device_path + ".missing", error) && !error.empty());
        assert(!second.open(malformed, error) && !error.empty());
        assert(second.open(device_path, error) && error.empty());
    }
#ifndef _WIN32
    assert(descriptor_count() == descriptors);
#endif
    Decoder moved;
    moved = std::move(second);
    assert(moved.width() && !second.width());
    assert(!moved.open(original + std::string("\0suffix", 7), error) && !error.empty());
    std::printf("PASS native path alias: %s; byte-identical decoded frames/PCM and seeks\n", device_path.c_str());
}
static uint64_t hash(const std::vector<uint8_t>& bytes) {
    uint64_t value = 1469598103934665603ULL;
    for (uint8_t b : bytes) { value ^= b; value *= 1099511628211ULL; }
    return value;
}
static void check(const std::string& path) {
    Decoder decoder;
    Frame frame;
    std::string error;
    assert(!decoder.next(frame, error) && !error.empty());
    assert(!decoder.seek(0, error) && !error.empty());
    assert(decoder.open(path, error) && error.empty());
    assert(decoder.width() > 0 && decoder.height() > 0);
    assert(decoder.has_audio() && decoder.duration() > 0);
    assert(!decoder.seek(-1, error) && !error.empty());
    assert(!decoder.seek(std::numeric_limits<double>::quiet_NaN(), error));
    uint64_t video = 0, audio = 0, sample_count = 0, first_hash = 0;
    double video_pts = -std::numeric_limits<double>::infinity();
    double audio_pts = video_pts, presentation_pts = video_pts, first_video_pts = 0, peak = 0;
    while (decoder.next(frame, error)) {
        assert(error.empty() && std::isfinite(frame.pts) && frame.duration > 0);
        // Future audio must not block discovery of older video. Audio itself
        // can arrive late at the bounded lookahead cap during long ASF gaps;
        // retain that real timestamp and every sample instead of retiming it.
        if(frame.kind==Frame::Video)
            assert(presentation_pts-frame.pts <= frame.duration+0.000001);
        presentation_pts = std::max(presentation_pts,frame.pts);
        if (frame.kind == Frame::Video) {
            assert(frame.pts + 0.000001 >= video_pts);
            video_pts = frame.pts;
            assert(frame.width == decoder.width() && frame.height == decoder.height());
            assert(frame.pixels.size() == size_t(frame.width) * frame.height * 4);
            assert(frame.samples.empty());
            for (size_t i = 3; i < frame.pixels.size(); i += 4 * 997)
                assert(frame.pixels[i] == 255);
            if (!video) { first_hash = hash(frame.pixels); first_video_pts = frame.pts; }
            ++video;
        } else {
            assert(frame.pts + 0.000001 >= audio_pts);
            audio_pts = frame.pts;
            assert(frame.rate == 48000 && frame.channels == 2);
            assert(!frame.samples.empty() && frame.samples.size() % 2 == 0);
            assert(frame.pixels.empty());
            assert(std::abs(frame.duration - double(frame.samples.size() / 2) / 48000) < 1e-9);
            for (float sample : frame.samples) {
                assert(std::isfinite(sample));
                peak = std::max(peak, std::abs(double(sample)));
            }
            sample_count += frame.samples.size() / 2;
            ++audio;
        }
    }
    if (!error.empty()) std::fprintf(stderr, "%s: %s\n", path.c_str(), error.c_str());
    // A legitimate movie may carry a silent audio stream (the menu background
    // does); compare/report the decoded samples instead of inventing sound.
    assert(error.empty() && video > 10 && audio > 10 && sample_count);
    assert(!decoder.next(frame, error) && error.empty());
    // Rewind after EOF must clear queued/delayed output and restart both codecs.
    assert(decoder.seek(0, error) && error.empty());
    bool rewound = false;
    for (unsigned i = 0; i < 100 && decoder.next(frame, error); ++i) {
        if (frame.kind == Frame::Video) {
            assert(hash(frame.pixels) == first_hash);
            assert(std::abs(frame.pts - first_video_pts) < 0.000001);
            rewound = true;
            break;
        }
    }
    assert(rewound && error.empty());
    assert(decoder.seek(decoder.duration() / 2, error));
    bool after_seek = false;
    for (unsigned i = 0; i < 100 && decoder.next(frame, error); ++i)
        if (frame.kind == Frame::Video) { after_seek = true; break; }
    assert(after_seek && error.empty());
    Decoder moved(std::move(decoder));
    assert(moved.width() > 0 && !decoder.width());
    assert(!moved.open(path + ".missing", error) && !error.empty());
    assert(!moved.width() && !moved.has_audio());
    std::printf("PASS %s: video=%llu audio=%llu stereo_samples=%llu peak=%.6f first_BGRA=%016llx\n",
        path.c_str(), (unsigned long long)video, (unsigned long long)audio,
        (unsigned long long)sample_count, peak, (unsigned long long)first_hash);
}
int main(int argc, char** argv) {
    if (argc == 5 && std::string(argv[1]) == "--compare-paths") {
        compare_paths(argv[2], argv[3], argv[4]);
        return 0;
    }
    if (argc < 2) { std::fprintf(stderr, "usage: wmv_decode_test <owned-media.wmv> [...]\n"); return 2; }
    for (int i = 1; i < argc; ++i) check(argv[i]);
}
