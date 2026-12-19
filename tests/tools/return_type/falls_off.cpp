// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A function that falls off its end without a value stops the build (package 1437): the tree compiles every target
// with -Werror=return-type (CMakeLists.txt). Package 1433's first cut of its fix was a function returning a task
// with no co_ statement, a plain function that returned nothing; clang printed -Wreturn-type as a warning and the
// build passed. The ctest return_type_falls_off builds the object below in the tree's build directory and passes
// when the build stops with the error; return_type_control builds the same source with every function returning
// (RETURN_TYPE_CONTROL) and passes when the build succeeds, so that the first fails for the flag alone.

namespace sgcl_return_type {
    struct task {  // a class result, as async::task<void> is
        void* frame;
    };

#ifdef RETURN_TYPE_CONTROL
    task first_cut() {
        return task{nullptr};
    }
    int sign(int x) {
        if (x > 0) {
            return 1;
        }
        return x < 0 ? -1 : 0;
    }
#else
    task first_cut() {  // no return and no co_ statement: a plain function that returns nothing
    }
    int sign(int x) {
        if (x > 0) {
            return 1;
        }
        if (x < 0) {
            return -1;
        }
    }
#endif

    int use() {
        return sign(2) + (first_cut().frame == nullptr ? 0 : 1);
    }
}
