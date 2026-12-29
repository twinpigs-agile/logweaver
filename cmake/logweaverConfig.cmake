# SPDX-License-Identifier: Apache-2.0
if(UNIX)
    include(CMakeFindDependencyMacro)
    find_dependency(Threads)
endif()
include("${CMAKE_CURRENT_LIST_DIR}/logweaverTargets.cmake")
