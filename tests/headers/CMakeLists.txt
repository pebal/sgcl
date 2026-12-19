# The headers' budget (tools/header_budget.py, its table tools/header_budget.txt;
# DESIGN 571 addendum, 572): every header the table checks compiles alone, brings
# no forbidden heavy standard header but where the table allows one with its
# reason, stays within its row's preprocessed lines and parse time, and keeps no
# body of a non-template function over 3 lines unless the table says why. The
# lines and the times are the reference toolchain's (Apple clang, libc++):
# elsewhere only the first two are checked. On Apple's systems the test runs
# Apple's clang whatever the build's compiler: under tools/brew_clang.cmake
# (DESIGN 750) clang 23's own headers alone add lines (arm_neon.h: 130 to
# sgcl/core.h), so its numbers would not be the table's. Its cap, 2400 s
# (DESIGN 931): the work, which does not depend on the configuration (the
# public headers compiled from the sources at -j 3), took 733-743 s beside the
# stage close's builders and 863 s beside a CPU load in the static
# configuration, and reached the former cap of 900 s beside the load in the
# shared one (results-2026-11-01); a net of tens of minutes above that, as the
# stage-close scripts' cap of the larger configurations (RULES 7, under load).
# Run alone: ctest -R header_budget
find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    set(SGCL_HEADER_BUDGET_CXX ${CMAKE_CXX_COMPILER})
    if(APPLE AND NOT CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang" AND EXISTS /usr/bin/c++)
        set(SGCL_HEADER_BUDGET_CXX /usr/bin/c++)
    endif()
    add_test(NAME header_budget
        COMMAND ${Python3_EXECUTABLE} -I ${PROJECT_SOURCE_DIR}/tools/header_budget.py
            --root ${PROJECT_SOURCE_DIR} --cxx ${SGCL_HEADER_BUDGET_CXX} -j 3)
    set_tests_properties(header_budget PROPERTIES LABELS headers TIMEOUT 2400)
    # The includes of sgcl/ and src/ (tools/include_cleaner.py, DESIGN 1020,
    # 1097): every header analysed alone and every unit of src/ by
    # clang-include-cleaner with the library's flags (the build's
    # SGCL_TOOL_CXX_FLAGS, -std=gnu++20, -I<root>, -DNDEBUG); an include
    # nothing uses or a name reached only through another header fails it
    # unless tools/include_cleaner_baseline.txt (empty since DESIGN 1097) holds
    # it. Its cap, 2400 s, as header_budget's: the whole tree (2207 files) took
    # 454 s at -j 6 beside a load of 13-17, 2655 s of CPU, about 900 s at -j 3.
    # Skipped (77) without Homebrew's LLVM. Run alone: ctest -R include_cleaner
    add_test(NAME include_cleaner
        COMMAND ${Python3_EXECUTABLE} -I ${PROJECT_SOURCE_DIR}/tools/include_cleaner.py --check
            --root ${PROJECT_SOURCE_DIR} "--cxx-flags=${SGCL_TOOL_CXX_FLAGS}" -j 3)
    set_tests_properties(include_cleaner PROPERTIES LABELS headers TIMEOUT 2400 SKIP_RETURN_CODE 77)
    # The library's reads of the machine's clock and entropy, each routed to a
    # simulation's run or allowed with its reason (DESIGN 609)
    add_test(NAME lint_sim COMMAND ${Python3_EXECUTABLE} -I ${PROJECT_SOURCE_DIR}/tools/lint_sim.py --root ${PROJECT_SOURCE_DIR})
    set_tests_properties(lint_sim PROPERTIES LABELS headers TIMEOUT 120)
endif()

# The install test: `cmake --install` into a scratch prefix, then a program of
# core (a container, make_tracked, a collection) built against the prefix's
# include/ and lib/ alone and run, and one that includes optional headers
# (their units from the archive sgcl_tables, TABLES_ARCHIVE: DESIGN 931)
# (install_check.cmake); the program is built with the build's
# CMAKE_CXX_FLAGS and CMAKE_EXE_LINKER_FLAGS and, in a build with
# SGCL_SANITIZER, the same sanitizer, as any program linking that library
# must be (its runtime, the link-time tag; a sanitizer given through those
# flags reaches it by them, DESIGN 940); a build
# configured with a toolchain file (tools/brew_clang.cmake, DESIGN 750)
# configures the program with it too, and its CMAKE_CXX_FLAGS, so both
# compile against one standard library
add_test(NAME install_check
    COMMAND ${CMAKE_COMMAND} -DBUILD_DIR=${PROJECT_BINARY_DIR} -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/install_check
        -DSOURCE_DIR=${PROJECT_SOURCE_DIR} -DCXX=${CMAKE_CXX_COMPILER} -DCONFIG=$<CONFIG>
        -DTABLES_ARCHIVE=$<TARGET_EXISTS:sgcl_tables>
        "-DSANITIZER=${SGCL_SANITIZER}" "-DTOOLCHAIN=${CMAKE_TOOLCHAIN_FILE}" "-DCXX_FLAGS=${CMAKE_CXX_FLAGS}"
        "-DLINKER_FLAGS=${CMAKE_EXE_LINKER_FLAGS}"
        -P ${CMAKE_CURRENT_SOURCE_DIR}/install_check.cmake)
set_tests_properties(install_check PROPERTIES LABELS headers TIMEOUT 900)

# The library as a part of another project: a project of its own outside the
# tree takes it by add_subdirectory, as README.md says, configured with its
# defaults, with the simulation's variant and shared (subproject_check.cmake).
# It builds the library twice, unoptimized: a static library is all its
# objects, whatever its program links, and the build's own library cannot
# stand in for it, since what is tested is the build another project makes.
# That build takes nothing from this one but the compiler, so one
# configuration registers it, the plain Release one.
if(CMAKE_BUILD_TYPE STREQUAL "Release" AND NOT SGCL_SANITIZER AND NOT SGCL_OVERFLOW_CHECKS AND NOT SGCL_SHARED)
    add_test(NAME subproject_check
        COMMAND ${CMAKE_COMMAND} -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/subproject_check
            -DSOURCE_DIR=${PROJECT_SOURCE_DIR} -DCXX=${CMAKE_CXX_COMPILER}
            "-DGENERATOR=${CMAKE_GENERATOR}" "-DMAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}"
            "-DTOOLCHAIN=${CMAKE_TOOLCHAIN_FILE}" "-DCXX_FLAGS=${CMAKE_CXX_FLAGS}"
            -P ${CMAKE_CURRENT_SOURCE_DIR}/subproject_check.cmake)
    set_tests_properties(subproject_check PROPERTIES LABELS headers TIMEOUT 2400 PROCESSORS 8)
endif()

# The shared library's exports (tools/shared_exports.py, DESIGN 574): every
# non-template function a header under sgcl/ declares and the library
# defines is exported (SGCL_API); one that is not links in the static
# library and fails only in a program of the shared one. Read from the
# objects of the library built with SGCL_SHARED: sgcl itself in such a
# build, else the shared variant sgcl_shared_engine_images, which
# tests_core_images and the shared_* programs link (../CMakeLists.txt; not
# tests_core, DESIGN 1291), the check refusing objects not built; and
# every function the test programs that link the library call is exported
# (--program-objects, the list tests/CMakeLists.txt generates, DESIGN 1105)
if(Python3_Interpreter_FOUND AND CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND DEFINED SGCL_ENGINE_SHARED_LIBRARY)
    add_test(NAME shared_exports
        COMMAND ${Python3_EXECUTABLE} -I ${PROJECT_SOURCE_DIR}/tools/shared_exports.py
            --root ${PROJECT_SOURCE_DIR} --cxx ${CMAKE_CXX_COMPILER} "--cxx-flags=${SGCL_TOOL_CXX_FLAGS}"
            --objects "$<TARGET_OBJECTS:${SGCL_ENGINE_SHARED_LIBRARY}>"
            --program-objects ${PROJECT_BINARY_DIR}/tests/shared_exports_programs.txt
        COMMAND_EXPAND_LISTS)
    set_tests_properties(shared_exports PROPERTIES LABELS headers TIMEOUT 900)
endif()
