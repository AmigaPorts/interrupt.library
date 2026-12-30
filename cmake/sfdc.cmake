# Copyright © 2020 Michal Schulz <michal.schulz@gmx.de>, 2025 Marlon Beijer <marlon@amigadev.com>
# https://github.com/michalsc
#
# This Source Code Form is subject to the terms of the
# Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
# with this file, You can obtain one at http://mozilla.org/MPL/2.0/.

# sfdc(<file> [FD]) creates a linkable SDK target named after the library.
# FD also generates the classic function descriptor in FD/<name>_lib.fd.
function(sfdc SFD_FILE)
    cmake_parse_arguments(SFDC "FD" "" "" ${ARGN})
    get_filename_component(LIB_NAME_FULL "${SFD_FILE}" NAME_WLE)
    string(REGEX REPLACE "_lib$" "" LIB_NAME "${LIB_NAME_FULL}")
    find_program(SFDC_EXECUTABLE sfdc REQUIRED)

    set(proto "include/proto/${LIB_NAME}.h")
    if(AMIGAOS4)
        set(target ppc-amigaos)
        set(modes interface macros proto)
        set(interface "include/interfaces/${LIB_NAME}.h")
        set(macros "include/inline4/${LIB_NAME}.h")
    else()
        set(target m68k-amigaos)
        set(modes clib macros pragmas proto)
        set(clib "include/clib/${LIB_NAME}_protos.h")
        set(macros "include/inline/${LIB_NAME}.h")
        set(pragmas "include/pragmas/${LIB_NAME}_pragmas.h")
        if(SFDC_FD)
            list(APPEND modes fd)
            set(fd "FD/${LIB_NAME}_lib.fd")
        endif()
    endif()

    set(source "${CMAKE_CURRENT_SOURCE_DIR}/${SFD_FILE}")
    set(outputs)
    foreach(mode IN LISTS modes)
        set(output "${CMAKE_CURRENT_BINARY_DIR}/${${mode}}")
        get_filename_component(directory "${output}" DIRECTORY)
        add_custom_command(
            OUTPUT "${output}"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${directory}"
            COMMAND "${SFDC_EXECUTABLE}" --target=${target} --mode=${mode}
                    --output=${output} "${source}"
            DEPENDS "${source}" "${SFDC_EXECUTABLE}"
            VERBATIM
        )
        list(APPEND outputs "${output}")
    endforeach()

    # INTERFACE libraries gained private sources in CMake 3.19.
    if(CMAKE_VERSION VERSION_LESS 3.19)
        add_custom_target(${LIB_NAME}_sfd_headers ALL DEPENDS ${outputs})
        add_library(${LIB_NAME} INTERFACE)
        add_dependencies(${LIB_NAME} ${LIB_NAME}_sfd_headers)
    else()
        add_library(${LIB_NAME} INTERFACE ${outputs})
    endif()

    target_include_directories(${LIB_NAME} INTERFACE
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/include>")
endfunction()
