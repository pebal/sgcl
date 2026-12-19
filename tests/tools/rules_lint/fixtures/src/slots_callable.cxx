// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): E7's unseen callables (fix round 1 of package 1481,
// D1). A call whose target the unit cannot see (sgcl::function, std::function, a pointer, a virtual of a class that
// is not final) puts the opaque mark in its function's summary; a capture around a call that reaches it holds any
// exception, so its rethrow passes a handler of std::system_error (a row), and a catch of all takes it (none). A
// callable whose body the unit holds and a virtual of a final class are followed. And the library's StoredException
// assigned from a capture and converted where it is rethrown (D5), both ways. Each line with an "expect:"
// comment says what the lint must find on it; a line without one must give nothing.
#include <sgcl/core/detail/stored_exception.h>

#include <exception>
#include <functional>
#include <stdexcept>
#include <utility>
#include <system_error>

namespace sgcl::fixture_callable {
    int refused(int x) {
        if (x < 0) throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again));
        return x;
    }
    int other(int x) {
        if (x > 100) throw std::runtime_error("other");
        return x;
    }

    // sgcl::function's shape (sgcl/core/function.h, which the fixtures' run reads as outside its tree): a call
    // through the invoker its storage keeps, after the precondition's test
    template<class Sig>
    class function;
    template<class R, class... Args>
    class function<R(Args...)> {
    public:
        explicit operator bool() const noexcept { return _invoke != nullptr; }
        R operator()(Args... a) const {
            if (!_invoke) throw std::bad_function_call();
            return _invoke(nullptr, std::forward<Args>(a)...);
        }

    private:
        R (*_invoke)(const void*, Args&&...) = nullptr;
    };

    // the barrier's completion (src/async/barrier_state.h): a capture around a call of the library's function
    struct Completion {
        function<void()> completion;
        void complete() {
            std::exception_ptr error;
            if (completion) {
                try {
                    completion();
                } catch (...) {
                    error = std::current_exception();
                }
            }
            if (error) std::rethrow_exception(error);
        }
    };
    int completed(Completion& c) noexcept {
        try {
            c.complete();  // expect: E7: what the program's callable throws, any exception
        } catch (const std::system_error&) {
            return 0;
        }
        return 1;
    }
    int completed_all(Completion& c) noexcept {
        try {
            c.complete();
        } catch (...) {
            return 0;
        }
        return 1;
    }

    // a callable whose body the unit holds: followed, its std::system_error taken by the handler
    struct Known {
        void operator()() const { (void)refused(-1); }
    };
    struct KnownCompletion {
        Known completion;
        void complete() {
            std::exception_ptr error;
            try {
                completion();
            } catch (...) {
                error = std::current_exception();
            }
            if (error) std::rethrow_exception(error);
        }
    };
    int completed_known(KnownCompletion& c) noexcept {
        try {
            c.complete();
        } catch (const std::system_error&) {
            return 0;
        }
        return 1;
    }

    // a call through a pointer member, inside a library type's own call
    struct Hook {
        void (*fn)() = nullptr;
        void operator()() const { fn(); }
    };
    void run_hook(const Hook& h) {
        std::exception_ptr error;
        try {
            h();
        } catch (...) {
            error = std::current_exception();
        }
        if (error) std::rethrow_exception(error);
    }
    int hooked(const Hook& h) noexcept {
        try {
            run_hook(h);  // expect: E7: a call through a pointer member, any exception
        } catch (const std::system_error&) {
            return 0;
        }
        return 1;
    }

    // std::function's call
    void run_std(const std::function<void()>& f) {
        std::exception_ptr error;
        try {
            f();
        } catch (...) {
            error = std::current_exception();
        }
        if (error) std::rethrow_exception(error);
    }
    int std_called(const std::function<void()>& f) noexcept {
        try {
            run_std(f);  // expect: E7: std::function's target, any exception
        } catch (const std::system_error&) {
            return 0;
        }
        return 1;
    }

    // a virtual of a class that is not final, and the same of a final class (resolved, followed)
    struct Step {
        virtual ~Step() = default;
        virtual void go() { (void)refused(-1); }
    };
    struct FinalStep final : Step {
        void go() override { (void)refused(-1); }
    };
    void run_step(Step& s) {
        std::exception_ptr error;
        try {
            s.go();
        } catch (...) {
            error = std::current_exception();
        }
        if (error) std::rethrow_exception(error);
    }
    void run_final_step(FinalStep& s) {
        std::exception_ptr error;
        try {
            s.go();
        } catch (...) {
            error = std::current_exception();
        }
        if (error) std::rethrow_exception(error);
    }
    int stepped(Step& s) noexcept {
        try {
            run_step(s);  // expect: E7: a virtual the object's class may override, any exception
        } catch (const std::system_error&) {
            return 0;
        }
        return 1;
    }
    int stepped_final(FinalStep& s) noexcept {
        try {
            run_final_step(s);
        } catch (const std::system_error&) {
            return 0;
        }
        return 1;
    }
    // a pure virtual (package 1506): no unit holds a body of it, so its call is the unseen target alone (D1), no row
    // of "no unit holds the body"; a capture around it holds any exception as around the virtual above
    struct PureStep {
        virtual ~PureStep() = default;
        virtual void go() = 0;
    };
    int stepped_pure(PureStep& s) noexcept {
        try {
            s.go();  // expect: none: a pure virtual, read as the unseen callable it is
        } catch (const std::system_error&) {
            return 0;
        }
        return 1;
    }
    // the same call reached through a function of the unit: its dependency keeps the flag on the way (the tree's
    // shape: response.cpp's end_body_use through the inline Body::abandon)
    void step_pure(PureStep& s) {
        s.go();
    }
    int stepped_pure_through(PureStep& s) noexcept {
        try {
            step_pure(s);  // expect: none: a pure virtual reached through a function of the unit
        } catch (const std::system_error&) {
            return 0;
        }
        return 1;
    }
    void run_pure_step(PureStep& s) {
        std::exception_ptr error;
        try {
            s.go();
        } catch (...) {
            error = std::current_exception();
        }
        if (error) std::rethrow_exception(error);
    }
    int stepped_pure_captured(PureStep& s) noexcept {
        try {
            run_pure_step(s);  // expect: E7: the capture of an unseen callable, any exception
        } catch (const std::system_error&) {
            return 0;
        }
        return 1;
    }

    // D5: the library's StoredException, assigned and converted where it is rethrown
    int stored_other() noexcept {
        sgcl::detail::StoredException kept;
        try {
            (void)other(200);
        } catch (...) {
            kept = std::current_exception();
        }
        try {
            if (kept) std::rethrow_exception(kept);  // expect: E7: std::runtime_error through StoredException
        } catch (const std::system_error&) {
            return 0;
        }
        return 1;
    }
    int stored_system() noexcept {
        sgcl::detail::StoredException kept;
        try {
            (void)refused(-1);
        } catch (...) {
            kept = std::current_exception();
        }
        try {
            if (kept) std::rethrow_exception(kept);
        } catch (const std::system_error&) {
            return 0;
        }
        return 1;
    }
}
