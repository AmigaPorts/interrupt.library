# SPDX-License-Identifier: MPL-2.0
# SDK only, for a parent project that provides sfdc() from CMakeAmigaCommon.
sfdc(interrupt.sfd)
target_include_directories(interrupt INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/../include")

install(FILES interrupt.sfd DESTINATION Developer/sfd)
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/../include/" "${CMAKE_CURRENT_BINARY_DIR}/include/" DESTINATION include)

if(AMIGAOS4)
    add_library(interrupt_mmio INTERFACE)
    target_include_directories(interrupt_mmio INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/../os4/include")
    target_link_libraries(interrupt INTERFACE interrupt_mmio)
    install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/../os4/include/" DESTINATION include)
endif()
