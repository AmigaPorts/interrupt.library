/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include <exec/interfaces.h>
#include <exec/interrupts.h>
#include <libraries/interrupt.h>

// Native main interface version 1. Method order follows sfd/interrupt.sfd.
struct InterruptIFace {
    struct InterfaceData Data;

    ULONG APICALL (*Obtain)(struct InterruptIFace* Self);
    ULONG APICALL (*Release)(struct InterruptIFace* Self);
    APTR APICALL (*Expunge)(struct InterruptIFace* Self);
    struct Interface* APICALL (*Clone)(struct InterruptIFace* Self);

    LONG APICALL (*AddIntServerEx)(struct InterruptIFace* Self, ULONG irq, UBYTE priority, BOOL edge,
        struct Interrupt* interrupt);
    LONG APICALL (*RemIntServerEx)(struct InterruptIFace* Self, ULONG irq, struct Interrupt* interrupt);
    LONG APICALL (*GetIntStatus)(struct InterruptIFace* Self, ULONG irq, BOOL* pending, BOOL* active, BOOL* enabled);
    LONG APICALL (*EnableInt)(struct InterruptIFace* Self, ULONG irq);
    LONG APICALL (*DisableInt)(struct InterruptIFace* Self, ULONG irq);
    LONG APICALL (*SetIntPriority)(struct InterruptIFace* Self, ULONG irq, UBYTE priority);
    LONG APICALL (*GetIntPriority)(struct InterruptIFace* Self, ULONG irq);
    LONG APICALL (*SetIntTriggerEdge)(struct InterruptIFace* Self, ULONG irq);
    LONG APICALL (*SetIntTriggerLevel)(struct InterruptIFace* Self, ULONG irq);
    LONG APICALL (*RouteIntToCpu)(struct InterruptIFace* Self, ULONG irq, UBYTE cpu);
    LONG APICALL (*UnrouteIntFromCpu)(struct InterruptIFace* Self, ULONG irq, UBYTE cpu);
    LONG APICALL (*QueryIntRoute)(struct InterruptIFace* Self, ULONG irq);
    LONG APICALL (*SetIntPending)(struct InterruptIFace* Self, ULONG irq);
    LONG APICALL (*ClearIntPending)(struct InterruptIFace* Self, ULONG irq);
    LONG APICALL (*SetIntActive)(struct InterruptIFace* Self, ULONG irq);
    LONG APICALL (*ClearIntActive)(struct InterruptIFace* Self, ULONG irq);
    LONG APICALL (*SetPriorityMask)(struct InterruptIFace* Self, UBYTE mask);
    LONG APICALL (*GetPriorityMask)(struct InterruptIFace* Self);
    LONG APICALL (*GetRunningPriority)(struct InterruptIFace* Self);
    LONG APICALL (*GetHighestPending)(struct InterruptIFace* Self);
    LONG APICALL (*GetControllerInfo)(struct InterruptIFace* Self, struct GICInfo* info);
    LONG APICALL (*SetIntPolarity)(struct InterruptIFace* Self, ULONG irq, BOOL active_low);
    LONG APICALL (*SetDispatchEnabled)(struct InterruptIFace* Self, BOOL enabled);
    LONG APICALL (*CollectInterrupts)(struct InterruptIFace* Self);
    LONG APICALL (*RequestWakeup)(struct InterruptIFace* Self);
    LONG APICALL (*ResolveInterrupt)(struct InterruptIFace* Self, APTR controller, const UBYTE* specifier, ULONG cells,
        struct InterruptRoute* route);
    LONG APICALL (*AllocMessageInterrupts)(struct InterruptIFace* Self, ULONG count, struct InterruptMessage* messages);
    LONG APICALL (*FreeMessageInterrupts)(struct InterruptIFace* Self, ULONG first_irq, ULONG count);
};
