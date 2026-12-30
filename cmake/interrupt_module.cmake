# SPDX-License-Identifier: MPL-2.0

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
