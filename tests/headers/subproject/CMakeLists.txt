# A project that uses the library as README.md says, "Dependencies and usage":
# the library's tree in its directory sgcl, add_subdirectory(sgcl), a program
# linked with it. ../subproject_check.cmake copies it out of the tree and
# configures it three ways; with no option it is a new user's first project.
# The settings are plain variables set before add_subdirectory, the simplest
# form a project has (docs/sgcl/core/config.md, "Setting a macro").
cmake_minimum_required(VERSION 3.18)
project(subproject LANGUAGES CXX)

option(SUBPROJECT_SIMULATION "The library with its simulation variant and a setting of its own" OFF)
option(SUBPROJECT_SHARED "The shared library, under a sanitizer" OFF)
if(SUBPROJECT_SIMULATION)
    set(SGCL_BUILD_SIMULATION ON)
    set(SGCL_DEFINITIONS "SGCL_WORKERS=3")
    set(SGCL_LIBRARY_PCH ON)
endif()
if(SUBPROJECT_SHARED)
    set(SGCL_SHARED ON)
    set(SGCL_SANITIZER thread)
endif()

get_cmake_property(CACHE_BEFORE CACHE_VARIABLES)
add_subdirectory(sgcl)

add_executable(app main.cpp)
target_link_libraries(app PRIVATE sgcl)
# the program's own warnings, errors here: none may come from the library's headers
if(NOT MSVC)
    target_compile_options(app PRIVATE -Wall -Wextra -Werror)
endif()
sgcl_embed_files(app NAME site_files DIRECTORY ${CMAKE_SOURCE_DIR}/public)
if(SUBPROJECT_SIMULATION)
    add_executable(app_sim sim.cpp)
    target_link_libraries(app_sim PRIVATE sgcl::sim)
endif()

# What the library brought into this project, read by the check: its targets
# and tests, one a line, the cache entries it made, what it left set on this
# directory, and what it gives a program that links it
function(describe DIR OUT)
    get_property(LINES DIRECTORY ${DIR} PROPERTY BUILDSYSTEM_TARGETS)
    get_property(TESTS DIRECTORY ${DIR} PROPERTY TESTS)
    foreach(T ${TESTS})
        list(APPEND LINES "test:${T}")
    endforeach()
    get_property(SUBDIRS DIRECTORY ${DIR} PROPERTY SUBDIRECTORIES)
    foreach(S ${SUBDIRS})
        describe(${S} MORE)
        list(APPEND LINES ${MORE})
    endforeach()
    set(${OUT} ${LINES} PARENT_SCOPE)
endfunction()
describe(${CMAKE_SOURCE_DIR} TARGETS)
list(SORT TARGETS)
get_cmake_property(CACHE_AFTER CACHE_VARIABLES)
list(REMOVE_ITEM CACHE_AFTER ${CACHE_BEFORE})
set(LEFT "")
foreach(P COMPILE_OPTIONS COMPILE_DEFINITIONS INCLUDE_DIRECTORIES LINK_OPTIONS LINK_LIBRARIES)
    get_property(V DIRECTORY PROPERTY ${P})
    if(V)
        list(APPEND LEFT "${P}=${V}")
    endif()
endforeach()
if(DEFINED CMAKE_CXX_STANDARD)
    list(APPEND LEFT "CMAKE_CXX_STANDARD=${CMAKE_CXX_STANDARD}")
endif()
get_target_property(TYPE sgcl TYPE)
get_target_property(GIVEN sgcl INTERFACE_COMPILE_OPTIONS)
file(WRITE ${CMAKE_BINARY_DIR}/targets.txt "${TARGETS}")
file(WRITE ${CMAKE_BINARY_DIR}/cache.txt "${CACHE_AFTER}")
file(WRITE ${CMAKE_BINARY_DIR}/left.txt "${LEFT}")
file(WRITE ${CMAKE_BINARY_DIR}/library.txt "${TYPE};${GIVEN}")
