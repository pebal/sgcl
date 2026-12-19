//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/io/detail/win_watch.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <src/io/detail/win_watch.h>

namespace sgcl::inline v1::io::detail::win {
#if (defined(_WIN32))
    uint8_t watch_ops_of(Dword action) noexcept {
        switch (action) {
            case FileActionAdded: return 1;                 // created
            case FileActionModified: return 2;              // modified
            case FileActionRemoved: return 4;               // removed
            case FileActionRenamedOldName:
            case FileActionRenamedNewName: return 8;        // renamed
        }
        return 0;
    }
#endif
}
