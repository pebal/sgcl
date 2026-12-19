//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A plugin with sgcl inside, for the cases of one engine per process
// (engine_images.cpp), built with hidden visibility (a plugin's Release
// flags) and loaded with RTLD_LOCAL. Built twice (tests/CMakeLists.txt):
//   engine_image_static  linked with the static library: a copy of the
//                        engine of its own beside the program's
//   engine_image_shared  linked with the shared library (SGCL_SHARED), as
//                        the program is: the program's engine
// Its entry points are C functions, exported.
#include <sgcl/core.h>
#include <src/core/detail/engine.h>   // the engine's identity, the library's own header

#include <cstdint>

#if defined(_WIN32)
#define ENGINE_IMAGE_API extern "C" __declspec(dllexport)
#else
#define ENGINE_IMAGE_API extern "C" __attribute__((visibility("default")))
#endif

namespace {
    struct Payload {
        int64_t value = 0;
        sgcl::tracked_ptr<Payload> next;
    };
}

// A managed object of the plugin's, kept by a root of the plugin's (a
// root_ptr made once and never freed), and its address: the plugin's first
// allocation builds the heap of the engine it links
ENGINE_IMAGE_API void* engine_image_alloc() {
    static sgcl::root_ptr<Payload>* keep = new sgcl::root_ptr<Payload>(sgcl::make_tracked<Payload>());
    return keep->get();
}

// The engine as the plugin sees it
ENGINE_IMAGE_API uintptr_t engine_image_heap_base() {
    return sgcl::detail::Heap::base();
}

ENGINE_IMAGE_API const void* engine_image_collector() {
    return &sgcl::detail::collector_instance();
}

ENGINE_IMAGE_API int engine_image_contains(const void* p) {
    return sgcl::detail::Heap::contains(p) ? 1 : 0;
}

ENGINE_IMAGE_API const void* engine_image_identity() {
    return sgcl::detail::engine_identity();
}

// A collection forced from the plugin, and the cycles counted since the start
ENGINE_IMAGE_API size_t engine_image_collect() {
    sgcl::collector::force_collect(true);
    return sgcl::collector::get_statistics().cycles;
}
