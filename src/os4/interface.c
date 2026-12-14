/* SPDX-License-Identifier: MPL-2.0 */
#include "apic_interface.h"
#include "apic_state.h"

#include <interfaces/exec.h>
#include <stddef.h>

enum { IRQ_SPURIOUS = 1023 };

static ULONG obtain(struct InterruptIFace* self)
{
    return __atomic_fetch_add(&self->Data.RefCount, 1, __ATOMIC_RELAXED);
}

static ULONG release(struct InterruptIFace* self)
{
    return __atomic_fetch_sub(&self->Data.RefCount, 1, __ATOMIC_RELAXED);
}

// Both library names refer to the same open controller.
static struct ApicState* controller(struct InterruptIFace* self)
{
    struct ApicLibraryBase* base = (struct ApicLibraryBase*)self->Data.LibBase;
    return base->state;
}

static LONG addServer(struct InterruptIFace* self, ULONG irq, UBYTE priority, BOOL edge, struct Interrupt* server)
{
    return addApicServer(controller(self), irq, priority, edge, server);
}

static LONG remServer(struct InterruptIFace* self, ULONG irq, struct Interrupt* server)
{
    return removeApicServer(controller(self), irq, server);
}

static LONG readState(struct ApicState* state, ULONG irq, struct PendingInterruptState* current)
{
    state->exec->Disable();
    LONG status = getPendingInterruptState(&state->queue->pending, irq, current);
    state->exec->Enable();
    return status;
}

static LONG getStatus(struct InterruptIFace* self, ULONG irq, BOOL* pending, BOOL* active, BOOL* enabled)
{
    struct PendingInterruptState current;
    LONG status = readState(controller(self), irq, &current);
    if (status) {
        return status;
    }

    if (pending) {
        *pending = current.pending;
    }
    if (active) {
        *active = current.active;
    }
    if (enabled) {
        *enabled = current.enabled;
    }

    return 0;
}

static LONG enableInt(struct InterruptIFace* self, ULONG irq)
{
    return changeApicInterrupt(controller(self), irq, INTERRUPT_ENABLED, 1);
}

static LONG disableInt(struct InterruptIFace* self, ULONG irq)
{
    return changeApicInterrupt(controller(self), irq, INTERRUPT_ENABLED, 0);
}

static LONG setPriority(struct InterruptIFace* self, ULONG irq, UBYTE priority)
{
    return changeApicInterrupt(controller(self), irq, INTERRUPT_PRIORITY, priority);
}

static LONG getPriority(struct InterruptIFace* self, ULONG irq)
{
    struct PendingInterruptState current;
    LONG status = readState(controller(self), irq, &current);
    return status ? status : current.priority;
}

static LONG setEdge(struct InterruptIFace* self, ULONG irq)
{
    return setApicTrigger(controller(self), irq, TRUE);
}

static LONG setLevel(struct InterruptIFace* self, ULONG irq)
{
    return setApicTrigger(controller(self), irq, FALSE);
}

static LONG route(struct ApicState* state, ULONG irq, UBYTE cpu, BOOL enabled)
{
    if (irq >= state->queue->pending.max_irqs) {
        return GIC400_ERR_INVALID_IRQ;
    }

    if (cpu >= state->target.cpu_count) {
        return GIC400_ERR_INVALID_ARGUMENT;
    }

    // The device tree identifies the CPU with the PPC delivery vectors.
    if (irq < INTERRUPT_SHARED_FIRST || cpu != state->target.cpu) {
        return GIC400_ERR_NOT_ROUTABLE;
    }

    return changeApicInterrupt(state, irq, INTERRUPT_ROUTED, enabled);
}

static LONG routeInt(struct InterruptIFace* self, ULONG irq, UBYTE cpu)
{
    return route(controller(self), irq, cpu, TRUE);
}

static LONG unrouteInt(struct InterruptIFace* self, ULONG irq, UBYTE cpu)
{
    return route(controller(self), irq, cpu, FALSE);
}

static LONG queryRoute(struct InterruptIFace* self, ULONG irq)
{
    if (irq < INTERRUPT_SHARED_FIRST) {
        return GIC400_ERR_NOT_ROUTABLE;
    }

    struct ApicState* state = controller(self);
    struct PendingInterruptState current;
    LONG status = readState(state, irq, &current);
    if (status) {
        return status;
    }

    return current.routed ? 1L << state->target.cpu : 0;
}

static LONG setPending(struct InterruptIFace* self, ULONG irq)
{
    return changeApicInterrupt(controller(self), irq, INTERRUPT_PENDING, 1);
}

static LONG clearPending(struct InterruptIFace* self, ULONG irq)
{
    return changeApicInterrupt(controller(self), irq, INTERRUPT_PENDING, 0);
}

static LONG setActive(struct InterruptIFace* self, ULONG irq)
{
    return changeApicInterrupt(controller(self), irq, INTERRUPT_ACTIVE, 1);
}

static LONG clearActive(struct InterruptIFace* self, ULONG irq)
{
    return changeApicInterrupt(controller(self), irq, INTERRUPT_ACTIVE, 0);
}

static LONG setMask(struct InterruptIFace* self, UBYTE mask)
{
    return setApicPriorityMask(controller(self), mask);
}

static LONG getMask(struct InterruptIFace* self)
{
    return controller(self)->queue->pending.mask;
}

static LONG getRunning(struct InterruptIFace* self)
{
    struct ApicState* state = controller(self);
    struct PendingInterrupts* pending = &state->queue->pending;
    state->exec->Disable();
    LONG result = pending->depth ? pending->running_priority[pending->depth - 1] : 255;
    state->exec->Enable();
    return result;
}

static LONG getHighest(struct InterruptIFace* self)
{
    struct ApicState* state = controller(self);
    state->exec->Disable();
    LONG result = highestPendingInterrupt(&state->queue->pending);
    state->exec->Enable();
    return result == GIC400_ERR_NOT_FOUND ? IRQ_SPURIOUS : result;
}

static LONG getInfo(struct InterruptIFace* self, struct GICInfo* info)
{
    if (!info) {
        return GIC400_ERR_INVALID_ARGUMENT;
    }

    struct ApicState* state = controller(self);
    *info = (struct GICInfo) {
        .maxIrqs = state->queue->pending.max_irqs,
        .cpuCount = state->target.cpu_count
    };
    return 0;
}

static LONG setPolarity(struct InterruptIFace* self, ULONG irq, BOOL active_low)
{
    return setApicPolarity(controller(self), irq, active_low);
}

static LONG setDispatchEnabled(struct InterruptIFace* self, BOOL enabled)
{
    return setApicDispatchEnabled(controller(self), enabled);
}

static LONG collectInterrupts(struct InterruptIFace* self)
{
    return collectApicInterrupts(controller(self));
}

static LONG requestWakeup(struct InterruptIFace* self)
{
    return requestApicWakeup(controller(self));
}

static LONG resolveInterrupt(struct InterruptIFace* self, APTR key, const UBYTE* specifier,
    ULONG cells, struct InterruptRoute* result)
{
    return resolveApicInterrupt(controller(self), key, specifier, cells, result);
}

static LONG allocMessages(struct InterruptIFace* self, ULONG count, struct InterruptMessage* messages)
{
    return allocateApicMessages(controller(self), count, messages);
}

static LONG freeMessages(struct InterruptIFace* self, ULONG first_irq, ULONG count)
{
    return freeApicMessages(controller(self), first_irq, count);
}

const APTR interruptMethods[] = {
    (APTR)obtain, (APTR)release, NULL, NULL,
    (APTR)addServer, (APTR)remServer, (APTR)getStatus, (APTR)enableInt, (APTR)disableInt,
    (APTR)setPriority, (APTR)getPriority, (APTR)setEdge, (APTR)setLevel,
    (APTR)routeInt, (APTR)unrouteInt, (APTR)queryRoute,
    (APTR)setPending, (APTR)clearPending, (APTR)setActive, (APTR)clearActive,
    (APTR)setMask, (APTR)getMask, (APTR)getRunning, (APTR)getHighest, (APTR)getInfo,
    (APTR)setPolarity, (APTR)setDispatchEnabled, (APTR)collectInterrupts, (APTR)requestWakeup,
    (APTR)resolveInterrupt, (APTR)allocMessages, (APTR)freeMessages, (APTR)-1
};

_Static_assert(sizeof(interruptMethods) - sizeof(APTR) ==
    sizeof(struct InterruptIFace) - offsetof(struct InterruptIFace, Obtain), "Interrupt interface size");
