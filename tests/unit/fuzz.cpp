#include "fuzz.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <fstream>
#include <mutex>
#include <new>
#include <random>
#include <thread>

#if defined(_MSC_VER)
#include <malloc.h>
#endif
#if defined(_WIN32)
#include <windows.h>
#endif
#if defined(__SANITIZE_ADDRESS__)
#include <sanitizer/asan_interface.h>
#endif

// The allocation limit is enforced by replacing the global allocation
// functions of the test executable. Outside a fuzzed call the limit is off and
// the functions behave like the default ones; they stay on malloc and free, so
// memory allocated by a library built against the default functions may still
// be released here and the other way round.
namespace {

thread_local th::u64 t_allocationLimit = 0; // 0 while no fuzzed call runs on this thread
thread_local th::u64 t_refusedAllocation = 0;

bool refuse(std::size_t size)
{
    if (t_allocationLimit != 0 && size > t_allocationLimit) {
        t_refusedAllocation = std::max<th::u64>(t_refusedAllocation, size);
        return true;
    }
    return false;
}

void* allocate(std::size_t size)
{
    if (refuse(size)) {
        throw std::bad_alloc();
    }
    for (;;) {
        if (void* p = std::malloc(size == 0 ? 1 : size)) {
            return p;
        }
        std::new_handler handler = std::get_new_handler();
        if (handler == nullptr) {
            throw std::bad_alloc();
        }
        handler();
    }
}

void* allocateAligned(std::size_t size, std::align_val_t alignment)
{
    if (refuse(size)) {
        throw std::bad_alloc();
    }
    const auto align = static_cast<std::size_t>(alignment);
    for (;;) {
#if defined(_MSC_VER)
        void* p = _aligned_malloc(size == 0 ? 1 : size, align);
#else
        void* p = std::aligned_alloc(align, ((size == 0 ? 1 : size) + align - 1) / align * align);
#endif
        if (p != nullptr) {
            return p;
        }
        std::new_handler handler = std::get_new_handler();
        if (handler == nullptr) {
            throw std::bad_alloc();
        }
        handler();
    }
}

void releaseAligned(void* p) noexcept
{
#if defined(_MSC_VER)
    _aligned_free(p);
#else
    std::free(p);
#endif
}

} // namespace

void* operator new(std::size_t size)
{
    return allocate(size);
}

void* operator new[](std::size_t size)
{
    return allocate(size);
}

void* operator new(std::size_t size, const std::nothrow_t&) noexcept
{
    try {
        return allocate(size);
    } catch (...) {
        return nullptr;
    }
}

void* operator new[](std::size_t size, const std::nothrow_t&) noexcept
{
    try {
        return allocate(size);
    } catch (...) {
        return nullptr;
    }
}

void* operator new(std::size_t size, std::align_val_t alignment)
{
    return allocateAligned(size, alignment);
}

void* operator new[](std::size_t size, std::align_val_t alignment)
{
    return allocateAligned(size, alignment);
}

void* operator new(std::size_t size, std::align_val_t alignment, const std::nothrow_t&) noexcept
{
    try {
        return allocateAligned(size, alignment);
    } catch (...) {
        return nullptr;
    }
}

void* operator new[](std::size_t size, std::align_val_t alignment, const std::nothrow_t&) noexcept
{
    try {
        return allocateAligned(size, alignment);
    } catch (...) {
        return nullptr;
    }
}

void operator delete(void* p) noexcept
{
    std::free(p);
}

void operator delete[](void* p) noexcept
{
    std::free(p);
}

void operator delete(void* p, std::size_t) noexcept
{
    std::free(p);
}

void operator delete[](void* p, std::size_t) noexcept
{
    std::free(p);
}

void operator delete(void* p, const std::nothrow_t&) noexcept
{
    std::free(p);
}

void operator delete[](void* p, const std::nothrow_t&) noexcept
{
    std::free(p);
}

void operator delete(void* p, std::align_val_t) noexcept
{
    releaseAligned(p);
}

void operator delete[](void* p, std::align_val_t) noexcept
{
    releaseAligned(p);
}

void operator delete(void* p, std::size_t, std::align_val_t) noexcept
{
    releaseAligned(p);
}

void operator delete[](void* p, std::size_t, std::align_val_t) noexcept
{
    releaseAligned(p);
}

void operator delete(void* p, std::align_val_t, const std::nothrow_t&) noexcept
{
    releaseAligned(p);
}

void operator delete[](void* p, std::align_val_t, const std::nothrow_t&) noexcept
{
    releaseAligned(p);
}

namespace th::fuzz {

namespace {

using Clock = std::chrono::steady_clock;

#if defined(_WIN32)
constexpr DWORD kHeapCorruption = 0xC0000374; // STATUS_HEAP_CORRUPTION, which windows.h leaves out
#endif

double secondsSince(Clock::time_point start)
{
    return std::chrono::duration<double>(Clock::now() - start).count();
}

std::filesystem::path failureFolder()
{
    return std::filesystem::temp_directory_path() / "th_fuzz";
}

/// Writes an input that failed next to the others, under a name made of the
/// target, the seed and the mutation.
std::filesystem::path saveInput(const std::string& label, ByteSpan input)
{
    std::string name;
    for (const char c : label) {
        const bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
        name += plain ? c : '_';
    }
    if (name.size() > 120) {
        name.resize(120);
    }
    std::error_code ec;
    std::filesystem::create_directories(failureFolder(), ec);
    const std::filesystem::path path = failureFolder() / (name + ".bin");
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(input.data()), static_cast<std::streamsize>(input.size()));
    return path;
}

/// Watches the input being run. It stops the process when one input runs for
/// longer than kHangSeconds, since a loop that never ends cannot be left from
/// inside the call, and it saves the input that crashes the process before
/// the crash takes it down; either way the input is on disk to reproduce.
class Watchdog
{
public:
    static Watchdog& instance()
    {
        static Watchdog watchdog;
        return watchdog;
    }

    void arm(const std::string& label, ByteSpan input)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_label = label;
        m_input = input;
        m_start = Clock::now();
        m_threadId = std::this_thread::get_id();
        m_armed = true;
    }

    void disarm()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_armed = false;
    }

    /// Called on the crashing thread before the process goes down. The lock
    /// is only tried: the crash may come while the watching thread holds it.
    void crashed(const std::string& what)
    {
        const bool locked = m_mutex.try_lock();
        if (m_armed && !m_crashSaved && m_threadId == std::this_thread::get_id()) {
            m_crashSaved = true;
            const std::filesystem::path saved = saveInput(m_label, m_input);
            std::fprintf(stderr, "fuzz: %s crashed (%s); the input is %s\n", m_label.c_str(), what.c_str(),
                         saved.string().c_str());
            std::fflush(stderr);
        }
        if (locked) {
            m_mutex.unlock();
        }
    }

    Watchdog(const Watchdog&) = delete;
    Watchdog& operator=(const Watchdog&) = delete;

private:
    Watchdog() : m_thread([this] { watch(); })
    {
#if defined(_WIN32)
        m_handler = AddVectoredExceptionHandler(1, &Watchdog::onException);
#endif
#if defined(__SANITIZE_ADDRESS__)
        // the address sanitizer ends the process without an exception
        __asan_set_death_callback([] { instance().crashed("address sanitizer report"); });
#endif
    }

    ~Watchdog()
    {
#if defined(_WIN32)
        if (m_handler != nullptr) {
            RemoveVectoredExceptionHandler(m_handler);
        }
#endif
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_stop = true;
        }
        m_wake.notify_all();
        m_thread.join();
    }

#if defined(_WIN32)
    static LONG WINAPI onException(EXCEPTION_POINTERS* info)
    {
        const DWORD code = info->ExceptionRecord->ExceptionCode;
        switch (code) {
        case EXCEPTION_ACCESS_VIOLATION:
        case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:
        case EXCEPTION_ILLEGAL_INSTRUCTION:
        case EXCEPTION_INT_DIVIDE_BY_ZERO:
        case EXCEPTION_STACK_OVERFLOW:
        case kHeapCorruption: {
            char text[32];
            std::snprintf(text, sizeof(text), "exception 0x%08lX", code);
            instance().crashed(text);
            break;
        }
        default: break;
        }
        return EXCEPTION_CONTINUE_SEARCH;
    }
#endif

    void watch()
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        while (!m_stop) {
            m_wake.wait_for(lock, std::chrono::milliseconds(250));
            if (m_armed && secondsSince(m_start) > kHangSeconds) {
                const std::filesystem::path saved = saveInput(m_label, m_input);
                std::fprintf(stderr, "fuzz: %s ran for more than %.0f s; the input is %s\n", m_label.c_str(),
                             kHangSeconds, saved.string().c_str());
                std::fflush(stderr);
                std::_Exit(3);
            }
        }
    }

    std::mutex m_mutex;
    std::condition_variable m_wake;
    std::string m_label;
    ByteSpan m_input;
    Clock::time_point m_start;
    std::thread::id m_threadId;
    bool m_armed = false;
    bool m_crashSaved = false;
    bool m_stop = false;
#if defined(_WIN32)
    void* m_handler = nullptr;
#endif
    std::thread m_thread;
};

std::string runChecked(const Target& target, ByteSpan input, const std::string& label, double& seconds)
{
    Watchdog::instance().arm(label, input);
    std::string what;
    t_refusedAllocation = 0;
    t_allocationLimit = allocationLimit(input.size());
    const Clock::time_point start = Clock::now();
    try {
        target.run(input);
    } catch (const std::bad_alloc&) {
        what = "allocation failed";
    } catch (const std::exception& e) {
        what = std::string("exception: ") + e.what();
    } catch (...) {
        what = "exception of an unknown type";
    }
    seconds = secondsSince(start);
    t_allocationLimit = 0;
    Watchdog::instance().disarm();
    if (t_refusedAllocation != 0) {
        what = "allocation of " + std::to_string(t_refusedAllocation) + " bytes for an input of " +
               std::to_string(input.size()) + " bytes" + (what.empty() ? std::string() : " (" + what + ")");
    } else if (what.empty() && seconds > kInputSeconds) {
        what = "took " + std::to_string(seconds) + " s";
    }
    return what;
}

/// Values a length or a count is replaced with, beside the ones derived from
/// the value itself.
constexpr std::array<u32, 6> kLengthValues{0u, 0xFFFFFFFFu, 0x80000000u, 0x7FFFFFFFu, 0xFFFFFFFEu, 0x00010000u};

constexpr std::array<u8, 6> kByteValues{0x00, 0xFF, 0x7F, 0x80, 0x01, 0xFE};

} // namespace

u64 allocationLimit(u64 size)
{
    return 64 * size + (u64{1} << 20);
}

void forEachMutation(const Bytes& seed, const Plan& plan, u64 rngSeed,
                     const std::function<void(const Bytes&, const std::string&)>& visit)
{
    std::mt19937_64 rng(rngSeed);
    const u64 size = seed.size();
    if (size == 0) {
        return;
    }

    // cuts spread over the whole seed, each moved by a random amount inside
    // its share, the first one at zero
    for (size_t i = 0; i < plan.truncations; ++i) {
        const u64 share = std::max<u64>(1, size / std::max<size_t>(1, plan.truncations));
        u64 at = std::min<u64>(size - 1, size * i / plan.truncations + (i == 0 ? 0 : rng() % share));
        Bytes input(seed.begin(), seed.begin() + static_cast<std::ptrdiff_t>(at));
        visit(input, "cut at " + std::to_string(at));
    }

    for (size_t i = 0; i < plan.corruptions; ++i) {
        Bytes input = seed;
        const u64 count = 1 + rng() % 8;
        std::string what = "bytes";
        for (u64 k = 0; k < count; ++k) {
            const u64 at = rng() % size;
            const u64 pick = rng();
            input[at] = pick % 2 == 0 ? static_cast<u8>(pick >> 8) : kByteValues[(pick >> 8) % kByteValues.size()];
            what += " " + std::to_string(at) + "=" + std::to_string(input[at]);
        }
        visit(input, what);
    }

    if (plan.lengths > 0 && size >= 4) {
        // a 32 bit value no larger than what is left of the file could be a
        // length, a count or an offset
        std::vector<u32> candidates;
        for (u64 at = 0; at + 4 <= size; ++at) {
            u32 value = 0;
            std::memcpy(&value, seed.data() + at, 4);
            if (value != 0 && value <= size - at) {
                candidates.push_back(static_cast<u32>(at));
            }
        }
        for (size_t i = 0; i < plan.lengths; ++i) {
            const u64 at = candidates.empty() ? rng() % (size - 3) : candidates[rng() % candidates.size()];
            u32 old = 0;
            std::memcpy(&old, seed.data() + at, 4);
            const u64 pick = rng() % (kLengthValues.size() + 3);
            u32 value = 0;
            if (pick < kLengthValues.size()) {
                value = kLengthValues[pick];
            } else if (pick == kLengthValues.size()) {
                value = old + 1;
            } else if (pick == kLengthValues.size() + 1) {
                value = old * 16 + 15;
            } else {
                value = static_cast<u32>(size);
            }
            Bytes input = seed;
            std::memcpy(input.data() + at, &value, 4);
            visit(input,
                  "length at " + std::to_string(at) + ": " + std::to_string(old) + " to " + std::to_string(value));
        }
    }

    if (size >= 4) {
        for (size_t i = 0; i < plan.swaps; ++i) {
            // blocks of up to a quarter of the seed, short ones more often
            const u64 longest = std::max<u64>(1, size / 4);
            const u64 length = 1 + (rng() % 2 == 0 ? rng() % std::min<u64>(longest, 64) : rng() % longest);
            const u64 first = rng() % (size - 2 * length + 1);
            const u64 second = first + length + rng() % (size - first - 2 * length + 1);
            Bytes input = seed;
            std::swap_ranges(input.begin() + static_cast<std::ptrdiff_t>(first),
                             input.begin() + static_cast<std::ptrdiff_t>(first + length),
                             input.begin() + static_cast<std::ptrdiff_t>(second));
            visit(input,
                  "swap " + std::to_string(length) + " at " + std::to_string(first) + " and " + std::to_string(second));
        }
    }
}

Report run(const Target& target, const std::vector<Seed>& seeds, const Plan& plan, u64 rngSeed)
{
    Report report;
    const Clock::time_point start = Clock::now();
    for (size_t s = 0; s < seeds.size(); ++s) {
        const Seed& seed = seeds[s];
        const auto check = [&](const Bytes& input, const std::string& mutation) {
            const std::string label = target.name + " / " + seed.name + " / " + mutation;
            double seconds = 0.0;
            const std::string what = runChecked(target, input, label, seconds);
            ++report.inputs;
            if (seconds > report.slowest) {
                report.slowest = seconds;
                report.slowestInput = label;
            }
            if (!what.empty()) {
                report.failures.push_back(Failure{label, what, saveInput(label, input)});
            }
        };
        check(seed.bytes, "as is");
        forEachMutation(seed.bytes, plan, rngSeed + 0x9E3779B97F4A7C15ull * (s + 1), check);
    }
    report.seconds = secondsSince(start);
    return report;
}

std::string runOne(const Target& target, ByteSpan input)
{
    double seconds = 0.0;
    return runChecked(target, input, target.name + " / single input", seconds);
}

} // namespace th::fuzz
