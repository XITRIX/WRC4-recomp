#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace wrc4::media {
struct Frame {
    enum Kind { Video, Audio };
    Kind kind = Video;
    double pts = 0, duration = 0;
    int width = 0, height = 0, rate = 48000, channels = 2;
    // Video is tightly packed, top-down BGRA; audio is interleaved float stereo.
    std::vector<uint8_t> pixels;
    std::vector<float> samples;
};

class Decoder {
public:
    Decoder();
    ~Decoder();
    Decoder(Decoder&&) noexcept;
    Decoder& operator=(Decoder&&) noexcept;
    Decoder(const Decoder&) = delete;
    Decoder& operator=(const Decoder&) = delete;
    // Read-only native filesystem path, including console devoptab prefixes.
    bool open(std::string path, std::string& error);
    // False with an empty error means EOF; a nonempty error describes failure.
    // Active tracks are merged by presentation timestamp with bounded decoded
    // lookahead, avoiding ASF interleave delays in clock-paced consumers.
    bool next(Frame& frame, std::string& error);
    bool seek(double seconds, std::string& error);
    int width() const noexcept;
    int height() const noexcept;
    double duration() const noexcept;
    bool has_audio() const noexcept;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace wrc4::media
