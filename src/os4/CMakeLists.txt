# SPDX-License-Identifier: MPL-2.0

add_executable(interrupt.library.kmod resident.c memory.c)
target_link_libraries(interrupt.library.kmod PRIVATE interrupt_controller gcc)
target_include_directories(interrupt.library.kmod PRIVATE ${PROJECT_SOURCE_DIR}/include/private)
target_compile_definitions(interrupt.library.kmod PRIVATE
    VERSION_STRING="${VERSTRING}" COMPATIBILITY_VERSTRING="${COMPATIBILITY_VERSTRING}"
    LIBRARY_VERSION=${PROJECT_VERSION_MAJOR} LIBRARY_REVISION=${PROJECT_VERSION_MINOR}
    LIBRARY_NAME="${PROJECT_NAME}")
target_compile_options(interrupt.library.kmod PRIVATE -O2 -ffreestanding -fno-common -fno-pic -msdata=none
    -fno-unwind-tables -fno-asynchronous-unwind-tables -Wall -Wextra -Werror)
target_link_options(interrupt.library.kmod PRIVATE -nostdlib -nostartfiles -Wl,--emit-relocs,-e,0
    -Wl,-T${CMAKE_CURRENT_SOURCE_DIR}/module.lds)
set_target_properties(interrupt.library.kmod PROPERTIES LINK_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/module.lds)

install(TARGETS interrupt.library.kmod RUNTIME DESTINATION Kickstart)
