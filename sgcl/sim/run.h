//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/sim/failure.h>
#include <sgcl/sim/options.h>
#include <sgcl/sim/world.h>

#include <sgcl/async/coroutine.h>
#include <sgcl/core/expected.h>

#include <concepts>
#include <cstdint>
#include <string>
#include <type_traits>

namespace sgcl::inline v1::sim {
    namespace detail {
        // A test made a task: the function given to run or explore, called
        // with the world (a pointer to it: it lives on the caller's stack
        // for the whole call)
        using TestCall = async::task<> (*)(void* test, world w);

        template<class R>
        struct TaskValue;

        template<class T>
        struct TaskValue<async::task<T>> {
            using type = T;
        };

        // The error a test returned, as the failure's signature
        SGCL_API void test_returned(const world& w, const std::string& what);

        template<class E>
        std::string error_text(const E& e) {
            if constexpr (requires { e.message(); }) {
                return std::string(e.message());
            } else if constexpr (requires { e.what(); }) {
                return std::string(e.what());
            } else if constexpr (std::is_convertible_v<const E&, std::string>) {
                return std::string(e);
            } else if constexpr (requires { std::string(e.as_string_view()); }) {
                return std::string(e.as_string_view());
            } else {
                return std::string("the test returned an error");
            }
        }

        template<class F>
        async::task<> call_test(void* f, world w) {
            F& test = *static_cast<F*>(f);
            using V = typename TaskValue<std::invoke_result_t<F&, world>>::type;
            if constexpr (std::is_void_v<V>) {
                co_await test(w);
            } else {
                auto r = co_await test(w);
                if (!r) {
                    test_returned(w, error_text(r.error()));
                }
            }
        }

        SGCL_API expected<summary, failure> run_seed(uint64_t seed, TestCall call, void* test, const options& o, const char* scenario);
    }

    // The test run under the seed, from a thread that is not a worker (the
    // test's own): the summary of a run that passed, or its failure. F: a
    // function of a world returning async::task<> or
    // async::task<expected<void, E>> (an error the test returns fails the run)
    template<class F>
    requires std::invocable<F&, world>
    expected<summary, failure> run(uint64_t seed, F test, const options& o = {}) {
        return detail::run_seed(seed, &detail::call_test<F>, &test, o, nullptr);
    }

    // A test registered by name, for explore's worker processes: a
    // constant made at namespace scope, no tracked word
    class scenario {
    public:
        using test_type = async::task<> (*)(world);

        // Links itself into the program's registry. The name is kept as the
        // pointer given, not copied: a literal, or a text that lives as
        // long as the scenario (one made at namespace scope lives to the
        // end of the program)
        SGCL_API scenario(const char* name, test_type test) noexcept;

        scenario(const scenario&) = delete;
        scenario& operator=(const scenario&) = delete;

        SGCL_INLINE_HOT const char* name() const noexcept {
            return _name;
        }

        SGCL_INLINE_HOT test_type test() const noexcept {
            return _test;
        }

    private:
        const char* _name;
        test_type _test;
        const scenario* _next = nullptr;

        friend struct detail::WorldAccess;
    };

    // In main, before anything else: a worker process of explore runs its
    // seeds here and ends; any other process has its command line recorded
    // for explore, and the call returns
    SGCL_API void init(int argc, char** argv);
}
