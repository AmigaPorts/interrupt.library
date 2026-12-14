/* SPDX-License-Identifier: MPL-2.0 */
#include "apic_state.h"

#include <exec/interrupts.h>
#include <interfaces/exec.h>

static LONG requestWake(struct ApicState* state)
{
    struct ApicQueue* queue = state->queue;
    if (queue->wake_outstanding) {
        return 0;
    }

    LONG status = requestLocalApic(&state->local, queue->wake_vector);
    if (!status) {
        queue->wake_outstanding = true;
    }

    return status;
}

static LONG wakePending(struct ApicState* state)
{
    struct ApicQueue* queue = state->queue;
    if (queue->dispatch.paused || highestPendingInterrupt(&queue->pending) < 0) {
        return 0;
    }

    return requestWake(state);
}

LONG allocateApicMessages(struct ApicState* state, ULONG count, struct InterruptMessage* messages)
{
    if (!state || !state->queue) {
        return GIC400_ERR_NOT_READY;
    }

    struct ApicQueue* queue = state->queue;
    state->exec->Disable();
    LONG status = allocateMessageInterrupts(&queue->messages, &queue->vectors, &state->local,
        &queue->pending, state->destination, count, messages);

    if (!status) {
        for (ULONG i = 0; i < count; ++i) {
            queue->config[messages[i].irq] = IRQ_EDGE;
        }
    }

    state->exec->Enable();
    return status;
}

LONG freeApicMessages(struct ApicState* state, ULONG first_irq, ULONG count)
{
    if (!state || !state->queue) {
        return GIC400_ERR_NOT_READY;
    }

    if (!count || count > 32 || (count & (count - 1)) || first_irq >= INTERRUPT_IRQ_LIMIT ||
        count > INTERRUPT_IRQ_LIMIT - first_irq) {
        return GIC400_ERR_INVALID_ARGUMENT;
    }

    struct ApicQueue* queue = state->queue;
    state->exec->Disable();

    // A masked server still owns its IRQ until removal.
    for (ULONG i = 0; i < count; ++i) {
        if (queue->handlers[first_irq + i]) {
            state->exec->Enable();
            return GIC400_ERR_NOT_READY;
        }
    }

    LONG status = freeMessageInterrupts(&queue->messages, &queue->vectors, &state->local,
        &queue->pending, first_irq, count);

    if (!status) {
        for (ULONG i = 0; i < count; ++i) {
            queue->config[first_irq + i] = 0;
        }
    }

    state->exec->Enable();
    return status;
}

static LONG configureSource(struct ApicState* state, ULONG irq, UBYTE config)
{
    struct ApicQueue* queue = state->queue;
    if (irq < INTERRUPT_SHARED_FIRST) {
        return 0;
    }

    if (isMessageInterrupt(&queue->messages, irq)) {
        return config == IRQ_EDGE ? 0 : GIC400_ERR_NOT_ROUTABLE;
    }

    if (config & IRQ_RESERVED) {
        return GIC400_ERR_NOT_ROUTABLE;
    }

    struct InterruptSource source;
    LONG status = findInterruptSource(&state->domains, irq, &source);
    if (status) {
        return status;
    }

    struct InterruptVectors* vectors = &queue->vectors;
    unsigned vector = vectors->vector_for_irq[irq];
    bool existing = vector != 0;

    if (existing) {
        bool pending, active;
        status = localApicStatus(&state->local, vector, &pending, &active);
        if (status || pending || active) {
            return status ? status : GIC400_ERR_NOT_READY;
        }
    } else {
        for (vector = 32; vector < 255; ++vector) {
            if (!(vectors->available[vector / 32] & (UINT32_C(1) << (vector & 31))) ||
                vectors->irq_for_vector[vector] != UINT16_MAX) {
                continue;
            }

            if (!bindInterruptVector(vectors, &state->local, irq, vector)) {
                break;
            }
        }

        if (vector == 255) {
            return GIC400_ERR_NOT_READY;
        }
    }

    status = routeIoApic(&source.domain->apic, source.pin, vector, state->destination,
        !!(config & IRQ_LOW), !(config & IRQ_EDGE));
    if (status) {
        if (existing) {
            // routeIoApic masks the pin before checking for delivery in
            // progress. Restore the existing owner's mask on a busy pin.
            updateCollectedInterruptMask(&queue->arrival, irq);
        } else {
            releaseInterruptVector(vectors, &state->local, irq);
        }
    }

    return status;
}

LONG setApicPolarity(struct ApicState* state, ULONG irq, BOOL active_low)
{
    if (!state || !state->queue) {
        return GIC400_ERR_NOT_READY;
    }

    struct ApicQueue* queue = state->queue;
    struct PendingInterruptState current;
    state->exec->Disable();
    LONG status = getPendingInterruptState(&queue->pending, irq, &current);

    if (!status) {
        if (active_low != FALSE && active_low != TRUE) {
            status = GIC400_ERR_INVALID_ARGUMENT;
        } else if (irq < INTERRUPT_SHARED_FIRST) {
            status = GIC400_ERR_NOT_ROUTABLE;
        } else if (queue->handlers[irq]) {
            status = GIC400_ERR_ALREADY_REGISTERED;
        } else if (current.enabled || current.pending || current.active ||
            (queue->pending.running[irq / 32] & (UINT32_C(1) << (irq & 31)))) {
            status = GIC400_ERR_NOT_READY;
        } else {
            UBYTE config = (queue->config[irq] & ~IRQ_LOW) | (active_low ? IRQ_LOW : 0);
            status = configureSource(state, irq, config);
            if (!status) {
                queue->config[irq] = config;
            }
        }
    }

    state->exec->Enable();
    return status;
}

static LONG updateMask(struct ApicQueue* queue, ULONG irq)
{
    return irq < INTERRUPT_SHARED_FIRST ? 0 : updateCollectedInterruptMask(&queue->arrival, irq);
}

LONG setApicTrigger(struct ApicState* state, ULONG irq, BOOL edge)
{
    if (!state || !state->queue) {
        return GIC400_ERR_NOT_READY;
    }

    struct ApicQueue* queue = state->queue;
    struct PendingInterruptState current;
    state->exec->Disable();
    LONG status = getPendingInterruptState(&queue->pending, irq, &current);

    if (!status) {
        UBYTE config = (queue->config[irq] & ~IRQ_EDGE) | (edge ? IRQ_EDGE : 0);
        status = configureSource(state, irq, config);
        if (!status) {
            queue->config[irq] = config;
            status = updateMask(queue, irq);
        }
    }

    state->exec->Enable();
    return status;
}

static LONG changeField(struct ApicState* state, ULONG irq, enum InterruptStateField field, unsigned value)
{
    struct ApicQueue* queue = state->queue;
    struct PendingInterruptState previous;
    LONG status = getPendingInterruptState(&queue->pending, irq, &previous);
    if (status) {
        return status;
    }

    if (irq >= INTERRUPT_SHARED_FIRST && !queue->vectors.vector_for_irq[irq]) {
        status = configureSource(state, irq, queue->config[irq]);
        if (status) {
            return status;
        }
    }

    status = setPendingInterruptState(&queue->pending, irq, field, value);
    if (status) {
        return status;
    }

    status = updateMask(queue, irq);
    if (!status) {
        status = wakePending(state);
    }

    if (status) {
        unsigned old = field == INTERRUPT_ENABLED ? previous.enabled :
            field == INTERRUPT_ROUTED ? previous.routed :
            field == INTERRUPT_PENDING ? previous.pending :
            field == INTERRUPT_ACTIVE ? previous.active : previous.priority;
        setPendingInterruptState(&queue->pending, irq, field, old);
        updateMask(queue, irq);
    }

    return status;
}

LONG changeApicInterrupt(struct ApicState* state, ULONG irq, enum InterruptStateField field, unsigned value)
{
    if (!state || !state->queue) {
        return GIC400_ERR_NOT_READY;
    }

    state->exec->Disable();
    LONG status = changeField(state, irq, field, value);
    state->exec->Enable();
    return status;
}

LONG setApicPriorityMask(struct ApicState* state, UBYTE mask)
{
    if (!state || !state->queue) {
        return GIC400_ERR_NOT_READY;
    }

    struct PendingInterrupts* pending = &state->queue->pending;
    state->exec->Disable();
    unsigned previous = pending->mask;
    LONG status = setPendingInterruptMask(pending, mask);
    if (!status) {
        status = wakePending(state);
        if (status) {
            setPendingInterruptMask(pending, previous);
        }
    }

    state->exec->Enable();
    return status;
}

static LONG setServerState(struct ApicQueue* queue, ULONG irq, unsigned priority, bool enabled, bool routed)
{
    // The IRQ was validated under Disable. Keep the route bound across
    // removal so an in-flight interrupt can still be collected and completed.
    setPendingInterruptState(&queue->pending, irq, INTERRUPT_PRIORITY, priority);
    setPendingInterruptState(&queue->pending, irq, INTERRUPT_ROUTED, routed);
    setPendingInterruptState(&queue->pending, irq, INTERRUPT_ENABLED, enabled);

    return updateMask(queue, irq);
}

static LONG changeServer(struct ApicState* state, ULONG irq, UBYTE priority, BOOL edge,
    struct Interrupt* server, bool adding)
{
    struct ApicQueue* queue = state->queue;
    struct PendingInterruptState previous;
    LONG status = getPendingInterruptState(&queue->pending, irq, &previous);
    if (status) {
        return status;
    }

    if (adding) {
        if (queue->handlers[irq]) {
            return queue->handlers[irq] == server ? 0 : GIC400_ERR_ALREADY_REGISTERED;
        }

        UBYTE config = (queue->config[irq] & ~IRQ_EDGE) | (edge ? IRQ_EDGE : 0);
        status = configureSource(state, irq, config);
        if (status) {
            return status;
        }

        queue->config[irq] = config;
        status = setServerState(queue, irq, priority, true, true);
        if (!status) {
            status = wakePending(state);
        }
    } else {
        if (!queue->handlers[irq]) {
            return GIC400_ERR_NOT_FOUND;
        }

        if (queue->handlers[irq] != server) {
            return GIC400_ERR_INVALID_ARGUMENT;
        }

        status = setServerState(queue, irq, previous.priority, false, irq < INTERRUPT_SHARED_FIRST);
    }

    if (status) {
        setServerState(queue, irq, previous.priority, previous.enabled, previous.routed);
        return status;
    }

    queue->handlers[irq] = adding ? server : NULL;
    return 0;
}

LONG addApicServer(struct ApicState* state, ULONG irq, UBYTE priority, BOOL edge, struct Interrupt* server)
{
    if (!server || !server->is_Code) {
        return GIC400_ERR_INVALID_ARGUMENT;
    }

    if (!state || !state->queue) {
        return GIC400_ERR_NOT_READY;
    }

    state->exec->Disable();
    LONG status = changeServer(state, irq, priority, edge, server, true);
    state->exec->Enable();
    return status;
}

LONG removeApicServer(struct ApicState* state, ULONG irq, struct Interrupt* server)
{
    if (!server) {
        return GIC400_ERR_INVALID_ARGUMENT;
    }

    if (!state || !state->queue) {
        return GIC400_ERR_NOT_READY;
    }

    state->exec->Disable();
    LONG status = changeServer(state, irq, 0, FALSE, server, false);
    state->exec->Enable();
    return status;
}

LONG requestApicWakeup(struct ApicState* state)
{
    if (!state || !state->queue) {
        return GIC400_ERR_NOT_READY;
    }

    state->exec->Disable();
    LONG status = requestWake(state);
    state->exec->Enable();
    return status;
}

LONG setApicDispatchEnabled(struct ApicState* state, BOOL enabled)
{
    if (!state || !state->queue) {
        return GIC400_ERR_NOT_READY;
    }

    if (enabled != FALSE && enabled != TRUE) {
        return GIC400_ERR_INVALID_ARGUMENT;
    }

    state->exec->Disable();
    struct PendingInterruptDispatch* dispatch = &state->queue->dispatch;
    bool paused = dispatch->paused;
    dispatch->paused = !enabled;
    LONG status = wakePending(state);
    if (status) {
        dispatch->paused = paused;
    }

    state->exec->Enable();
    return status;
}

LONG collectApicInterrupts(struct ApicState* state)
{
    if (!state || !state->queue) {
        return GIC400_ERR_NOT_READY;
    }

    struct ApicQueue* queue = state->queue;
    state->exec->Disable();
    LONG status = collectInterruptArrivals(&queue->arrival, queue->wake_vector, &queue->wake_outstanding);
    state->exec->Enable();
    return status;
}

LONG dispatchApicInterrupt(struct ApicState* state, struct ExceptionContext* context)
{
    if (!state || !state->queue) {
        return GIC400_ERR_NOT_READY;
    }

    state->exec->Disable();
    LONG result = dispatchPendingInterrupt(&state->queue->dispatch, context);
    if (result > 0) {
        LONG status = wakePending(state);
        if (status) {
            result = status;
        }
    }
    state->exec->Enable();
    return result;
}
