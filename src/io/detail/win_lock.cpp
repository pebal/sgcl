//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/io/detail/win_lock.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <src/io/detail/win_lock.h>

namespace sgcl::inline v1::io::detail::win {
#if (defined(_WIN32))
    Dword lock_range(Handle file, bool exclusive, bool wait, uint64_t offset, uint64_t length) noexcept {
        Overlapped o = {};
        o.offset = Dword(offset & 0xFFFFFFFFu);
        o.offset_high = Dword(offset >> 32);
        const uint64_t n = length ? length : ~uint64_t(0);
        Dword flags = (exclusive ? LockfileExclusiveLock : 0) | (wait ? 0 : LockfileFailImmediately);
        if (!LockFileEx(file, flags, 0, Dword(n & 0xFFFFFFFFu), Dword(n >> 32), reinterpret_cast<::_OVERLAPPED*>(&o))) {
            return GetLastError();
        }
        return 0;
    }

    Dword unlock_range(Handle file, uint64_t offset, uint64_t length) noexcept {
        Overlapped o = {};
        o.offset = Dword(offset & 0xFFFFFFFFu);
        o.offset_high = Dword(offset >> 32);
        const uint64_t n = length ? length : ~uint64_t(0);
        if (!UnlockFileEx(file, 0, Dword(n & 0xFFFFFFFFu), Dword(n >> 32), reinterpret_cast<::_OVERLAPPED*>(&o))) {
            return GetLastError();
        }
        return 0;
    }
#endif
}
