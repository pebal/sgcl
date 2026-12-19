//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The shared library loaded by a thread other than the main one (DESIGN
// 1161): this program links no sgcl; a thread of its own loads the plugin
// engine_image_shared (engine_image_lib.cpp), which links the shared
// library, so that the library's static initialization runs on that thread;
// the thread registers with the collector (the plugin's first allocation, a
// root_ptr) and ends. The engine took the thread that loaded the library for
// the main one (thread.cpp, a static initialized with the loading thread's
// id), and that thread's end stopped the collector: every cycle asked for
// after it was refused, the garbage of the program kept for good. The
// collector must go on: cycles asked for from the main thread after the
// loader's end run. Run by tests_core_images (core/images/engine_images.cpp,
// EngineImages_Tests) as a child; 0 and a line on stderr when the cycles run.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <dlfcn.h>
#include <thread>
#include <tests/helper_path.h>

namespace {
    void* image = nullptr;
    void* (*alloc_entry)() = nullptr;
    size_t (*collect_entry)() = nullptr;

    template<class F>
    void entry(const char* name, F& f) {
        f = (F)::dlsym(image, name);
        if (!f) {
            std::fprintf(stderr, "dlsym %s: %s\n", name, ::dlerror());
            std::exit(3);
        }
    }
}

int main() {
    size_t cycles_on_loader = 0;
    std::thread loader([&] {
        image = ::dlopen(helper_path(ENGINE_IMAGE_PLUGIN), RTLD_NOW | RTLD_LOCAL);
        if (!image) {
            std::fprintf(stderr, "dlopen %s: %s\n", helper_path(ENGINE_IMAGE_PLUGIN), ::dlerror());
            std::exit(3);
        }
        entry("engine_image_alloc", alloc_entry);
        entry("engine_image_collect", collect_entry);
        alloc_entry();                       // the thread registered: a root_ptr of the plugin's
        cycles_on_loader = collect_entry();  // a cycle, waited for
    });
    loader.join();                           // the loader's thread-locals destroyed: its Thread let go
    const size_t first = collect_entry();
    const size_t second = collect_entry();
    std::fprintf(stderr, "cycles: %zu on the loading thread, %zu and %zu after its end\n", cycles_on_loader, first, second);
    if (cycles_on_loader == 0 || first <= cycles_on_loader || second <= first) {
        std::fprintf(stderr, "the collector stopped with the thread that loaded the library\n");
        return 1;
    }
    std::fprintf(stderr, "the collector collects after the loading thread ended\n");
    return 0;
}
