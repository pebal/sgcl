//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The second image of shared/singleflight.cpp: a library of the program's,
// built with hidden visibility (a plugin's Release flags) and linked with
// the shared library, as the program is. What it instantiates of
// singleflight is its own, the constants of the headers' templates among
// it, and FlightAnswer's typeinfo is its own too
#include <tests/shared/singleflight_answer.h>

extern "C" __attribute__((visibility("default"))) int singleflight_image_run(const sgcl::async::singleflight* flights, const char* key) {
    sgcl::async::singleflight mine = *flights;   // a copy: the same table
    return mine.run(sgcl::string(key), [] { return FlightAnswer{7}; }).wait().v;
}
