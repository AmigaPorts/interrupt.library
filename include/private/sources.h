/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include "controller.h"
#include "domain.h"
#include "pending.h"
#include "vector.h"

enum { IRQ_EDGE = 1, IRQ_LOW = 2, IRQ_RESERVED = 4 };

// Startup only, before publishing any source. The controller owner serializes
// the indexed register reads. No route is changed and no vector is acknowledged.
LONG initDeliveryVectors(const struct LocalApic* local, const struct InterruptTarget* target,
    struct InterruptVectors* vectors, unsigned* wake_vector);
LONG readInterruptPins(const struct InterruptDomains* domains, const struct InterruptVectors* vectors,
    ULONG destination, UBYTE config[INTERRUPT_IRQ_LIMIT], uint32_t available[INTERRUPT_WORDS]);

// Apply the platform wiring to the discovered pins outside the MMIO lock.
// Discard all startup state on failure.
LONG initInterruptQueue(APTR tree, APTR platform, ULONG max_irqs, UBYTE config[INTERRUPT_IRQ_LIMIT],
    uint32_t available[INTERRUPT_WORDS], struct PendingInterrupts* pending);
