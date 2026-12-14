/* SPDX-License-Identifier: MPL-2.0 */
#include "sources.h"
#include "tree_client.h"

static ULONG readCell(const UBYTE* value)
{
    return ((ULONG)value[0] << 24) | ((ULONG)value[1] << 16) | ((ULONG)value[2] << 8) | value[3];
}

LONG initDeliveryVectors(const struct LocalApic* local, const struct InterruptTarget* target,
    struct InterruptVectors* vectors, unsigned* wake_vector)
{
    LONG status = initInterruptVectors(target->available, vectors);
    if (status) {
        return status;
    }

    // Keep the first idle self-IPI out of both wired and message allocations.
    for (unsigned vector = 32; vector < 255; ++vector) {
        uint32_t bit = UINT32_C(1) << (vector & 31);
        if (!(vectors->available[vector / 32] & bit)) {
            continue;
        }

        bool pending, active;
        status = localApicStatus(local, vector, &pending, &active);
        if (status) {
            return status;
        }

        if (!pending && !active) {
            vectors->available[vector / 32] &= ~bit;
            *wake_vector = vector;
            return 0;
        }
    }

    return GIC400_ERR_NOT_READY;
}

LONG readInterruptPins(const struct InterruptDomains* domains, const struct InterruptVectors* vectors,
    ULONG destination, UBYTE config[INTERRUPT_IRQ_LIMIT], uint32_t available[INTERRUPT_WORDS])
{
    for (ULONG i = 0; i < domains->count; ++i) {
        const struct IoApicDomain* domain = &domains->domains[i];

        for (unsigned pin = 0; pin < domain->apic.input_count; ++pin) {
            ULONG irq = INTERRUPT_SHARED_FIRST + domain->gsi_base + pin;
            struct IoApicState hardware;
            LONG status = ioApicState(&domain->apic, pin, &hardware);
            if (status) {
                return status;
            }

            available[irq / 32] |= UINT32_C(1) << (irq & 31);
            config[irq] = IRQ_LOW; // PCI defaults to active-low, level-triggered.

            unsigned vector = hardware.vector;
            if (!hardware.masked || hardware.delivery_pending || hardware.remote_irr || hardware.delivery_mode ||
                hardware.logical_destination || (vector && (hardware.destination != destination ||
                !(vectors->available[vector / 32] & (UINT32_C(1) << (vector & 31)))))) {
                config[irq] |= IRQ_RESERVED;
            }
        }
    }

    return 0;
}

LONG initInterruptQueue(APTR DeviceTreeBase, APTR platform, ULONG max_irqs, UBYTE config[INTERRUPT_IRQ_LIMIT],
    uint32_t available[INTERRUPT_WORDS], struct PendingInterrupts* pending)
{
    APTR property = DT_FindProperty(platform, (CONST_STRPTR)"isa-interrupts");
    const UBYTE* isa = property ? DT_GetPropValue(property) : NULL;

    if (!isa || DT_GetPropLen(property) != 16 * 12) {
        return GIC400_ERR_DEVTREE;
    }

    for (unsigned i = 0; i < 16; ++i) {
        ULONG gsi = readCell(isa + 12 * i + 4);
        ULONG sense = readCell(isa + 12 * i + 8);

        if (readCell(isa + 12 * i) != i || sense > 3) {
            return GIC400_ERR_DEVTREE;
        }

        if (gsi >= max_irqs - INTERRUPT_SHARED_FIRST) {
            continue;
        }

        ULONG irq = INTERRUPT_SHARED_FIRST + gsi;
        config[irq] = (config[irq] & IRQ_RESERVED) |
            ((sense == 1 || sense == 3) ? IRQ_LOW : 0) | ((sense == 0 || sense == 3) ? IRQ_EDGE : 0);
    }

    property = DT_FindProperty(platform, (CONST_STRPTR)"nmi-interrupts");
    if (!property || DT_GetPropLen(property) % 4) {
        return GIC400_ERR_DEVTREE;
    }

    const UBYTE* nmi = DT_GetPropValue(property);
    ULONG length = DT_GetPropLen(property);
    if (length && !nmi) {
        return GIC400_ERR_DEVTREE;
    }

    for (ULONG i = 0; i < length; i += 4) {
        ULONG gsi = readCell(nmi + i);
        if (gsi < max_irqs - INTERRUPT_SHARED_FIRST) {
            ULONG irq = INTERRUPT_SHARED_FIRST + gsi;
            available[irq / 32] &= ~(UINT32_C(1) << (irq & 31));
        }
    }

    // The local software interrupts are always routed to this CPU.
    available[0] = UINT32_C(0xffff0000);
    LONG status = initPendingInterrupts(available, max_irqs, 127, pending);
    if (status) {
        return status;
    }

    for (unsigned irq = 16; irq < INTERRUPT_SHARED_FIRST; ++irq) {
        setPendingInterruptState(pending, irq, INTERRUPT_ROUTED, 1);
    }

    return 0;
}
