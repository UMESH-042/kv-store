// Optional Linux diagnostic. Link with -Wl,--wrap=fsync to time the real call.
// Keep the return value and errno intact. Use only for a separate profiling run.
#include <cerrno>
#include <chrono>
#include <cstdio>

extern "C" int __real_fsync(int);
extern "C" int __wrap_fsync(int fd) {
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    const int result = __real_fsync(fd);
    const int saved = errno;
    const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
        Clock::now() - start).count();
    std::fprintf(stderr, "fsync_ns=%lld\n", static_cast<long long>(ns));
    errno = saved;
    return result;
}
