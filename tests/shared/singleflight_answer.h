//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The result type of the calls of shared/singleflight.cpp, the same type in
// the program and in its image (shared/singleflight_image.cpp), whose
// typeinfo the image, built with hidden visibility, has of its own
#pragma once

#include <sgcl/async.h>

struct FlightAnswer {
    int v = 0;
};

// The image's: a caller of `key` on flights, on this thread, whose f gives
// FlightAnswer{7}; what the call gave it
extern "C" __attribute__((visibility("default"))) int singleflight_image_run(const sgcl::async::singleflight* flights, const char* key);
