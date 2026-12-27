# SPDX-License-Identifier: MPL-2.0
# Native AmigaOS 4 build. The parent provides the devicetree SDK and sfdc().
add_subdirectory(../sfd sdk)
add_executable(interrupt.library.kmod
    resident.c
    interface.c
    ../library/controllers.c
    ../library/servers.c
    ../library/attrs.c
    ../library/resolve.c
    ../library/messages.c
)
target_compile_definitions(interrupt.library.kmod PRIVATE
    LIBRARY_NAME="interrupt.library" LIBRARY_VERSION=2 LIBRARY_REVISION=1
    LIBRARY_IDSTRING="$VER: interrupt.library 2.1" LIBRARY_PRIORITY=103)
target_compile_options(interrupt.library.kmod PRIVATE
    -O2 -ffreestanding -fno-common -fno-pic -msdata=none -fno-unwind-tables
    -fno-asynchronous-unwind-tables -Wall -Wextra -Werror)
target_include_directories(interrupt.library.kmod PRIVATE ../library "${emu68-common_SOURCE_DIR}/include")
target_link_libraries(interrupt.library.kmod PRIVATE interrupt devicetree gcc)
target_link_options(interrupt.library.kmod PRIVATE -nostdlib -nostartfiles -Wl,--emit-relocs,-e,0
    -Wl,-T${CMAKE_CURRENT_SOURCE_DIR}/module.lds)
set_target_properties(interrupt.library.kmod PROPERTIES LINK_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/module.lds)
install(TARGETS interrupt.library.kmod RUNTIME DESTINATION Kickstart)
