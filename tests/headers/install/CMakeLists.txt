# The programs built from the installed library alone (install_check.cmake):
# include/ and lib/ of the prefix, through find_package(SGCL) and the exported
# target, the source tree nowhere on its paths. install_check includes none of the optional
# headers, install_check_tables some (their units come from the exported
# archive SGCL::sgcl_tables, which SGCL::sgcl links: DESIGN 931);
# install_check_compress names every member a compressed stream inherits from
# the library's explicit instantiations (DESIGN 931)
cmake_minimum_required(VERSION 3.20)
project(sgcl_install_check CXX)
find_package(SGCL REQUIRED)
if(NOT SGCL_DIR STREQUAL "${SGCL_PREFIX}/lib/cmake/SGCL")
    message(FATAL_ERROR "find_package(SGCL) found ${SGCL_DIR}, not the library of ${SGCL_PREFIX}")
endif()
add_executable(install_check main.cpp)
target_link_libraries(install_check SGCL::sgcl)
add_executable(install_check_tables tables.cpp)
target_link_libraries(install_check_tables SGCL::sgcl)
add_executable(install_check_compress compress.cpp)
target_link_libraries(install_check_compress SGCL::sgcl)
