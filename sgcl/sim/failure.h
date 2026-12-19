//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API, SGCL_TYPE_VISIBLE

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/sim/options.h>
#include <sgcl/core/family.h>

#include <cstdint>
#include <exception>
#include <string>
#include <utility>

namespace sgcl::inline v1::sim {
    namespace detail {
        struct FailureState;   // src/sim/world_state.h (the library's alone)
        struct FailureAccess;
    }

    // Why a run failed, with what replays it: a value (a handle of one
    // word to a state nobody changes). A default-constructed one is empty:
    // each of its operations throws std::logic_error at the call
    class SGCL_TYPE_VISIBLE failure {
    public:
        using families = sgcl::families<sgcl::family::error>;
        failure() noexcept = default;

        // One line: the kind, the seed, what failed, the faults, the trace,
        // how to replay
        SGCL_API string message() const;
        SGCL_API failure_kind kind() const;
        SGCL_API uint64_t seed() const;
        SGCL_API const string& scenario() const;           // its name, empty for a function's run
        SGCL_API const string& signature() const;          // what failed: the check's text, the exception's type and what()
        SGCL_API uint64_t step() const;
        SGCL_API duration at() const;                      // the virtual time of the failure
        SGCL_API const vector<string>& faults() const;     // the fault ids that fired; after shrinking, the ones it needs
        SGCL_API const string& trace_path() const;         // the trace written, empty when none was

    private:
        friend struct detail::FailureAccess;

        SGCL_INLINE_HOT explicit failure(tracked_ptr<detail::FailureState> s) noexcept
        : _s(std::move(s)) {
        }

        tracked_ptr<detail::FailureState> _s;
    };

    // What world::check throws when the check is false: the task that made
    // it ends there. The run has recorded the failure already, so a program
    // that catches it changes nothing
    class check_failed : public std::exception {
    public:
        SGCL_API explicit check_failed(const char* what);
        SGCL_API const char* what() const noexcept override;

    private:
        std::string _what;   // plain text: an exception object holds no tracked word
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::sim::failure) == 8);
    static_assert(alignof(sgcl::sim::failure) == 8);
}
#endif
// ABI layout end
