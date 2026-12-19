# One test program per module, each over the module's directory, so that a
# module is built and run on its own: cmake --build <dir> --target
# tests_async && ctest --test-dir <dir> -R async. main.cpp (the listener
# that clears the stack between tests) and types.h are shared. The target
# `tests` builds them all.
add_custom_target(tests)

# The memory meter (common/memory_meter.h, DESIGN 556): its counters and the
# program's operator new, linked into every test program. An archive, its
# operator new weak: a program with an operator new of its own keeps it
# (common/memory_meter_new.cpp). The instruction counter of
# common/linearity.h (common/work_meter.cpp) is linked the same way.
add_library(sgcl_test_memory STATIC common/memory_meter.cpp common/memory_meter_new.cpp common/memory_meter_internal.h
            common/work_meter.h common/work_meter.cpp)
# its headers are included by their path from the root (<tests/common/work_meter.h>, DESIGN 1024)
target_include_directories(sgcl_test_memory PRIVATE ${PROJECT_SOURCE_DIR})

# Precompiled headers of the test programs (SGCL_TEST_PCH): per program core,
# its module's umbrella header (tests/types.h's two), googletest and the std
# headers most tests include, parsed once instead of once a source. A source
# that must see a macro before its first include, or is compiled with
# definitions of its own, sets SKIP_PRECOMPILE_HEADERS (below). Measured
# 2026-10-13 (Release, -j 3, clean builds of the programs, the library built):
# tests_core 42.6 -> 26.5 s, tests_containers 63.9 -> 58.9, tests_txt 52.3 -> 34.2,
# tests_io 102.6 -> 90.8 s, tests_time 17.4 -> 13.6, tests_compress 52.7 -> 41.4,
# tests_encoding 117.9 -> 80.5 s. Warnings of the library's headers are then
# reported once, when the header is precompiled (CMake marks it a system
# header for the sources).
# The build seat's guard (tests/seat_guard.h, DESIGN 1343): ON only in the
# build seat's build directories, which tools/build_seat.py configures with
# it. A test program then knows the build directory it was built in and stops
# at its start, with a line that says why and how, when it runs anywhere else
# without the hand-over's SGCL_TEST_SOURCE_DIR and SGCL_TEST_HELPER_DIR: what
# it would read of the build path would be another package's. OFF (a plain
# build of the tree), the programs run as they always did. One definition,
# the same for every program beside SGCL_TEST_SOURCE_ROOT, so that the
# precompiled headers stay shared.
option(SGCL_TEST_SEAT_GUARD "Test programs refuse to run outside the build seat's build path without its variables" OFF)
set(SGCL_TEST_GUARD_DEFINITION)
if(SGCL_TEST_SEAT_GUARD)
    set(SGCL_TEST_GUARD_DEFINITION SGCL_TEST_BUILD_ROOT="${PROJECT_BINARY_DIR}")
endif()
option(SGCL_TEST_PCH "Precompile the headers every source of a test program includes" ON)
# With clang, -fpch-instantiate-templates (DESIGN 574, measured 2026-10-13,
# Release, -j 3, clean builds of the programs): tests_net 88.5 -> 81.1 s
# (user 250 -> 227 s, frontend 117 -> 91 s), tests_core 27.3 -> 24.6 s.
# -fpch-codegen with the PCH's object linked was measured too: within 2 %
# of this alone (the sources still inline the PCH's functions), not used.
option(SGCL_TEST_PCH_INSTANTIATE "clang: instantiate the templates of the precompiled headers once, in the PCH" ON)
set(SGCL_TEST_PCH_STD <algorithm> <atomic> <chrono> <cstdint> <cstring> <functional> <map> <memory> <random> <set>
    <string> <string_view> <thread> <unordered_map> <vector>)

# The program `TARGET` of a module's sources (less those given after it),
# linked with sgcl, or with SGCL_TEST_LIBRARY when it is set: a variant of
# the library built with the program's settings (../CMakeLists.txt:
# sgcl_library_variant; a setting the library's code reads is the library's
# and its programs', never one program's alone)
# The helpers a test program starts or loads by their place in the build
# directory (a program, a plugin, a directory the build made; the program
# reads each through tests/helper_path.h): listed per program, one path a
# line, in <build>/tests/helpers/<program>.txt, which the build seat hands
# over beside the program (tools/build_seat.py, DESIGN 1303). Every path a
# test program has compiled in that lies in the build directory is listed
# here: the seat refuses to hand over a program naming one that is not.
function(sgcl_test_helpers PROGRAM)
    set_property(GLOBAL APPEND PROPERTY SGCL_TEST_HELPERS_${PROGRAM} ${ARGN})
    set_property(GLOBAL APPEND PROPERTY SGCL_TEST_HELPER_PROGRAMS ${PROGRAM})
endfunction()
function(sgcl_test_program TARGET MODULE)
    file(GLOB SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/${MODULE}/*.cpp")
    list(REMOVE_ITEM SOURCES ${ARGN})
    add_executable(${TARGET} main.cpp types.h ${SOURCES})
    if(SGCL_TEST_LIBRARY)
        target_link_libraries(${TARGET} gtest ${SGCL_TEST_LIBRARY} sgcl_test_memory)
    else()
        target_link_libraries(${TARGET} gtest sgcl sgcl_test_memory)
    endif()
    # a white-box program (SGCL_WHITE_BOX_LIBRARY, below): listed for
    # shared_exports, which leaves its objects out in both builds (DESIGN 1105)
    if(SGCL_TEST_LIBRARY AND SGCL_TEST_LIBRARY STREQUAL SGCL_WHITE_BOX_LIBRARY)
        set_property(GLOBAL APPEND PROPERTY SGCL_WHITE_BOX_PROGRAMS ${TARGET})
    endif()
    target_include_directories(${TARGET} PRIVATE ${PROJECT_SOURCE_DIR})
    # the repository's root, absolute, for the tests' data files
    # (tests/source_root.h): __FILE__ is relative when the build directory
    # is inside the tree
    target_compile_definitions(${TARGET} PRIVATE SGCL_TEST_SOURCE_ROOT="${PROJECT_SOURCE_DIR}" ${SGCL_TEST_GUARD_DEFINITION})
    # tests/types.h includes core and this module's umbrella only (net/http -> sgcl/net.h; containers -> core)
    string(REGEX REPLACE "/.*" "" TOP ${MODULE})
    set(PCH "${PROJECT_SOURCE_DIR}/sgcl/core.h")
    if(NOT TOP STREQUAL "containers" AND EXISTS "${PROJECT_SOURCE_DIR}/sgcl/${TOP}.h")
        target_compile_definitions(${TARGET} PRIVATE SGCL_TEST_MODULE_HEADER=<sgcl/${TOP}.h>)
        list(APPEND PCH "${PROJECT_SOURCE_DIR}/sgcl/${TOP}.h")
    endif()
    if(SGCL_TEST_PCH)
        target_precompile_headers(${TARGET} PRIVATE ${PCH} <gtest/gtest.h> ${SGCL_TEST_PCH_STD})
        # the templates the precompiled headers' inline code uses, instantiated
        # once in the PCH instead of again at the end of every source (clang:
        # CMake's PCH_INSTANTIATE_TEMPLATES passes it for Clang, not AppleClang)
        if(SGCL_TEST_PCH_INSTANTIATE AND CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND NOT MSVC)
            target_compile_options(${TARGET} PRIVATE -fpch-instantiate-templates)
        endif()
    endif()
    add_test(NAME ${TARGET} COMMAND ${TARGET})
    add_dependencies(tests ${TARGET})
endfunction()

function(sgcl_test_module MODULE)
    get_filename_component(NAME ${MODULE} NAME)
    sgcl_test_program(tests_${NAME} ${MODULE} ${ARGN})
endfunction()

# static_init*.cpp create a managed object in a global's initializer, before
# main: a program of its own, so that the object living for the whole run
# does not disturb the live-object counts the suite asserts.
sgcl_test_module(core
    "${CMAKE_CURRENT_SOURCE_DIR}/core/static_init.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/static_init_factory.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/teardown.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/log_level_program.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/tunable_program.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/abi_mix.cpp")
# the engine's cases that hang or end a process, run by tests_core as
# children, one case per argument (core/engine_exit.cpp)
add_executable(tests_core_engine_cases core/engine/engine_cases.cpp)
target_link_libraries(tests_core_engine_cases sgcl)
target_include_directories(tests_core_engine_cases PRIVATE ${PROJECT_SOURCE_DIR})
add_dependencies(tests_core tests_core_engine_cases)
target_compile_definitions(tests_core PRIVATE SGCL_CORE_ENGINE_CASES="$<TARGET_FILE:tests_core_engine_cases>")
# the cases whose defect is an assertion of the library's inline code, built
# with assertions on in every build type (the library's layout does not depend
# on NDEBUG), run by tests_core as children (core/engine/assert_cases.cpp)
add_executable(tests_core_assert_cases core/engine/assert_cases.cpp)
target_link_libraries(tests_core_assert_cases sgcl)
target_include_directories(tests_core_assert_cases PRIVATE ${PROJECT_SOURCE_DIR})
target_compile_options(tests_core_assert_cases PRIVATE -UNDEBUG)
add_dependencies(tests_core tests_core_assert_cases)
target_compile_definitions(tests_core PRIVATE SGCL_CORE_ASSERT_CASES="$<TARGET_FILE:tests_core_assert_cases>")
sgcl_test_helpers(tests_core $<TARGET_FILE:tests_core_engine_cases> $<TARGET_FILE:tests_core_assert_cases>)
# The diagnostic build of the engine (SGCL_DIAGNOSTICS=1, DESIGN 670): the
# collector's check of the words its pointer maps dropped as data, which the
# library of every other program does not make, a build with assertions
# included: a program of its own (core/diagnostics/), linked with the
# library built so, in every build type
sgcl_library_variant(sgcl_diagnostics SGCL_DIAGNOSTICS=1)
set(SGCL_TEST_LIBRARY sgcl_diagnostics)
sgcl_test_program(tests_core_diagnostics core/diagnostics)
unset(SGCL_TEST_LIBRARY)
# one engine per process (src/core/detail/engine.h): a program and a plugin
# holding sgcl (core/engine/engine_images.cpp, engine_image_lib.cpp; the plugin
# built with hidden visibility and loaded with RTLD_LOCAL), run as children
# by tests_core_images, a test program of their own (core/images/). Twice:
# both linking the static library (two copies of the engine, the second one
# ended), and both linking the shared one (one engine). Whichever of the two
# `sgcl` is not, a variant of the library is built for: in a static build a
# shared copy of the whole library, which tests_core_images, the shared_*
# programs and the task_closure_*_shared programs link and tests_core does
# not build (DESIGN 1291: it was 48 per cent of tests_core's compile).
if(NOT WIN32)
    sgcl_test_program(tests_core_images core/images)
    # the static library inside a plugin needs position-independent code:
    # sgcl's on Apple's systems (always), a variant built so elsewhere
    if(SGCL_SHARED OR NOT APPLE)
        sgcl_library_variant(sgcl_static_engine_images)
        set_target_properties(sgcl_static_engine_images PROPERTIES POSITION_INDEPENDENT_CODE ON)
        set(SGCL_ENGINE_STATIC_LIBRARY sgcl_static_engine_images)
    else()
        set(SGCL_ENGINE_STATIC_LIBRARY sgcl)
    endif()
    if(SGCL_SHARED)
        set(SGCL_ENGINE_SHARED_LIBRARY sgcl)
    else()
        if(NOT TARGET sgcl_shared_engine_images)
            sgcl_add_library(sgcl_shared_engine_images SHARED)
            set_target_properties(sgcl_shared_engine_images PROPERTIES EXCLUDE_FROM_ALL ON)
            if(TARGET sgcl_shared_engine_images_tables)
                set_target_properties(sgcl_shared_engine_images_tables PROPERTIES EXCLUDE_FROM_ALL ON)
            endif()
        endif()
        set(SGCL_ENGINE_SHARED_LIBRARY sgcl_shared_engine_images)
    endif()
    foreach(KIND static shared)
        string(TOUPPER ${KIND} KIND_UPPER)
        set(LIBRARY ${SGCL_ENGINE_${KIND_UPPER}_LIBRARY})
        add_library(engine_image_${KIND} MODULE core/engine/engine_image_lib.cpp)
        target_link_libraries(engine_image_${KIND} ${LIBRARY})
        target_include_directories(engine_image_${KIND} PRIVATE ${PROJECT_SOURCE_DIR})
        if(NOT MSVC)
            target_compile_options(engine_image_${KIND} PRIVATE -fvisibility=hidden -fvisibility-inlines-hidden)
        endif()
        add_executable(tests_core_engine_images_${KIND} core/engine/engine_images.cpp)
        target_link_libraries(tests_core_engine_images_${KIND} ${LIBRARY} ${CMAKE_DL_LIBS})
        target_include_directories(tests_core_engine_images_${KIND} PRIVATE ${PROJECT_SOURCE_DIR})
        target_compile_definitions(tests_core_engine_images_${KIND} PRIVATE ENGINE_IMAGE_PLUGIN="$<TARGET_FILE:engine_image_${KIND}>")
        add_dependencies(tests_core_images tests_core_engine_images_${KIND} engine_image_${KIND})
        target_compile_definitions(tests_core_images PRIVATE SGCL_CORE_ENGINE_IMAGES_${KIND_UPPER}="$<TARGET_FILE:tests_core_engine_images_${KIND}>")
        sgcl_test_helpers(tests_core_images $<TARGET_FILE:tests_core_engine_images_${KIND}> $<TARGET_FILE:engine_image_${KIND}>)
    endforeach()
    target_compile_definitions(tests_core_engine_images_shared PRIVATE ENGINE_IMAGE_SHARED)
    # the shared library loaded by a thread other than the main one (a dlopen
    # of the plugin that links it), the thread then ended: the collector goes
    # on (core/engine/loaded_by_thread.cpp, DESIGN 1161). The program links
    # no sgcl of its own, so that the library's static initialization runs on
    # the loading thread; run by tests_core_images as a child
    add_executable(tests_core_loaded_by_thread core/engine/loaded_by_thread.cpp)
    target_link_libraries(tests_core_loaded_by_thread ${CMAKE_DL_LIBS} Threads::Threads)
    target_include_directories(tests_core_loaded_by_thread PRIVATE ${PROJECT_SOURCE_DIR})
    target_compile_definitions(tests_core_loaded_by_thread PRIVATE ENGINE_IMAGE_PLUGIN="$<TARGET_FILE:engine_image_shared>")
    add_dependencies(tests_core_loaded_by_thread engine_image_shared)
    add_dependencies(tests_core_images tests_core_loaded_by_thread)
    target_compile_definitions(tests_core_images PRIVATE SGCL_CORE_LOADED_BY_THREAD="$<TARGET_FILE:tests_core_loaded_by_thread>")
    sgcl_test_helpers(tests_core_images $<TARGET_FILE:tests_core_loaded_by_thread>)
    # exceptions thrown by the shared library, caught by a program's catch
    # by type (shared/exceptions.cpp, DESIGN 580): linked with the shared
    # library in both configurations
    add_executable(shared_exceptions shared/exceptions.cpp)
    target_link_libraries(shared_exceptions ${SGCL_ENGINE_SHARED_LIBRARY})
    target_include_directories(shared_exceptions PRIVATE ${PROJECT_SOURCE_DIR})
    add_dependencies(tests shared_exceptions)
    add_test(NAME shared_exceptions COMMAND shared_exceptions)
    set_tests_properties(shared_exceptions PROPERTIES TIMEOUT 60)
    # views of types the shared library describes, given by the program
    # (shared/mapper.cpp, DESIGN 589)
    add_executable(shared_mapper shared/mapper.cpp)
    target_link_libraries(shared_mapper ${SGCL_ENGINE_SHARED_LIBRARY})
    target_include_directories(shared_mapper PRIVATE ${PROJECT_SOURCE_DIR})
    add_dependencies(tests shared_mapper)
    add_test(NAME shared_mapper COMMAND shared_mapper)
    set_tests_properties(shared_mapper PROPERTIES TIMEOUT 60)
    # a singleflight call joined from another image of the program, a
    # library of its own built with hidden visibility (shared/singleflight.cpp,
    # DESIGN 881): the result's type compared by same_type, not by the
    # address of a header's constant
    add_library(shared_singleflight_image SHARED shared/singleflight_image.cpp)
    target_link_libraries(shared_singleflight_image ${SGCL_ENGINE_SHARED_LIBRARY})
    target_include_directories(shared_singleflight_image PRIVATE ${PROJECT_SOURCE_DIR})
    target_compile_options(shared_singleflight_image PRIVATE -fvisibility=hidden -fvisibility-inlines-hidden)
    add_executable(shared_singleflight shared/singleflight.cpp)
    target_link_libraries(shared_singleflight shared_singleflight_image ${SGCL_ENGINE_SHARED_LIBRARY})
    target_include_directories(shared_singleflight PRIVATE ${PROJECT_SOURCE_DIR})
    add_dependencies(tests shared_singleflight)
    add_test(NAME shared_singleflight COMMAND shared_singleflight)
    set_tests_properties(shared_singleflight PROPERTIES TIMEOUT 120)
    # the arena of txt::format's wide fields, one per thread in the process
    # and given back when the thread ends, the program's fields too
    # (shared/format_arena.cpp, DESIGN 904)
    add_executable(shared_format_arena shared/format_arena.cpp)
    target_link_libraries(shared_format_arena ${SGCL_ENGINE_SHARED_LIBRARY})
    target_include_directories(shared_format_arena PRIVATE ${PROJECT_SOURCE_DIR})
    add_dependencies(tests shared_format_arena)
    add_test(NAME shared_format_arena COMMAND shared_format_arena)
    set_tests_properties(shared_format_arena PROPERTIES TIMEOUT 120)
    # box<T> of an object another image made: the slicing check of a build
    # with assertions compares the types by same_type (shared/box.cpp, DESIGN
    # 904, 908): a whole object is no slicing (shared_box), a derived one the
    # image made by make_tracked is, the run ending in the assertion
    # (shared_box_sliced: the program's handler of the abort answers ok)
    add_library(shared_box_image SHARED shared/box_image.cpp)
    target_link_libraries(shared_box_image ${SGCL_ENGINE_SHARED_LIBRARY})
    target_include_directories(shared_box_image PRIVATE ${PROJECT_SOURCE_DIR})
    target_compile_options(shared_box_image PRIVATE -fvisibility=hidden -fvisibility-inlines-hidden)
    add_executable(shared_box shared/box.cpp)
    target_link_libraries(shared_box shared_box_image ${SGCL_ENGINE_SHARED_LIBRARY})
    target_include_directories(shared_box PRIVATE ${PROJECT_SOURCE_DIR})
    add_dependencies(tests shared_box)
    add_test(NAME shared_box COMMAND shared_box)
    set_tests_properties(shared_box PROPERTIES TIMEOUT 60)
    add_test(NAME shared_box_sliced COMMAND shared_box sliced)
    set_tests_properties(shared_box_sliced PROPERTIES TIMEOUT 60
        PASS_REGULAR_EXPRESSION "box<T> would slice a derived object" FAIL_REGULAR_EXPRESSION "FAILED")
endif()
# A public header that hands out a task links on its own (DESIGN 1104):
# each program of task_closure/ includes one such header first, without the
# precompiled headers, awaits tasks through it and links the library alone,
# no other unit of the program bringing sgcl/async/scheduler.h. Before 1104
# the scheduler's calls async/coroutine.h declares had their bodies inline in
# scheduler.h, and such a program failed to link (an undefined enqueue).
# In a static build twice: with sgcl (the static library) and with the shared
# variant of the engine images (task_closure_<name>_shared); in a shared build
# once, sgcl being the shared library
file(GLOB SGCL_TASK_CLOSURE "${CMAKE_CURRENT_SOURCE_DIR}/task_closure/*.cpp")
set_source_files_properties(${SGCL_TASK_CLOSURE} PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
foreach(F ${SGCL_TASK_CLOSURE})
    get_filename_component(N ${F} NAME_WE)
    set(KINDS sgcl)
    if(NOT WIN32 AND NOT SGCL_SHARED)
        list(APPEND KINDS shared)
    endif()
    foreach(KIND ${KINDS})
        if(KIND STREQUAL "shared")
            set(T task_closure_${N}_shared)
            set(LIBRARY ${SGCL_ENGINE_SHARED_LIBRARY})
        else()
            set(T task_closure_${N})
            set(LIBRARY sgcl)
        endif()
        add_executable(${T} ${F})
        target_link_libraries(${T} ${LIBRARY})
        target_include_directories(${T} PRIVATE ${PROJECT_SOURCE_DIR})
        add_dependencies(tests ${T})
        add_test(NAME ${T} COMMAND ${T})
        set_tests_properties(${T} PROPERTIES TIMEOUT 60)
    endforeach()
endforeach()
# The white-box programs of a shared build (DESIGN 580): those whose tests
# derive from or construct the library's private polymorphic classes (their
# vtables and typeinfo hidden in the shared library, which exports its
# public API alone: h2::StreamOwner, ssh's ServerConn and
# ServerSessionChannel, sftp's DiskFs and MemoryFs, jsonrpc's links) link
# the static library, built here as a variant; the shared library's own
# behaviour is the other programs' and the ctests' (shared_exceptions,
# shared_exports). In a static build they link sgcl as the others:
# SGCL_WHITE_BOX_LIBRARY is sgcl there, so that sgcl_test_program knows them
# in both builds (shared_exports leaves their objects out, DESIGN 1105).
if(SGCL_SHARED)
    if(TARGET sgcl_static_engine_images)
        set(SGCL_WHITE_BOX_LIBRARY sgcl_static_engine_images)
    else()
        sgcl_library_variant(sgcl_static_white_box)
        set(SGCL_WHITE_BOX_LIBRARY sgcl_static_white_box)
    endif()
else()
    set(SGCL_WHITE_BOX_LIBRARY sgcl)
endif()
# The compile-time errors of mapper_view and mapper (core/mapper.h) and of
# a program's imap store whose optional operation keeps the form before
# DESIGN 972 (net/imap/backend.h) and a class missing what a txt provider
# is made of (DESIGN 1028, txt/mixin/), and a task let go of where it was made
# (DESIGN 1457, async/compile_fail/: the compiler's warning on a dropped
# [[nodiscard]] result, read as the words): each file of <module>/compile_fail/
# must fail to compile, or be warned of, with the words of its "// expect:"
# line (ctest -R compile_fail). The words of core, net and txt are the
# library's own messages; those of async are clang's wording of its warning,
# so async is listed only under clang (Clang and AppleClang); the other
# compilers' wording is owed to the Windows and Linux machine, read from a run
# there, never written from memory
set(SGCL_COMPILE_FAIL_MODULES core net txt)
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    list(APPEND SGCL_COMPILE_FAIL_MODULES async)
endif()
foreach(M ${SGCL_COMPILE_FAIL_MODULES})
    file(GLOB SGCL_COMPILE_FAIL "${CMAKE_CURRENT_SOURCE_DIR}/${M}/compile_fail/*.cpp")
    foreach(F ${SGCL_COMPILE_FAIL})
        get_filename_component(N ${F} NAME_WE)
        file(STRINGS ${F} EXPECT REGEX "^// expect: ")
        string(REPLACE "// expect: " "" EXPECT "${EXPECT}")
        add_test(NAME tests_${M}_compile_fail_${N}
            COMMAND ${CMAKE_CXX_COMPILER} ${SGCL_TOOL_CXX_FLAG_LIST} -std=c++20 -fsyntax-only -I${PROJECT_SOURCE_DIR} ${F})
        set_tests_properties(tests_${M}_compile_fail_${N} PROPERTIES PASS_REGULAR_EXPRESSION "${EXPECT}")
    endforeach()
endforeach()
# The other way of async/compile_fail/ (DESIGN 1457): every form that uses a
# task compiles with the warning on a dropped result made an error. No
# compiler's wording is read, so it stands under every compiler that takes the
# loop's flags: -Wunused-result and -Wunused-value are warnings of GCC as
# they are of clang (both in g++-16 --help=warnings)
add_test(NAME tests_async_compile_pass_task_kept
    COMMAND ${CMAKE_CXX_COMPILER} ${SGCL_TOOL_CXX_FLAG_LIST} -std=c++20 -fsyntax-only -Werror=unused-result
        -Werror=unused-value -I${PROJECT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/async/compile_pass/task_kept.cpp)
# Each object described (DESIGN 529: the table made once per type is the
# default): the mapper's tests with describe run per object
add_executable(tests_describe_per_object main.cpp types.h core/mapper.cpp encoding/mapper_formats.cpp)
target_link_libraries(tests_describe_per_object gtest sgcl sgcl_test_memory)
target_include_directories(tests_describe_per_object PRIVATE ${PROJECT_SOURCE_DIR})
target_compile_definitions(tests_describe_per_object PRIVATE SGCL_TEST_SOURCE_ROOT="${PROJECT_SOURCE_DIR}" ${SGCL_TEST_GUARD_DEFINITION}
    SGCL_TEST_MODULE_HEADER=<sgcl/encoding.h> SGCL_DESCRIBE_PER_OBJECT)
add_test(NAME tests_describe_per_object COMMAND tests_describe_per_object)
add_dependencies(tests tests_describe_per_object)
sgcl_test_module(containers)   # core's containers (sgcl/core), a program of their own
# The proof of inplace_vector (DESIGN 1297, 1298): its contracts
# (containers/inplace_vector_contracts.h) checked over the whole small domain
# of containers/proof/, a program of its own: every member in every state of
# N = 0 to 4 with every argument form of the boundaries, for fourteen kinds of
# element, once without a throw and once for every point at which an element's
# operation throws (InplaceVectorProof.DomainOf*), and every sequence of up to
# two members of int's vector in constant expressions (static_asserts, again
# at run time). The constant-expression unit evaluates 16,820 sequences at
# compile time, past clang's default budget of steps. The tie, the arithmetic
# of sizes and the proof file are the ctests inplace_vector_proof_* of
# tests/tools/CMakeLists.txt.
# Run alone: ctest -R tests_containers_proof
sgcl_test_program(tests_containers_proof containers/proof)
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    set_source_files_properties(${CMAKE_CURRENT_SOURCE_DIR}/containers/proof/domain_constexpr.cpp
        PROPERTIES COMPILE_OPTIONS "-fconstexpr-steps=400000000")
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    set_source_files_properties(${CMAKE_CURRENT_SOURCE_DIR}/containers/proof/domain_constexpr.cpp
        PROPERTIES COMPILE_OPTIONS "-fconstexpr-ops-limit=4000000000")
endif()
set_tests_properties(tests_containers_proof PROPERTIES TIMEOUT 1200)
# The proof of math::money (DESIGN 1297, 1298, 1337): its contracts
# (math/money_contracts.h) checked over the whole small domain of math/proof/,
# a program of its own: every member in every state of nine currencies by
# forty-five amounts with every argument form of the boundaries, every pair,
# the constructors, the texts around the limit of 1024 bytes and sequences
# (MoneyProof.Domain), and split and allocate at 2^20 parts
# (MoneyProof.DomainAtThePartLimit). The tie, the arithmetic of sizes and the
# proof file are the ctests money_proof_* of tests/tools/CMakeLists.txt.
# Run alone: ctest -R tests_math_proof
sgcl_test_program(tests_math_proof math/proof)
set_tests_properties(tests_math_proof PROPERTIES TIMEOUT 1200)
# The C++23 ranges of core/ranges.h and the container half of C++23 (DESIGN
# 528): the same sources three times. tests_ranges in the library's C++20
# (every item the library's own); tests_ranges23 in C++23 (the standard's
# item where its feature-test macro is defined, the own elsewhere: what a
# C++23 program gets), with alias.cpp (which is which) and headers23.cpp
# (the whole library compiled under C++23); tests_ranges23_own in C++23 with
# SGCL_RANGES_OWN (every item own, and the standard's run beside it on the
# same input as the oracle where the build has it)
sgcl_test_program(tests_ranges ranges23 "${CMAKE_CURRENT_SOURCE_DIR}/ranges23/alias.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/ranges23/headers23.cpp")
sgcl_test_program(tests_ranges23 ranges23)
set_target_properties(tests_ranges23 PROPERTIES CXX_STANDARD 23)
sgcl_test_program(tests_ranges23_own ranges23 "${CMAKE_CURRENT_SOURCE_DIR}/ranges23/alias.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/ranges23/headers23.cpp")
set_target_properties(tests_ranges23_own PROPERTIES CXX_STANDARD 23)
target_compile_definitions(tests_ranges23_own PRIVATE SGCL_RANGES_OWN)
# the two headers of 528 that are not in sgcl/core.h, each alone in its source
set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/ranges23/alone_ranges.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/ranges23/alone_utility.cpp"
                            PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
# The numeric items of core (DESIGN 528, 611: mdspan, submdspan, mdslice,
# saturating and checked arithmetic, float16): the same sources three times,
# as the ranges above. tests_numeric in C++20 (every item the library's
# own); tests_numeric26 in C++26 (the standard's item where its feature-test
# macro is defined), with alias.cpp; tests_numeric26_own in C++26 with
# SGCL_NUMERIC_OWN (every item own, the standard's run beside it as the
# oracle where the build has it)
sgcl_test_program(tests_numeric numeric "${CMAKE_CURRENT_SOURCE_DIR}/numeric/alias.cpp")
sgcl_test_program(tests_numeric26 numeric)
sgcl_test_program(tests_numeric26_own numeric "${CMAKE_CURRENT_SOURCE_DIR}/numeric/alias.cpp")
target_compile_definitions(tests_numeric26_own PRIVATE SGCL_NUMERIC_OWN)
# C++26 by the compiler's own flag where CMake has no dialect for it (Apple
# clang): after the C++23 that CXX_STANDARD gives, the later -std wins
foreach(T tests_numeric26 tests_numeric26_own)
    set_target_properties(${T} PROPERTIES CXX_STANDARD 23)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
        target_compile_options(${T} PRIVATE -std=c++2c)
    endif()
endforeach()
# the headers of 611 that are not in sgcl/core.h, each alone in its source
set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/numeric/alone_mdspan.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/numeric/alone_float16.cpp"
                            "${CMAKE_CURRENT_SOURCE_DIR}/numeric/alone_inplace_vector.cpp" PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
# stacktrace (DESIGN 611): a program of its own, built with -g and frame
# pointers; chain_dwarf4.cpp with DWARF 4, chain_dwarf5.cpp with DWARF 5.
# Its cases: a shared library with -g and without sgcl (one engine per
# process), a program given a dSYM by dsymutil (Apple), and object files of
# a sample built by Homebrew's LLVM (ELF for x86-64 and aarch64, DWARF 4 and
# 5, compressed by llvm-objcopy with zlib and zstd; Mach-O for arm64) whose
# line programs the tests read beside llvm-dwarfdump's. The test reads the
# library's own DWARF reader (src/core/stacktrace/): the static library in a
# shared build, as the white-box programs below.
set(SGCL_TEST_LIBRARY ${SGCL_WHITE_BOX_LIBRARY})   # the static library in a shared build (below)
sgcl_test_program(tests_stacktrace stacktrace)
unset(SGCL_TEST_LIBRARY)
target_compile_options(tests_stacktrace PRIVATE -g -fno-omit-frame-pointer)
set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/stacktrace/chain_dwarf4.cpp" PROPERTIES COMPILE_OPTIONS "-gdwarf-4" SKIP_PRECOMPILE_HEADERS ON)
set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/stacktrace/chain_dwarf5.cpp" PROPERTIES COMPILE_OPTIONS "-gdwarf-5" SKIP_PRECOMPILE_HEADERS ON)
if(NOT WIN32)
    add_library(stacktrace_library_case SHARED stacktrace/cases/library_case.cpp)
    target_compile_options(stacktrace_library_case PRIVATE -g)
    add_dependencies(tests_stacktrace stacktrace_library_case)
    target_compile_definitions(tests_stacktrace PRIVATE SGCL_STACKTRACE_LIBRARY_CASE="$<TARGET_FILE:stacktrace_library_case>")
    sgcl_test_helpers(tests_stacktrace $<TARGET_FILE:stacktrace_library_case>)
endif()
if(APPLE)
    add_executable(stacktrace_dsym_case stacktrace/cases/dsym_case.cpp)
    target_link_libraries(stacktrace_dsym_case sgcl)
    target_include_directories(stacktrace_dsym_case PRIVATE ${PROJECT_SOURCE_DIR})
    target_compile_options(stacktrace_dsym_case PRIVATE -g -fno-omit-frame-pointer)
    add_custom_command(TARGET stacktrace_dsym_case POST_BUILD COMMAND dsymutil $<TARGET_FILE:stacktrace_dsym_case> VERBATIM)
    add_dependencies(tests_stacktrace stacktrace_dsym_case)
    target_compile_definitions(tests_stacktrace PRIVATE SGCL_STACKTRACE_DSYM_CASE="$<TARGET_FILE:stacktrace_dsym_case>")
    sgcl_test_helpers(tests_stacktrace $<TARGET_FILE:stacktrace_dsym_case> $<TARGET_FILE:stacktrace_dsym_case>.dSYM)
endif()
find_program(SGCL_LLVM_CLANG clang++ HINTS /opt/homebrew/opt/llvm/bin /usr/local/opt/llvm/bin NO_DEFAULT_PATH)
find_program(SGCL_LLVM_OBJCOPY llvm-objcopy HINTS /opt/homebrew/opt/llvm/bin /usr/local/opt/llvm/bin)
find_program(SGCL_LLVM_DWARFDUMP llvm-dwarfdump HINTS /opt/homebrew/opt/llvm/bin /usr/local/opt/llvm/bin)
if(SGCL_LLVM_CLANG AND SGCL_LLVM_OBJCOPY AND SGCL_LLVM_DWARFDUMP)
    set(SAMPLE "${CMAKE_CURRENT_SOURCE_DIR}/stacktrace/cases/elf_sample.cpp")
    set(OUT "${CMAKE_CURRENT_BINARY_DIR}/stacktrace_objects")
    set(OBJECTS "")
    foreach(CASE "x86_64-linux-gnu;5" "x86_64-linux-gnu;4" "aarch64-linux-gnu;5" "arm64-apple-macos13;5" "arm64-apple-macos13;4")
        list(GET CASE 0 TRIPLE)
        list(GET CASE 1 VERSION)
        set(O "${OUT}/sample_${TRIPLE}_dwarf${VERSION}.o")
        add_custom_command(OUTPUT "${O}" COMMAND ${CMAKE_COMMAND} -E make_directory "${OUT}"
                           COMMAND "${SGCL_LLVM_CLANG}" --target=${TRIPLE} -c -g -gdwarf-${VERSION} -O1 -I "${PROJECT_SOURCE_DIR}" "${SAMPLE}" -o "${O}"
                           DEPENDS "${SAMPLE}" "${CMAKE_CURRENT_SOURCE_DIR}/stacktrace/cases/elf_sample.h" VERBATIM)
        list(APPEND OBJECTS "${O}")
    endforeach()
    foreach(Z zlib zstd)
        set(O "${OUT}/sample_x86_64-linux-gnu_dwarf5_${Z}.o")
        add_custom_command(OUTPUT "${O}" COMMAND "${SGCL_LLVM_OBJCOPY}" --compress-debug-sections=${Z} "${OUT}/sample_x86_64-linux-gnu_dwarf5.o" "${O}"
                           DEPENDS "${OUT}/sample_x86_64-linux-gnu_dwarf5.o" VERBATIM)
        list(APPEND OBJECTS "${O}")
    endforeach()
    add_custom_target(stacktrace_objects DEPENDS ${OBJECTS})
    add_dependencies(tests_stacktrace stacktrace_objects)
    target_compile_definitions(tests_stacktrace PRIVATE SGCL_STACKTRACE_OBJECTS="${OUT}" SGCL_LLVM_DWARFDUMP="${SGCL_LLVM_DWARFDUMP}")
    sgcl_test_helpers(tests_stacktrace "${OUT}")
endif()
sgcl_test_module(immutable)
sgcl_test_module(concurrent)
sgcl_test_module(async "${CMAKE_CURRENT_SOURCE_DIR}/async/env_settings.cpp")   # env_settings.cpp: a program of its own, below
# the end of a program with the runtime busy (DESIGN 478), run by tests_async
# as a child, one case per argument (exit_teardown.cpp)
add_executable(tests_async_exit_cases async/exit/exit_cases.cpp)
target_link_libraries(tests_async_exit_cases sgcl)
target_include_directories(tests_async_exit_cases PRIVATE ${PROJECT_SOURCE_DIR})
target_compile_definitions(tests_async_exit_cases PRIVATE SGCL_TEST_SOURCE_ROOT="${PROJECT_SOURCE_DIR}"
    ${SGCL_TEST_GUARD_DEFINITION})
add_dependencies(tests_async tests_async_exit_cases)
target_compile_definitions(tests_async PRIVATE SGCL_ASYNC_EXIT_CASES="$<TARGET_FILE:tests_async_exit_cases>")
sgcl_test_helpers(tests_async $<TARGET_FILE:tests_async_exit_cases>)
sgcl_test_module(io)
# the platform declarations' tests whose SDK headers must come first, as a
# program writes them (DESIGN 1228): without the precompiled headers, which
# are read as a system header and so hid a C function the library declared
# again with another exception specification; and a program's own C names
# the library once used, before and after its headers, and windows.h before
# and after the Windows declarations (DESIGN 1231)
foreach(F io/system_platform.cpp io/sdk_headers_first.cpp io/sdk_headers_after.cpp io/c_names_first.cpp io/c_names_after.cpp
          io/win_declarations_first.cpp io/win_declarations_after.cpp)
    set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/${F}" PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
endforeach()
sgcl_embed_files(tests_io NAME test_embedded DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/io/embed_data)   # io::embedded_fs (io/embedded.cpp)
# a volume that refuses fsetattrlist(2): an interposer inserted into a child
# that copies a tree by io::copy_dir's walk (io/copy_dir.cpp,
# io/refused_setattr/)
if(APPLE)
    add_library(tests_io_refuse_setattr SHARED io/refused_setattr/refuse.cpp)
    add_executable(tests_io_copy_child io/refused_setattr/copy_child.cpp)
    target_link_libraries(tests_io_copy_child sgcl)
    target_include_directories(tests_io_copy_child PRIVATE ${PROJECT_SOURCE_DIR})
    add_dependencies(tests_io tests_io_copy_child tests_io_refuse_setattr)
    target_compile_definitions(tests_io PRIVATE SGCL_IO_COPY_CHILD="$<TARGET_FILE:tests_io_copy_child>"
        SGCL_IO_REFUSE_SETATTR="$<TARGET_FILE:tests_io_refuse_setattr>")
    sgcl_test_helpers(tests_io $<TARGET_FILE:tests_io_copy_child> $<TARGET_FILE:tests_io_refuse_setattr>)
endif()
# the children of io::command and pty made the second way: in a process whose
# soft limit of open files the runtime raised (from 256, macOS's default) and
# gives back to its children before their exec (io/exec.h: _spawn_forked)
if(NOT WIN32)
    add_test(NAME tests_io_file_limit COMMAND /bin/sh -c "ulimit -Sn 256 && exec \"$0\" --gtest_filter=IoExec*:IoPty*:IoLimits*" $<TARGET_FILE:tests_io>)
endif()
sgcl_test_module(txt)
# the dictionaries of the word segmentation (sgcl/txt/dictionaries/): a
# program of its own, so that tests_txt holds the rules of UAX #14 and #29
# without them, as a program that includes none gets them
sgcl_test_program(tests_txt_dictionaries txt_dictionaries)
sgcl_test_module(math)
# lgamma_platform.cpp defines _REENTRANT before its first include (lgamma_r)
set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/math/lgamma_platform.cpp" PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
sgcl_test_module(hash)
# hash and crypto have a road on the processor's own instructions and one in
# plain C++, chosen at compile time: the _portable programs are the same
# sources built for the second road, so that every vector is checked on both
sgcl_library_variant(sgcl_hash_portable SGCL_HASH_PORTABLE)
set(SGCL_TEST_LIBRARY sgcl_hash_portable)
sgcl_test_program(tests_hash_portable hash)
unset(SGCL_TEST_LIBRARY)
foreach(T tests_hash tests_hash_portable)
    sgcl_link_references(${T} SGCL_TEST xxhash)   # libxxhash: XXH32 and XXH64's oracle
endforeach()
sgcl_test_module(compress)
target_link_libraries(tests_compress z bz2)   # zlib and libbz2 of the system: oracles of the tests only
sgcl_link_references(tests_compress SGCL_TEST lz4 zstd brotli)   # LZ4's, zstd's and brotli's oracles (../CMakeLists.txt)
if(SGCL_HAVE_LIBLZMA)   # liblzma, the LZMA tests' oracle (../CMakeLists.txt)
    target_include_directories(tests_compress PRIVATE ${SGCL_XZ_ROOT}/include)
    target_link_libraries(tests_compress ${SGCL_LIBLZMA})
    target_compile_definitions(tests_compress PRIVATE SGCL_TEST_LIBLZMA=1)
endif()
if(SGCL_HAVE_OPENSSL)   # the crypto tests hold the module against OpenSSL (../CMakeLists.txt)
    sgcl_test_module(crypto)
    sgcl_library_variant(sgcl_crypto_portable SGCL_CRYPTO_PORTABLE)
    set(SGCL_TEST_LIBRARY sgcl_crypto_portable)
    sgcl_test_program(tests_crypto_portable crypto)
    unset(SGCL_TEST_LIBRARY)
    foreach(T tests_crypto tests_crypto_portable)
        target_include_directories(${T} PRIVATE ${SGCL_OPENSSL_ROOT}/include)
        target_link_libraries(${T} ${SGCL_LIBCRYPTO})
        target_compile_definitions(${T} PRIVATE SGCL_TEST_OPENSSL=1)
    endforeach()
    # the PKCS #11 test token (crypto/pkcs11_token/token.cpp): a module over
    # OpenSSL's libcrypto that crypto/pkcs11.cpp loads by its path
    add_library(sgcl_test_pkcs11_token MODULE crypto/pkcs11_token/token.cpp)
    target_include_directories(sgcl_test_pkcs11_token PRIVATE ${PROJECT_SOURCE_DIR} ${SGCL_OPENSSL_ROOT}/include)
    target_link_libraries(sgcl_test_pkcs11_token ${SGCL_LIBCRYPTO})
    foreach(T tests_crypto tests_crypto_portable)
        add_dependencies(${T} sgcl_test_pkcs11_token)
        target_compile_definitions(${T} PRIVATE SGCL_TEST_PKCS11_TOKEN="$<TARGET_FILE:sgcl_test_pkcs11_token>")
        sgcl_test_helpers(${T} $<TARGET_FILE:sgcl_test_pkcs11_token>)
    endforeach()
    # the managed allocations under the pkcs11 registry's lock (DESIGN 685):
    # a program built with assertions on, src/crypto/pkcs11.cpp compiled into
    # it the same way so that the engine's count of a thread's allocations
    # (kept only by code built with assertions) sees what that file
    # allocates; run by tests_crypto as children (crypto/assert/pkcs11_cases.cpp).
    # The static library only: its pkcs11.o is then not linked beside this one
    if(NOT SGCL_SHARED)
        add_executable(tests_crypto_pkcs11_assert_cases crypto/assert/pkcs11_cases.cpp ${PROJECT_SOURCE_DIR}/src/crypto/pkcs11.cpp)
        target_link_libraries(tests_crypto_pkcs11_assert_cases sgcl)
        target_include_directories(tests_crypto_pkcs11_assert_cases PRIVATE ${PROJECT_SOURCE_DIR})
        target_compile_options(tests_crypto_pkcs11_assert_cases PRIVATE -UNDEBUG)
        add_dependencies(tests_crypto_pkcs11_assert_cases sgcl_test_pkcs11_token)
        target_compile_definitions(tests_crypto_pkcs11_assert_cases PRIVATE SGCL_TEST_PKCS11_TOKEN="$<TARGET_FILE:sgcl_test_pkcs11_token>")
        add_dependencies(tests_crypto tests_crypto_pkcs11_assert_cases)
        target_compile_definitions(tests_crypto PRIVATE SGCL_PKCS11_ASSERT_CASES="$<TARGET_FILE:tests_crypto_pkcs11_assert_cases>")
        sgcl_test_helpers(tests_crypto $<TARGET_FILE:tests_crypto_pkcs11_assert_cases>)
    endif()
    if(SGCL_HAVE_BLAKE3)   # BLAKE3's C library, the reference of crypto/blake3.cpp alone (../CMakeLists.txt)
        set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/crypto/blake3.cpp" PROPERTIES
            INCLUDE_DIRECTORIES "${SGCL_BLAKE3_ROOT}/include" COMPILE_DEFINITIONS SGCL_TEST_BLAKE3=1 SKIP_PRECOMPILE_HEADERS ON)
        target_link_libraries(tests_crypto ${SGCL_LIBBLAKE3})
        target_link_libraries(tests_crypto_portable ${SGCL_LIBBLAKE3})
    endif()
else()
    # without OpenSSL (a processor it has no library for: x86-64 under
    # Rosetta on Apple silicon) the ciphers' vectors alone: NIST, RFC and
    # Wycheproof, the contracts, and the paths against each other
    set(SGCL_CRYPTO_VECTOR_SOURCES
        "${CMAKE_CURRENT_SOURCE_DIR}/crypto/cipher_vectors.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/crypto/cipher_wycheproof.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/crypto/cipher_contract.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/crypto/cipher_paths.cpp")
    sgcl_library_variant(sgcl_crypto_portable SGCL_CRYPTO_PORTABLE)
    foreach(T tests_crypto tests_crypto_portable)
        add_executable(${T} main.cpp types.h ${SGCL_CRYPTO_VECTOR_SOURCES})
        target_include_directories(${T} PRIVATE ${PROJECT_SOURCE_DIR})
        add_test(NAME ${T} COMMAND ${T})
        add_dependencies(tests ${T})
    endforeach()
    target_link_libraries(tests_crypto gtest sgcl sgcl_test_memory)
    target_link_libraries(tests_crypto_portable gtest sgcl_crypto_portable sgcl_test_memory)
endif()
sgcl_test_module(time)
# the tz database built in on a system with none (sgcl/time/tzdata.h): zone::load
# pointed at a directory that is not there
sgcl_library_variant(sgcl_time_tzdata SGCL_TIME_NO_SYSTEM_ZONEINFO)
set(SGCL_TEST_LIBRARY sgcl_time_tzdata)
sgcl_test_program(tests_time_tzdata time/tzdata_only)
unset(SGCL_TEST_LIBRARY)
sgcl_test_module(encoding)
# XML and mail in the multi byte encodings of txt: a program of its own,
# which includes their tables (sgcl/txt/encodings/); tests_encoding does not
sgcl_test_program(tests_encoding_cjk encoding_cjk)
sgcl_test_module(slog)
# os_log_platform.cpp renames the SDK's _os_log_impl by a macro before its
# first include of <os/log.h>, to see the call os_log_with_type makes
set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/slog/os_log_platform.cpp" PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
# the collector's lines through slog (DESIGN 283 Q7): SGCL_LOG_PRINT_LEVEL is
# the whole program's and the library's, so a program of its own at level 3,
# linked with the library built at it
sgcl_library_variant(sgcl_log3 SGCL_LOG_PRINT_LEVEL=3)
add_executable(tests_slog_collector_log main.cpp types.h slog/collector_log/collector_log.cpp)
target_link_libraries(tests_slog_collector_log gtest sgcl_log3 sgcl_test_memory)
target_include_directories(tests_slog_collector_log PRIVATE ${PROJECT_SOURCE_DIR})
add_test(NAME tests_slog_collector_log COMMAND tests_slog_collector_log)
add_dependencies(tests tests_slog_collector_log)
# the docs' program, run by tests_slog_collector_log as a child for the lines
# of its exit (TheExitWritesTheLastLines)
# (level 1, its own #define, and the library built at it)
sgcl_library_variant(sgcl_log1 SGCL_LOG_PRINT_LEVEL=1)
add_executable(tests_slog_collector_exit_program slog/collector_log/exit_program.cpp)
target_link_libraries(tests_slog_collector_exit_program sgcl_log1)
target_include_directories(tests_slog_collector_exit_program PRIVATE ${PROJECT_SOURCE_DIR})
add_dependencies(tests_slog_collector_log tests_slog_collector_exit_program)
target_compile_definitions(tests_slog_collector_log PRIVATE SGCL_SLOG_EXIT_PROGRAM="$<TARGET_FILE:tests_slog_collector_exit_program>")
sgcl_test_helpers(tests_slog_collector_log $<TARGET_FILE:tests_slog_collector_exit_program>)
# records at the end of a program (a static's destructor, a buffered target), run as a child the same way
add_executable(tests_slog_exit_cases slog/collector_log/exit_cases.cpp)
target_link_libraries(tests_slog_exit_cases sgcl_log1)
target_include_directories(tests_slog_exit_cases PRIVATE ${PROJECT_SOURCE_DIR})
add_dependencies(tests_slog_collector_log tests_slog_exit_cases)
target_compile_definitions(tests_slog_collector_log PRIVATE SGCL_SLOG_EXIT_CASES="$<TARGET_FILE:tests_slog_exit_cases>")
sgcl_test_helpers(tests_slog_collector_log $<TARGET_FILE:tests_slog_exit_cases>)
sgcl_test_module(net)
# the drop harness (DESIGN 1275): every public type with close() or a stop,
# and every channel a public function returns, dropped without it in three
# cases (a marked case in a process of its own) and collected, its descriptors, threads,
# timers and live objects counted; a program of its own across the modules,
# its table checked against the headers by tools/drop_unclosed.py (the
# ctest drop_unclosed_test in tests/tools)
sgcl_test_module(drop)
# smtp/authentication_results.h alone gives its errors' category and codes (DESIGN 1097): without the precompiled
# headers
set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/net/alone_authentication_results.cpp" PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
# net/tls_identity_password.cpp: OpenSSL's EVP tells which wrong passwords'
# padding reads (DESIGN 849); OpenSSL's headers and definition for that
# source alone, its libcrypto linked into the program
if(SGCL_HAVE_OPENSSL)
    set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/net/tls_identity_password.cpp" PROPERTIES
        INCLUDE_DIRECTORIES "${SGCL_OPENSSL_ROOT}/include" COMPILE_DEFINITIONS SGCL_TEST_OPENSSL=1 SKIP_PRECOMPILE_HEADERS ON)
    target_link_libraries(tests_net ${SGCL_LIBCRYPTO})
endif()
# tests/net/tlsfuzzer: the TLS server against tlsfuzzer's scripts, the
# whole suite once; a program of its own, not a test program (DESIGN 1208),
# skipped (77) without the oracle's archives in ~/Programming/oracles/tlsfuzzer
add_executable(tls_tlsfuzzer net/tlsfuzzer/tlsfuzzer.cpp)
target_link_libraries(tls_tlsfuzzer sgcl)
target_include_directories(tls_tlsfuzzer PRIVATE ${PROJECT_SOURCE_DIR})
target_compile_definitions(tls_tlsfuzzer PRIVATE SGCL_TEST_SOURCE_ROOT="${PROJECT_SOURCE_DIR}" ${SGCL_TEST_GUARD_DEFINITION})
add_dependencies(tests tls_tlsfuzzer)
add_test(NAME tls_tlsfuzzer COMMAND tls_tlsfuzzer)
set_tests_properties(tls_tlsfuzzer PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 3600)

set(SGCL_TEST_LIBRARY ${SGCL_WHITE_BOX_LIBRARY})   # the static library in a shared build (above)
sgcl_test_module(net/http)
unset(SGCL_TEST_LIBRARY)
# a program compiled without -fvisibility=hidden, as a program of its own
# build (run_blocks', a Debug configuration's) is, against the static
# library built with it: the library's test of an object's type (is<U>,
# as<U>) must agree with the typeinfo the program's object made
# (net/http/visibility/default_visibility.cpp, DESIGN 986). The source's
# own option comes after the library's INTERFACE -fvisibility=hidden.
add_executable(http_default_visibility net/http/visibility/default_visibility.cpp)
target_link_libraries(http_default_visibility ${SGCL_WHITE_BOX_LIBRARY})   # the static library in a shared build
set_property(GLOBAL APPEND PROPERTY SGCL_WHITE_BOX_PROGRAMS http_default_visibility)
target_include_directories(http_default_visibility PRIVATE ${PROJECT_SOURCE_DIR})
if(NOT MSVC)
    set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/net/http/visibility/default_visibility.cpp"
        PROPERTIES COMPILE_OPTIONS "-fvisibility=default;-fno-visibility-inlines-hidden")
endif()
add_dependencies(tests http_default_visibility)
add_test(NAME http_default_visibility COMMAND http_default_visibility)
set_tests_properties(http_default_visibility PROPERTIES TIMEOUT 60)
sgcl_test_module(net/imap)
# the client's header alone gives its errors' category and codes (DESIGN 1097): without the precompiled headers
set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/net/imap/alone_client.cpp" PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
set(SGCL_TEST_LIBRARY ${SGCL_WHITE_BOX_LIBRARY})   # the static library in a shared build (above)
sgcl_test_module(net/ssh)
unset(SGCL_TEST_LIBRARY)
set(SGCL_TEST_LIBRARY ${SGCL_WHITE_BOX_LIBRARY})   # the static library in a shared build (above)
sgcl_test_module(net/sftp)
unset(SGCL_TEST_LIBRARY)
sgcl_test_module(net/acme)
# the account key's header alone gives its errors' categories and codes, crypto's and io's (DESIGN 1097): without the precompiled headers
set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/net/acme/alone_key.cpp" PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
sgcl_test_module(net/oauth2)
sgcl_test_module(net/mail)
# the PKCS #11 test token (crypto/pkcs11_token/token.cpp) behind the keys of
# net's protocols: tls::identity::from_key, dkim::signer::from_key (DESIGN 663)
if(TARGET sgcl_test_pkcs11_token)
    foreach(T tests_net tests_mail tests_drop)
        add_dependencies(${T} sgcl_test_pkcs11_token)
        target_compile_definitions(${T} PRIVATE SGCL_TEST_PKCS11_TOKEN="$<TARGET_FILE:sgcl_test_pkcs11_token>")
        sgcl_test_helpers(${T} $<TARGET_FILE:sgcl_test_pkcs11_token>)
    endforeach()
endif()
sgcl_test_module(net/pop3)
# the server's header alone gives its errors' categories and codes, net's and imap's (DESIGN 1097): without the precompiled headers
set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/net/pop3/alone_server.cpp" PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
sgcl_test_module(net/mqtt)
# the client's and the broker's headers alone give their errors' category and codes (DESIGN 1097): without the precompiled headers
set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/net/mqtt/alone_client.cpp"
                            "${CMAKE_CURRENT_SOURCE_DIR}/net/mqtt/alone_broker.cpp" PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
sgcl_test_module(net/ldap)
# the client's header alone gives its errors' category and codes (DESIGN 1097): without the precompiled headers
set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/net/ldap/alone_client.cpp" PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
sgcl_test_module(net/amqp)
sgcl_test_module(net/nats)
# the client's header alone gives its errors' category and codes (DESIGN 1097): without the precompiled headers
set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/net/nats/alone_client.cpp" PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
set(SGCL_TEST_LIBRARY ${SGCL_WHITE_BOX_LIBRARY})   # the static library in a shared build (above)
sgcl_test_module(net/jsonrpc)
unset(SGCL_TEST_LIBRARY)
sgcl_test_module(net/socks5)
set(SGCL_TEST_LIBRARY ${SGCL_WHITE_BOX_LIBRARY})   # the static library in a shared build (above)
sgcl_test_module(net/webdav)
unset(SGCL_TEST_LIBRARY)
sgcl_test_module(net/ntp)
sgcl_test_module(net/grpc)   # gRPC; grpc_interop.cpp runs grpc-go when SGCL_GRPC_GO_INTEROP names its binary
sgcl_test_module(net/s3)
sgcl_test_module(net/saml)
set(SGCL_TEST_LIBRARY ${SGCL_WHITE_BOX_LIBRARY})   # the static library in a shared build (above)
sgcl_test_module(net/dns_server)   # the DNS server; its fuzz harnesses in net/dns_server/fuzz
unset(SGCL_TEST_LIBRARY)
set(SGCL_TEST_LIBRARY ${SGCL_WHITE_BOX_LIBRARY})   # the static library in a shared build (above)
sgcl_test_module(net/snmp)   # SNMP; interop with net-snmp's snmpd, snmptrapd and tools when on the machine
# the client's and the notification's headers alone give their errors' category and codes (DESIGN 1097): without
# the precompiled headers
set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/net/snmp/alone_client.cpp"
                            "${CMAKE_CURRENT_SOURCE_DIR}/net/snmp/alone_notification.cpp" PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
unset(SGCL_TEST_LIBRARY)
set(SGCL_TEST_LIBRARY ${SGCL_WHITE_BOX_LIBRARY})   # the static library in a shared build (above)
sgcl_test_module(net/dtls)   # DTLS 1.2 and 1.3; interop with openssl s_client/s_server -dtls1_2 when on the machine
unset(SGCL_TEST_LIBRARY)
sgcl_test_module(codec)
# codec's kernels have a road of 128-bit vectors (NEON, SSE2) and one in
# plain C++: the same sources built for the second, every file checked on both
sgcl_library_variant(sgcl_codec_portable SGCL_CODEC_PORTABLE)
set(SGCL_TEST_LIBRARY sgcl_codec_portable)
sgcl_test_program(tests_codec_portable codec)
unset(SGCL_TEST_LIBRARY)
# office: spreadsheets, Avro containers, Arrow IPC (DESIGN 619); its
# oracles are programs (tests/office/oracle/*.py, run by the scratch venv
# ~/Programming/oracles/venv-g14; 7zz for nothing here), skipped without them
sgcl_test_module(office)
# the public API across the modules: the public names of what a program sees (DESIGN 1036, 1049) and every
# error type's message() escaping the text from outside (RULES 4 "Errors")
sgcl_test_module(api)
# the memory meter's own tests (common/memory_meter.h)
sgcl_test_program(tests_memory_meter common/memory_meter)

add_executable(static_init_test core/static_init.cpp core/static_init_factory.cpp core/static_init.h)
target_link_libraries(static_init_test gtest sgcl sgcl_test_memory)
target_include_directories(static_init_test PRIVATE ${PROJECT_SOURCE_DIR})
add_test(NAME static_init_test COMMAND static_init_test)
add_dependencies(tests static_init_test)

# teardown.cpp: the library used from a static destructor, after the main
# thread's Thread is gone (its object is the process, not a test case): once
# with a global unique_ptr, once with a thread_local destroyed after the Thread.
add_executable(teardown_test core/teardown.cpp)
target_link_libraries(teardown_test sgcl)
target_include_directories(teardown_test PRIVATE ${PROJECT_SOURCE_DIR})
add_test(NAME teardown_test COMMAND teardown_test)
add_dependencies(tests teardown_test)

add_executable(teardown_thread_local_test core/teardown.cpp)
target_compile_definitions(teardown_thread_local_test PRIVATE TEARDOWN_THREAD_LOCAL=1)
target_link_libraries(teardown_thread_local_test sgcl)
target_include_directories(teardown_thread_local_test PRIVATE ${PROJECT_SOURCE_DIR})
add_test(NAME teardown_thread_local_test COMMAND teardown_thread_local_test)
add_dependencies(tests teardown_thread_local_test)

# log_level_program.cpp: a program built at another SGCL_LOG_PRINT_LEVEL than
# the library it links (2, or 1 where the library's settings give 2). The
# level is in the link-time tag (sgcl/core/detail/settings.h:
# SGCL_ABI_SYMBOL), so the program must compile and fail to link: the test
# builds it (outside `all` and `tests`) and passes when the linker names its
# tag undefined, sgcl_abi_v7_<sanitizer>_g<G>_sp<SP>_l<level>
set(SGCL_LOG_LEVEL_PROGRAM 2)
if(SGCL_DEFINITIONS MATCHES "SGCL_LOG_PRINT_LEVEL=2")
    set(SGCL_LOG_LEVEL_PROGRAM 1)
endif()
add_executable(log_level_program EXCLUDE_FROM_ALL core/log_level_program.cpp)
target_compile_definitions(log_level_program PRIVATE SGCL_LOG_PRINT_LEVEL=${SGCL_LOG_LEVEL_PROGRAM})
target_link_libraries(log_level_program sgcl)
target_include_directories(log_level_program PRIVATE ${PROJECT_SOURCE_DIR})
add_test(NAME log_level_program
    COMMAND ${CMAKE_COMMAND} --build ${PROJECT_BINARY_DIR} --target log_level_program --config $<CONFIG>)
set_tests_properties(log_level_program PROPERTIES
    PASS_REGULAR_EXPRESSION "sgcl_abi_v7_[a-z]+_g[0-9]+_sp[0-9]+_l${SGCL_LOG_LEVEL_PROGRAM}"
    TIMEOUT 600)

# tunable_program.cpp: a program built with other values of the tunables
# than its library (DESIGN 573): it compiles, links and reads the library's
# values, its own -D reaching nothing. With a library built with none of
# the fourteen settings sgcl::config exports (SGCL_DEFINITIONS: the seven
# below and the seven the program defines in its source), the values read
# are checked against the defaults; with any of them, only against the
# program's own values.
add_executable(tunable_program core/tunable_program.cpp)
target_compile_definitions(tunable_program PRIVATE SGCL_WORKERS=7 SGCL_WORKER_SPIN_US=3 SGCL_BLOCKING_THREADS=5
    SGCL_BLOCKING_IDLE_MS=1 SGCL_BACKOFF_MAX=2 SGCL_SWEEP_THREADS_MAX=3 SGCL_HEAP_FREE_CHUNK_RESERVE=1)
if(SGCL_DEFINITIONS MATCHES "SGCL_(WORKERS|WORKER_SPIN_US|BLOCKING_THREADS|BLOCKING_IDLE_MS|BACKOFF_MAX|SWEEP_THREADS_MAX|HEAP_FREE_CHUNK_RESERVE|HEAP_TRIM_IDLE_CYCLES|RELEASE_THREAD_PAGES|MARK_OBJECT_THRESHOLD|MARK_PREFETCH_WINDOW|HELPERS_GROWTH_THRESHOLD|HELPERS_BUDGET_START|STACK_SP_TAG_MASK)=")
    target_compile_definitions(tunable_program PRIVATE TUNABLE_DEFAULTS=0)
else()
    target_compile_definitions(tunable_program PRIVATE TUNABLE_DEFAULTS=1)
endif()
target_link_libraries(tunable_program sgcl)
target_include_directories(tunable_program PRIVATE ${PROJECT_SOURCE_DIR})
add_dependencies(tests tunable_program)
add_test(NAME tunable_program COMMAND tunable_program)
set_tests_properties(tunable_program PROPERTIES TIMEOUT 60)

# env_settings.cpp: the settings of the environment (SGCL_WORKERS,
# SGCL_WORKER_SPIN_US, SGCL_BLOCKING_THREADS, SGCL_MEMORY_LIMIT), each read
# once where it is first needed, so each case is a process of its own with
# the variables set before it starts
add_executable(env_settings_test async/env_settings.cpp)
target_link_libraries(env_settings_test sgcl)
target_include_directories(env_settings_test PRIVATE ${PROJECT_SOURCE_DIR})
add_dependencies(tests env_settings_test)
add_test(NAME env_settings_workers COMMAND env_settings_test workers)
set_tests_properties(env_settings_workers PROPERTIES ENVIRONMENT "SGCL_WORKERS=3;SGCL_WORKER_SPIN_US=5;SGCL_BLOCKING_THREADS=7" TIMEOUT 60)
add_test(NAME env_settings_explicit COMMAND env_settings_test explicit)
set_tests_properties(env_settings_explicit PROPERTIES ENVIRONMENT "SGCL_WORKERS=3;SGCL_WORKER_SPIN_US=5;SGCL_BLOCKING_THREADS=7" TIMEOUT 60)
add_test(NAME env_settings_memory COMMAND env_settings_test memory 67108864)
set_tests_properties(env_settings_memory PROPERTIES ENVIRONMENT "SGCL_MEMORY_LIMIT=64M" TIMEOUT 60)
add_test(NAME env_settings_percent COMMAND env_settings_test percent 50)
set_tests_properties(env_settings_percent PROPERTIES ENVIRONMENT "SGCL_MEMORY_LIMIT=50%" TIMEOUT 60)
add_test(NAME env_settings_invalid COMMAND env_settings_test invalid)
set_tests_properties(env_settings_invalid PROPERTIES ENVIRONMENT "SGCL_WORKERS=abc;SGCL_MEMORY_LIMIT=12Q" TIMEOUT 60)

# The headers' budget: compiled alone, the forbidden standard headers, the
# lines, the parse times and the bodies left in the headers (headers/)
add_subdirectory(headers)

# The deterministic simulation (DESIGN 531, 609): its tests link the
# library's simulation variant (SGCL_BUILD_SIMULATION builds it); the
# simulated disk's are tests_io's, in any build
if(SGCL_BUILD_SIMULATION)
    set(SGCL_TEST_LIBRARY sgcl_sim)
    sgcl_test_program(tests_sim sim "${CMAKE_CURRENT_SOURCE_DIR}/sim/workers_program.cpp")
    unset(SGCL_TEST_LIBRARY)
    # explore's worker processes: a program of its own, whose main calls sim::init
    add_executable(tests_sim_workers sim/workers_program.cpp)
    target_link_libraries(tests_sim_workers sgcl_sim)
    target_include_directories(tests_sim_workers PRIVATE ${PROJECT_SOURCE_DIR})
    add_dependencies(tests tests_sim_workers)
    add_test(NAME tests_sim_workers COMMAND tests_sim_workers)
    set_tests_properties(tests_sim_workers PROPERTIES TIMEOUT 600)

    # The variant in the link-time tag: an object built for the library
    # without the simulation, linked with sgcl_sim, and one built for
    # sgcl_sim, linked with sgcl, both fail to link, naming the tag of their
    # own build (outside `all`: ctest builds them and reads the linker)
    add_library(abi_mix_plain_obj OBJECT EXCLUDE_FROM_ALL core/abi_mix.cpp)
    target_link_libraries(abi_mix_plain_obj PRIVATE sgcl)
    add_executable(abi_mix_plain_on_sim EXCLUDE_FROM_ALL $<TARGET_OBJECTS:abi_mix_plain_obj>)
    target_link_libraries(abi_mix_plain_on_sim sgcl_sim)
    add_test(NAME abi_mix_plain_on_sim
        COMMAND ${CMAKE_COMMAND} --build ${PROJECT_BINARY_DIR} --target abi_mix_plain_on_sim --config $<CONFIG>)
    set_tests_properties(abi_mix_plain_on_sim PROPERTIES
        PASS_REGULAR_EXPRESSION "sgcl_abi_v7_[a-z]+_g[0-9]+_sp[0-9]+_l[0-9]+_r[0-9]+_sim0"
        TIMEOUT 900)
    add_library(abi_mix_sim_obj OBJECT EXCLUDE_FROM_ALL core/abi_mix.cpp)
    target_link_libraries(abi_mix_sim_obj PRIVATE sgcl_sim)
    add_executable(abi_mix_sim_on_plain EXCLUDE_FROM_ALL $<TARGET_OBJECTS:abi_mix_sim_obj>)
    target_link_libraries(abi_mix_sim_on_plain sgcl)
    add_test(NAME abi_mix_sim_on_plain
        COMMAND ${CMAKE_COMMAND} --build ${PROJECT_BINARY_DIR} --target abi_mix_sim_on_plain --config $<CONFIG>)
    set_tests_properties(abi_mix_sim_on_plain PROPERTIES
        PASS_REGULAR_EXPRESSION "sgcl_abi_v7_[a-z]+_g[0-9]+_sp[0-9]+_l[0-9]+_r[0-9]+_sim1"
        TIMEOUT 900)
endif()

# box<T> refuses a type derived from T (DESIGN 600): each case must fail to
# compile (ctest builds it and reads its output), refused by box's
# constraints: no constructor or assignment matches; the control, T
# itself, compiles and runs
foreach(CASE VALUE ASSIGN IN_PLACE FROM_BOX ASSIGN_BOX)
    string(TOLOWER ${CASE} LOWER)
    add_library(box_slicing_${LOWER} OBJECT EXCLUDE_FROM_ALL compile_fail/box_slicing.cpp)
    target_compile_definitions(box_slicing_${LOWER} PRIVATE BOX_SLICING_${CASE})
    target_include_directories(box_slicing_${LOWER} PRIVATE ${PROJECT_SOURCE_DIR})
    add_test(NAME box_slicing_${LOWER} COMMAND ${CMAKE_COMMAND} --build ${PROJECT_BINARY_DIR} --target box_slicing_${LOWER})
    set_tests_properties(box_slicing_${LOWER} PROPERTIES PASS_REGULAR_EXPRESSION "no matching constructor for initialization of 'sgcl::box<|no viable conversion from '[^']*Derived' to 'sgcl::box<|no viable overloaded '='")
endforeach()
add_executable(box_slicing_control compile_fail/box_slicing.cpp)
target_link_libraries(box_slicing_control sgcl)
target_include_directories(box_slicing_control PRIVATE ${PROJECT_SOURCE_DIR})
add_test(NAME box_slicing_control COMMAND box_slicing_control)
add_dependencies(tests box_slicing_control)

# The white-box sources of programs that otherwise test the shared library
# (DESIGN 931): in a shared build each source here reaches a function of the
# library's private headers (src/), which the shared library does not export
# (RULES 7: private classes are never exported for tests), or replaces a
# function of the system's for the library's own calls (DESIGN 1106), and is moved from
# its program into <program>_white_box, the same flags and libraries with the
# static library (SGCL_WHITE_BOX_LIBRARY) for sgcl, so that the rest of the
# program still links and tests the shared one; what a moved source tests of
# the public API runs on the static library there. A static build keeps every
# source in its program, unchanged.
#   compress/openpgp_hooks.cpp: crypto::openpgp::detail (src/crypto/openpgp/pgp.h)
#   crypto/ecc_dudect.cpp: crypto::detail::c448::base_mul, declared by the test (src/crypto/curve448.cpp)
#   crypto/secret_residue.cpp: crypto::detail::c448::base_mul and sc_reduce, declared by the test (src/crypto/curve448.cpp),
#     openpgp::detail::rsa_key_of and cfb_decrypt (src/crypto/openpgp/pgp.h)
#   crypto/openpgp_gpg.cpp, openpgp_lengths.cpp, openpgp_rfc.cpp: crypto::openpgp::detail (src/crypto/openpgp/pgp.h, hook.h)
#   encoding/flatbuffers.cpp: encoding::detail::FbBuilder, FbTable (src/encoding/detail/flatbuffers.h)
#   encoding/plain_copies_decision.cpp: encoding::detail::written_by_keys, plain_copies_gathered (src/encoding/detail/plain_copies.h),
#     avro_held_walks (src/encoding/detail/avro_schema.h)
#   encoding/protobuf_index.cpp: encoding::detail::pb_general_indexed, pb_general_steps (src/encoding/detail/protobuf_index.h)
#   encoding/protobuf_pointer_holds.cpp: encoding::detail::pb_pointer_holds, pb_holds_decided (src/encoding/detail/protobuf_index.h)
#   encoding/xml_schema.cpp: encoding::detail::xsd_* (src/encoding/detail/xsd_compile.h)
#   io/heap_refused.cpp: no private header; its realloc, which refuses read_all's growth, reaches only a library
#     linked into the program (the shared library's calls bind to the system's on macOS: DESIGN 1106)
#   office/arrow_union_detail.cpp: office::detail::SchemaData's union lookups (src/office/arrow_state.h)
#   office/encryption.cpp, module_review_detail.cpp, module_review_json.cpp, span_contract.cpp, xlsx_write.cpp: office::detail
#     (src/office/detail/, src/office/arrow_state.h),
#     compress::zip::detail::WriterAccess (src/compress/zip_state.h)
#
# HELPERS (after the moved sources): units of the test's own the moved sources
# call (a test helper with a definition of its own, such as crypto's
# freed-block watch, freed_watch.cpp): compiled into both programs, left in the
# function's program and added to the white-box one (DESIGN 1105: the shared
# build's tests_crypto_white_box did not link, openpgp_gpg.cpp calling the
# watch that only secret_bytes.cpp defined)
function(sgcl_white_box_sources TARGET)
    cmake_parse_arguments(WB "" "" "HELPERS" ${ARGN})
    # the moved sources, by program, for shared_exports' list of the objects
    # of the programs that link the shared library (below)
    foreach(F ${WB_UNPARSED_ARGUMENTS})
        set_property(GLOBAL APPEND PROPERTY SGCL_WHITE_BOX_MOVED "${TARGET}.dir/${F}")
    endforeach()
    if(NOT SGCL_SHARED OR NOT TARGET ${TARGET})
        return()
    endif()
    set(MOVED "")
    foreach(F ${WB_UNPARSED_ARGUMENTS})
        list(APPEND MOVED "${CMAKE_CURRENT_SOURCE_DIR}/${F}")
    endforeach()
    set(HELPERS "")
    foreach(F ${WB_HELPERS})
        list(APPEND HELPERS "${CMAKE_CURRENT_SOURCE_DIR}/${F}")
    endforeach()
    get_target_property(SOURCES ${TARGET} SOURCES)
    list(REMOVE_ITEM SOURCES ${MOVED})
    set_target_properties(${TARGET} PROPERTIES SOURCES "${SOURCES}")
    set(WHITE ${TARGET}_white_box)
    add_executable(${WHITE} main.cpp types.h ${MOVED} ${HELPERS})
    foreach(P INCLUDE_DIRECTORIES COMPILE_DEFINITIONS COMPILE_OPTIONS LINK_OPTIONS PRECOMPILE_HEADERS)
        get_target_property(V ${TARGET} ${P})
        if(V)
            set_property(TARGET ${WHITE} PROPERTY ${P} "${V}")
        endif()
    endforeach()
    get_target_property(LIBRARIES ${TARGET} LINK_LIBRARIES)
    list(TRANSFORM LIBRARIES REPLACE "^sgcl$" ${SGCL_WHITE_BOX_LIBRARY})
    target_link_libraries(${WHITE} ${LIBRARIES})
    get_target_property(DEPENDENCIES ${TARGET} MANUALLY_ADDED_DEPENDENCIES)
    if(DEPENDENCIES)
        add_dependencies(${WHITE} ${DEPENDENCIES})
    endif()
    add_test(NAME ${WHITE} COMMAND ${WHITE})
    add_dependencies(tests ${WHITE})
endfunction()
sgcl_white_box_sources(tests_compress compress/openpgp_hooks.cpp)
sgcl_white_box_sources(tests_crypto crypto/ecc_dudect.cpp crypto/openpgp_gpg.cpp crypto/openpgp_lengths.cpp crypto/openpgp_rfc.cpp crypto/secret_residue.cpp crypto/secret_surface.cpp HELPERS crypto/freed_watch.cpp)
sgcl_white_box_sources(tests_encoding encoding/flatbuffers.cpp encoding/plain_copies_decision.cpp encoding/protobuf_index.cpp encoding/protobuf_pointer_holds.cpp encoding/xml_schema.cpp)
sgcl_white_box_sources(tests_async async/plain_refused.cpp)
sgcl_white_box_sources(tests_io io/heap_refused.cpp)
sgcl_white_box_sources(tests_office office/arrow_union_detail.cpp office/encryption.cpp office/module_review_detail.cpp office/module_review_json.cpp office/span_contract.cpp office/xlsx_write.cpp)

# IoWatch_Tests.FiftyThousandFiles makes 50 000 files in a watched directory:
# on macOS that burst holds FSEvents' daemon (fseventsd, one per machine)
# minutes behind, and every stream of the machine waits with it (DESIGN 995
# point 5 (c): a stream made right after it got no callback in 300 s). A
# ctest entry of its own (DESIGN 1034): tests_io's own entry runs every
# other test (GTEST_FILTER, which a filter on the command line overrides, so
# a direct run of the program still runs it), and the burst runs alone
# (RUN_SERIAL) after the programs whose tests wait on the system's watch
# (DEPENDS orders it after them when they run; a name not registered, as
# tests_sim without the simulation's build, is passed over)
add_test(NAME tests_io_watch_burst COMMAND tests_io --gtest_filter=IoWatch_Tests.FiftyThousandFiles)
set_tests_properties(tests_io PROPERTIES ENVIRONMENT "GTEST_FILTER=-IoWatch_Tests.FiftyThousandFiles")
set_tests_properties(tests_io_watch_burst PROPERTIES RUN_SERIAL TRUE DEPENDS "tests_io;tests_io_file_limit;tests_txt;tests_http;tests_sim")

# The tables of peer stores (package 1270, tests/common/peer_stores.h): a
# ctest a module's table, its rows the stores rules_lint G6 lists in the
# module (tests/tools/peer_stores_test.py holds the two together); the
# program's own entry runs them too
foreach(M codec compress io office txt)
    add_test(NAME peer_stores_${M} COMMAND tests_${M} --gtest_filter=*PeerStores_*)
    set_tests_properties(peer_stores_${M} PROPERTIES TIMEOUT 600)
endforeach()

# The objects of the programs that link the library itself (sgcl, the
# shared library in a shared build), for shared_exports' check of the
# functions a test calls (tests/headers, DESIGN 1105): a program that calls
# a function the library defines but does not export links only in a static
# build. White-box programs and the sources the shared build moves into them
# link the static library there and are left out ("skip" lines), as the
# whole programs that link SGCL_WHITE_BOX_LIBRARY (SGCL_WHITE_BOX_PROGRAMS:
# sgcl in a static build, the static library in a shared one) are in both
# builds; the variants' programs link a variant
get_directory_property(SGCL_EXPORT_TARGETS BUILDSYSTEM_TARGETS)
get_property(SGCL_EXPORT_WHITE_BOX GLOBAL PROPERTY SGCL_WHITE_BOX_PROGRAMS)
set(SGCL_EXPORT_PROGRAM_OBJECTS "")
foreach(T ${SGCL_EXPORT_TARGETS})
    get_target_property(SGCL_EXPORT_TYPE ${T} TYPE)
    get_target_property(SGCL_EXPORT_LIBS ${T} LINK_LIBRARIES)
    if(SGCL_EXPORT_TYPE STREQUAL "EXECUTABLE" AND NOT T MATCHES "_white_box$" AND NOT T IN_LIST SGCL_EXPORT_WHITE_BOX
       AND SGCL_EXPORT_LIBS AND "sgcl" IN_LIST SGCL_EXPORT_LIBS)
        list(APPEND SGCL_EXPORT_PROGRAM_OBJECTS "$<TARGET_OBJECTS:${T}>")
    endif()
endforeach()
get_property(SGCL_EXPORT_MOVED GLOBAL PROPERTY SGCL_WHITE_BOX_MOVED)
set(SGCL_EXPORT_SKIPS "")
foreach(M ${SGCL_EXPORT_MOVED})
    string(APPEND SGCL_EXPORT_SKIPS "skip ${M}\n")
endforeach()
file(GENERATE OUTPUT ${PROJECT_BINARY_DIR}/tests/shared_exports_programs.txt
     CONTENT "${SGCL_EXPORT_SKIPS}$<JOIN:${SGCL_EXPORT_PROGRAM_OBJECTS},\n>\n")

# The rules lint plugin (DESIGN 751) on every program and object of the
# tests made above; the variants of the library have it from sgcl_add_library
if(SGCL_RULES_LINT_PLUGIN_OPTIONS)
    get_directory_property(SGCL_TEST_TARGETS BUILDSYSTEM_TARGETS)
    foreach(T ${SGCL_TEST_TARGETS})
        get_target_property(SGCL_TEST_TARGET_TYPE ${T} TYPE)
        if(SGCL_TEST_TARGET_TYPE MATCHES "EXECUTABLE|STATIC_LIBRARY|SHARED_LIBRARY|MODULE_LIBRARY|OBJECT_LIBRARY")
            sgcl_rules_lint_plugin(${T})
        endif()
    endforeach()
endif()
# the helpers' lists (sgcl_test_helpers above)
get_property(SGCL_TEST_HELPER_PROGRAMS GLOBAL PROPERTY SGCL_TEST_HELPER_PROGRAMS)
if(SGCL_TEST_HELPER_PROGRAMS)
    list(REMOVE_DUPLICATES SGCL_TEST_HELPER_PROGRAMS)
endif()
foreach(P ${SGCL_TEST_HELPER_PROGRAMS})
    get_property(HELPERS GLOBAL PROPERTY SGCL_TEST_HELPERS_${P})
    list(REMOVE_DUPLICATES HELPERS)
    list(JOIN HELPERS "\n" TEXT)
    file(GENERATE OUTPUT ${PROJECT_BINARY_DIR}/tests/helpers/${P}.txt CONTENT "${TEXT}\n")
endforeach()
