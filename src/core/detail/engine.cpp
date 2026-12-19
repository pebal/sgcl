//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// One engine per process: the claim of a copy of the engine (engine.h)
#include <src/core/detail/engine.h>
#include <sgcl/core/detail/os.h>   // SGCL_ASAN, SGCL_COLD

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <random>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cwchar>
#else
#include <dlfcn.h>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace sgcl::inline v1::detail {
    namespace {
        // What a copy's marker points at: written before the marker, kept
        // for the life of the process
        struct EngineIdentity {
            uint64_t magic;
            uint64_t nonce[2];   // random: memory that holds the same address after an exec is not this
        };

        constexpr uint64_t EngineIdentityMagic = 0x5347434C454E4731ull;   // "SGCLENG1"

        // This copy's identity: a static of the library, one per copy of the
        // engine (hidden in a static library linked into an image, one for
        // the process in the shared library)
        constinit EngineIdentity this_engine_identity = {};

        // The path of the image holding `p`, or a description when the
        // system gives none. Cold: the message of two engines
        const char* engine_image_path(const void* p, char* buffer, size_t size) noexcept {
#if defined(_WIN32)
            HMODULE module = nullptr;
            if (::GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)p, &module)
                && ::GetModuleFileNameA(module, buffer, (DWORD)size) > 0) {
                buffer[size - 1] = 0;
                return buffer;
            }
#else
            (void)buffer;
            (void)size;
            Dl_info info;
            if (::dladdr(p, &info) && info.dli_fname && *info.dli_fname) {
                return info.dli_fname;
            }
#endif
            return "an image of this program";
        }

        [[noreturn]] SGCL_COLD void second_engine(const void* other) noexcept {
            char mine_buffer[1024];
            char other_buffer[1024];
            std::fprintf(stderr,
                         "[sgcl] two copies of sgcl's engine in one process: %s and %s (first) each hold one, with a heap and a "
                         "collector of its own; when more than one image of a process (the program and a dynamic library) uses "
                         "sgcl, every one of them must link sgcl as one shared library (CMake: -DSGCL_SHARED=ON)\n",
                         engine_image_path(&this_engine_identity, mine_buffer, sizeof mine_buffer),
                         engine_image_path(other, other_buffer, sizeof other_buffer));
            std::fflush(stderr);
            std::terminate();
        }

        // The marker's text for this copy's identity
        void engine_marker_text(char* text, size_t size) noexcept {
            std::snprintf(text, size, "1:%llx:%llx:%llx", (unsigned long long)(uintptr_t)&this_engine_identity,
                          (unsigned long long)this_engine_identity.nonce[0], (unsigned long long)this_engine_identity.nonce[1]);
        }
    }

    bool parse_engine_marker(const char* text, EngineMarker& m) noexcept {
        if (!text || std::strncmp(text, "1:", 2)) {
            return false;   // none, or a marker of another format
        }
        const char* p = text + 2;
        uint64_t* fields[] = {&m.address, &m.nonce[0], &m.nonce[1]};
        for (size_t i = 0; i < 3; ++i) {
            char* end = nullptr;
            *fields[i] = std::strtoull(p, &end, 16);
            // a field added later goes at the end: a marker with more is read by its first three
            if (end == p || (i < 2 ? *end != ':' : *end != 0 && *end != ':')) {
                return false;
            }
            p = end + 1;
        }
        return true;
    }

    // Read back at its address in a way that fails instead of faulting
    // where the process cannot read (after an exec the address may be
    // anything). POSIX: through a pipe, since write(2) from such an address
    // fails with EFAULT; with no pipe (no descriptor left) the answer is
    // no, a marker this process cannot check taken for an old one. Windows:
    // ReadProcessMemory on the process itself, which fails on memory it
    // cannot read.
    bool engine_alive(const EngineMarker& m) noexcept {
        if (m.address == 0) {
            return false;
        }
#if defined(SGCL_ASAN)
        // the sanitizer checks the bytes write(2) took: an address it holds
        // poisoned (a redzone, a freed block) is no identity
        if (__asan_region_is_poisoned((void*)(uintptr_t)m.address, sizeof(EngineIdentity))) {
            return false;
        }
#endif
        EngineIdentity copy = {};
        bool read = false;
#if defined(_WIN32)
        SIZE_T n = 0;
        read = ::ReadProcessMemory(::GetCurrentProcess(), (LPCVOID)(uintptr_t)m.address, &copy, sizeof copy, &n) && n == sizeof copy;
#else
        int fd[2];
        if (::pipe(fd) != 0) {
            return false;
        }
        ::fcntl(fd[0], F_SETFD, FD_CLOEXEC);
        ::fcntl(fd[1], F_SETFD, FD_CLOEXEC);
        read = ::write(fd[1], (const void*)(uintptr_t)m.address, sizeof copy) == (ssize_t)sizeof copy
               && ::read(fd[0], &copy, sizeof copy) == (ssize_t)sizeof copy;
        ::close(fd[0]);
        ::close(fd[1]);
#endif
        return read && copy.magic == EngineIdentityMagic && copy.nonce[0] == m.nonce[0] && copy.nonce[1] == m.nonce[1];
    }

    const void* engine_identity() noexcept {
        return this_engine_identity.magic == EngineIdentityMagic ? &this_engine_identity : nullptr;
    }

    void engine_claim() noexcept {
        if (this_engine_identity.magic == EngineIdentityMagic) {
            return;   // claimed already (at the load, or by the heap)
        }
        // The nonce made before any lock is taken: a source of entropy may
        // load a library or block
        uint64_t nonce[2] = {0, 0};
        try {
            std::random_device device;
            nonce[0] = (uint64_t(device()) << 32) ^ device();
            nonce[1] = (uint64_t(device()) << 32) ^ device();
        } catch (...) {   // no source of entropy: the clocks and the addresses
            nonce[0] = uint64_t(std::chrono::steady_clock::now().time_since_epoch().count()) ^ uint64_t((uintptr_t)&this_engine_identity);
            nonce[1] = uint64_t(std::chrono::system_clock::now().time_since_epoch().count()) ^ uint64_t((uintptr_t)&nonce);
        }
        nonce[1] |= 1;   // never all zero
        EngineMarker m;
        bool marked = false;
        char text[128];
#if defined(_WIN32)
        // The process's environment block, under a mutex named after the
        // process: two copies claiming at once see each other. The mutex
        // lives while a handle of it is open, and each claim closes its own.
        wchar_t name[64];
        std::swprintf(name, sizeof name / sizeof name[0], L"Local\\sgcl-engine-%lu", (unsigned long)::GetCurrentProcessId());
        HANDLE mutex = ::CreateMutexW(nullptr, FALSE, name);
        DWORD waited = mutex ? ::WaitForSingleObject(mutex, 1000) : WAIT_FAILED;   // a second at most: a holder needs microseconds
        const bool locked = waited == WAIT_OBJECT_0 || waited == WAIT_ABANDONED;
        DWORD n = ::GetEnvironmentVariableA(EngineMarkerName, text, sizeof text);
        marked = n > 0 && n < sizeof text && parse_engine_marker(text, m);
#else
        // The environment under the lock of stderr (flockfile: a lock of the
        // C library, one per process whatever each image links), so that
        // of two copies claiming at once the second sees the first
        ::flockfile(stderr);
        marked = parse_engine_marker(std::getenv(EngineMarkerName), m);
#endif
        if (marked && m.address != (uint64_t)(uintptr_t)&this_engine_identity && engine_alive(m)) {
#if defined(_WIN32)
            if (locked) {
                ::ReleaseMutex(mutex);
            }
            if (mutex) {
                ::CloseHandle(mutex);
            }
#else
            ::funlockfile(stderr);
#endif
            second_engine((const void*)(uintptr_t)m.address);
        }
        this_engine_identity.nonce[0] = nonce[0];
        this_engine_identity.nonce[1] = nonce[1];
        this_engine_identity.magic = EngineIdentityMagic;
        engine_marker_text(text, sizeof text);
#if defined(_WIN32)
        ::SetEnvironmentVariableA(EngineMarkerName, text);
        if (locked) {
            ::ReleaseMutex(mutex);
        }
        if (mutex) {
            ::CloseHandle(mutex);
        }
#else
        ::setenv(EngineMarkerName, text, 1);
        ::funlockfile(stderr);
#endif
    }

    namespace {
        // The claim at the load of the image holding this copy: before any
        // allocation of the image's code (but one in a static initializer
        // run before this one, which claims through the heap's build)
        struct EngineClaimAtLoad {
            EngineClaimAtLoad() noexcept {
                engine_claim();
            }
        };

        EngineClaimAtLoad engine_claim_at_load;
    }
}
