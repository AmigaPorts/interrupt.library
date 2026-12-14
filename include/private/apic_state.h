/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include "controller.h"
#include "domain.h"
#include "local_apic.h"
#include "arrival.h"
#include "dispatch.h"
#include "sources.h"

struct ExecBase;
struct ExecIFace;
struct MMUIFace;
struct ApicPage;

struct ApicQueue {
    struct InterruptVectors vectors;
    struct PendingInterrupts pending;
    struct MessageInterrupts messages;
    struct InterruptArrival arrival;
    UBYTE config[INTERRUPT_IRQ_LIMIT];
    unsigned wake_vector;
    bool wake_outstanding;
    struct Interrupt* handlers[INTERRUPT_IRQ_LIMIT];
    struct PendingInterruptDispatch dispatch;
};

struct ApicState {
    struct ExecIFace* exec;
    struct MMUIFace* mmu;
    APTR tree, root;
    struct ApicPage* pages;
    ULONG page_size;
    struct LocalApic local;
    ULONG destination;
    struct InterruptTarget target;
    struct InterruptDomains domains;
    struct ApicQueue* queue;
};

// Task context, with exclusive controller access. The caller supplies a
// zeroed state and stops all interrupt users before releasing it.
LONG openApicState(struct ExecBase* sys, struct ApicState* state);
// A busy controller stays intact so its owner can drain it and retry.
LONG closeApicState(struct ApicState* state);
LONG resolveApicInterrupt(struct ApicState* state, APTR controller, const UBYTE* specifier,
    ULONG cells, struct InterruptRoute* route);

// Run on the controller's CPU. Collection acknowledges hardware without
// calling servers. Dispatch runs at most one eligible callback per entry.
LONG collectApicInterrupts(struct ApicState* state);
LONG dispatchApicInterrupt(struct ApicState* state, struct ExceptionContext* context);
LONG setApicDispatchEnabled(struct ApicState* state, BOOL enabled);
LONG requestApicWakeup(struct ApicState* state);
LONG allocateApicMessages(struct ApicState* state, ULONG count, struct InterruptMessage* messages);
LONG freeApicMessages(struct ApicState* state, ULONG first_irq, ULONG count);
LONG setApicPolarity(struct ApicState* state, ULONG irq, BOOL active_low);
LONG setApicTrigger(struct ApicState* state, ULONG irq, BOOL edge);
LONG changeApicInterrupt(struct ApicState* state, ULONG irq, enum InterruptStateField field, unsigned value);
LONG setApicPriorityMask(struct ApicState* state, UBYTE mask);
LONG addApicServer(struct ApicState* state, ULONG irq, UBYTE priority, BOOL edge, struct Interrupt* server);
LONG removeApicServer(struct ApicState* state, ULONG irq, struct Interrupt* server);
