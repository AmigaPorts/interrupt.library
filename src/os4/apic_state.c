/* SPDX-License-Identifier: MPL-2.0 */
#include "apic_state.h"
#include "tree_client.h"

#include <exec/memory.h>
#include <interrupt/mmio.h>
#include <interfaces/exec.h>

// Only map the register spans used by local_apic.c and io_apic.c.
enum { LOCAL_REGISTERS = 0x400, IO_REGISTERS = 0x14 };

struct ApicPage {
    struct ApicPage* next;
    APTR address;
};

static APTR allocate(struct ExecIFace* exec, ULONG size)
{
    const struct TagItem tags[] = {
        { AVT_Type, MEMF_SHARED },
        { AVT_ClearWithValue, 0 },
        { TAG_DONE, 0 }
    };

    return exec->AllocVecTagList(size, tags);
}

LONG resolveApicInterrupt(struct ApicState* state, APTR controller, const UBYTE* specifier,
    ULONG cells, struct InterruptRoute* route)
{
    if (!controller || !specifier || !route) {
        return GIC400_ERR_INVALID_ARGUMENT;
    }

    if (!state || !state->queue) {
        return GIC400_ERR_NOT_READY;
    }

    const struct DtInterrupt description = {controller, specifier, cells};
    return resolveInterruptDescription(state->tree, state->root, &state->domains, &description, route);
}

static LONG mapPage(struct ApicState* state, APTR page)
{
    struct MMUIFace* mmu = state->mmu;
    const ULONG required = MEMATTRF_READ_WRITE | MEMATTRF_CACHEINHIBIT | MEMATTRF_GUARDED;
    const ULONG mask = MEMATTRF_NOT_MAPPED | MEMATTRF_RW_MASK | MEMATTRF_CACHEINHIBIT | MEMATTRF_GUARDED;
    ULONG attributes = mmu->GetMemoryAttrs(page, 0);

    // A compatible existing page is borrowed. Never remap another owner's
    // memory, even if the virtual address matches the controller's address.
    BOOL borrowed = attributes != MEMATTRF_NOT_MAPPED;
    if (!borrowed) {
        struct ApicPage* entry = allocate(state->exec, sizeof(*entry));
        if (!entry) {
            return GIC400_ERR_NO_MEMORY;
        }

        if (!mmu->MapMemory(page, page, state->page_size, required)) {
            state->exec->FreeVec(entry);
            return GIC400_ERR_NOT_READY;
        }

        entry->address = page;
        entry->next = state->pages;
        state->pages = entry;
        attributes = mmu->GetMemoryAttrs(page, 0);
    }

    if ((attributes & mask) != required || !identityIoPage(state->exec, mmu, page, borrowed)) {
        return GIC400_ERR_NOT_READY;
    }

    return 0;
}

static LONG mapRegisters(struct ApicState* state, const struct ApicWindow* window, ULONG length)
{
    ULONG mask = state->page_size - 1;
    ULONG first = window->address & ~mask;

    if (!first || window->size < length || window->size - 1 > UINT32_MAX - window->address) {
        return GIC400_ERR_DEVTREE;
    }

    ULONG last = (window->address + length - 1) & ~mask;
    for (ULONG page = first; ; page += state->page_size) {
        LONG status = mapPage(state, (APTR)page);
        if (status || page == last) {
            return status;
        }
    }
}

static LONG openLocal(struct ApicState* state, APTR platform)
{
    struct ApicWindow window;
    LONG status = findApicWindow(state->tree, state->root, APIC_LOCAL, NULL, &window);
    if (status) {
        return status;
    }

    status = mapRegisters(state, &window, LOCAL_REGISTERS);
    if (status) {
        return status;
    }

    status = openLocalApic((APTR)window.address, window.size, &state->local);
    if (status) {
        return status;
    }

    LONG id = localApicId(&state->local);
    if (id < 0) {
        return id;
    }

    // Only the calling processor's installed vectors can deliver its IRQs.
    state->destination = id;
    return readInterruptTarget(state->tree, platform, id, &state->target);
}

static LONG openDomains(struct ApicState* state, APTR platform)
{
    struct ApicWindow window;
    APTR previous = NULL;
    ULONG count = 0;
    LONG status;

    while (!(status = findApicWindow(state->tree, state->root, APIC_IO, previous, &window))) {
        if (++count > INTERRUPT_IRQ_LIMIT - INTERRUPT_SHARED_FIRST) {
            return GIC400_ERR_DEVTREE;
        }
        previous = window.key;
    }

    if (status != GIC400_ERR_NOT_FOUND || !count) {
        return status;
    }

    struct IoApicDomain* domains = allocate(state->exec, count * sizeof(*domains));
    if (!domains) {
        return GIC400_ERR_NO_MEMORY;
    }

    state->domains.domains = domains;
    previous = NULL;

    for (ULONG i = 0; i < count; ++i) {
        status = findApicWindow(state->tree, state->root, APIC_IO, previous, &window);
        if (status) {
            return status;
        }

        // Never allow a malformed selector address to write into the local
        // controller or a different I/O controller during the probe.
        ULONG address = window.address;
        ULONG local = (ULONG)state->local.registers;
        if (address - local < LOCAL_REGISTERS || local - address < IO_REGISTERS) {
            return GIC400_ERR_DEVTREE;
        }

        for (ULONG j = 0; j < i; ++j) {
            ULONG other = (ULONG)domains[j].apic.registers;
            if (address - other < IO_REGISTERS || other - address < IO_REGISTERS) {
                return GIC400_ERR_DEVTREE;
            }
        }

        previous = window.key;
        domains[i].key = window.key;
        status = readIoApicGsiBase(state->tree, state->root, platform, window.key, &domains[i].gsi_base);
        if (status) {
            return status;
        }

        status = mapRegisters(state, &window, IO_REGISTERS);
        if (status) {
            return status;
        }

        // IOREGSEL and IOWIN must remain paired across each probe.
        state->exec->Disable();
        status = openIoApic((APTR)window.address, window.size, &domains[i].apic);
        state->exec->Enable();
        if (status) {
            return status;
        }
    }

    return initInterruptDomains(domains, count, &state->domains);
}

static LONG openQueue(struct ApicState* state, APTR platform)
{
    struct ApicQueue* queue = allocate(state->exec, sizeof(*queue));
    if (!queue) {
        return GIC400_ERR_NO_MEMORY;
    }

    state->queue = queue;
    LONG status = initDeliveryVectors(&state->local, &state->target, &queue->vectors, &queue->wake_vector);
    if (status) {
        return status;
    }

    status = initMessageInterrupts(state->domains.max_irqs, &queue->messages);
    if (status) {
        return status;
    }

    uint32_t available[INTERRUPT_WORDS] = {0};
    state->exec->Disable();
    status = readInterruptPins(&state->domains, &queue->vectors, state->destination, queue->config, available);
    state->exec->Enable();
    if (status) {
        return status;
    }

    return initInterruptQueue(state->tree, platform, state->domains.max_irqs, queue->config,
        available, &queue->pending);
}

static void releaseResources(struct ApicState* state)
{
    struct ExecIFace* exec = state->exec;
    APTR DeviceTreeBase = state->tree;

    if (state->queue) {
        exec->FreeVec(state->queue);
    }

    if (state->domains.domains) {
        exec->FreeVec((APTR)state->domains.domains);
    }

    while (state->pages) {
        struct ApicPage* entry = state->pages;
        state->pages = entry->next;
        state->mmu->UnmapMemory(entry->address, state->page_size);
        exec->FreeVec(entry);
    }

    if (state->mmu) {
        exec->DropInterface((struct Interface*)state->mmu);
    }

    if (state->root) {
        DT_CloseKey(state->root);
    }

    if (DeviceTreeBase) {
        exec->DropInterface(DeviceTreeBase);
    }
}

static LONG checkVector(const struct LocalApic* local, unsigned vector)
{
    bool pending, active;
    LONG status = localApicStatus(local, vector, &pending, &active);
    if (status) {
        return status;
    }

    return pending || active ? GIC400_ERR_NOT_READY : 0;
}

// Called with interrupts disabled. Never acknowledge or reprogram a pin
// during teardown. The driver that owns the device must quiesce it first.
static LONG checkIdle(const struct ApicState* state)
{
    const struct ApicQueue* queue = state->queue;
    const struct PendingInterrupts* pending = &queue->pending;

    if (queue->messages.blocks || pending->depth || queue->wake_outstanding ||
        localApicId(&state->local) != (LONG)state->destination) {
        return GIC400_ERR_NOT_READY;
    }

    for (unsigned i = 0; i < INTERRUPT_WORDS; ++i) {
        if (pending->enabled[i] || pending->pending[i] || pending->active[i] || pending->running[i]) {
            return GIC400_ERR_NOT_READY;
        }
    }

    for (unsigned irq = 0; irq < pending->max_irqs; ++irq) {
        if (queue->handlers[irq]) {
            return GIC400_ERR_NOT_READY;
        }

        unsigned vector = queue->vectors.vector_for_irq[irq];
        if (!vector) {
            continue;
        }

        struct InterruptSource source;
        LONG status = findInterruptSource(&state->domains, irq, &source);
        if (status) {
            return status;
        }

        struct IoApicState pin;
        status = ioApicState(&source.domain->apic, source.pin, &pin);
        if (status) {
            return status;
        }

        if (!pin.masked || pin.delivery_pending || pin.remote_irr || pin.vector != vector ||
            pin.delivery_mode || pin.logical_destination || pin.destination != state->destination) {
            return GIC400_ERR_NOT_READY;
        }

        status = checkVector(&state->local, vector);
        if (status) {
            return status;
        }
    }

    return checkVector(&state->local, queue->wake_vector);
}

LONG closeApicState(struct ApicState* state)
{
    if (!state || !state->exec) {
        return 0;
    }

    struct ExecIFace* exec = state->exec;
    exec->Disable();
    LONG status = checkIdle(state);
    if (status) {
        exec->Enable();
        return status;
    }

    struct ApicState released = *state;
    *state = (struct ApicState){0};
    exec->Enable();
    releaseResources(&released);
    return 0;
}

LONG openApicState(struct ExecBase* sys, struct ApicState* state)
{
    if (!sys || !sys->MainInterface || !state || state->exec) {
        return GIC400_ERR_INVALID_ARGUMENT;
    }

    struct ExecIFace* exec = (struct ExecIFace*)sys->MainInterface;
    struct Library* resource = exec->OpenResource("devicetree.resource");
    if (!resource) {
        return GIC400_ERR_NOT_READY;
    }

    struct ApicState pending = {.exec = exec};
    APTR DeviceTreeBase = exec->GetInterface(resource, "main", 1, NULL);
    if (!DeviceTreeBase) {
        return GIC400_ERR_NOT_READY;
    }

    pending.tree = DeviceTreeBase;
    pending.root = DT_OpenKey("/");
    APTR platform = DT_OpenKey("/emu68");
    LONG status = GIC400_ERR_DEVTREE;

    if (pending.root && platform) {
        const struct TagItem tags[] = {
            { GCIT_CPUPageSize, (ULONG)&pending.page_size },
            { TAG_DONE, 0 }
        };

        status = GIC400_ERR_NOT_READY;
        exec->GetCPUInfo(tags);
        if (pending.page_size >= 4096 && !(pending.page_size & (pending.page_size - 1))) {
            pending.mmu = (struct MMUIFace*)exec->GetInterface(&sys->LibNode, "MMU", 1, NULL);
        }

        if (pending.mmu) {
            status = openLocal(&pending, platform);
            if (!status) {
                status = openDomains(&pending, platform);
            }
            if (!status) {
                status = openQueue(&pending, platform);
            }
        }
    }

    if (platform) {
        DT_CloseKey(platform);
    }

    if (status) {
        releaseResources(&pending);
        return status;
    }

    *state = pending;
    // The collector keeps these references for the lifetime of the controller.
    struct ApicQueue* queue = state->queue;
    queue->arrival = (struct InterruptArrival) {
        &state->domains, &queue->vectors, &state->local, &queue->pending, &queue->messages
    };
    queue->dispatch.interrupts = &queue->pending;
    queue->dispatch.exec_base = sys;
    queue->dispatch.handlers = queue->handlers;
    queue->dispatch.arrival = &queue->arrival;
    queue->dispatch.paused = true;
    return 0;
}
