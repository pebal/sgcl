//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// One engine per process (src/core/detail/engine.h) with a plugin holding
// sgcl (engine_image_lib.cpp, loaded with RTLD_LOCAL): each case a child of
// tests_core_images (core/images/engine_images.cpp: EngineImages_Tests), one
// case per argument. A case returns 0 when the engine behaves; a case the engine must
// end shows as a signal (std::terminate) with its line on stderr. Built
// twice (tests/CMakeLists.txt): ENGINE_IMAGE_SHARED with the program and the
// plugin linking the shared library, else both linking the static one.
//   one_engine      (shared) the program's engine is the plugin's: one heap,
//                   one collector, one identity, the objects of each in it
//   two_engines     (static) the program's engine runs; the plugin, its
//                   copy of the engine claiming the process at its load:
//                   ended there
//   plugin_unused   (static) the same before this program allocates
//                   anything: a copy of the engine is a second engine,
//                   used or not (in a Debug build, whose library keeps its
//                   symbols of default visibility, the plugin's allocations
//                   ran on the program's thread-locals and its own heap was
//                   never built: one engine on two copies of its state)
//   fork_child      the child of a fork keeps the engine and its marker
//   exec_same_pid   this process replaced by exec (the same pid, the marker
//                   inherited) starts its engine
//   exec_spawned    a new process spawned with this one's environment (the
//                   marker inherited) starts its engine
//   after_exec      the second half of the two above
#include <sgcl/core.h>
#include <src/core/detail/engine.h>   // the engine's identity and marker, the library's own header
#include <tests/helper_path.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace {
    using namespace sgcl;

    struct Node {
        int64_t value = 0;
        tracked_ptr<Node> next;
    };

    const char* self_path = nullptr;

    struct Plugin {
        void* (*alloc)() = nullptr;
        uintptr_t (*heap_base)() = nullptr;
        const void* (*collector)() = nullptr;
        int (*contains)(const void*) = nullptr;
        const void* (*identity)() = nullptr;
        size_t (*collect)() = nullptr;
    };

    template<class F>
    void entry(void* image, const char* name, F& f) {
        f = (F)::dlsym(image, name);
        if (!f) {
            std::fprintf(stderr, "dlsym %s: %s\n", name, ::dlerror());
            std::exit(3);
        }
    }

    // The plugin, loaded with RTLD_LOCAL, and its entry points
    Plugin load() {
        void* image = ::dlopen(helper_path(ENGINE_IMAGE_PLUGIN), RTLD_NOW | RTLD_LOCAL);
        if (!image) {
            std::fprintf(stderr, "dlopen %s: %s\n", helper_path(ENGINE_IMAGE_PLUGIN), ::dlerror());
            std::exit(3);
        }
        Plugin p;
        entry(image, "engine_image_alloc", p.alloc);
        entry(image, "engine_image_heap_base", p.heap_base);
        entry(image, "engine_image_collector", p.collector);
        entry(image, "engine_image_contains", p.contains);
        entry(image, "engine_image_identity", p.identity);
        entry(image, "engine_image_collect", p.collect);
        return p;
    }

    // The marker of the environment, alive and naming this image's engine
    bool marker_names_this_engine() {
        detail::EngineMarker m;
        return detail::parse_engine_marker(std::getenv(detail::EngineMarkerName), m) && detail::engine_identity()
               && m.address == (uint64_t)(uintptr_t)detail::engine_identity() && detail::engine_alive(m);
    }

    int one_engine() {
        root_ptr<Node> mine = make_tracked<Node>();
        Plugin plugin = load();
        void* theirs = plugin.alloc();
        const bool heap = plugin.heap_base() == detail::Heap::base();
        const bool collector = plugin.collector() == &detail::collector_instance();
        const bool identity = plugin.identity() == detail::engine_identity() && marker_names_this_engine();
        const bool objects = detail::Heap::contains(theirs) && plugin.contains(mine.get());
        const size_t before = collector::get_statistics().cycles;
        const size_t after = plugin.collect();
        const bool cycles = after > before && collector::get_statistics().cycles >= after;
        std::fprintf(stderr, "heap %d collector %d identity %d objects %d cycles %d\n", heap, collector, identity, objects, cycles);
        if (heap && collector && identity && objects && cycles) {
            std::fprintf(stderr, "one engine for the program and the plugin\n");
            return 0;
        }
        return 1;
    }

    int two_engines() {
        root_ptr<Node> mine = make_tracked<Node>();
        Plugin plugin = load();   // ended here
        plugin.alloc();
        std::fprintf(stderr, "a second engine started\n");
        return 1;
    }

    int plugin_unused() {
        load();   // ended here
        std::fprintf(stderr, "a second engine loaded\n");
        return 1;
    }

    int fork_child() {
        root_ptr<Node> mine = make_tracked<Node>();
        mine->value = 42;
        const pid_t pid = ::fork();
        if (pid == 0) {
            ::_exit(mine->value == 42 && marker_names_this_engine() ? 0 : 1);
        }
        int status = 0;
        ::waitpid(pid, &status, 0);
        if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
            std::fprintf(stderr, "the child of a fork kept the engine\n");
            return 0;
        }
        return 1;
    }

    int exec_spawned() {
        root_ptr<Node> mine = make_tracked<Node>();
        if (!marker_names_this_engine()) {
            return 4;   // nothing to inherit
        }
        char* argv[] = {const_cast<char*>(self_path), const_cast<char*>("after_exec"), nullptr};
        pid_t pid = 0;
        if (::posix_spawn(&pid, self_path, nullptr, nullptr, argv, environ) != 0) {
            return 3;
        }
        int status = 0;
        ::waitpid(pid, &status, 0);
        return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
    }

    int exec_same_pid() {
        root_ptr<Node> mine = make_tracked<Node>();
        if (!marker_names_this_engine()) {
            return 4;
        }
        char* argv[] = {const_cast<char*>(self_path), const_cast<char*>("after_exec"), nullptr};
        ::execv(self_path, argv);
        return 3;
    }

    // The inherited marker named the old image's engine; this image's
    // engine replaced it at its load
    int after_exec() {
        if (!marker_names_this_engine()) {
            std::fprintf(stderr, "the marker does not name this engine at main: %s\n", std::getenv(detail::EngineMarkerName));
            return 1;
        }
        root_ptr<Node> mine = make_tracked<Node>();
        if (!marker_names_this_engine()) {
            std::fprintf(stderr, "the marker does not name this engine: %s\n", std::getenv(detail::EngineMarkerName));
            return 1;
        }
        std::fprintf(stderr, "allocated after exec\n");
        return 0;
    }
}

int main(int argc, char** argv) {
    self_path = argv[0];
    const char* which = argc > 1 ? argv[1] : "";
#if defined(ENGINE_IMAGE_SHARED)
    if (!std::strcmp(which, "one_engine")) return one_engine();
#else
    if (!std::strcmp(which, "two_engines")) return two_engines();
    if (!std::strcmp(which, "plugin_unused")) return plugin_unused();
#endif
    if (!std::strcmp(which, "fork_child")) return fork_child();
    if (!std::strcmp(which, "exec_spawned")) return exec_spawned();
    if (!std::strcmp(which, "exec_same_pid")) return exec_same_pid();
    if (!std::strcmp(which, "after_exec")) return after_exec();
    std::fprintf(stderr, "unknown case %s\n", which);
    return 2;
}
