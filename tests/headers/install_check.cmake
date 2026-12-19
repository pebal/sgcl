# The install test (ctest install_check): `cmake --install` of the build into
# a scratch prefix, then three programs built against that prefix alone
# (install/: find_package(SGCL), the exported target SGCL::sgcl, include/ and lib/ of the prefix)
# and run: one includes none of the optional headers and has none of their
# units, the other includes some and has theirs (DESIGN 931: the archive of
# the optional headers' units, lib/libsgcl_tables.a, installed and exported
# beside the library, static or shared); the third names every member of
# compress's readers and writers the library instantiates (DESIGN 931).
# Only sgcl/ is installed: the prefix must hold no src/ and the program must
# compile without the source tree. LICENSE, NOTICE and the licence texts of
# the data built into the library (licenses/) go with it (share/doc/sgcl),
# identical to the tree's, and nothing else: the texts of the tests' data
# (licenses/tests/, NOTICE section 7) are never installed.
#   cmake -DBUILD_DIR=<build> -DWORK_DIR=<scratch> -DSOURCE_DIR=<tree>
#         -DCXX=<compiler> -DCONFIG=<config> [-DTABLES_ARCHIVE=<1|0>] [-DSANITIZER=<address|thread|address,undefined>]
#         [-DTOOLCHAIN=<toolchain file>] [-DCXX_FLAGS=<the build's CMAKE_CXX_FLAGS>]
#         [-DLINKER_FLAGS=<the build's CMAKE_EXE_LINKER_FLAGS>] -P install_check.cmake
set(PREFIX "${WORK_DIR}/prefix")
file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
function(run)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE out)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "install_check: ${ARGN}\n${out}")
    endif()
endfunction()
if(CONFIG)
    run(${CMAKE_COMMAND} --install "${BUILD_DIR}" --prefix "${PREFIX}" --config "${CONFIG}")
else()
    run(${CMAKE_COMMAND} --install "${BUILD_DIR}" --prefix "${PREFIX}")
endif()
if(NOT EXISTS "${PREFIX}/include/sgcl/core.h")
    message(FATAL_ERROR "install_check: no include/sgcl/core.h in ${PREFIX}")
endif()
file(GLOB_RECURSE STRAY "${PREFIX}/include/src/*")
if(STRAY)
    message(FATAL_ERROR "install_check: the prefix holds the library's own headers: ${STRAY}")
endif()
# the licence, NOTICE and the texts of licenses/ (the data built into the
# library), byte for byte; the texts of licenses/tests/ (the tests' data)
# nowhere in the prefix
file(GLOB LIBRARY_TEXTS LIST_DIRECTORIES false RELATIVE "${SOURCE_DIR}/licenses" "${SOURCE_DIR}/licenses/*")
file(GLOB TEST_TEXTS LIST_DIRECTORIES false RELATIVE "${SOURCE_DIR}/licenses/tests" "${SOURCE_DIR}/licenses/tests/*")
if(NOT LIBRARY_TEXTS OR NOT TEST_TEXTS)
    message(FATAL_ERROR "install_check: no licence texts in ${SOURCE_DIR}/licenses or ${SOURCE_DIR}/licenses/tests")
endif()
set(LEGAL LICENSE NOTICE)
foreach(F ${LIBRARY_TEXTS})
    list(APPEND LEGAL "licenses/${F}")
endforeach()
foreach(F ${LEGAL})
    set(INSTALLED "${PREFIX}/share/doc/sgcl/${F}")
    if(NOT EXISTS "${INSTALLED}")
        message(FATAL_ERROR "install_check: no share/doc/sgcl/${F} in ${PREFIX}")
    endif()
    file(SHA256 "${SOURCE_DIR}/${F}" WANT)
    file(SHA256 "${INSTALLED}" HAVE)
    if(NOT WANT STREQUAL HAVE)
        message(FATAL_ERROR "install_check: share/doc/sgcl/${F} differs from the tree's ${F}")
    endif()
endforeach()
file(GLOB_RECURSE EVERYTHING LIST_DIRECTORIES false RELATIVE "${PREFIX}" "${PREFIX}/*")
foreach(F ${EVERYTHING})
    get_filename_component(NAME "${F}" NAME)
    if(NAME IN_LIST TEST_TEXTS)
        message(FATAL_ERROR "install_check: ${F} installed: the texts of licenses/tests/ stay in the source tree")
    endif()
endforeach()
file(GLOB_RECURSE DOCS LIST_DIRECTORIES false RELATIVE "${PREFIX}/share/doc/sgcl" "${PREFIX}/share/doc/sgcl/*")
list(SORT DOCS)
set(WANT_DOCS ${LEGAL})
list(SORT WANT_DOCS)
if(NOT DOCS STREQUAL WANT_DOCS)
    message(FATAL_ERROR "install_check: share/doc/sgcl holds ${DOCS}, not ${WANT_DOCS}")
endif()
set(TYPE Release)
if(CONFIG)
    set(TYPE ${CONFIG})
endif()
# a library built with a sanitizer is linked by programs built with it
# alone: its runtime, and the link-time tag (asan, tsan) the library defines
# and its headers name (sgcl/core/detail/settings.h). The sanitizer comes
# from SGCL_SANITIZER (added here) or from the build's own flags (a
# configure with -fsanitize=undefined in CMAKE_CXX_FLAGS and
# CMAKE_EXE_LINKER_FLAGS: DESIGN 940), so the program gets the build's
# CMAKE_CXX_FLAGS and CMAKE_EXE_LINKER_FLAGS whenever they are not empty;
# without either, a library that the undefined-behaviour sanitizer
# instrumented left its __ubsan_handle_* calls unresolved
set(PROGRAM_CXX_FLAGS "${CXX_FLAGS}")
set(PROGRAM_LINKER_FLAGS "${LINKER_FLAGS}")
if(SANITIZER)
    string(APPEND PROGRAM_CXX_FLAGS " -fsanitize=${SANITIZER}")
    string(APPEND PROGRAM_LINKER_FLAGS " -fsanitize=${SANITIZER}")
    # the address sanitizer under clang keeps locals on the real stack, as
    # CMakeLists.txt compiles the library: the collector scans it for roots
    string(REPLACE "," ";" SANITIZER_LIST "${SANITIZER}")
    if("address" IN_LIST SANITIZER_LIST)
        execute_process(COMMAND ${CXX} --version OUTPUT_VARIABLE CXX_VERSION ERROR_QUIET)
        if(CXX_VERSION MATCHES "clang")
            string(APPEND PROGRAM_CXX_FLAGS " -fsanitize-address-use-after-return=never")
        endif()
    endif()
endif()
string(STRIP "${PROGRAM_CXX_FLAGS}" PROGRAM_CXX_FLAGS)
string(STRIP "${PROGRAM_LINKER_FLAGS}" PROGRAM_LINKER_FLAGS)
set(SANITIZER_FLAGS "")
if(PROGRAM_CXX_FLAGS)
    list(APPEND SANITIZER_FLAGS "-DCMAKE_CXX_FLAGS=${PROGRAM_CXX_FLAGS}")
endif()
if(PROGRAM_LINKER_FLAGS)
    list(APPEND SANITIZER_FLAGS "-DCMAKE_EXE_LINKER_FLAGS=${PROGRAM_LINKER_FLAGS}")
endif()
# a build configured with a toolchain file (tools/brew_clang.cmake, DESIGN
# 750): the program with it too, so that both compile against one standard
# library; its flags (CXX_FLAGS) stay in front of the sanitizer's above
set(TOOLCHAIN_FLAGS "")
if(TOOLCHAIN)
    set(TOOLCHAIN_FLAGS -DCMAKE_TOOLCHAIN_FILE=${TOOLCHAIN})
endif()
run(${CMAKE_COMMAND} -S "${SOURCE_DIR}/tests/headers/install" -B "${WORK_DIR}/build"
    -DCMAKE_CXX_COMPILER=${CXX} -DCMAKE_BUILD_TYPE=${TYPE} -DSGCL_PREFIX=${PREFIX} -DCMAKE_PREFIX_PATH=${PREFIX} ${TOOLCHAIN_FLAGS} ${SANITIZER_FLAGS})
run(${CMAKE_COMMAND} --build "${WORK_DIR}/build")
# the program's compile lines name the prefix, never the source tree
file(GLOB_RECURSE FLAGS "${WORK_DIR}/build/*flags.make")
foreach(F ${FLAGS})
    file(READ "${F}" TEXT)
    string(FIND "${TEXT}" "${SOURCE_DIR}/sgcl" AT)
    string(FIND "${TEXT}" "-I${SOURCE_DIR} " AT2)
    if(NOT AT EQUAL -1 OR NOT AT2 EQUAL -1)
        message(FATAL_ERROR "install_check: the source tree on the program's include path (${F})")
    endif()
endforeach()
# the archive of the optional headers' units, where the build makes one (all
# but Windows' shared library, whose DLL holds them: DESIGN 931)
if(TABLES_ARCHIVE AND NOT EXISTS "${PREFIX}/lib/libsgcl_tables.a" AND NOT EXISTS "${PREFIX}/lib/sgcl_tables.lib")
    message(FATAL_ERROR "install_check: no archive of the optional headers' units (sgcl_tables) in ${PREFIX}/lib")
endif()
run("${WORK_DIR}/build/install_check")
run("${WORK_DIR}/build/install_check_tables")
run("${WORK_DIR}/build/install_check_compress")
message(STATUS "install_check: built and ran against ${PREFIX}")
