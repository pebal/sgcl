#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
# The agents' compiler (DESIGN 748, 750): Homebrew's clang 23.1.2 with the
# system's libc++, as a CMake toolchain file. The presets agent-release,
# agent-debug, agent-asan and agent-tsan (CMakePresets.json) name it; by hand:
#
#   cmake -B build-rel -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=tools/brew_clang.cmake
#
# Why the system's libc++: Homebrew's clang compiles by default against its
# own libc++ headers (23) and links the system's libc++ dylib (21,
# /usr/lib/libc++.1.dylib), a pair nobody ships. -nostdinc++ and the SDK's
# headers make headers and dylib one standard library, as in every Apple
# build: the layouts, the header budget's lines (tools/header_budget.txt) and
# the tests' oracles see the libc++ the programs load. What this gives is
# LLVM 23's frontend: the one the rules_lint plugin loads into, and ~20 % less
# compile time than Apple's clang (the probe: .agent/handoff/reports/
# brew-clang-probe-2026-10-25.md, sections 5 and 7).
#
# The version is pinned (`brew pin llvm`, per machine): a configure with any
# other version fails here, so a `brew upgrade` never changes the agents'
# compiler unnoticed. Raising it is the coordinator's decision, with a cold
# rebuild of every build directory made with this file and of tools/rules_lint.
#
# What stays on Apple's clang (/usr/bin/c++, the apple-* presets): the
# Release engine builds the owner approves, the stage close's runs (the full
# Release build and tests, Debug, ASan, TSan), the stack-residue tests of
# crypto, and every benchmark figure in the docs.
#
# The flags go into CMAKE_CXX_FLAGS_INIT, which only seeds CMAKE_CXX_FLAGS: a
# configure that sets CMAKE_CXX_FLAGS itself must keep them, or it fails below.
# Flags of one build type go into CMAKE_CXX_FLAGS_<CONFIG> instead.

set(SGCL_BREW_CLANG_VERSION 23.1.2)
set(SGCL_BREW_LLVM /opt/homebrew/opt/llvm)

set(CMAKE_C_COMPILER ${SGCL_BREW_LLVM}/bin/clang)
set(CMAKE_CXX_COMPILER ${SGCL_BREW_LLVM}/bin/clang++)
if(NOT EXISTS ${CMAKE_CXX_COMPILER})
    message(FATAL_ERROR "tools/brew_clang.cmake: no ${CMAKE_CXX_COMPILER} (brew install llvm; DESIGN 748)")
endif()

# A toolchain file is read before the compiler is identified, so the version
# is asked of the compiler itself; CMAKE_CXX_COMPILER_VERSION, once known,
# must agree.
execute_process(COMMAND ${CMAKE_CXX_COMPILER} -dumpversion
    OUTPUT_VARIABLE _sgcl_brew_version OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE _sgcl_brew_rc)
if(DEFINED CMAKE_CXX_COMPILER_VERSION)
    set(_sgcl_brew_version ${CMAKE_CXX_COMPILER_VERSION})
endif()
if(NOT _sgcl_brew_rc EQUAL 0 OR NOT _sgcl_brew_version VERSION_EQUAL SGCL_BREW_CLANG_VERSION)
    message(FATAL_ERROR "tools/brew_clang.cmake: ${CMAKE_CXX_COMPILER} is clang '${_sgcl_brew_version}', "
        "the agents' builds are pinned to ${SGCL_BREW_CLANG_VERSION} (DESIGN 748: `brew pin llvm`; raising "
        "the version is the coordinator's decision, with a cold rebuild of these build directories)")
endif()

# One SDK for the system headers (-isysroot) and libc++'s (-isystem); xcrun's
# follows the selected Xcode or the Command Line Tools
execute_process(COMMAND xcrun --show-sdk-path
    OUTPUT_VARIABLE _sgcl_sdk OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE _sgcl_sdk_rc)
if(NOT _sgcl_sdk_rc EQUAL 0 OR NOT EXISTS "${_sgcl_sdk}/usr/include/c++/v1/__config")
    message(FATAL_ERROR "tools/brew_clang.cmake: `xcrun --show-sdk-path` gives '${_sgcl_sdk}', which holds no libc++ headers")
endif()
set(CMAKE_OSX_SYSROOT "${_sgcl_sdk}" CACHE PATH "The SDK (tools/brew_clang.cmake)" FORCE)

set(_sgcl_libcxx_flags "-nostdinc++ -isystem ${_sgcl_sdk}/usr/include/c++/v1")
set(CMAKE_CXX_FLAGS_INIT "${_sgcl_libcxx_flags}")
if(DEFINED CACHE{CMAKE_CXX_FLAGS} AND NOT "$CACHE{CMAKE_CXX_FLAGS}" MATCHES "-nostdinc\\+\\+ -isystem ${_sgcl_sdk}/usr/include/c\\+\\+/v1")
    message(FATAL_ERROR "tools/brew_clang.cmake: CMAKE_CXX_FLAGS is '$CACHE{CMAKE_CXX_FLAGS}', without "
        "'${_sgcl_libcxx_flags}': Homebrew's libc++ headers would meet the system's dylib (DESIGN 748). "
        "Keep the two in the value, or put the other flags into CMAKE_CXX_FLAGS_<CONFIG>")
endif()
