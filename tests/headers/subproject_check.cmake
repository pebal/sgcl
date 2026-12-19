# The library as a part of another project (ctest subproject_check, DESIGN
# 1693): the project subproject/ is copied out of the tree, the tree stands in
# it as its directory sgcl (a link), and it takes the library by
# add_subdirectory(sgcl), as README.md, "Dependencies and usage", gives it.
# Four build directories:
# - default: configured with no option of the library's, every target built,
#   the program run. The configure says nothing of the library's own (a
#   missing googletest, a missing oracle) and warns of nothing; the project's
#   targets are its own and the library's two, no test and no benchmark; the
#   library leaves no option, definition or language standard on the project's
#   directory, and its cache entries carry its name. The program compiles with
#   -Wall -Wextra -Werror, the library's headers being system headers to it. The project's install
#   installs the library (install_check builds against one). On Apple's systems the
#   program is then linked without CMake too, by the command of
#   docs/sgcl/core/config.md, "Release builds and symbols".
# - simulation: SGCL_BUILD_SIMULATION, SGCL_DEFINITIONS and SGCL_LIBRARY_PCH
#   as plain variables of the project before add_subdirectory; the test
#   program linked with sgcl::sim alone is built (the variant, not sgcl) and
#   run, and prints the setting, which so counts in the first configure.
# - shared: SGCL_SHARED and SGCL_SANITIZER given so, configured only: the
#   library is a shared one and gives its programs the sanitizer's flags.
#   Building it would cost the library a third time; tests_core_images and
#   the shared_* programs link a shared library this tree builds.
# - alone: the tree itself, the top project, configured only and with no
#   option: the tests are on, the benchmarks off, and nothing the benchmarks
#   alone compare with is looked for.
# No build type is given, so nothing is optimized: the cheapest build there
# is, and what a plain configure makes. The compiles run at
# CMAKE_BUILD_PARALLEL_LEVEL, 8 where the environment does not give it.
#   cmake -DWORK_DIR=<scratch> -DSOURCE_DIR=<tree> -DCXX=<compiler>
#         -DGENERATOR=<generator> [-DMAKE_PROGRAM=<its program>]
#         [-DTOOLCHAIN=<toolchain file>] [-DCXX_FLAGS=<the build's
#         CMAKE_CXX_FLAGS, for the link without CMake>] -P subproject_check.cmake
cmake_minimum_required(VERSION 3.18)
set(PROJECT "${WORK_DIR}/project")
# the link goes first and by itself: what is removed below it is this check's
# own, never the tree behind it
file(REMOVE "${PROJECT}/sgcl")
if(EXISTS "${PROJECT}/sgcl")
    message(FATAL_ERROR "subproject_check: ${PROJECT}/sgcl is no link of this check's")
endif()
file(REMOVE_RECURSE "${WORK_DIR}")
file(COPY "${SOURCE_DIR}/tests/headers/subproject/" DESTINATION "${PROJECT}")
file(CREATE_LINK "${SOURCE_DIR}" "${PROJECT}/sgcl" SYMBOLIC)
if(NOT DEFINED ENV{CMAKE_BUILD_PARALLEL_LEVEL})
    set(ENV{CMAKE_BUILD_PARALLEL_LEVEL} 8)
endif()

function(run OUT)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE out)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "subproject_check: ${ARGN}\n${out}")
    endif()
    set(${OUT} "${out}" PARENT_SCOPE)
endfunction()

# the project, or the tree SOURCE names, configured in build directory NAME
# with the options given
set(SOURCE "${PROJECT}")
function(configure NAME OUT)
    set(FLAGS -G "${GENERATOR}" "-DCMAKE_CXX_COMPILER=${CXX}")
    if(MAKE_PROGRAM)
        list(APPEND FLAGS "-DCMAKE_MAKE_PROGRAM=${MAKE_PROGRAM}")
    endif()
    if(TOOLCHAIN)
        list(APPEND FLAGS "-DCMAKE_TOOLCHAIN_FILE=${TOOLCHAIN}")
    endif()
    run(out ${CMAKE_COMMAND} -S "${SOURCE}" -B "${WORK_DIR}/${NAME}" ${FLAGS} ${ARGN})
    set(${OUT} "${out}" PARENT_SCOPE)
endfunction()

function(expect WHAT HAVE WANT)
    if(NOT HAVE STREQUAL WANT)
        message(FATAL_ERROR "subproject_check: ${WHAT}:\n${HAVE}\nnot\n${WANT}")
    endif()
endfunction()
function(expect_file WHAT FILE WANT)
    file(READ "${WORK_DIR}/${FILE}" HAVE)
    expect("${WHAT}" "${HAVE}" "${WANT}")
endfunction()

# the archive of the optional headers' units is no target of its own in
# Windows' shared library alone (CMakeLists.txt, sgcl_add_library)
set(SHARED_TABLES ";sgcl_tables")
if(CMAKE_HOST_WIN32)
    set(SHARED_TABLES "")
endif()

# default
configure(default SAID)
if(SAID MATCHES "SGCL:|googletest|Warning")
    message(FATAL_ERROR "subproject_check: the library's own words in another project's configure:\n${SAID}")
endif()
expect_file("the project's targets" default/targets.txt "app;app_site_files_embed;sgcl;sgcl_tables")
expect_file("what the library left on the project's directory" default/left.txt "")
file(READ "${WORK_DIR}/default/cache.txt" ENTRIES)
list(FILTER ENTRIES EXCLUDE REGEX "^(SGCL_|CMAKE_|FIND_PACKAGE_MESSAGE_DETAILS_)")
expect("cache entries without the library's name" "${ENTRIES}" "")
run(SAID ${CMAKE_COMMAND} --build "${WORK_DIR}/default")
run(SAID "${WORK_DIR}/default/app")
expect("the program's output" "${SAID}" "value 2, workers 0, <h1>Built in</h1>\n")
run(SAID ${CMAKE_COMMAND} --install "${WORK_DIR}/default" --prefix "${WORK_DIR}/prefix")
foreach(F include/sgcl/core.h lib/cmake/SGCL/SGCLConfig.cmake share/doc/sgcl/LICENSE)
    if(NOT EXISTS "${WORK_DIR}/prefix/${F}")
        message(FATAL_ERROR "subproject_check: the project's install left no ${F}")
    endif()
endforeach()
if(CMAKE_HOST_APPLE)
    separate_arguments(CXX_FLAGS UNIX_COMMAND "${CXX_FLAGS}")
    run(SAID ${CXX} ${CXX_FLAGS} -std=c++20 -O3 -DNDEBUG -fvisibility=hidden -fvisibility-inlines-hidden
        -I "${PROJECT}/sgcl" -I "${WORK_DIR}/default/sgcl_embed" "${PROJECT}/main.cpp"
        "${WORK_DIR}/default/sgcl/libsgcl_tables.a" "${WORK_DIR}/default/sgcl/libsgcl.a"
        -framework ImageIO -framework CoreGraphics -framework CoreFoundation -framework Accelerate
        -framework Security -framework CoreServices -framework Foundation
        -Wl,-x -Wl,-dead_strip -o "${WORK_DIR}/app_without_cmake")
    run(SAID "${WORK_DIR}/app_without_cmake")
    expect("the output of the program linked without CMake" "${SAID}" "value 2, workers 0, <h1>Built in</h1>\n")
endif()

# simulation
configure(simulation SAID -DSUBPROJECT_SIMULATION=ON)
expect_file("the project's targets with the simulation" simulation/targets.txt
    "app;app_sim;app_site_files_embed;sgcl;sgcl_sim;sgcl_sim_tables;sgcl_tables")
run(SAID ${CMAKE_COMMAND} --build "${WORK_DIR}/simulation" --target app_sim)
run(SAID "${WORK_DIR}/simulation/app_sim")
expect("the simulation's output" "${SAID}" "simulated an hour: true, workers 3\n")

# shared
configure(shared SAID -DSUBPROJECT_SHARED=ON)
expect_file("the project's targets with the shared library" shared/targets.txt "app;app_site_files_embed;sgcl${SHARED_TABLES}")
file(READ "${WORK_DIR}/shared/library.txt" LIBRARY)
if(NOT LIBRARY MATCHES "^SHARED_LIBRARY;.*[-/]fsanitize=thread")
    message(FATAL_ERROR "subproject_check: sgcl's type and what it gives its programs: ${LIBRARY}")
endif()

# alone
set(SOURCE "${SOURCE_DIR}")
configure(alone SAID)
file(STRINGS "${WORK_DIR}/alone/CMakeCache.txt" ENTRIES REGEX "^SGCL_(BUILD_TESTS|BUILD_BENCHMARKS|LIBYAML|CODEC_LIBS_ROOT)[:_]")
expect("the tree's own defaults" "${ENTRIES}" "SGCL_BUILD_BENCHMARKS:BOOL=OFF;SGCL_BUILD_TESTS:BOOL=ON")

# the objects of two unoptimized libraries: nothing reads them again
file(REMOVE "${PROJECT}/sgcl")
file(REMOVE_RECURSE "${WORK_DIR}")
message(STATUS "subproject_check: built and ran as a part of another project")
