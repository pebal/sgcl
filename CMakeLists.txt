cmake_minimum_required(VERSION 3.18)
project(SGCL LANGUAGES CXX)

# A directory configured before with another compiler keeps it: CMake reads
# a toolchain file only at the first configure, and names it "not used" after.
# tools/brew_clang.cmake sets SGCL_BREW_CLANG_VERSION when it is read (DESIGN 750)
if(CMAKE_TOOLCHAIN_FILE MATCHES "brew_clang\\.cmake$" AND NOT DEFINED SGCL_BREW_CLANG_VERSION)
    message(FATAL_ERROR "${CMAKE_BINARY_DIR} was configured with ${CMAKE_CXX_COMPILER}, not with "
        "tools/brew_clang.cmake: configure it afresh (cmake --preset <name> --fresh)")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Whether this tree is the project being configured, or a part of another one
# that took it with add_subdirectory (README.md, "Dependencies and usage";
# ctest subproject_check). There CMAKE_SOURCE_DIR and CMAKE_BINARY_DIR are the
# other project's: the library's own files are named from PROJECT_SOURCE_DIR,
# what its build makes from PROJECT_BINARY_DIR, in the tests' and the
# benchmarks' CMakeLists.txt too. (PROJECT_IS_TOP_LEVEL is CMake 3.21's.)
if(CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)
    set(SGCL_TOP_LEVEL ON)
else()
    set(SGCL_TOP_LEVEL OFF)
endif()

# A setting that is no ON/OFF option: a cache entry, as set(... CACHE) makes
# one, but a plain variable another project set before add_subdirectory stays
# in force, as it does for option(). In this CMake's policies (CMP0126 OLD)
# set(... CACHE) removes such a variable from the scope it runs in when it
# makes the entry, so that project's setting would count from its second
# configure on and not in the first; here that scope is the function's own.
function(sgcl_setting NAME DEFAULT TYPE DOC)
    set(${NAME} "${DEFAULT}" CACHE ${TYPE} "${DOC}")
endfunction()

# The tests are the library's own work: built by default where it is the
# project itself, not in another project that uses it. The benchmarks are
# built where they are asked for alone (the presets agent-* and apple-* ask)
option(SGCL_BUILD_TESTS "Build unit and stress tests (requires external/googletest)" ${SGCL_TOP_LEVEL})
option(SGCL_BUILD_BENCHMARKS "Build benchmarks (always optimized)" OFF)
sgcl_setting(SGCL_SANITIZER "" STRING "Sanitizer for everything this tree builds: address, address,undefined, thread or empty")
set_property(CACHE SGCL_SANITIZER PROPERTY STRINGS "" address "address,undefined" thread)

# Sanitizer flags applied to everything built in this tree (the library,
# tests, benchmarks, googletest); set before the library, whose objects must
# be built alike (sgcl/core/config.h: SGCL_BUILD_SYMBOL). In another project
# they reach no target of its own by the directory, so sgcl_add_library gives
# them to the programs that link the library. address,undefined
# adds the undefined-behaviour sanitizer to the address one (the agent-asan
# preset, DESIGN 750); MSVC has no undefined-behaviour sanitizer and builds
# address alone.
set(SGCL_SANITIZER_COMPILE_OPTIONS "")
set(SGCL_SANITIZER_LINK_OPTIONS "")
if(SGCL_SANITIZER)
    string(REPLACE "," ";" SGCL_SANITIZER_LIST "${SGCL_SANITIZER}")
    if(MSVC)
        if("undefined" IN_LIST SGCL_SANITIZER_LIST)
            list(REMOVE_ITEM SGCL_SANITIZER_LIST undefined)
            message(STATUS "SGCL: MSVC has no undefined-behaviour sanitizer: building with /fsanitize=address alone")
        endif()
        string(REPLACE ";" "," SGCL_SANITIZER_MSVC "${SGCL_SANITIZER_LIST}")
        set(SGCL_SANITIZER_COMPILE_OPTIONS /fsanitize=${SGCL_SANITIZER_MSVC})
    else()
        set(SGCL_SANITIZER_COMPILE_OPTIONS -fsanitize=${SGCL_SANITIZER} -fno-omit-frame-pointer -g)
        set(SGCL_SANITIZER_LINK_OPTIONS -fsanitize=${SGCL_SANITIZER})
        if("address" IN_LIST SGCL_SANITIZER_LIST AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
            # locals must stay on the real stack: the collector scans it for roots
            list(APPEND SGCL_SANITIZER_COMPILE_OPTIONS -fsanitize-address-use-after-return=never)
        endif()
    endif()
    add_compile_options(${SGCL_SANITIZER_COMPILE_OPTIONS})
    add_link_options(${SGCL_SANITIZER_LINK_OPTIONS})
    message(STATUS "SGCL: building with -fsanitize=${SGCL_SANITIZER}")
endif()

# The integer-wrap build (SGCL_OVERFLOW_CHECKS, the preset agent-overflow;
# docs/tools/overflow_checks.md), set before the library as the sanitizers are
include(${PROJECT_SOURCE_DIR}/tools/overflow_checks.cmake)

# A function that falls off its end without a value stops the build (package
# 1437): in every target of this tree, the library and its variants, the tests,
# the benchmarks, googletest, and in no target of another project that takes
# the library (a directory's options reach the directories below it alone).
# A plain function returning a task with no co_
# statement (package 1433's first cut of a fix) returns nothing at all, which
# clang printed as a warning while the build passed. The fuzz harnesses,
# compiled by tests/fuzz/run.sh's own command, carry the same flag; the docs'
# programs (tools/run_blocks.py) fail on any warning already. clang and GCC
# alone: MSVC's C4715
# also stands after a switch that covers every enumerator, a form the tree
# writes. Its test: ctest return_type_falls_off (tests/tools/CMakeLists.txt).
if(NOT MSVC)
    add_compile_options(-Werror=return-type)
endif()

# The flags with which the tools' ctests call the compiler themselves
# (layout_asserts, shared_exports, the compile_fail cases):
# the build's CMAKE_CXX_FLAGS and its SDK, so a tool parses the headers as the
# build's rules compile them. Under tools/brew_clang.cmake (the agent-*
# presets, DESIGN 750) these carry the system's libc++ headers, without which
# Homebrew's clang would read its own; empty in a build on Apple's clang
# with no flags of its own. One string, as CMAKE_CXX_FLAGS is.
set(SGCL_TOOL_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
if(APPLE AND CMAKE_OSX_SYSROOT)
    string(APPEND SGCL_TOOL_CXX_FLAGS " -isysroot ${CMAKE_OSX_SYSROOT}")
endif()
string(STRIP "${SGCL_TOOL_CXX_FLAGS}" SGCL_TOOL_CXX_FLAGS)
separate_arguments(SGCL_TOOL_CXX_FLAG_LIST UNIX_COMMAND "${SGCL_TOOL_CXX_FLAGS}")

# The rules lint as a compiler plugin (tools/rules_lint, DESIGN 641, 751): in
# every compile of the library and of the tests, so that a finding reaches the
# author in the build of the change. A new gate finding is an error of the
# compile, one the baseline (tools/rules_lint_baseline.txt) holds or a
# `// rules-lint: ok <reason>` mark covers a warning; the run over the whole
# tree (tools/rules_lint.py) stays the gate for what one unit cannot tell. The
# plugin is built at configure by tools/rules_lint/build.sh --plugin against
# Homebrew's LLVM, and loads only into that LLVM's clang: on by default under
# tools/brew_clang.cmake (the agent-* presets), off otherwise (the apple-*
# presets: Apple's clang cannot load it), and only when sgcl is the top-level
# project. Another compiler than <LLVM>/bin/clang++ fails the configure;
# then an LLVM without LibTooling fails it with the lint's message
# (SGCL_RULES_LINT_PLUGIN=OFF builds without the plugin either way). A change
# of the lint's source or of build.sh (both in the plugin's hash), or a
# plugin gone from its cache, configures the tree again.
# SGCL_RULES_LINT_PLUGIN_PATH names a plugin built elsewhere, which the
# compiles load instead of the one build.sh makes from this tree: the build
# seat (tools/build_seat.py, DESIGN 1303, 1322) builds it from
# conservative-stack's tip, so that a package changing the lint, built by the
# seat over that tip, does not change every unit's command line; empty (the
# default), the plugin is this tree's own.
sgcl_setting(SGCL_RULES_LINT_PLUGIN_PATH "" FILEPATH "A rules lint plugin built elsewhere, loaded instead of this tree's (the build seat's, DESIGN 1303); empty: this tree's own")
if(DEFINED SGCL_BREW_CLANG_VERSION AND SGCL_TOP_LEVEL)
    set(SGCL_RULES_LINT_PLUGIN_DEFAULT ON)
else()
    set(SGCL_RULES_LINT_PLUGIN_DEFAULT OFF)
endif()
option(SGCL_RULES_LINT_PLUGIN "Compile the library and the tests with the rules lint as a clang plugin (tools/rules_lint; Homebrew's clang alone)" ${SGCL_RULES_LINT_PLUGIN_DEFAULT})
set(SGCL_RULES_LINT_PLUGIN_OPTIONS "")
if(SGCL_RULES_LINT_PLUGIN)
    if(DEFINED ENV{LLVM})
        set(SGCL_RULES_LINT_LLVM "$ENV{LLVM}")
    else()
        set(SGCL_RULES_LINT_LLVM /opt/homebrew/opt/llvm)
    endif()
    get_filename_component(SGCL_RULES_LINT_CLANG "${SGCL_RULES_LINT_LLVM}/bin/clang++" REALPATH)
    get_filename_component(SGCL_BUILD_CLANG "${CMAKE_CXX_COMPILER}" REALPATH)
    if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang" OR NOT SGCL_BUILD_CLANG STREQUAL SGCL_RULES_LINT_CLANG)
        message(FATAL_ERROR "SGCL_RULES_LINT_PLUGIN: the rules lint plugin loads only into the clang it is built "
            "with, ${SGCL_RULES_LINT_LLVM}/bin/clang++ (tools/brew_clang.cmake, the agent-* presets); this build's "
            "compiler is ${CMAKE_CXX_COMPILER}. Configure with the toolchain file, or with -DSGCL_RULES_LINT_PLUGIN=OFF")
    endif()
    if(SGCL_RULES_LINT_PLUGIN_PATH)
        if(NOT EXISTS "${SGCL_RULES_LINT_PLUGIN_PATH}")
            message(FATAL_ERROR "SGCL_RULES_LINT_PLUGIN_PATH: no plugin at ${SGCL_RULES_LINT_PLUGIN_PATH}")
        endif()
        set(SGCL_RULES_LINT_BUILD_RC 0)
        set(SGCL_RULES_LINT_BUILD_OUT "${SGCL_RULES_LINT_PLUGIN_PATH}")
    else()
        execute_process(COMMAND sh ${PROJECT_SOURCE_DIR}/tools/rules_lint/build.sh --plugin
            OUTPUT_VARIABLE SGCL_RULES_LINT_BUILD_OUT ERROR_VARIABLE SGCL_RULES_LINT_BUILD_ERR
            RESULT_VARIABLE SGCL_RULES_LINT_BUILD_RC OUTPUT_STRIP_TRAILING_WHITESPACE)
    endif()
    if(SGCL_RULES_LINT_BUILD_RC EQUAL 77)
        string(STRIP "${SGCL_RULES_LINT_BUILD_ERR}" SGCL_RULES_LINT_BUILD_ERR)
        message(FATAL_ERROR "${SGCL_RULES_LINT_BUILD_ERR}; SGCL_RULES_LINT_PLUGIN=OFF builds without the plugin")
    elseif(NOT SGCL_RULES_LINT_BUILD_RC EQUAL 0)
        message(FATAL_ERROR "SGCL_RULES_LINT_PLUGIN: the plugin did not build:\n${SGCL_RULES_LINT_BUILD_OUT}\n${SGCL_RULES_LINT_BUILD_ERR}")
    endif()
    string(REGEX REPLACE ".*\n" "" SGCL_RULES_LINT_PLUGIN_FILE "${SGCL_RULES_LINT_BUILD_OUT}")
    set(SGCL_RULES_LINT_BASELINE "${PROJECT_SOURCE_DIR}/tools/rules_lint_baseline.txt")
    set(SGCL_RULES_LINT_PLUGIN_OPTIONS
        "-fplugin=${SGCL_RULES_LINT_PLUGIN_FILE}"
        "-fplugin-arg-sgcl_rules_lint-root=${PROJECT_SOURCE_DIR}"
        "-fplugin-arg-sgcl_rules_lint-baseline=${SGCL_RULES_LINT_BASELINE}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        tools/rules_lint/rules_lint.cpp tools/rules_lint/baseline.h tools/rules_lint/build.sh
        "${SGCL_RULES_LINT_PLUGIN_FILE}")
    message(STATUS "SGCL: the rules lint plugin in every compile of the library and the tests (${SGCL_RULES_LINT_PLUGIN_FILE})")
endif()
# The plugin's options on a target the lint reads: the library and its
# variants (sgcl_add_library), every program and object of tests/
function(sgcl_rules_lint_plugin TARGET)
    if(SGCL_RULES_LINT_PLUGIN_OPTIONS)
        get_target_property(SGCL_RULES_LINT_HAS ${TARGET} COMPILE_OPTIONS)
        if(NOT SGCL_RULES_LINT_HAS OR NOT "-fplugin=${SGCL_RULES_LINT_PLUGIN_FILE}" IN_LIST SGCL_RULES_LINT_HAS)
            target_compile_options(${TARGET} PRIVATE ${SGCL_RULES_LINT_PLUGIN_OPTIONS})
        endif()
    endif()
endfunction()

# The library (DESIGN 570): one compiled library, sgcl, static by default.
# The headers keep templates, constexpr functions, the hot ones
# (SGCL_INLINE_HOT) and bodies of a few lines; everything else is compiled
# once, in src/, whose tree mirrors sgcl/ (sgcl/a/b.h -> src/a/b.cpp,
# tools/move_bodies.py). One heap and one collector per process: the
# engine's singletons and thread-locals are defined in the library alone.
# A program links it: target_link_libraries(app sgcl).
#
# SGCL_SHARED builds a shared library instead (DESIGN 571). It is built with
# hidden visibility and exports what its headers declare SGCL_API (the
# public API and the detail that header-inline code needs:
# sgcl/core/detail/api.h); the state of the inline functions and templates
# that stay in the headers is SGCL_VISIBLE, one per process, merged by the
# dynamic linker, as the engine's is by its definition in the library.
#
# SGCL_DEFINITIONS: the library's settings (sgcl/core/config.h:
# SGCL_GENERATIONAL, SGCL_LOG_PRINT_LEVEL, SGCL_WORKERS, ...), a list of
# NAME=VALUE given to the library. Those in SGCL_LIBRARY_SETTINGS are the
# library's alone (DESIGN 573: their values are defined in the library,
# src/core/detail/library_settings.h, and no header reads them); the others
# (the link-time tag's, the code paths of the headers) are given to every
# program that links it too. SGCL_DIAGNOSTICS=1 is the diagnostic build of
# the engine, a setting of the library alone, off by default in every build
# type: the collector's check of the words its pointer maps dropped as data
# (rule 2's report, "classified as data but holds a pointer"), which a build
# with assertions alone does not make (DESIGN 670;
# src/core/detail/library_settings.h; tests_core_diagnostics links a variant).
option(SGCL_SHARED "Build sgcl as a shared library (static by default)" OFF)
sgcl_setting(SGCL_DEFINITIONS "" STRING "The library's settings (sgcl/core/config.h), NAME=VALUE;...")
set(SGCL_LIBRARY_SETTINGS
    SGCL_HEAP_FREE_CHUNK_RESERVE SGCL_HEAP_TRIM_IDLE_CYCLES SGCL_RELEASE_THREAD_PAGES SGCL_SWEEP_THREADS_MAX
    SGCL_MARK_OBJECT_THRESHOLD SGCL_MARK_PREFETCH_WINDOW SGCL_BACKOFF_MAX SGCL_WORKERS SGCL_WORKER_SPIN_US
    SGCL_BLOCKING_THREADS SGCL_BLOCKING_IDLE_MS SGCL_HELPERS_GROWTH_THRESHOLD SGCL_HELPERS_BUDGET_START
    SGCL_STACK_SP_TAG_MASK SGCL_WORKER_STACK_CLEAR SGCL_COMPRESS_7ZAES_FUZZ SGCL_TIMERS_CONDVAR SGCL_DIAGNOSTICS)
find_package(Threads REQUIRED)

file(GLOB_RECURSE SGCL_HEADERS CONFIGURE_DEPENDS "sgcl/*.h")
file(GLOB_RECURSE SGCL_LIBRARY_SOURCES CONFIGURE_DEPENDS "src/*.cpp")
# The world of sgcl::sim (DESIGN 531, 609): in the simulation variant alone
file(GLOB SGCL_SIM_SOURCES CONFIGURE_DEPENDS "src/sim/*.cpp")
list(REMOVE_ITEM SGCL_LIBRARY_SOURCES ${SGCL_SIM_SOURCES})
# The units of the optional headers (DESIGN 931): the tables of
# sgcl/txt/dictionaries/, sgcl/txt/encodings/ and sgcl/txt/collation/ (each
# header's arrays an object of their own, tools/table_split.py) and the tz
# database of sgcl/time/tzdata.h (its tables and the functions that read
# them). Each header registers its unit in an inline variable, emitted in
# every file that includes it, the unit's own included. They are not the
# library's members but those of an archive of their own, <library>_tables,
# which the library links as a dependency of its interface: a program takes
# a unit only when a file of its own that includes the header names the
# unit's symbols, whether the library is static or shared. In the shared
# library they would be loaded with it, their registrations run at its load,
# and every program would have every one (RULES 5: "linked only into
# programs that include it").
file(GLOB SGCL_TABLE_SOURCES CONFIGURE_DEPENDS
    "src/txt/dictionaries/*.cpp" "src/txt/encodings/*.cpp" "src/txt/collation/*.cpp")
list(APPEND SGCL_TABLE_SOURCES
    ${PROJECT_SOURCE_DIR}/src/time/tzdata.cpp ${PROJECT_SOURCE_DIR}/src/time/detail/tzdata_tables.cpp)
list(REMOVE_ITEM SGCL_LIBRARY_SOURCES ${SGCL_TABLE_SOURCES})
# The engine's sources (src/core/detail: the collector, the heap, the
# allocators, the thread registry) compiled as one unit, as they were
# compiled together in every program before: the collector's loops call the
# heap's and the pages' functions, which inline there as before.
file(GLOB SGCL_ENGINE_SOURCES CONFIGURE_DEPENDS "src/core/detail/*.cpp")
set_source_files_properties(${SGCL_ENGINE_SOURCES} PROPERTIES UNITY_GROUP sgcl_engine)
# slog's rendering as one unit too: render_json (logger.cpp) calls per
# record json_attrs (detail/render.cpp), level_text (level.cpp), put_uint
# and time_json (detail/text.cpp), which inline there as they did in every
# program before (slog.json_info3 +9% as four objects)
set(SGCL_SLOG_RENDER_SOURCES
    ${PROJECT_SOURCE_DIR}/src/slog/logger.cpp ${PROJECT_SOURCE_DIR}/src/slog/level.cpp
    ${PROJECT_SOURCE_DIR}/src/slog/detail/render.cpp ${PROJECT_SOURCE_DIR}/src/slog/detail/text.cpp)
set_source_files_properties(${SGCL_SLOG_RENDER_SOURCES} PROPERTIES UNITY_GROUP sgcl_slog_render)
# The regex calls and the machine as one unit: contains/find/the set's match
# (regex.cpp, regex_set.cpp) make a matcher and run it per call
# (detail/regex_vm.cpp), which inline there as they did in every program
# before (m.regex.line +5%: three library calls a match as separate objects)
set(SGCL_REGEX_SOURCES
    ${PROJECT_SOURCE_DIR}/src/txt/regex.cpp ${PROJECT_SOURCE_DIR}/src/txt/regex_set.cpp
    ${PROJECT_SOURCE_DIR}/src/txt/detail/regex_vm.cpp)
set_source_files_properties(${SGCL_REGEX_SOURCES} PROPERTIES UNITY_GROUP sgcl_regex)

# Release builds of a static library and of the programs that link it: no
# exported symbols and no local symbol table. Every inline function and
# template a program instantiates would otherwise be a weak exported symbol
# of the program, with its mangled name in the string table and a binding
# for dyld (the async example program: 1.43 MB, 788 KB with these flags, the
# code itself unchanged). Off for a program whose own API must stay
# exported. With them, the Release link drops the functions of the
# library's objects that nothing calls (-dead_strip, --gc-sections): an
# object of the library holds every body of its header, and a program
# that calls one would otherwise carry them all (a small program: 193 KB of
# code, 117 KB stripped, 119 KB before the library).
option(SGCL_HIDDEN_VISIBILITY "Release: hide the symbols of the static library and of the programs linking it, drop their local symbol table and the library's unused functions" ON)

# Precompiled headers of the library's sources (SGCL_LIBRARY_PCH, DESIGN
# 1284, 1285): the core umbrella and the std headers most sources include,
# parsed once per library target instead of once a source, clang's
# instantiation of their templates done once in the precompiled header
# (-fpch-instantiate-templates, as the test programs', DESIGN 574). On for a
# build of this tree, the merge gate's and the integration build (the
# agent-int preset) included; off when sgcl is added to another project as a
# subdirectory, and off in the build that proves every source includes what it
# uses: the library built once at a stage's close with -DSGCL_LIBRARY_PCH=OFF
# (DESIGN 1367). Every variant of the library made by sgcl_add_library
# gets its own (its flags and settings), the archives of the optional
# headers' units none. Measured on the whole library (789 units, 24 at a
# time, the compilers' CPU, DESIGN 1285): 1942 and 1873 s without the
# precompiled header, 1743 and 1652 s with it (the rules lint plugin in every
# compile); without the plugin 1744 against 1284 s. Wider sets (a module's umbrella, or every header 8 % of a
# module's sources include, a precompiled header per module) made sources
# fail on names they met twice, took 20 times the disk, and under the plugin,
# which reads the whole precompiled header in every unit, gained 3 % more at
# the same wall time. A source that must see a macro before its first include
# is compiled without it (SGCL_LIBRARY_PCH_SKIP). Under CMake's Makefile
# generator a library target with a precompiled header names every source's
# precompiled-header options in its flags.make, on which the header and every
# object depend: a source added to or removed from the library recompiles the
# whole target (794 units, 89 s, 1746 s of CPU against one unit without the
# header); under Ninja one unit. The agent-* presets therefore use Ninja
# (CMakePresets.json, DESIGN 1285); a Makefile build pays it.
option(SGCL_LIBRARY_PCH "Precompile the core umbrella and the common std headers for the library's sources" ${SGCL_TOP_LEVEL})
set(SGCL_LIBRARY_PCH_HEADERS <sgcl/core.h> <algorithm> <atomic> <chrono> <cstdint> <cstring> <functional> <map> <memory>
    <random> <set> <string> <string_view> <thread> <unordered_map> <vector>)
set(SGCL_LIBRARY_PCH_SKIP
    ${PROJECT_SOURCE_DIR}/src/io/detail/wait_ready.cpp      # _DARWIN_UNLIMITED_SELECT before <sys/select.h>
    ${PROJECT_SOURCE_DIR}/src/time/message_dates.cpp)       # SGCL_MESSAGE_DATES_UNIT before its header

# The library NAME (STATIC or SHARED) with the settings given after the type
# (NAME=VALUE: SGCL_DEFINITIONS and these, the library's, and its programs'
# but for SGCL_LIBRARY_SETTINGS):
# sgcl itself and the variants a test or a benchmark needs (a program built
# with settings of its own links a library built with them)
function(sgcl_add_library NAME TYPE)
    add_library(${NAME} ${TYPE} ${SGCL_LIBRARY_SOURCES} ${SGCL_HEADERS})
    # the simulation's variant (SGCL_SIMULATION=1, given here or in
    # SGCL_DEFINITIONS: a fuzz build's library) has the world's sources too
    if("SGCL_SIMULATION=1" IN_LIST ARGN OR "SGCL_SIMULATION=1" IN_LIST SGCL_DEFINITIONS)
        target_sources(${NAME} PRIVATE ${SGCL_SIM_SOURCES})
    endif()
    set_target_properties(${NAME} PROPERTIES UNITY_BUILD ON UNITY_BUILD_MODE GROUP)
    # the engine's group for a library made in another directory too (the
    # variants of tests/): source properties are per directory
    set_source_files_properties(${SGCL_ENGINE_SOURCES} TARGET_DIRECTORY ${NAME} PROPERTIES UNITY_GROUP sgcl_engine)
    set_source_files_properties(${SGCL_SLOG_RENDER_SOURCES} TARGET_DIRECTORY ${NAME} PROPERTIES UNITY_GROUP sgcl_slog_render)
    set_source_files_properties(${SGCL_REGEX_SOURCES} TARGET_DIRECTORY ${NAME} PROPERTIES UNITY_GROUP sgcl_regex)
    if(SGCL_LIBRARY_PCH)
        target_precompile_headers(${NAME} PRIVATE ${SGCL_LIBRARY_PCH_HEADERS})
        # CMake's PCH_INSTANTIATE_TEMPLATES passes it for Clang, not AppleClang
        if(CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND NOT MSVC)
            target_compile_options(${NAME} PRIVATE -fpch-instantiate-templates)
        endif()
        set_source_files_properties(${SGCL_LIBRARY_PCH_SKIP} TARGET_DIRECTORY ${NAME} PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
    endif()
    # The include path is the tree's root: <sgcl/sgcl.h>. Not the
    # sgcl directory itself, whose headers are named after their std
    # counterparts (string.h among them) and would shadow the C headers.
    target_include_directories(${NAME} PUBLIC
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}>
        $<INSTALL_INTERFACE:include>
    )
    target_compile_features(${NAME} PUBLIC cxx_std_20)
    sgcl_rules_lint_plugin(${NAME})
    foreach(DEFINITION ${SGCL_DEFINITIONS} ${ARGN})
        string(REGEX REPLACE "=.*" "" DEFINITION_NAME "${DEFINITION}")
        if(DEFINITION_NAME IN_LIST SGCL_LIBRARY_SETTINGS)
            target_compile_definitions(${NAME} PRIVATE ${DEFINITION})
        else()
            target_compile_definitions(${NAME} PUBLIC ${DEFINITION})
        endif()
    endforeach()
    target_link_libraries(${NAME} PUBLIC Threads::Threads)
    # In another project the library's headers are system headers, as those of
    # an installed library are for CMake: a program's own -Wall -Wextra
    # -Werror is about its sources. The library itself, and everything in this
    # tree, compiles them with their warnings
    if(NOT SGCL_TOP_LEVEL)
        target_include_directories(${NAME} SYSTEM INTERFACE $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}>)
    endif()
    # SGCL_SANITIZER in another project: its programs are built and linked as
    # the library is (in this tree the directory's options reach them all)
    if(NOT SGCL_TOP_LEVEL AND SGCL_SANITIZER)
        target_compile_options(${NAME} INTERFACE ${SGCL_SANITIZER_COMPILE_OPTIONS})
        target_link_options(${NAME} INTERFACE ${SGCL_SANITIZER_LINK_OPTIONS})
    endif()
    # the units of the optional headers (SGCL_TABLE_SOURCES above): an
    # archive of their own, NAME_tables, one object a unit (no unity build),
    # compiled as a program of NAME is (NAME's interface: SGCL_SHARED, the
    # settings, the include path, the flags) and linked after NAME on a
    # program's line; position-independent, for a program that is itself a
    # shared library or a plugin. Apple's linker finds what a unit calls in
    # an archive before it, and a library named twice on one line is a
    # warning of its (ignoring duplicate libraries); a static link elsewhere
    # names NAME again after the units (a cycle of two archives, which CMake
    # repeats), a shared one finds them in the library named before.
    #
    # Windows' shared library keeps them as its members, as before (UNTESTED
    # here, DESIGN 931): the headers declare the tables and tzdata's
    # functions SGCL_API, __declspec(dllimport) outside the DLL, and dllimport
    # data or functions cannot be defined in a unit of a static archive
    # (MSVC C2491). Lifting it is a change of the headers: a declaration
    # macro of their own (nothing on every platform) in the 15 optional
    # headers of txt, sgcl/time/detail/tzdata_tables.h and sgcl/time/tzdata.h,
    # emitted by tools/table_split.py and tools/tz_tables.py, the generators
    # rerun: the follow-up for the Windows machine
    if(WIN32 AND TYPE STREQUAL "SHARED")
        target_sources(${NAME} PRIVATE ${SGCL_TABLE_SOURCES})
    else()
        add_library(${NAME}_tables STATIC ${SGCL_TABLE_SOURCES})
        set_target_properties(${NAME}_tables PROPERTIES UNITY_BUILD OFF POSITION_INDEPENDENT_CODE ON)
        target_include_directories(${NAME}_tables PRIVATE $<TARGET_PROPERTY:${NAME},INTERFACE_INCLUDE_DIRECTORIES>)
        target_compile_definitions(${NAME}_tables PRIVATE $<TARGET_PROPERTY:${NAME},INTERFACE_COMPILE_DEFINITIONS>)
        target_compile_options(${NAME}_tables PRIVATE $<TARGET_PROPERTY:${NAME},INTERFACE_COMPILE_OPTIONS>)
        target_compile_features(${NAME}_tables PRIVATE cxx_std_20)
        target_link_libraries(${NAME} INTERFACE ${NAME}_tables)
        if(TYPE STREQUAL "STATIC" AND NOT APPLE)
            target_link_libraries(${NAME}_tables INTERFACE ${NAME})
        endif()
        sgcl_rules_lint_plugin(${NAME}_tables)
        if(SGCL_HIDDEN_VISIBILITY AND NOT MSVC AND NOT APPLE)
            target_compile_options(${NAME}_tables PRIVATE "$<$<CONFIG:Release>:-ffunction-sections;-fdata-sections>")
        endif()
    endif()
    # The system frameworks codec::heif calls on Apple's systems (ImageIO for
    # HEIF and AVIF, CoreGraphics, CoreFoundation, vImage in Accelerate), and
    # Security, whose trust settings crypto::x509 reads the system's roots from
    # (src/crypto/detail/apple_security.h), and CoreServices, whose FSEvents
    # io::watch reads the changes of the file system with
    # (src/io/detail/apple_fsevents.h), and Foundation, whose NSFileManager
    # moves a file to the trash for io::move_to_trash and whose NSProcessInfo
    # names the system's version (src/io/detail/apple_foundation.h: the
    # Objective-C runtime's calls, no Objective-C), linked with the library. A program that makes no call still lists them (loaded
    # from the shared cache at start); -Wl,-dead_strip_dylibs drops them.
    # Their headers are never included: src/codec/detail/apple_imageio.h,
    # src/crypto/detail/apple_security.h and src/io/detail/apple_fsevents.h
    # declare what they call (the rule for platform headers).
    if(APPLE)
        target_link_libraries(${NAME} PUBLIC
            "-framework ImageIO"
            "-framework CoreGraphics"
            "-framework CoreFoundation"
            "-framework Accelerate"
            "-framework Security"
            "-framework CoreServices"
            "-framework Foundation"
        )
    endif()
    # DbgHelp: the names, files and lines of a stacktrace on Windows
    # (src/core/stacktrace/stacktrace.cpp)
    if(WIN32)
        target_link_libraries(${NAME} PUBLIC dbghelp)
    endif()
    if(TYPE STREQUAL "SHARED")
        target_compile_definitions(${NAME} PUBLIC SGCL_SHARED PRIVATE SGCL_BUILDING_LIBRARY)
        if(NOT MSVC)
            target_compile_options(${NAME} PRIVATE -fvisibility=hidden -fvisibility-inlines-hidden)
        endif()
    endif()
    if(SGCL_HIDDEN_VISIBILITY AND NOT MSVC)
        set(HIDDEN "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:CXX>>:-fvisibility=hidden;-fvisibility-inlines-hidden>")
        if(TYPE STREQUAL "STATIC")
            target_compile_options(${NAME} PRIVATE ${HIDDEN})
        endif()
        target_compile_options(${NAME} INTERFACE ${HIDDEN})
        if(APPLE)
            target_link_options(${NAME} INTERFACE "$<$<CONFIG:Release>:-Wl,-x;-Wl,-dead_strip>")
        else()
            target_compile_options(${NAME} PRIVATE "$<$<CONFIG:Release>:-ffunction-sections;-fdata-sections>")
            target_link_options(${NAME} INTERFACE "$<$<CONFIG:Release>:-Wl,-x;-Wl,--gc-sections>")
        endif()
    endif()
endfunction()

if(SGCL_SHARED)
    sgcl_add_library(sgcl SHARED)
else()
    sgcl_add_library(sgcl STATIC)
endif()

# The library's deterministic-simulation variant (DESIGN 531, 609; the
# owner's decision of 2026-10-17): sgcl_sim, the same sources built with
# SGCL_SIMULATION=1, which it gives to every program that links it (a
# definition of its interface), and the world of sgcl::sim (src/sim/). The
# variant is in the link-time tag (sgcl/core/detail/settings.h: _sim1), so a
# program built for one library and linked with the other fails to link.
# Static only: the simulation is a test tool, one engine per process. A
# test build only: no production program links it.
option(SGCL_BUILD_SIMULATION "Build sgcl_sim, the library's deterministic-simulation variant (static, a test build only)" OFF)
if(SGCL_BUILD_SIMULATION)
    sgcl_add_library(sgcl_sim STATIC SGCL_SIMULATION=1)
    add_library(sgcl::sim ALIAS sgcl_sim)
endif()

# A variant of the library for the programs built with settings of their own
# (NAME=VALUE after the name), made when such a program is built
function(sgcl_library_variant NAME)
    if(NOT TARGET ${NAME})
        sgcl_add_library(${NAME} STATIC ${ARGN})
        set_target_properties(${NAME} ${NAME}_tables PROPERTIES EXCLUDE_FROM_ALL ON)
    endif()
endfunction()

# The library of the benchmarks, which are always built optimized, in
# SGCL_OPTIMIZED_LIBRARY: sgcl in a Release build with NDEBUG and without
# settings of their own, else the variant NAME built as they are (-O3,
# NDEBUG, the settings); a Release build whose flags keep the assertions
# (agent-checked) gets the variant too (DESIGN 1292)
function(sgcl_optimized_library NAME)
    if(CMAKE_BUILD_TYPE STREQUAL "Release" AND NOT ARGN
       AND CMAKE_CXX_FLAGS_RELEASE MATCHES "[-/]DNDEBUG")
        set(SGCL_OPTIMIZED_LIBRARY sgcl PARENT_SCOPE)
        return()
    endif()
    if(NOT TARGET ${NAME})
        sgcl_add_library(${NAME} STATIC NDEBUG ${ARGN})
        set_target_properties(${NAME} ${NAME}_tables PROPERTIES EXCLUDE_FROM_ALL ON)
        if(MSVC)
            target_compile_options(${NAME} PRIVATE /O2)
        else()
            target_compile_options(${NAME} PRIVATE -O3)
        endif()
    endif()
    set(SGCL_OPTIMIZED_LIBRARY ${NAME} PARENT_SCOPE)
endfunction()

# sgcl_embed_files: files compiled into a program, for io::embedded_fs
include(${PROJECT_SOURCE_DIR}/tools/sgcl_embed.cmake)

# One subdirectory per module (core, concurrent, async, io, ...), each with
# its own detail/; the includes inside are spelled from the root in angle
# brackets (<sgcl/core/slice.h>), found through the include path: the tree's
# root in the build, include/ when installed.
install(DIRECTORY sgcl/
    DESTINATION include/sgcl
    FILES_MATCHING PATTERN "*.h"
)

# the library and the archive of its optional headers' units (DESIGN 931),
# which SGCL::sgcl links: both in the export, one link of SGCL::sgcl takes both
set(SGCL_INSTALL_TARGETS sgcl)
if(TARGET sgcl_tables)
    list(APPEND SGCL_INSTALL_TARGETS sgcl_tables)
endif()
install(TARGETS ${SGCL_INSTALL_TARGETS}
    EXPORT sgclTargets
    ARCHIVE DESTINATION lib
    LIBRARY DESTINATION lib
    RUNTIME DESTINATION bin
    INCLUDES DESTINATION include
)

install(EXPORT sgclTargets
    FILE sgclTargets.cmake
    NAMESPACE SGCL::
    DESTINATION lib/cmake/SGCL
)
install(FILES tools/SGCLConfig.cmake
    DESTINATION lib/cmake/SGCL
)

# The licence and the attributions travel with the binaries: LICENSE, NOTICE
# (the third-party data the library and its headers carry) and the full texts
# of the data built into the library (licenses/); the texts of the tests'
# data (licenses/tests/, NOTICE section 7) stay in the source tree
install(FILES LICENSE NOTICE
    DESTINATION share/doc/sgcl
)
install(DIRECTORY licenses/
    DESTINATION share/doc/sgcl/licenses
    PATTERN tests EXCLUDE
)

# The libraries the tests and the benchmarks compare with, looked for only
# where one of the two is built: a project that takes the library alone is
# asked for none of them and told of none.
if(SGCL_BUILD_TESTS OR SGCL_BUILD_BENCHMARKS)
    # OpenSSL 3's libcrypto: the oracle the crypto tests and benchmarks hold the
    # module against, linked to them alone, never to the library. Homebrew's
    # openssl@3 on macOS, the system's elsewhere; where it is not found the
    # crypto tests are not built and the benchmarks have no openssl side.
    if(APPLE)
        set(SGCL_OPENSSL_DEFAULT "/opt/homebrew/opt/openssl@3")
    else()
        set(SGCL_OPENSSL_DEFAULT "/usr")
    endif()
    sgcl_setting(SGCL_OPENSSL_ROOT "${SGCL_OPENSSL_DEFAULT}" PATH "An OpenSSL 3 installation, the crypto tests' and benchmarks' oracle")
    find_library(SGCL_LIBCRYPTO NAMES crypto HINTS "${SGCL_OPENSSL_ROOT}/lib" "${SGCL_OPENSSL_ROOT}/lib64" NO_DEFAULT_PATH)
    if(SGCL_LIBCRYPTO AND EXISTS "${SGCL_OPENSSL_ROOT}/include/openssl/evp.h")
        set(SGCL_HAVE_OPENSSL TRUE)
    else()
        set(SGCL_HAVE_OPENSSL FALSE)
        message(STATUS "SGCL: no OpenSSL 3 at SGCL_OPENSSL_ROOT (${SGCL_OPENSSL_ROOT}): tests_crypto runs the vectors alone, without the oracle")
    endif()

    # liblzma (xz's): the oracle of the LZMA tests and the other side of
    # bench_lzma, linked to them alone. Homebrew's xz on macOS, the system's
    # elsewhere; where it is not found the tests that need it are skipped and
    # the benchmark measures the library only.
    if(APPLE)
        set(SGCL_XZ_DEFAULT "/opt/homebrew/opt/xz")
    else()
        set(SGCL_XZ_DEFAULT "/usr")
    endif()
    sgcl_setting(SGCL_XZ_ROOT "${SGCL_XZ_DEFAULT}" PATH "An xz (liblzma) installation, the LZMA tests' and benchmark's oracle")
    find_library(SGCL_LIBLZMA NAMES lzma HINTS "${SGCL_XZ_ROOT}/lib" "${SGCL_XZ_ROOT}/lib64" NO_DEFAULT_PATH)
    if(SGCL_LIBLZMA AND EXISTS "${SGCL_XZ_ROOT}/include/lzma.h")
        set(SGCL_HAVE_LIBLZMA TRUE)
    else()
        set(SGCL_HAVE_LIBLZMA FALSE)
        message(STATUS "SGCL: no liblzma at SGCL_XZ_ROOT (${SGCL_XZ_ROOT}): the LZMA tests against it are skipped")
    endif()

    # libyaml: the other side of bench_yaml (Go's standard library has no YAML),
    # linked to it alone and looked for with the benchmarks alone; where it is
    # not found the benchmark measures the library only
    if(SGCL_BUILD_BENCHMARKS)
        if(APPLE)
            set(SGCL_LIBYAML_DEFAULT "/opt/homebrew/opt/libyaml")
        else()
            set(SGCL_LIBYAML_DEFAULT "/usr")
        endif()
        sgcl_setting(SGCL_LIBYAML_ROOT "${SGCL_LIBYAML_DEFAULT}" PATH "A libyaml installation, bench_yaml's reference")
        find_library(SGCL_LIBYAML NAMES yaml HINTS "${SGCL_LIBYAML_ROOT}/lib" "${SGCL_LIBYAML_ROOT}/lib64" NO_DEFAULT_PATH)
        if(SGCL_LIBYAML AND EXISTS "${SGCL_LIBYAML_ROOT}/include/yaml.h")
            set(SGCL_HAVE_LIBYAML TRUE)
        else()
            set(SGCL_HAVE_LIBYAML FALSE)
        endif()
    endif()

    # BLAKE3's C library, its authors': the reference the BLAKE3 tests and
    # bench_crypto hold the module to (Go has no BLAKE3), linked to them alone.
    # Homebrew's blake3 on macOS, the system's elsewhere; where it is not found
    # the tests run the published vectors alone and the benchmark has no
    # reference side.
    if(APPLE)
        set(SGCL_BLAKE3_DEFAULT "/opt/homebrew/opt/blake3")
    else()
        set(SGCL_BLAKE3_DEFAULT "/usr")
    endif()
    sgcl_setting(SGCL_BLAKE3_ROOT "${SGCL_BLAKE3_DEFAULT}" PATH "A BLAKE3 C library installation, the BLAKE3 tests' and benchmark's reference")
    find_library(SGCL_LIBBLAKE3 NAMES blake3 HINTS "${SGCL_BLAKE3_ROOT}/lib" "${SGCL_BLAKE3_ROOT}/lib64" NO_DEFAULT_PATH)
    if(SGCL_LIBBLAKE3 AND EXISTS "${SGCL_BLAKE3_ROOT}/include/blake3.h")
        set(SGCL_HAVE_BLAKE3 TRUE)
    else()
        set(SGCL_HAVE_BLAKE3 FALSE)
        message(STATUS "SGCL: no BLAKE3 C library at SGCL_BLAKE3_ROOT (${SGCL_BLAKE3_ROOT}): the BLAKE3 tests run the published vectors alone")
    endif()

    # xxHash, LZ4, zstd and brotli (Homebrew's on macOS, the system's
    # elsewhere): the oracles of the tests of XXH32/XXH64 and of the compress
    # formats of the same names, and the other side of their benchmarks, linked
    # to those alone. SGCL_HAVE_<NAME> says which were found; a test or a
    # benchmark case that needs a missing one is skipped.
    if(APPLE)
        set(SGCL_REFERENCE_DEFAULT "/opt/homebrew/opt")
    else()
        set(SGCL_REFERENCE_DEFAULT "")
    endif()
    sgcl_setting(SGCL_REFERENCE_ROOT "${SGCL_REFERENCE_DEFAULT}" PATH "Where xxhash, lz4, zstd and brotli are installed, one directory each (empty: the system's)")
    function(sgcl_find_reference NAME HEADER)
        if(SGCL_REFERENCE_ROOT)
            set(ROOT "${SGCL_REFERENCE_ROOT}/${NAME}")
        else()
            set(ROOT "/usr")
        endif()
        set(LIBS "")
        foreach(L ${ARGN})
            find_library(SGCL_LIB_${L} NAMES ${L} HINTS "${ROOT}/lib" "${ROOT}/lib64" NO_DEFAULT_PATH)
            if(NOT SGCL_LIB_${L})
                set(SGCL_HAVE_${NAME} FALSE PARENT_SCOPE)
                message(STATUS "SGCL: no ${NAME} at ${ROOT}: the tests and benchmarks against it are skipped")
                return()
            endif()
            list(APPEND LIBS ${SGCL_LIB_${L}})
        endforeach()
        if(NOT EXISTS "${ROOT}/include/${HEADER}")
            set(SGCL_HAVE_${NAME} FALSE PARENT_SCOPE)
            message(STATUS "SGCL: no ${NAME} at ${ROOT}: the tests and benchmarks against it are skipped")
            return()
        endif()
        set(SGCL_HAVE_${NAME} TRUE PARENT_SCOPE)
        set(SGCL_${NAME}_INCLUDE "${ROOT}/include" PARENT_SCOPE)
        set(SGCL_${NAME}_LIBS ${LIBS} PARENT_SCOPE)
    endfunction()
    sgcl_find_reference(xxhash xxhash.h xxhash)
    sgcl_find_reference(lz4 lz4frame.h lz4)
    sgcl_find_reference(zstd zstd.h zstd)
    sgcl_find_reference(brotli brotli/encode.h brotlienc brotlidec brotlicommon)
    # Attaches the references found to a test or a benchmark program:
    # SGCL_TEST_<NAME>=1 (or SGCL_BENCH_<NAME>=1) where one was found
    function(sgcl_link_references TARGET PREFIX)
        foreach(NAME ${ARGN})
            if(SGCL_HAVE_${NAME})
                string(TOUPPER ${NAME} UPPER)
                target_include_directories(${TARGET} PRIVATE ${SGCL_${NAME}_INCLUDE})
                target_link_libraries(${TARGET} ${SGCL_${NAME}_LIBS})
                target_compile_definitions(${TARGET} PRIVATE ${PREFIX}_${UPPER}=1)
            endif()
        endforeach()
    endfunction()
endif()

if(SGCL_BUILD_BENCHMARKS)
    add_subdirectory(benchmarks)
endif()

if(SGCL_BUILD_TESTS)
    # The tools' own tests (tests/tools: tools/lint_handles.py) need only
    # Python: registered with googletest or without it
    enable_testing()
    add_subdirectory(tests/tools)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/external/googletest/CMakeLists.txt")
        # plain variables, which googletest's option() takes: forced cache
        # entries would be another project's too, for a googletest of its own
        set(BUILD_GMOCK OFF)
        set(INSTALL_GTEST OFF)
        add_subdirectory(external/googletest)
        enable_testing()
        add_subdirectory(tests)
    else()
        message(WARNING "SGCL: external/googletest is missing; run "
            "'git submodule update --init' to build the tests (SGCL_BUILD_TESTS=OFF to silence)")
    endif()
endif()
