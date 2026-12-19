//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io: a growth of read_all's plain memory the system refuses ends the
// program (os::memory_refused). The refusal is this program's realloc,
// which reaches only a library linked into the program: in a shared build
// the library's calls bind to the system's realloc (macOS's two-level
// namespace) and this definition, called by nothing of the program, is not
// even linked in. So this source is a white-box one there
// (tests/CMakeLists.txt: sgcl_white_box_sources), in tests_io_white_box
// with the static library, and stays in tests_io in a static build.
#include <tests/types.h>

#include <atomic>
#include <cstdio>
#include <cstring>

// A realloc the test can make fail: the calls of a library linked into this
// binary (and the binary's own) go to this definition, which passes them to
// the system's until refuse_realloc is set. Only where the binary may define
// it: macOS (a static library's calls bind to the program's symbol) without
// a sanitizer, which replaces the allocator itself.
#if defined(__APPLE__) && defined(__has_feature)
#if !__has_feature(address_sanitizer) && !__has_feature(thread_sanitizer)
#define SGCL_TEST_REFUSED_REALLOC 1
#endif
#endif
#if defined(SGCL_TEST_REFUSED_REALLOC)
#include <dlfcn.h>

namespace {
    std::atomic<bool> refuse_realloc = {false};
}

extern "C" void* realloc(void* p, size_t n) {
    using Fn = void* (*)(void*, size_t);
    static const Fn system = reinterpret_cast<Fn>(dlsym(RTLD_NEXT, "realloc"));
    if (refuse_realloc.load(std::memory_order_relaxed)) {
        return nullptr;
    }
    return system(p, n);
}
#endif

namespace {
    namespace io = sgcl::io;
}

// A growth the system refuses half-way through the reads ends the program
// with one line naming it, as running out of managed memory does. The
// stream ends after 64 MB: where the refusal does not reach read_all (the
// shared library's own realloc: the stage close of 1103, a child that grew
// for 48 s until it was killed, with no line), the child reads to that end
// and lives, a failure of the death test in a second
TEST(IoHeap_Tests, GatheringRefusedHalfWayEnds) {
#if !defined(SGCL_TEST_REFUSED_REALLOC)
    GTEST_SKIP() << "realloc can be refused only on macOS without a sanitizer";
#else
    GTEST_FLAG_SET(death_test_style, "threadsafe");   // a forked child may not allocate managed memory (os.h)
    struct Refusing {
    public:
        using families = sgcl::families<io::family::reader>;

        size_t done = 0;

        // the first block is given, then the system refuses the second;
        // the end of the stream at 64 MB
        expected<size_t, io::error> read(span<byte> out) noexcept {
            if (done >= (size_t(64) << 20)) {
                return size_t(0);
            }
            if (done) {
                refuse_realloc = true;
            }
            std::memset(out.data(), 'x', out.size());
            done += out.size();
            return out.size();
        }
    };
    EXPECT_DEATH({
        sgcl::tracked_ptr<Refusing> r = make_tracked<Refusing>();
        auto v = io::read_all(r);
        std::fprintf(stderr, "read %zu bytes\n", v ? v->size() : 0);
    }, "sgcl: out of memory: a buffer of gathered bytes of [0-9]+ bytes was refused");
#endif
}
