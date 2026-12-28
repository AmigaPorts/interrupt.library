# SPDX-License-Identifier: MPL-2.0
cmake_minimum_required(VERSION 3.14.0)
project(interrupt.library VERSION 2.1 LANGUAGES C)

list(PREPEND CMAKE_MODULE_PATH "${PROJECT_SOURCE_DIR}/cmake")

option(INTERRUPT_SDK_ONLY "Generate the client SDK without building the interrupt modules" OFF)

include(cmake/CMakeAmigaCommon/CMakeLists.txt)

if(CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
    set(CMAKE_INSTALL_PREFIX "${CMAKE_SOURCE_DIR}/install" CACHE PATH "Install path" FORCE)
endif()

sfdc(sfd/interrupt.sfd FD)
target_include_directories(interrupt INTERFACE
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:include>"
)

install(FILES sfd/interrupt.sfd DESTINATION Developer/sfd)
install(DIRECTORY include/ "${CMAKE_CURRENT_BINARY_DIR}/include/" DESTINATION include)
if(NOT AMIGAOS4)
    install(FILES "${CMAKE_CURRENT_BINARY_DIR}/FD/interrupt_lib.fd" DESTINATION Developer/FD)
endif()

if(AMIGAOS4)
    add_library(interrupt_mmio INTERFACE)
    target_include_directories(interrupt_mmio INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/os4/include")
    target_link_libraries(interrupt INTERFACE interrupt_mmio)
    install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/os4/include/" DESTINATION include)
endif()

if(NOT INTERRUPT_SDK_ONLY)
    if(AMIGAOS4)
        include(CPM-init)
        if(NOT TARGET devicetree)
            CPMGetPackage(devicetree.resource)
        endif()
        if(NOT emu68-common_SOURCE_DIR)
            CPMGetPackage(emu68-common)
        endif()

        add_subdirectory(os4)
    else()
        include(interrupt_68k)
    endif()
endif()
