/* SPDX-License-Identifier: MPL-2.0 */
// Link with interrupt_controller. Supply the discovery results here so the
// test can place a selector and its data window on different MMU pages.
#include "apic_state.h"
#include "apic_interface.h"

#include <exec/exec.h>
#include <interfaces/devicetree.h>
#include <interfaces/exec.h>
#include <interrupt/mmio.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#ifndef __amigaos4__
#error Build with the AmigaOS 4 SDK
#endif

#define CHECK(condition) do { if (!(condition)) { abort(); } } while (0)

enum { PAGE = 4096 };
static UBYTE memory[3 * PAGE] __attribute__((aligned(PAGE)));
static struct ExecBase sys;
static struct Library resource;
static struct DeviceTreeIFace tree;
static struct MMUIFace mmu;
static ULONG io_address, page_size, mappings, allocations, interfaces, keys, probes;
static APTR borrowed, reject, wrong;
static BOOL routable;
static unsigned disabled;
static ULONG isa[16][3], nmi, nmi_length, redirection;
static const ULONG required = MEMATTRF_READ_WRITE | MEMATTRF_GUARDED | MEMATTRF_CACHEINHIBIT;

static APTR openResource(struct ExecIFace* self, CONST_STRPTR name)
{
    (void)self;
    CHECK(!strcmp(name, "devicetree.resource"));
    return &resource;
}

static struct Interface* obtain(struct ExecIFace* self, struct Library* base, CONST_STRPTR name,
    ULONG version, const struct TagItem* tags)
{
    (void)self;
    CHECK(version == 1 && !tags);
    ++interfaces;
    if (base == &resource) {
        CHECK(!strcmp(name, "main"));
        return (struct Interface*)&tree;
    }

    CHECK(base == &sys.LibNode && !strcmp(name, "MMU"));
    return (struct Interface*)&mmu;
}

static void drop(struct ExecIFace* self, struct Interface* iface)
{
    (void)self;
    CHECK(interfaces && !mappings && !disabled);
    if (iface == (struct Interface*)&tree) {
        CHECK(!keys);
    } else {
        CHECK(iface == (struct Interface*)&mmu);
    }

    --interfaces;
}

static APTR openKey(struct DeviceTreeIFace* self, CONST_STRPTR name)
{
    CHECK(self == &tree && interfaces);
    ++keys;
    return !strcmp(name, "/") ? &tree : (APTR)&resource;
}

static void closeKey(struct DeviceTreeIFace* self, APTR key)
{
    CHECK(self == &tree && key && keys);
    --keys;
}

static APTR findProperty(struct DeviceTreeIFace* self, APTR key, CONST_STRPTR name)
{
    CHECK(self == &tree && key == &resource && !disabled);
    if (!strcmp(name, "isa-interrupts")) {
        return isa;
    }

    CHECK(!strcmp(name, "nmi-interrupts"));
    return &nmi;
}

static ULONG propertyLength(struct DeviceTreeIFace* self, APTR property)
{
    CHECK(self == &tree && (property == isa || property == &nmi));
    return property == isa ? sizeof(isa) : nmi_length;
}

static CONST_APTR propertyValue(struct DeviceTreeIFace* self, APTR property)
{
    CHECK(self == &tree && (property == isa || property == &nmi));
    return property;
}

static APTR allocate(struct ExecIFace* self, uint32 size, const struct TagItem* tags)
{
    (void)self;
    CHECK(!disabled && tags[0].ti_Tag == AVT_Type && tags[0].ti_Data == MEMF_SHARED);
    ++allocations;
    return calloc(1, size);
}

static void release(struct ExecIFace* self, APTR ptr)
{
    (void)self;
    CHECK(allocations && !disabled);
    --allocations;
    free(ptr);
}

static void cpuInfo(struct ExecIFace* self, const struct TagItem* tags)
{
    (void)self;
    CHECK(tags[0].ti_Tag == GCIT_CPUPageSize);
    *(ULONG*)tags[0].ti_Data = page_size;
}

static ULONG bit(APTR ptr)
{
    ULONG offset = (ULONG)ptr - (ULONG)memory;
    CHECK(offset < sizeof(memory) && !(offset % PAGE));
    return 1UL << (offset / PAGE);
}

static ULONG attributes(struct MMUIFace* self, APTR ptr, ULONG flags)
{
    CHECK(self == &mmu && !flags);
    return ptr == borrowed || (mappings & bit(ptr)) ? required : MEMATTRF_NOT_MAPPED;
}

static BOOL map(struct MMUIFace* self, APTR ptr, APTR target, ULONG size, ULONG flags)
{
    CHECK(self == &mmu && ptr == target && flags == required && size == PAGE);
    CHECK(ptr != borrowed && !(mappings & bit(ptr)) && !disabled);
    if (ptr == reject) {
        return FALSE;
    }

    mappings |= bit(ptr);
    return TRUE;
}

static void unmap(struct MMUIFace* self, APTR ptr, ULONG size)
{
    CHECK(self == &mmu && ptr != borrowed && size == PAGE && (mappings & bit(ptr)));
    mappings &= ~bit(ptr);
}

static void checkBlocks(void)
{
    struct InterruptDataBlock block = {0xf0001fff, 0xf000002a};
    CHECK(identityIoBlock(&block, 0xfee00000));
    CHECK(identityIoBlock(&block, 0xffffffff));
    CHECK(!identityIoBlock(&block, 0xefffffff));

    block.lower = 0xe000002a;
    CHECK(!identityIoBlock(&block, 0xfee00000));
    for (unsigned flags = 0; flags < 128; ++flags) {
        block.lower = 0xf0000000 | flags;
        CHECK(!!identityIoBlock(&block, 0xfee00000) == ((flags & 0x2b) == 0x2a));
    }

    for (unsigned i = 0; i < 12; ++i) {
        ULONG size = 0x20000UL << i;
        block.upper = 0xc0000003 | (((size - 1) >> 15) & 0x1ffc);
        block.lower = 0xc000002a;
        CHECK(identityIoBlock(&block, 0xc0000000 + size - 1));
        CHECK(!identityIoBlock(&block, 0xc0000000 + size));
        block.upper &= ~2UL;
        CHECK(!identityIoBlock(&block, 0xc0000000));
    }

    block.upper = 0xc0000017;
    CHECK(!identityIoBlock(&block, 0xc0000000));
}

static BOOL supervisor;
static unsigned lookups;

static APTR superState(struct ExecIFace* self)
{
    if (supervisor) {
        return NULL;
    }

    supervisor = TRUE;
    return self;
}

static void userState(struct ExecIFace* self, APTR stack)
{
    if (!supervisor || stack != self) {
        abort();
    }

    supervisor = FALSE;
}

static APTR physical(struct MMUIFace* self, APTR ptr)
{
    if (!supervisor) {
        abort();
    }

    ++lookups;
    CHECK(self == &mmu && (ptr == borrowed || (mappings & bit(ptr))));
    return ptr == wrong ? NULL : ptr;
}

static void disable(struct ExecIFace* self)
{
    (void)self;
    CHECK((mappings & 6) == 6);
    ++disabled;
    ++probes;
    // The test latch supplies one version and then the same redirection
    // entry for each pin. Both halves are read through the data window.
    ULONG value = probes == 1 ? 0x00170011 : redirection;
    ULONG little = __builtin_bswap32(value);
    memcpy(memory + 2 * PAGE, &little, sizeof(little));
}

static void enable(struct ExecIFace* self)
{
    (void)self;
    CHECK(disabled);
    --disabled;
}

LONG findApicWindow(APTR handle, APTR root, enum ApicKind kind, APTR previous, struct ApicWindow* window)
{
    CHECK(handle == &tree && root == &tree);
    if (previous) {
        return GIC400_ERR_NOT_FOUND;
    }

    if (kind == APIC_LOCAL) {
        *window = (struct ApicWindow){.key = memory, .address = (ULONG)memory, .size = PAGE};
    } else {
        *window = (struct ApicWindow){.key = &io_address, .address = io_address, .size = 0x20};
    }
    return 0;
}

LONG readInterruptTarget(APTR handle, APTR platform, ULONG id, struct InterruptTarget* target)
{
    CHECK(handle == &tree && platform == &resource && id == 17);
    if (!routable) {
        return GIC400_ERR_NOT_ROUTABLE;
    }

    *target = (struct InterruptTarget){.cpu = 2, .cpu_count = 4, .available = {0, 3}};
    return 0;
}

LONG readIoApicGsiBase(APTR handle, APTR root, APTR platform, APTR key, ULONG* gsi)
{
    CHECK(handle == &tree && root == &tree && platform == &resource && key == &io_address);
    *gsi = 8;
    return 0;
}

static void checkFailure(struct ApicState* state, LONG expected, ULONG expected_probes)
{
    CHECK(openApicState(&sys, state) == expected);
    CHECK(!state->exec && !state->queue && !mappings && !interfaces && !allocations && !keys && !disabled);
    CHECK(probes == expected_probes);
    probes = 0;
}

static struct ExceptionContext frames[2];
static unsigned calls;

static ULONG localServer(struct ExceptionContext* frame, struct ExecBase* base, APTR data)
{
    struct ApicState* state = data;
    struct ApicQueue* queue = state->queue;

    CHECK(frame == &frames[1] && base == &sys && disabled == 2);
    CHECK(calls == 1 && queue->pending.depth == 2);
    CHECK(!removeApicServer(state, 16, queue->handlers[16]));
    ++calls;
    return 0;
}

static ULONG messageServer(struct ExceptionContext* frame, struct ExecBase* base, APTR data)
{
    struct ApicState* state = data;
    struct PendingInterrupts* pending = &state->queue->pending;

    CHECK(frame == &frames[0] && base == &sys && disabled == 1);
    CHECK(!calls && pending->depth == 1);
    ++calls;

    CHECK(!setPendingInterruptState(pending, 16, INTERRUPT_PENDING, 1));
    CHECK(!dispatchApicInterrupt(state, &frames[1]));
    CHECK(!setPendingInterruptState(pending, 16, INTERRUPT_PRIORITY, 8));
    CHECK(dispatchApicInterrupt(state, &frames[1]) == 1);
    CHECK(calls == 2 && pending->depth == 1 && disabled == 1);
    return 0;
}

static void checkInterface(struct ApicState* state)
{
    struct ApicLibraryBase base = {.state = state};
    struct InterruptIFace methods = {.Data = {.LibBase = &base.library}};
    struct InterruptIFace* api = &methods;
    const size_t size = sizeof(methods) - offsetof(struct InterruptIFace, Obtain);
    CHECK(interruptMethods[size / sizeof(APTR)] == (APTR)-1);
    memcpy((UBYTE*)api + offsetof(struct InterruptIFace, Obtain), interruptMethods, size);
    CHECK(api->Obtain() == 0 && api->Data.RefCount == 1);
    CHECK(!api->Expunge && !api->Clone);

    struct GICInfo info;
    CHECK(!api->GetControllerInfo(&info) && info.maxIrqs == 64 && info.cpuCount == 4);
    CHECK(api->GetRunningPriority() == 255 && api->GetHighestPending() == 1023);
    CHECK(api->GetPriorityMask() == 127 && !api->CollectInterrupts());
    CHECK(!api->SetDispatchEnabled(FALSE));
    const UBYTE spec[] = {0, 0, 0, 23, 0, 0, 0, 1};
    struct InterruptRoute route;
    CHECK(!api->ResolveInterrupt(&io_address, spec, 2, &route) && route.irq == 63);

    struct InterruptMessage message;
    CHECK(!api->AllocMessageInterrupts(1, &message));
    CHECK(closeApicState(state) == GIC400_ERR_NOT_READY && !disabled);
    ULONG irq = message.irq;
    CHECK(!api->GetControllerInfo(&info) && info.maxIrqs == irq + 1);
    CHECK(!api->SetIntPolarity(irq, FALSE));
    CHECK(api->SetIntTriggerLevel(irq) == GIC400_ERR_NOT_ROUTABLE);
    CHECK(!api->SetIntTriggerEdge(irq));
    struct Interrupt server = {.is_Code = (APTR)messageServer, .is_Data = state};
    CHECK(!api->AddIntServerEx(irq, 25, TRUE, &server));
    CHECK(api->GetIntPriority(irq) == 25 && api->QueryIntRoute(irq) == 4);
    CHECK(api->RouteIntToCpu(irq, 0) == GIC400_ERR_NOT_ROUTABLE);
    CHECK(api->RouteIntToCpu(irq, 4) == GIC400_ERR_INVALID_ARGUMENT);
    CHECK(!api->UnrouteIntFromCpu(irq, 2) && !api->QueryIntRoute(irq));
    CHECK(!api->SetIntPending(irq) && api->GetHighestPending() == 1023);
    CHECK(!api->RouteIntToCpu(irq, 2) && api->GetHighestPending() == (LONG)irq);
    CHECK(!api->SetIntActive(irq) && api->GetHighestPending() == 1023);
    BOOL pending, active, enabled;
    CHECK(!api->GetIntStatus(irq, &pending, &active, &enabled) && pending && active && enabled);
    CHECK(!api->ClearIntActive(irq) && api->GetHighestPending() == (LONG)irq);
    CHECK(!api->DisableInt(irq) && api->GetHighestPending() == 1023);
    CHECK(!api->EnableInt(irq) && api->GetHighestPending() == (LONG)irq);
    CHECK(!api->SetIntPriority(irq, 50) && !api->SetPriorityMask(50));
    CHECK(api->GetHighestPending() == 1023 && !api->SetDispatchEnabled(TRUE));

    // Busy local APIC. A failed wake must roll back both kinds of change.
    memory[0x301] = 0x10;
    CHECK(api->RequestWakeup() == GIC400_ERR_NOT_READY);
    CHECK(api->SetPriorityMask(127) == GIC400_ERR_NOT_READY && api->GetPriorityMask() == 50);
    CHECK(api->SetIntPriority(irq, 49) == GIC400_ERR_NOT_READY && api->GetIntPriority(irq) == 50);
    memory[0x301] = 0;
    CHECK(!api->SetDispatchEnabled(FALSE));
    CHECK(!api->ClearIntPending(irq) && !api->SetPriorityMask(127));
    CHECK(!api->RemIntServerEx(irq, &server));
    CHECK(!api->GetIntStatus(irq, &pending, &active, &enabled) && !pending && !active && !enabled);
    CHECK(!api->FreeMessageInterrupts(irq, 1));
    CHECK(api->GetIntStatus(irq, NULL, NULL, NULL) == GIC400_ERR_INVALID_IRQ);
    CHECK(!api->AddIntServerEx(16, 25, TRUE, &server) && !api->DisableInt(16));
    CHECK(closeApicState(state) == GIC400_ERR_NOT_READY && !disabled);
    CHECK(!api->RemIntServerEx(16, &server));
    CHECK(!api->SetIntPending(16));
    CHECK(closeApicState(state) == GIC400_ERR_NOT_READY && !disabled);
    CHECK(!api->ClearIntPending(16));
    CHECK(api->Release() == 1 && !api->Data.RefCount && !disabled);
}

static void checkQueue(struct ApicState* state)
{
    struct ApicQueue* queue = state->queue;
    struct PendingInterruptState current;
    CHECK(queue && queue->arrival.domains == &state->domains && queue->arrival.apic == &state->local);
    CHECK(queue->arrival.interrupts == &queue->pending && queue->arrival.vectors == &queue->vectors);
    CHECK(queue->arrival.messages == &queue->messages && queue->messages.first_irq == 64);
    CHECK(queue->pending.mask == 127 && state->target.available[1] == 3);
    CHECK(queue->wake_vector == 32 && queue->vectors.available[1] == 2);

    // The domain starts at GSI 8. GSI 10 is reserved for an NMI.
    CHECK(getPendingInterruptState(&queue->pending, 15, &current) == GIC400_ERR_INVALID_IRQ);
    CHECK(!getPendingInterruptState(&queue->pending, 16, &current) && current.routed && !current.enabled);
    CHECK(getPendingInterruptState(&queue->pending, 39, &current) == GIC400_ERR_INVALID_IRQ);
    CHECK(!getPendingInterruptState(&queue->pending, 40, &current) && !current.routed && !current.enabled);
    CHECK(getPendingInterruptState(&queue->pending, 42, &current) == GIC400_ERR_INVALID_IRQ);
    CHECK(queue->config[40] == IRQ_EDGE && queue->config[41] == IRQ_LOW);
    CHECK(queue->config[43] == (IRQ_LOW | IRQ_EDGE) && queue->config[63] == IRQ_LOW);

    const UBYTE spec[] = {0, 0, 0, 23, 0, 0, 0, 1};
    struct InterruptRoute route;
    CHECK(!resolveApicInterrupt(state, &io_address, spec, 2, &route));
    CHECK(route.irq == 63 && route.active_low && !route.edge);
    CHECK(resolveApicInterrupt(state, &io_address, spec, 1, &route) == GIC400_ERR_DEVTREE);
    CHECK(resolveApicInterrupt(state, memory, spec, 2, &route) == GIC400_ERR_NOT_FOUND);
    CHECK(route.irq == 63 && route.active_low && !route.edge && !disabled);
    CHECK(setApicPolarity(state, 16, FALSE) == GIC400_ERR_NOT_ROUTABLE);
    CHECK(setApicPolarity(state, 42, TRUE) == GIC400_ERR_INVALID_IRQ);
    CHECK(setApicPolarity(state, 63, 2) == GIC400_ERR_INVALID_ARGUMENT);

    struct InterruptMessage message;
    CHECK(allocateApicMessages(state, 0, &message) == GIC400_ERR_INVALID_ARGUMENT);
    CHECK(!allocateApicMessages(state, 1, &message));
    CHECK(message.irq == 64 && message.data == 0x4021 && message.address_low == 0xfee11000);
    CHECK(!setApicPolarity(state, message.irq, FALSE));
    CHECK(setApicPolarity(state, message.irq, TRUE) == GIC400_ERR_NOT_ROUTABLE);
    CHECK(queue->config[message.irq] == IRQ_EDGE && !disabled);
    memory[0x110] = 2;
    CHECK(collectPendingInterrupt(&queue->arrival) == 1);
    memory[0x110] = 0;
    CHECK(!getPendingInterruptState(&queue->pending, message.irq, &current) && current.pending);
    CHECK(setApicPolarity(state, message.irq, FALSE) == GIC400_ERR_NOT_READY);
    CHECK(freeApicMessages(state, message.irq, 1) == GIC400_ERR_NOT_READY);
    struct Interrupt local = {.is_Code = (APTR)localServer, .is_Data = state};
    struct Interrupt msi = {.is_Code = (APTR)messageServer, .is_Data = state};
    CHECK(addApicServer(state, 42, 60, TRUE, &local) == GIC400_ERR_INVALID_IRQ);
    CHECK(!addApicServer(state, 16, 60, TRUE, &local));
    CHECK(!addApicServer(state, 16, 60, TRUE, &local));
    CHECK(addApicServer(state, 16, 60, TRUE, &msi) == GIC400_ERR_ALREADY_REGISTERED);
    CHECK(removeApicServer(state, 16, &msi) == GIC400_ERR_INVALID_ARGUMENT);
    CHECK(addApicServer(state, message.irq, 60, FALSE, &msi) == GIC400_ERR_NOT_ROUTABLE);
    CHECK(!addApicServer(state, message.irq, 60, TRUE, &msi));
    CHECK(addApicServer(state, 40, 60, TRUE, &local) == GIC400_ERR_NOT_READY);

    CHECK(!collectApicInterrupts(state));
    CHECK(!dispatchApicInterrupt(state, &frames[0]) && !calls);
    CHECK(setApicDispatchEnabled(state, 2) == GIC400_ERR_INVALID_ARGUMENT);
    CHECK(!setPendingInterruptMask(&queue->pending, 60));
    CHECK(!setApicDispatchEnabled(state, TRUE) && !queue->wake_outstanding);
    CHECK(!dispatchApicInterrupt(state, &frames[0]) && !calls);
    CHECK(!setApicDispatchEnabled(state, FALSE));
    CHECK(!setPendingInterruptMask(&queue->pending, 127));

    memory[0x301] = 0x10;
    CHECK(requestApicWakeup(state) == GIC400_ERR_NOT_READY && !queue->wake_outstanding);
    CHECK(setApicDispatchEnabled(state, TRUE) == GIC400_ERR_NOT_READY);
    CHECK(!dispatchApicInterrupt(state, &frames[0]) && !calls && !queue->wake_outstanding);
    memory[0x301] = 0;
    CHECK(!setApicDispatchEnabled(state, TRUE) && queue->wake_outstanding);
    CHECK(memory[0x300] == queue->wake_vector && memory[0x302] == 4);
    memory[0x300] = 0;
    CHECK(!requestApicWakeup(state) && !memory[0x300]);
    CHECK(dispatchApicInterrupt(state, &frames[0]) == 1);
    CHECK(!queue->pending.depth && !disabled && calls == 2);
    CHECK(!dispatchApicInterrupt(state, &frames[0]));

    CHECK(!getPendingInterruptState(&queue->pending, 16, &current) && !current.enabled && current.routed);
    CHECK(removeApicServer(state, 16, &local) == GIC400_ERR_NOT_FOUND);
    CHECK(!setPendingInterruptState(&queue->pending, message.irq, INTERRUPT_ENABLED, 0));
    CHECK(!setPendingInterruptState(&queue->pending, message.irq, INTERRUPT_ROUTED, 0));
    CHECK(freeApicMessages(state, message.irq, 1) == GIC400_ERR_NOT_READY);
    CHECK(freeApicMessages(state, INTERRUPT_IRQ_LIMIT - 1, 2) == GIC400_ERR_INVALID_ARGUMENT);
    CHECK(!disabled && queue->config[message.irq] == IRQ_EDGE && queue->messages.blocks == 1);
    CHECK(!removeApicServer(state, message.irq, &msi));
    CHECK(!freeApicMessages(state, message.irq, 1));
    CHECK(!queue->config[message.irq] && !queue->messages.blocks && !disabled);
    CHECK(queue->wake_outstanding && closeApicState(state) == GIC400_ERR_NOT_READY);
    // This register fixture has no self-IPI delivery or EOI side effect.
    queue->wake_outstanding = false;
}

static ULONG wiredServer(struct ExceptionContext* frame, struct ExecBase* base, APTR data)
{
    unsigned* count = data;
    CHECK(frame == &frames[0] && base == &sys && disabled == 1);
    ++*count;
    return 0;
}

static void checkWired(struct ApicState* state)
{
    struct ApicQueue* queue = state->queue;
    unsigned count = 0;
    struct Interrupt server = {.is_Code = (APTR)wiredServer, .is_Data = &count};
    const ULONG masked = 1UL << 16;
    const ULONG level = 1UL << 15;
    const ULONG low = 1UL << 13;

    CHECK(!setApicPolarity(state, 63, FALSE));
    CHECK(!queue->config[63]);
    CHECK(!setApicPolarity(state, 63, TRUE));
    CHECK(queue->config[63] == IRQ_LOW);
    CHECK(!setApicDispatchEnabled(state, TRUE));
    CHECK(!addApicServer(state, 63, 10, FALSE, &server));
    CHECK(queue->vectors.vector_for_irq[63] == 33);
    ULONG entry;
    memcpy(&entry, memory + 2 * PAGE, sizeof(entry));
    CHECK((__builtin_bswap32(entry) & 0x1ffff) == (level | low | 33));
    CHECK(setApicPolarity(state, 63, FALSE) == GIC400_ERR_ALREADY_REGISTERED);
    CHECK(queue->config[63] == IRQ_LOW && !disabled);

    // A busy pin keeps its old trigger and must still deliver to the server.
    redirection = level | low | 33 | (1UL << 12);
    CHECK(setApicTrigger(state, 63, TRUE) == GIC400_ERR_NOT_READY);
    memcpy(&entry, memory + 2 * PAGE, sizeof(entry));
    CHECK(__builtin_bswap32(entry) == redirection && queue->config[63] == IRQ_LOW);
    redirection = level | low | 33;
    CHECK(!setApicTrigger(state, 63, TRUE));
    memcpy(&entry, memory + 2 * PAGE, sizeof(entry));
    CHECK(__builtin_bswap32(entry) == (low | 33) && queue->config[63] == (IRQ_EDGE | IRQ_LOW));
    redirection = low | 33;
    CHECK(!setApicTrigger(state, 63, FALSE));
    memcpy(&entry, memory + 2 * PAGE, sizeof(entry));
    CHECK(__builtin_bswap32(entry) == (level | low | 33) && queue->config[63] == IRQ_LOW);

    // A changed vector prevents rearming after the callback. Pausing must
    // still allow retrying that completion without invoking the server twice.
    CHECK(!setPendingInterruptState(&queue->pending, 63, INTERRUPT_PENDING, 1));
    redirection = masked | level | low | 34;
    CHECK(dispatchApicInterrupt(state, &frames[0]) == GIC400_ERR_NOT_ROUTABLE);
    CHECK(count == 1 && queue->pending.depth == 1 && !disabled);
    CHECK(!setApicDispatchEnabled(state, FALSE));
    redirection = masked | level | low | 33;
    CHECK(dispatchApicInterrupt(state, &frames[0]) == 1);
    CHECK(count == 1 && !queue->pending.depth && !disabled);
    memcpy(&entry, memory + 2 * PAGE, sizeof(entry));
    CHECK(!(__builtin_bswap32(entry) & masked));

    redirection = level | low | 33;
    CHECK(!removeApicServer(state, 63, &server));
    memcpy(&entry, memory + 2 * PAGE, sizeof(entry));
    CHECK(__builtin_bswap32(entry) & masked);
}

static void checkClose(struct ApicState* state)
{
    const ULONG idle = (17UL << 24) | (1UL << 16) | (1UL << 15) | (1UL << 13) | 33;
    const ULONG busy[] = {
        idle & ~(1UL << 16),  // Unmasked
        idle | (1UL << 12),   // Delivery pending
        idle | (1UL << 14),   // Remote IRR
        idle ^ (1UL << 24),   // Destination changed
        idle ^ 1              // Vector changed
    };

    struct ApicQueue* queue = state->queue;
    for (unsigned i = 0; i < sizeof(busy) / sizeof(*busy); ++i) {
        redirection = busy[i];
        CHECK(closeApicState(state) == GIC400_ERR_NOT_READY);
        ULONG entry;
        memcpy(&entry, memory + 2 * PAGE, sizeof(entry));
        CHECK(__builtin_bswap32(entry) == busy[i]);
        CHECK(state->queue == queue && mappings == 6 && interfaces == 2 && !disabled);
    }

    redirection = idle;
    for (unsigned offset = 0x110; offset <= 0x210; offset += 0x100) {
        // Both the wake vector and the wired vector must be idle in ISR and IRR.
        memory[offset] = 1;
        CHECK(closeApicState(state) == GIC400_ERR_NOT_READY);
        memory[offset] = 2;
        CHECK(closeApicState(state) == GIC400_ERR_NOT_READY);
        memory[offset] = 0;
    }

    memory[0x23] = 18;
    CHECK(closeApicState(state) == GIC400_ERR_NOT_READY && !disabled);
    memory[0x23] = 17;
    CHECK(!closeApicState(state));
    CHECK(!closeApicState(state));
}

static void checkReservations(struct ApicState* state)
{
    const ULONG masked = 1UL << 16;
    const ULONG local = 17UL << 24;
    const ULONG reserved[] = {
        0,                       // Unmasked
        masked | (1UL << 12),    // Delivery pending
        masked | (1UL << 14),    // Remote IRR
        masked | (4UL << 8),     // NMI delivery
        masked | (1UL << 11),    // Logical destination
        masked | (3UL << 24) | 33,
        masked | local | 32,     // Self-IPI
        masked | local | 34      // Outside this CPU's vector row
    };

    for (unsigned i = 0; i < sizeof(reserved) / sizeof(*reserved); ++i) {
        redirection = reserved[i];
        CHECK(!openApicState(&sys, state));
        CHECK(state->queue->config[40] == (IRQ_RESERVED | IRQ_EDGE));
        CHECK(state->queue->config[63] == (IRQ_RESERVED | IRQ_LOW));
        struct Interrupt server = {.is_Code = (APTR)localServer, .is_Data = state};
        CHECK(addApicServer(state, 40, 1, TRUE, &server) == GIC400_ERR_NOT_ROUTABLE);
        CHECK(!closeApicState(state));
        CHECK(!mappings && !interfaces && !allocations && !keys && !disabled && probes == 4);
        probes = 0;
    }

    redirection = masked | local | 33;
    CHECK(!openApicState(&sys, state));
    CHECK(state->queue->config[40] == IRQ_EDGE && state->queue->config[63] == IRQ_LOW);
    CHECK(!closeApicState(state));
    probes = 0;
}

int main(void)
{
    checkBlocks();

    struct ExecIFace exec = {
        .OpenResource = openResource, .GetInterface = obtain, .DropInterface = drop,
        .SuperState = superState, .UserState = userState,
        .GetCPUInfo = cpuInfo, .AllocVecTagList = allocate, .FreeVec = release,
        .Disable = disable, .Enable = enable
    };
    sys.MainInterface = (struct Interface*)&exec;
    tree.DT_OpenKey = openKey;
    tree.DT_CloseKey = closeKey;
    tree.DT_FindProperty = findProperty;
    tree.DT_GetPropLen = propertyLength;
    tree.DT_GetPropValue = propertyValue;
    mmu.GetMemoryAttrs = attributes;
    mmu.MapMemory = map;
    mmu.UnmapMemory = unmap;
    mmu.GetPhysicalAddress = physical;

    struct ApicState state = {0};
    memory[0x20 + 3] = 17;
    memory[0x30] = 0x14;
    page_size = PAGE + 1;
    checkFailure(&state, GIC400_ERR_NOT_READY, 0);
    page_size = PAGE;
    checkFailure(&state, GIC400_ERR_NOT_ROUTABLE, 0);

    routable = TRUE;
    io_address = (ULONG)memory + 0x20;
    checkFailure(&state, GIC400_ERR_DEVTREE, 0);
    io_address = (ULONG)memory + 2 * PAGE - 16;
    reject = memory + 2 * PAGE;
    checkFailure(&state, GIC400_ERR_NOT_READY, 0);
    reject = NULL;
    wrong = memory + PAGE;
    checkFailure(&state, GIC400_ERR_NOT_READY, 0);
    wrong = NULL;

    for (unsigned i = 0; i < 16; ++i) {
        isa[i][0] = i;
        isa[i][1] = i;
        isa[i][2] = i & 3;
    }

    memory[0x210] = 1;
    memory[0x110] = 2;
    checkFailure(&state, GIC400_ERR_NOT_READY, 1);
    memory[0x110] = 0;
    isa[8][2] = 4;
    checkFailure(&state, GIC400_ERR_DEVTREE, 2);
    isa[8][2] = 0;
    nmi_length = 3;
    checkFailure(&state, GIC400_ERR_DEVTREE, 2);
    nmi_length = sizeof(nmi);
    nmi = 10;

    CHECK(!openApicState(&sys, &state) && state.queue->wake_vector == 33);
    CHECK(state.queue->config[40] == (IRQ_RESERVED | IRQ_EDGE));
    CHECK(!closeApicState(&state));
    probes = 0;
    memory[0x210] = 0;
    checkReservations(&state);

    redirection = 1UL << 16;
    borrowed = memory;
    CHECK(!openApicState(&sys, &state));
    CHECK(state.destination == 17 && state.target.cpu == 2 && state.domains.count == 1);
    CHECK(state.domains.domains[0].gsi_base == 8 && state.domains.domains[0].apic.input_count == 24);
    CHECK(probes == 2 && mappings == 6 && !disabled);
    checkInterface(&state);
    checkQueue(&state);
    checkWired(&state);
    CHECK(openApicState(&sys, &state) == GIC400_ERR_INVALID_ARGUMENT);
    checkClose(&state);
    CHECK(collectApicInterrupts(&state) == GIC400_ERR_NOT_READY);
    CHECK(dispatchApicInterrupt(&state, &frames[0]) == GIC400_ERR_NOT_READY);
    CHECK(requestApicWakeup(&state) == GIC400_ERR_NOT_READY);
    CHECK(setApicDispatchEnabled(&state, TRUE) == GIC400_ERR_NOT_READY);
    CHECK(!state.exec && !mappings && !interfaces && !allocations && !keys && !disabled);
    CHECK(lookups && !supervisor);
    return 0;
}
