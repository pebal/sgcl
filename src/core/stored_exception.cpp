//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/core/detail/stored_exception.h (fix-x X1); expected.h for bad_expected_access
#include <sgcl/core/detail/stored_exception.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>

#include <exception>
#include <utility>

namespace sgcl::inline v1::detail {
    StoredException& StoredException::_set(std::exception_ptr e) noexcept {
        _p = nullptr;
        if (!e) {
            return *this;
        }
        try {
            std::rethrow_exception(e);
        } catch (const bad_expected_access<void>& b) {
            if (auto stored = b._stored()) {
                _p = std::move(stored);
                return *this;
            }
        } catch (...) {
        }
        _p = make_tracked<StoredPlain>(std::move(e));
        return *this;
    }
}
