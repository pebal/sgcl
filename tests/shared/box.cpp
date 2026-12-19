//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// box<T> of a T that another image of the program made (ctests shared_box and
// shared_box_sliced, DESIGN 904, 908): the check of a build with assertions
// that a box does not slice a derived object compares types by same_type,
// never by typeid's ==, which in a shared build tells the typeinfo of the
// image that made the object (shared/box_image.cpp, hidden visibility) from
// the program's own of the very same type. Without an argument (shared_box):
// a whole BoxShape the image made is no derived object (== took it for one,
// and the assertion "box<T> would slice a derived object" ended the program).
// With `sliced` (shared_box_sliced): a non-polymorphic BoxDerived the image
// made by make_tracked, boxed as box<BoxBase>, is one, which only the type the
// library recorded for the object tells (detail::sliced_in_heap): its base,
// the image's BoxBase, is the program's BoxBase only by same_type, so by ==
// the slicing went through unreported. The assertion's abort is the expected
// end there: a handler of SIGABRT, armed only around that box's
// construction, prints `ok` and exits with 0; a box made prints `FAILED`
// (the ctest passes on the assertion's text and fails on `FAILED`).
// The check is compiled in this file whatever the build's configuration:
// NDEBUG is undefined before the first include, and nothing of the library's
// layout or link marker depends on it. Linked with the shared library in both
// configurations, as shared_exceptions; the program fails when the case fails.
#undef NDEBUG

#include <tests/shared/box_shape.h>
#include <sgcl/core.h>

#include <csignal>
#include <cstdio>
#include <cstring>
#include <unistd.h>

namespace {
    volatile std::sig_atomic_t in_sliced_box = 0;

    // The assertion's abort inside the sliced box's construction: the
    // expected end. Any other abort stays a failure
    extern "C" void on_abort(int) {
        const char* line = in_sliced_box ? "ok\n" : "FAILED: aborted outside the sliced box\n";
        (void)!::write(1, line, std::strlen(line));
        ::_exit(in_sliced_box ? 0 : 1);
    }

    int sliced() {
        sgcl::tracked_ptr<BoxBase> made = box_image_derived();
        std::signal(SIGABRT, on_abort);
        in_sliced_box = 1;
        sgcl::box<BoxBase> held(*made);   // the check ends the program here
        in_sliced_box = 0;
        std::printf("FAILED: box<BoxBase> of a BoxDerived the image made was not refused (side %d)\n", held->side);
        return 1;
    }
}

int main(int argc, char** argv) {
    if (argc > 1 && std::strcmp(argv[1], "sliced") == 0) {
        return sliced();
    }
    const BoxShape& made = *box_image_shape();
    sgcl::box<BoxShape> held(made);   // the check runs here
    bool ok = held->side == 3 && held->sides() == 4;
    std::printf("%s\n", ok ? "ok" : "FAILED");
    return ok ? 0 : 1;
}
