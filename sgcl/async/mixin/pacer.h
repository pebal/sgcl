//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

namespace sgcl::inline v1::async {
    namespace detail {
        struct PaceState;   // src/async/debounce_state.h (the library's alone)

        // The two looks the members share, compiled once (src/async/debounce.cpp)
        SGCL_API bool pace_pending(const PaceState& s) noexcept;

        SGCL_API void pace_cancel(PaceState& s) noexcept;
    }

    namespace mixin {
        // The provider of a call paced on the module's clock
        // (family::pacer: debounce, throttle): D's call, operator(), puts
        // the function off (a debounce, until the calls stop coming) or
        // thins it (a throttle, to one a period); what it carries is the
        // look and the drop of the call that waits, the same for both:
        // pending() and cancel(), over D's state, which D gives the
        // provider alone through a private _pace_state() (the library's
        // state: a program's pacer gives its own pending and cancel). In
        // the form of MIXINS.md §6: D is the final class, reached by
        // self(); a public default constructor, a protected copy
        template<class D>
        class pacer {
        public:
            pacer() noexcept = default;

            // Whether a call waits for its time: a debounce's call pending,
            // a throttle's trailing call (false once the token is stopped)
            bool pending() const noexcept {
                return detail::pace_pending(*self()._pace_state());
            }

            // The call that waits dropped
            void cancel() const noexcept {
                detail::pace_cancel(*self()._pace_state());
            }

        protected:
            pacer(const pacer&) noexcept = default;
            pacer& operator=(const pacer&) noexcept = default;

        private:
            const D& self() const noexcept {
                return static_cast<const D&>(*this);
            }
        };
    }
}
