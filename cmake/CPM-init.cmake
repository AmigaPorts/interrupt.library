# SPDX-License-Identifier: MPL-2.0
include(CPM)

if(NOT CPM_SOURCE_CACHE)
    set(CPM_SOURCE_CACHE "${PROJECT_SOURCE_DIR}/external")
endif()

CPMUsePackageLock(package-lock.cmake)
