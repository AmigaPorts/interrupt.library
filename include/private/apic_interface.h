/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include <exec/libraries.h>
#include <interfaces/interrupt.h>

struct ApicLibraryBase {
    struct Library library;
    struct ApicState* state;
};

extern const APTR interruptMethods[];
