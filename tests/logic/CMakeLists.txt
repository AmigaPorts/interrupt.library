# SPDX-License-Identifier: MPL-2.0
# The logic tier's program, run under vamos on the host (emu68-common's emu68_logic_program()).
# No debug definitions here: nothing answers at the debug port under vamos.
find_package(Emu68Common 3.0 CONFIG REQUIRED)
find_package(GIC400 1.3 CONFIG REQUIRED)    # the old client's headers (legacy.c)

set(INTERRUPT_TEST_WARNINGS -Wall -Wextra -Wconversion -Wsign-conversion -Wshadow -Wmissing-prototypes
    -Wstrict-prototypes)

# LogicInterrupt: the five modules as they are, started through their resident tags (loader.c)
# over registers of RAM (model.c, registers.h).
set(interrupt_core_sources
    ${PROJECT_SOURCE_DIR}/library/main.c ${PROJECT_SOURCE_DIR}/library/controllers.c
    ${PROJECT_SOURCE_DIR}/library/servers.c ${PROJECT_SOURCE_DIR}/library/attrs.c
    ${PROJECT_SOURCE_DIR}/library/resolve.c ${PROJECT_SOURCE_DIR}/library/messages.c ${PROJECT_SOURCE_DIR}/library/chain.c)
set(interrupt_gic_sources
    ${PROJECT_SOURCE_DIR}/gic/gic_main.c ${PROJECT_SOURCE_DIR}/gic/gic_controller.c
    ${PROJECT_SOURCE_DIR}/gic/gic_hw.c ${PROJECT_SOURCE_DIR}/gic/gic_legacy.c
    ${PROJECT_SOURCE_DIR}/gic/gic_dispatch.c)
set(interrupt_rp1_sources
    ${PROJECT_SOURCE_DIR}/rp1/rp1_main.c ${PROJECT_SOURCE_DIR}/rp1/rp1_controller.c
    ${PROJECT_SOURCE_DIR}/rp1/rp1_glue.c)
set(interrupt_mip_sources
    ${PROJECT_SOURCE_DIR}/mip/mip_main.c ${PROJECT_SOURCE_DIR}/mip/mip_controller.c)
set(interrupt_forwarder_sources ${PROJECT_SOURCE_DIR}/forwarder/forwarder.c)

emu68_logic_program(LogicInterrupt
    SOURCES interrupt.c model.c loader.c legacy.c peekgic.c peekrp1.c
            ${interrupt_core_sources} ${interrupt_gic_sources} ${interrupt_rp1_sources}
            ${interrupt_mip_sources} ${interrupt_forwarder_sources}
    INCLUDES ${PROJECT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}
    LIBRARIES interrupt_headers GIC400::gic400_headers
    OPTIONS ${INTERRUPT_TEST_WARNINGS})

# interrupt_logic_module(<file name> <version> <source>...)
# A module's sources: its own name and version, and the model in place of its registers.
function(interrupt_logic_module file version)
    set_property(SOURCE ${ARGN} APPEND PROPERTY COMPILE_DEFINITIONS
        LIBRARY_NAME="${file}" LIBRARY_IDSTRING="${file} for LogicInterrupt"
        LIBRARY_VERSION=${version} LIBRARY_REVISION=0)
endfunction()
interrupt_logic_module(interrupt.library ${PROJECT_VERSION_MAJOR} ${interrupt_core_sources})
interrupt_logic_module(gic-400.intc ${PROJECT_VERSION_MAJOR} ${interrupt_gic_sources} peekgic.c)
interrupt_logic_module(rp1.intc ${PROJECT_VERSION_MAJOR} ${interrupt_rp1_sources} peekrp1.c)
interrupt_logic_module(bcm2712-mip.intc ${PROJECT_VERSION_MAJOR} ${interrupt_mip_sources})
interrupt_logic_module(gic400.library 2 ${interrupt_forwarder_sources})
set_property(SOURCE ${interrupt_core_sources} ${interrupt_gic_sources} ${interrupt_rp1_sources}
    APPEND PROPERTY COMPILE_OPTIONS -include ${CMAKE_CURRENT_SOURCE_DIR}/registers.h)
set_property(SOURCE ${interrupt_mip_sources}
    APPEND PROPERTY COMPILE_OPTIONS -include ${CMAKE_CURRENT_SOURCE_DIR}/registers-mip.h)

