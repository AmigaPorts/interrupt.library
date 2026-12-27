# SPDX-License-Identifier: MPL-2.0
cmake_minimum_required(VERSION 3.14.0)
project(interrupt.library VERSION 2.1 LANGUAGES C)

if(AMIGAOS4)
    include(FetchContent)
    FetchContent_Declare(CMakeAmigaCommon
        GIT_REPOSITORY https://github.com/AmigaPorts/cmake-amiga-common-library.git
        GIT_TAG 3ffdf1dc50372505dcdb3e6dcdb216dfc791301c)
    FetchContent_Declare(devicetree
        GIT_REPOSITORY https://github.com/AmigaPorts/devicetree.resource.git
        GIT_TAG 84fe330ef7a975407008ab3652f08fd4e96e0786)
    # Headers only, under the MPL-2.0 option.
    FetchContent_Declare(emu68-common
        GIT_REPOSITORY https://github.com/rondoval/emu68-common.git
        GIT_TAG 6370f1722dca6f959e3e53c92541b5d620e463f1
        SOURCE_SUBDIR include)
    FetchContent_MakeAvailable(CMakeAmigaCommon devicetree emu68-common)
    add_subdirectory(os4)
    return()
endif()

# interrupt.library and what belongs to it, for Emu68 to embed (AGENTS.md):
#
#   interrupt.library   the core: controllers, lines, servers. No hardware of its own
#   gic-400.intc        the driver of the ARM GIC-400, with gic400.library's 21 calls
#   rp1.intc            the interrupt lines of a Pi 5's RP1
#   bcm2712-mip.intc    the message interrupts of a Pi 5's PCIe slot
#   gic400.library      the old name, every call forwarded to gic-400.intc

string(TIMESTAMP CURRENT_DATE "(%d.%m.%Y)")
if(EMU68_BUILD_STAMP)   # local-build marker from the stack's build.sh; empty in releases
    string(APPEND CURRENT_DATE " ${EMU68_BUILD_STAMP}")
endif()

find_package(Emu68Common 3.0 CONFIG REQUIRED)

# SFD -> clib/inline/pragmas/proto headers and the FD file
set(INTERRUPT_GENERATED_INCLUDE_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated/include)
set(INTERRUPT_GENERATED_FD_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated/FD)
emu68_sfd_headers(interrupt_sfd_headers ALL
    OUTPUT_DIR ${INTERRUPT_GENERATED_INCLUDE_DIR}
    FD_DIR ${INTERRUPT_GENERATED_FD_DIR}
    SFD ${CMAKE_CURRENT_SOURCE_DIR}/sfd/interrupt.sfd
)

if(CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
    set(CMAKE_INSTALL_PREFIX "${CMAKE_SOURCE_DIR}/install" CACHE PATH "Install path" FORCE)
endif()

# CPU, FPU and frame-pointer flags come from the stack's toolchain file and are not repeated here.
set(INTERRUPT_WARNINGS -Wall -Wextra -Wconversion -Wsign-conversion -Wshadow -Wmissing-prototypes
    -Wstrict-prototypes)

add_library(interrupt_headers INTERFACE)
target_include_directories(interrupt_headers
    INTERFACE
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${INTERRUPT_GENERATED_INCLUDE_DIR}>
        $<INSTALL_INTERFACE:include>
)
add_dependencies(interrupt_headers interrupt_sfd_headers)

# interrupt_module(<target> <file name> <major> <minor> SOURCES <file>... [ASM <file>...]
#                  [SERVERS <name>...] [NO_COMMON])
# One of the five modules. ASM names the sources whose payload is file-scope asm(), which stay
# real objects under LTO; SERVERS the interrupt servers in them, whose Z flag the build checks.
function(interrupt_module target file major minor)
    cmake_parse_arguments(ARG "NO_COMMON" "" "SOURCES;ASM;SERVERS" ${ARGN})
    add_executable(${target} ${ARG_SOURCES} ${ARG_ASM})
    target_compile_definitions(${target} PRIVATE
        LIBRARY_NAME="${file}"
        LIBRARY_IDSTRING="$VER: ${file} ${major}.${minor} ${CURRENT_DATE}"
        LIBRARY_VERSION=${major}
        LIBRARY_REVISION=${minor}
    )
    # On the target, not the directory: the test program under tests/ is a hosted one
    target_compile_options(${target} PRIVATE -O3 -ffreestanding ${INTERRUPT_WARNINGS})
    target_link_options(${target} PRIVATE -nostdlib -nostartfiles -Wall -Wextra -s)
    target_link_libraries(${target} PRIVATE interrupt_headers)
    if(NOT ARG_NO_COMMON)
        target_link_libraries(${target} PRIVATE Emu68Common::common)
    endif()
    get_filename_component(name ${file} NAME_WE)
    get_filename_component(suffix ${file} EXT)
    set_target_properties(${target} PROPERTIES OUTPUT_NAME ${name} SUFFIX ${suffix})
    # Entry at offset 0, the resident tag, no writable data: these go into Emu68's ROM
    emu68_module_layout(${target})
    emu68_enable_lto(${target})
    if(ARG_ASM)
        emu68_lto_keep_real_objects(${target} ${ARG_ASM})
    endif()
    if(ARG_SERVERS)
        emu68_isr_z_check(${target} SERVERS ${ARG_SERVERS})
    endif()
    install(TARGETS ${target} RUNTIME DESTINATION Emu68/interrupt)
endfunction()

# The test program first: the debug definitions below must not reach it, as nothing answers at
# the debug port where it runs.
add_subdirectory(tests)

# Debug-output backend defines (EMU68_DEBUG_BACKEND, see emu68-common).
emu68_debug_definitions()

interrupt_module(interrupt_library interrupt.library ${PROJECT_VERSION_MAJOR} ${PROJECT_VERSION_MINOR}
    SOURCES library/main.c library/controllers.c library/servers.c library/attrs.c library/resolve.c library/messages.c
    ASM library/chain.c
    SERVERS chain_run)

interrupt_module(gic_intc gic-400.intc ${PROJECT_VERSION_MAJOR} ${PROJECT_VERSION_MINOR}
    SOURCES gic/gic_main.c gic/gic_controller.c gic/gic_hw.c gic/gic_legacy.c
    ASM gic/gic_dispatch.c
    SERVERS gic_dispatch)

interrupt_module(rp1_intc rp1.intc ${PROJECT_VERSION_MAJOR} ${PROJECT_VERSION_MINOR}
    SOURCES rp1/rp1_main.c rp1/rp1_controller.c
    ASM rp1/rp1_glue.c
    SERVERS rp1_level_run)

interrupt_module(mip_intc bcm2712-mip.intc ${PROJECT_VERSION_MAJOR} ${PROJECT_VERSION_MINOR}
    SOURCES mip/mip_main.c mip/mip_controller.c)

# The forwarder keeps gic400.library's name and continues its versions: 1.x drove the GIC itself.
interrupt_module(gic400_forwarder gic400.library 2 0
    ASM forwarder/forwarder.c
    NO_COMMON)

# Headers, FD file, Autodocs
install(DIRECTORY include/ DESTINATION include)
install(DIRECTORY ${INTERRUPT_GENERATED_INCLUDE_DIR}/ DESTINATION include)
install(DIRECTORY ${INTERRUPT_GENERATED_FD_DIR}/ DESTINATION Developer/FD)
install(FILES sfd/interrupt.sfd DESTINATION Developer/sfd)
install(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/Autodocs DESTINATION Developer)

install(TARGETS interrupt_headers EXPORT InterruptLibraryTargets)
install(EXPORT InterruptLibraryTargets
    NAMESPACE InterruptLibrary::
    FILE InterruptLibraryTargets.cmake
    DESTINATION lib/cmake/InterruptLibrary
)

include(CMakePackageConfigHelpers)
configure_package_config_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/cmake/InterruptLibraryConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/InterruptLibraryConfig.cmake
    INSTALL_DESTINATION lib/cmake/InterruptLibrary
)
write_basic_package_version_file(
    ${CMAKE_CURRENT_BINARY_DIR}/InterruptLibraryConfigVersion.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)
install(
    FILES
        ${CMAKE_CURRENT_BINARY_DIR}/InterruptLibraryConfig.cmake
        ${CMAKE_CURRENT_BINARY_DIR}/InterruptLibraryConfigVersion.cmake
    DESTINATION lib/cmake/InterruptLibrary
)
