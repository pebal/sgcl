# What find_package(SGCL) reads of an installed library (CMakeLists.txt
# installs it as lib/cmake/SGCL/SGCLConfig.cmake, beside the exported
# targets): the target SGCL::sgcl, and the threads library it links. No
# version file stands beside it: the library has no version number yet, so
# find_package(SGCL <version>) finds nothing.
include(CMakeFindDependencyMacro)
find_dependency(Threads)
include("${CMAKE_CURRENT_LIST_DIR}/sgclTargets.cmake")
