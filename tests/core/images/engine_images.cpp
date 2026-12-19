//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// One engine per process (src/core/detail/engine.h): a program and a plugin
// holding sgcl (core/engine/engine_images.cpp, engine_image_lib.cpp), each
// case a child with a deadline. A program of its own (tests/CMakeLists.txt):
// in a static build its children link the shared copy of the library that
// only they and the shared_* programs need, which tests_core no longer
// compiles (DESIGN 1291).
#include <tests/types.h>
#include <tests/core/child_case.h>
#include <tests/helper_path.h>

#include <string>

namespace {
    using child_case::CaseRun;
    using child_case::expect_clean_runs;
    using child_case::run_case;
}

#if defined(SGCL_CORE_ENGINE_IMAGES_STATIC) && defined(SGCL_CORE_ENGINE_IMAGES_SHARED)
// src/core/detail/engine.h: a program and a plugin (a dynamic library loaded
// with RTLD_LOCAL, hidden visibility), each linking the static library, held
// two copies of the engine, each with its heap and its collector, blind to
// the other's pointers (Release; in Debug, the library's symbols of default
// visibility, the plugin's allocations ran on the program's thread-locals
// and nothing ended: one engine on two copies of its state): the plugin's
// copy claims the process at its load, whether the program allocated before
// or not, and ends the program with a line naming the plugin, the program
// (first) and the shared library as the remedy
TEST(EngineImages_Tests, ASecondEngineEndsTheProgram) {
    for (const char* which : {"two_engines", "plugin_unused"}) {
        const CaseRun run = run_case(which, 30, helper_path(SGCL_CORE_ENGINE_IMAGES_STATIC));
        EXPECT_FALSE(run.clean) << which << "\n" << run.err;
        EXPECT_EQ(run.how.rfind("signal", 0), 0u) << which << ": " << run.how << "\n" << run.err;
        const auto line = run.err.find("[sgcl] two copies of sgcl's engine in one process: ");
        EXPECT_NE(line, std::string::npos) << which << "\n" << run.err;
        const auto plugin = run.err.find("engine_image_static", line);
        const auto program = run.err.find("tests_core_engine_images_static (first)", line);
        EXPECT_TRUE(plugin != std::string::npos && program != std::string::npos && plugin < program) << which << "\n" << run.err;
        EXPECT_NE(run.err.find("-DSGCL_SHARED=ON"), std::string::npos) << which << "\n" << run.err;
        EXPECT_EQ(run.err.find("a second engine"), std::string::npos) << which << "\n" << run.err;
    }
}

// The program and the plugin linking the shared library (SGCL_SHARED): one
// heap, one collector, one identity, each image's objects in the heap the
// other sees
TEST(EngineImages_Tests, TheSharedLibraryIsOneEngine) {
    expect_clean_runs("one_engine", "one engine for the program and the plugin", 1, 30, helper_path(SGCL_CORE_ENGINE_IMAGES_SHARED));
}

#if defined(SGCL_CORE_LOADED_BY_THREAD)
// thread.cpp, register_thread: the engine took the thread that loaded the
// library for the main one, so a shared library loaded by dlopen from
// another thread stopped the collector when that thread ended, and every
// cycle asked for afterwards was refused (DESIGN 1161). The main thread is
// asked from the system now (os::is_main_thread): the loader's end lets its
// Thread go like any other's, and the cycles go on
TEST(EngineImages_Tests, TheLibraryLoadedByAThreadOutlivesTheThread) {
    expect_clean_runs("", "the collector collects after the loading thread ended", 1, 30, helper_path(SGCL_CORE_LOADED_BY_THREAD));
}
#endif

// engine.h, engine_alive: the child of a fork keeps the parent's engine,
// whose marker names it; the marker inherited through an exec names an
// engine of the old image, which the new one does not have, whether the
// process is new (spawned) or the same one (exec, the same pid)
TEST(EngineImages_Tests, AForkedChildAndAnExecAreNoSecondEngine) {
    for (const char* program : {helper_path(SGCL_CORE_ENGINE_IMAGES_STATIC), helper_path(SGCL_CORE_ENGINE_IMAGES_SHARED)}) {
        expect_clean_runs("fork_child", "the child of a fork kept the engine", 1, 30, program);
        expect_clean_runs("exec_spawned", "allocated after exec", 1, 30, program);
        expect_clean_runs("exec_same_pid", "allocated after exec", 1, 30, program);
    }
}
#endif
