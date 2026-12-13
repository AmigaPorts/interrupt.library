/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include <interfaces/interrupt.h>

#define AddIntServerEx(irq, priority, edge, interrupt) \
    (IInterrupt->AddIntServerEx((irq), (priority), (edge), (interrupt)))
#define RemIntServerEx(irq, interrupt) (IInterrupt->RemIntServerEx((irq), (interrupt)))
#define GetIntStatus(irq, pending, active, enabled) (IInterrupt->GetIntStatus((irq), (pending), (active), (enabled)))
#define EnableInt(irq) (IInterrupt->EnableInt((irq)))
#define DisableInt(irq) (IInterrupt->DisableInt((irq)))
#define SetIntPriority(irq, priority) (IInterrupt->SetIntPriority((irq), (priority)))
#define GetIntPriority(irq) (IInterrupt->GetIntPriority((irq)))
#define SetIntTriggerEdge(irq) (IInterrupt->SetIntTriggerEdge((irq)))
#define SetIntTriggerLevel(irq) (IInterrupt->SetIntTriggerLevel((irq)))
#define RouteIntToCpu(irq, cpu) (IInterrupt->RouteIntToCpu((irq), (cpu)))
#define UnrouteIntFromCpu(irq, cpu) (IInterrupt->UnrouteIntFromCpu((irq), (cpu)))
#define QueryIntRoute(irq) (IInterrupt->QueryIntRoute((irq)))
#define SetIntPending(irq) (IInterrupt->SetIntPending((irq)))
#define ClearIntPending(irq) (IInterrupt->ClearIntPending((irq)))
#define SetIntActive(irq) (IInterrupt->SetIntActive((irq)))
#define ClearIntActive(irq) (IInterrupt->ClearIntActive((irq)))
#define SetPriorityMask(mask) (IInterrupt->SetPriorityMask((mask)))
#define GetPriorityMask() (IInterrupt->GetPriorityMask())
#define GetRunningPriority() (IInterrupt->GetRunningPriority())
#define GetHighestPending() (IInterrupt->GetHighestPending())
#define GetControllerInfo(info) (IInterrupt->GetControllerInfo((info)))
#define SetIntPolarity(irq, active_low) (IInterrupt->SetIntPolarity((irq), (active_low)))
#define SetDispatchEnabled(enabled) (IInterrupt->SetDispatchEnabled((enabled)))
#define CollectInterrupts() (IInterrupt->CollectInterrupts())
#define RequestWakeup() (IInterrupt->RequestWakeup())
#define ResolveInterrupt(controller, specifier, cells, route) \
    (IInterrupt->ResolveInterrupt((controller), (specifier), (cells), (route)))
#define AllocMessageInterrupts(count, messages) (IInterrupt->AllocMessageInterrupts((count), (messages)))
#define FreeMessageInterrupts(first_irq, count) (IInterrupt->FreeMessageInterrupts((first_irq), (count)))
