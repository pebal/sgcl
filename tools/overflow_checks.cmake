#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
# The integer-wrap build (package 1272a; DESIGN 1267, the class "integer wrap";
# the page docs/tools/overflow_checks.md): clang's checks of integer overflow
# in everything this tree builds (the library, its tables, the test programs,
# googletest), set before the library, whose objects must be built alike. The
# preset agent-overflow (CMakePresets.json) turns it on; by hand:
#
#   cmake --preset agent-overflow
#
# SGCL_OVERFLOW_CHECKS names the checks, the words of clang's -fsanitize=
# (empty: off). The preset gives unsigned-integer-overflow and
# signed-integer-overflow (a sum, difference or product of integers whose
# result the type cannot hold, unsigned: defined behaviour, wrapped modulo
# 2^N, the usual road to a short allocation; signed: undefined behaviour), and
# implicit-integer-truncation and implicit-integer-sign-change (a value an
# implicit conversion changes: a size narrowed into a smaller type, a negative
# count turned into a large unsigned one), which the trial of package 1272a
# found nowhere in the library on its paths.
#
# Not recovering: the first report ends the program (-fno-sanitize-recover),
# with the source line and, under UBSAN_OPTIONS=print_stacktrace=1, its stack.
# SGCL_OVERFLOW_RECOVER=ON compiles the checks recoverable instead, so that
# one run of a program prints every place once (the runtime's own deduplication
# per source location) and goes on: the form of a whole run, whose reports
# tools/overflow_reports.py reads against the known inline wraps.
#
# The functions that wrap on purpose and hold nothing else are the entries of
# tools/overflow_ignorelist.txt, given to every compile
# (-fsanitize-ignorelist); clang writes the file into every unit's dependency
# list, so an edit of it compiles the whole tree again. A wrap written inline
# beside size arithmetic stays checked: tools/overflow_known.txt names it for
# tools/overflow_reports.py, the reader of a run's reports.
#
# Two idioms clang recognises itself are not instrumented
# (-fsanitize-undefined-ignore-overflow-pattern): a test of an unsigned sum
# against one of its operands (`a + b < a`), whose wrap the compare itself
# catches, and the negation of an unsigned constant (`-1UL`). The signed form
# (add-signed-overflow-test) is not named: a signed sum that overflows is
# undefined behaviour, the compiler may fold `a + b < a` to `b < 0`, and the
# compare catches nothing. clang 23's unsigned-post-decr-while left
# `while (n--)` reported in a probe of this version at -O0 and -O1, so it is
# not named either.
#
# Homebrew's and Apple's clang alone: GCC has no unsigned-integer-overflow
# check and MSVC none of them, and the configure stops there.
sgcl_setting(SGCL_OVERFLOW_CHECKS "" STRING "clang's integer-overflow checks for everything this tree builds (unsigned-integer-overflow,signed-integer-overflow: the preset agent-overflow); empty: off")
option(SGCL_OVERFLOW_RECOVER "The overflow checks print and go on (a census of every place) instead of ending the program" OFF)
set(SGCL_OVERFLOW_IGNORELIST "${CMAKE_CURRENT_LIST_DIR}/overflow_ignorelist.txt")

if(SGCL_OVERFLOW_CHECKS)
    if(MSVC OR NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR "SGCL_OVERFLOW_CHECKS: clang's integer checks need clang; ${CMAKE_CXX_COMPILER_ID} has no unsigned-integer-overflow check")
    endif()
    if(SGCL_OVERFLOW_RECOVER)
        set(_sgcl_overflow_recover -fsanitize-recover=${SGCL_OVERFLOW_CHECKS})
    else()
        set(_sgcl_overflow_recover -fno-sanitize-recover=${SGCL_OVERFLOW_CHECKS})
    endif()
    add_compile_options(-fsanitize=${SGCL_OVERFLOW_CHECKS} ${_sgcl_overflow_recover}
        -fsanitize-ignorelist=${SGCL_OVERFLOW_IGNORELIST}
        -fsanitize-undefined-ignore-overflow-pattern=add-unsigned-overflow-test,negated-unsigned-const
        -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=${SGCL_OVERFLOW_CHECKS})
    message(STATUS "SGCL: building with -fsanitize=${SGCL_OVERFLOW_CHECKS} (${_sgcl_overflow_recover}), the functions of tools/overflow_ignorelist.txt left out")
endif()
