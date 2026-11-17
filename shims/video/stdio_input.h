#pragma once

// Private FFmpeg input adapter. Native paths (including devoptab "sdmc:")
// belong to the C runtime filesystem, never FFmpeg's URL protocol registry.
extern "C" {
#include <libavformat/avio.h>
#include <libavutil/error.h>
}
#include <cerrno>
#include <cstdio>
#include <cstdint>
#include <limits>
#ifndef _WIN32
#include <sys/types.h>
#endif

namespace wrc4::media::detail {
class StdioInput {
public:
    StdioInput() = default;
    ~StdioInput() { reset(); }
    StdioInput(const StdioInput&) = delete;
    StdioInput& operator=(const StdioInput&) = delete;
    // The object must stay at a stable address while AVIO holds its opaque ptr.
    void reset(std::FILE* file = nullptr) {
        if (file_ != file) {
            if (file_) std::fclose(file_);
            file_ = file;
        }
        read_error_ = 0;
    }

    static int read(void* opaque, uint8_t* buffer, int count) {
        if (!opaque || !buffer || count <= 0) return AVERROR(EINVAL);
        auto& input = *static_cast<StdioInput*>(opaque);
        if (!input.file_) return AVERROR(EBADF);
        if (input.read_error_) return AVERROR(input.read_error_);
        errno = 0;
        const size_t received = std::fread(buffer, 1, size_t(count), input.file_);
        if (std::ferror(input.file_)) input.read_error_ = errno ? errno : EIO;
        // Deliver a partial read before reporting a latched error on the next
        // refill. FFmpeg requires a negative EOF/error, never a zero-byte read.
        if (received) return int(received);
        if (input.read_error_) return AVERROR(input.read_error_);
        return std::feof(input.file_) ? AVERROR_EOF : AVERROR(EIO);
    }

    static int64_t seek(void* opaque, int64_t offset, int whence) {
        if (!opaque) return AVERROR(EINVAL);
        auto& input = *static_cast<StdioInput*>(opaque);
        if (!input.file_) return AVERROR(EBADF);
        const int mode = whence & ~AVSEEK_FORCE;
        if (mode == AVSEEK_SIZE) {
            // devoptab implements stdio seek/tell. Query size without changing
            // the logical cursor and without relying on a host pathname/stat.
            const int64_t position = tell_file(input.file_);
            if (position < 0) return last_error();
            if (seek_file(input.file_, 0, SEEK_END) != 0) return last_error();
            const int64_t length = tell_file(input.file_);
            const int length_error = errno ? errno : EIO;
            if (seek_file(input.file_, position, SEEK_SET) != 0) {
                input.read_error_ = errno ? errno : EIO;
                return AVERROR(input.read_error_);
            }
            return length < 0 ? AVERROR(length_error) : length;
        }
        if (mode != SEEK_SET && mode != SEEK_CUR && mode != SEEK_END)
            return AVERROR(EINVAL);
        if (seek_file(input.file_, offset, mode) != 0) return last_error();
        std::clearerr(input.file_);
        input.read_error_ = 0;
        const int64_t position = tell_file(input.file_);
        return position < 0 ? last_error() : position;
    }

private:
    static int64_t last_error() { return AVERROR(errno ? errno : EIO); }
    static int seek_file(std::FILE* file, int64_t offset, int whence) {
        errno = 0;
#ifdef _WIN32
        return _fseeki64(file, offset, whence);
#else
        if (offset < std::numeric_limits<off_t>::min() ||
            offset > std::numeric_limits<off_t>::max()) {
            errno = EOVERFLOW;
            return -1;
        }
        return fseeko(file, static_cast<off_t>(offset), whence);
#endif
    }
    static int64_t tell_file(std::FILE* file) {
        errno = 0;
#ifdef _WIN32
        return _ftelli64(file);
#else
        return ftello(file);
#endif
    }
    std::FILE* file_ = nullptr;
    int read_error_ = 0;
};
} // namespace wrc4::media::detail
