#include "../../shims/video/stdio_input.h"
#include <array>
#include <cassert>
#include <cstdio>
#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#endif

using wrc4::media::detail::StdioInput;
int main() {
    constexpr std::array<uint8_t, 7> bytes = {0, 1, 2, 127, 128, 254, 255};
    std::FILE* file = std::tmpfile();
    assert(file && std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size());
    assert(std::fflush(file) == 0 && std::fseek(file, 0, SEEK_SET) == 0);
#ifndef _WIN32
    const int owned_fd = fileno(file);
#endif
    {
        StdioInput input;
        input.reset(file);
        std::array<uint8_t, 16> buffer{};
        assert(StdioInput::read(nullptr, buffer.data(), 1) == AVERROR(EINVAL));
        assert(StdioInput::read(&input, nullptr, 1) == AVERROR(EINVAL));
        assert(StdioInput::read(&input, buffer.data(), 0) == AVERROR(EINVAL));
        assert(StdioInput::seek(&input, 0, AVSEEK_SIZE) == int64_t(bytes.size()));
        assert(StdioInput::seek(&input, 0, SEEK_CUR) == 0);
        assert(StdioInput::read(&input, buffer.data(), 3) == 3);
        assert(buffer[0] == 0 && buffer[1] == 1 && buffer[2] == 2);
        assert(StdioInput::seek(&input, 999, AVSEEK_SIZE | AVSEEK_FORCE) == 7);
        assert(StdioInput::seek(&input, 0, SEEK_CUR) == 3);
        assert(StdioInput::read(&input, buffer.data(), int(buffer.size())) == 4);
        assert(buffer[0] == 127 && buffer[3] == 255);
        assert(StdioInput::read(&input, buffer.data(), 1) == AVERROR_EOF);
        assert(StdioInput::seek(&input, 0, AVSEEK_SIZE) == 7);
        assert(StdioInput::read(&input, buffer.data(), 1) == AVERROR_EOF);
        assert(StdioInput::seek(&input, -2, SEEK_END | AVSEEK_FORCE) == 5);
        assert(StdioInput::read(&input, buffer.data(), 1) == 1 && buffer[0] == 254);
        assert(StdioInput::seek(&input, -5, SEEK_CUR) == 1);
        assert(StdioInput::read(&input, buffer.data(), 1) == 1 && buffer[0] == 1);
        assert(StdioInput::seek(&input, -1, SEEK_SET) < 0);
        assert(StdioInput::seek(&input, 0, 0x40000) == AVERROR(EINVAL));
        // Exercise a 64-bit cursor without allocating or writing a giant file.
        constexpr int64_t large = (int64_t{1} << 33) + 17;
        assert(StdioInput::seek(&input, large, SEEK_SET) == large);
        assert(StdioInput::seek(&input, 0, AVSEEK_SIZE) == 7);
        assert(StdioInput::seek(&input, 0, SEEK_CUR) == large);
        assert(StdioInput::read(&input, buffer.data(), 1) == AVERROR_EOF);
        assert(StdioInput::seek(&input, 0, SEEK_SET) == 0);
        assert(StdioInput::read(&input, buffer.data(), 1) == 1 && buffer[0] == 0);
    }
#ifndef _WIN32
    errno = 0;
    assert(fcntl(owned_fd, F_GETFD) == -1 && errno == EBADF);
    // A failed size/seek query must leave a nonseekable stream readable.
    int pipe_fd[2];
    assert(pipe(pipe_fd) == 0 && write(pipe_fd[1], bytes.data(), bytes.size()) == 7);
    close(pipe_fd[1]);
    file = fdopen(pipe_fd[0], "rb");
    assert(file);
    {
        StdioInput input;
        input.reset(file);
        uint8_t buffer[8]{};
        assert(StdioInput::seek(&input, 0, AVSEEK_SIZE) == AVERROR(ESPIPE));
        assert(StdioInput::read(&input, buffer, 8) == 7 && buffer[6] == 255);
        assert(StdioInput::read(&input, buffer, 1) == AVERROR_EOF);
    }
    // Invalid read access is an I/O error, not clean EOF.
    const int write_fd = open("/dev/null", O_WRONLY);
    assert(write_fd >= 0);
    file = fdopen(write_fd, "wb");
    assert(file);
    {
        StdioInput input;
        input.reset(file);
        uint8_t byte = 0;
        const int rc = StdioInput::read(&input, &byte, 1);
        assert(rc < 0 && rc != AVERROR_EOF);
        assert(StdioInput::read(&input, &byte, 1) == rc);
    }
#endif
    std::puts("PASS stdio AVIO: short reads/EOF, size/cursor preservation, seek modes/flags, 64-bit offsets, errors, ownership");
}
