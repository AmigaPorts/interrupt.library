// SPDX-License-Identifier: MPL-2.0
#include <stdarg.h>
#include <stddef.h>
#include <interfaces/interrupt.h>
#include "interrupt_private.h"

static struct InterruptBase *base(struct InterruptIFace *self)
{
    return (struct InterruptBase *)self->Data.LibBase;
}

static ULONG obtain(struct InterruptIFace *self)
{
    return __atomic_fetch_add(&self->Data.RefCount, 1, __ATOMIC_RELAXED);
}

static ULONG release(struct InterruptIFace *self)
{
    return __atomic_fetch_sub(&self->Data.RefCount, 1, __ATOMIC_RELAXED);
}

static LONG resolve(struct InterruptIFace *self, APTR key, const ULONG *specifier, ULONG cells,
    struct InterruptRoute *route)
{
    return LibResolveInterrupt(key, specifier, cells, route, base(self));
}

static LONG addServer(struct InterruptIFace *self, ULONG number, ULONG flags, struct Interrupt *server)
{
    return LibAddInterruptServer(number, flags, server, base(self));
}

static LONG remServer(struct InterruptIFace *self, ULONG number, struct Interrupt *server)
{
    return LibRemInterruptServer(number, server, base(self));
}

static LONG enable(struct InterruptIFace *self, ULONG number)
{
    return LibEnableInterrupt(number, base(self));
}

static LONG disable(struct InterruptIFace *self, ULONG number)
{
    return LibDisableInterrupt(number, base(self));
}

static ULONG getAttrsA(struct InterruptIFace *self, ULONG number, const struct TagItem *tags)
{
    return LibGetInterruptAttrsA(number, tags, base(self));
}

static ULONG VARARGS68K getAttrs(struct InterruptIFace *self, ULONG number, ...)
{
    va_list args;
    va_startlinear(args, number);
    ULONG result = getAttrsA(self, number, va_getlinearva(args, const struct TagItem *));
    va_end(args);
    return result;
}

static ULONG setAttrsA(struct InterruptIFace *self, ULONG number, const struct TagItem *tags)
{
    return LibSetInterruptAttrsA(number, tags, base(self));
}

static ULONG VARARGS68K setAttrs(struct InterruptIFace *self, ULONG number, ...)
{
    va_list args;
    va_startlinear(args, number);
    ULONG result = setAttrsA(self, number, va_getlinearva(args, const struct TagItem *));
    va_end(args);
    return result;
}

static struct InterruptController *nextController(struct InterruptIFace *self, struct InterruptController *previous)
{
    return LibNextInterruptController(previous, base(self));
}

static LONG addController(struct InterruptIFace *self, struct InterruptController *controller)
{
    return LibAddInterruptController(controller, base(self));
}

static LONG remController(struct InterruptIFace *self, struct InterruptController *controller)
{
    return LibRemInterruptController(controller, base(self));
}

static LONG allocMessages(struct InterruptIFace *self, APTR key, ULONG count, ULONG flags,
    struct InterruptMessage *messages)
{
    return LibAllocInterruptMessages(key, count, flags, messages, base(self));
}

static LONG freeMessages(struct InterruptIFace *self, const struct InterruptMessage *messages, ULONG count)
{
    return LibFreeInterruptMessages(messages, count, base(self));
}

// Index by the generated interface. Unlike the 68k library, each tagcall
// occupies its own native slot immediately after the corresponding A method.
#define SLOT(method) ((offsetof(struct InterruptIFace, method) - offsetof(struct InterruptIFace, Obtain)) / sizeof(APTR))
const APTR interruptMethods[] = {
    [SLOT(Obtain)] = obtain,
    [SLOT(Release)] = release,
    [SLOT(ResolveInterrupt)] = resolve,
    [SLOT(AddInterruptServer)] = addServer,
    [SLOT(RemInterruptServer)] = remServer,
    [SLOT(EnableInterrupt)] = enable,
    [SLOT(DisableInterrupt)] = disable,
    [SLOT(GetInterruptAttrsA)] = getAttrsA,
    [SLOT(GetInterruptAttrs)] = getAttrs,
    [SLOT(SetInterruptAttrsA)] = setAttrsA,
    [SLOT(SetInterruptAttrs)] = setAttrs,
    [SLOT(NextInterruptController)] = nextController,
    [SLOT(AddInterruptController)] = addController,
    [SLOT(RemInterruptController)] = remController,
    [SLOT(AllocInterruptMessages)] = allocMessages,
    [SLOT(FreeInterruptMessages)] = freeMessages,
    (APTR)-1
};

_Static_assert(sizeof(interruptMethods) - sizeof(APTR) ==
    sizeof(struct InterruptIFace) - offsetof(struct InterruptIFace, Obtain), "Interrupt interface size");

// A shared line calls every server, including those after the first claim.
ULONG chain_run(struct ExceptionContext *context, struct ExecBase *sys, struct InterruptLine *line)
{
    typedef ULONG (*Handler)(struct ExceptionContext *, struct ExecBase *, APTR);
    ULONG claimed = 0;

    for (struct MinNode *node = line->servers.mlh_Head; node->mln_Succ; node = node->mln_Succ) {
        struct Interrupt *server = ((struct InterruptServer *)node)->server;
        Handler handler = (APTR)server->is_Code;
        claimed |= handler(context, sys, server->is_Data);
    }

    return claimed;
}
