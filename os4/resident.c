// SPDX-License-Identifier: MPL-2.0
#include <exec/exec.h>
#include <dos/dos.h>
#include "interrupt_private.h"
#include <minlist.h>

extern const APTR interruptMethods[];

static ULONG obtain(struct LibraryManagerInterface *self)
{
    return __atomic_fetch_add(&self->Data.RefCount, 1, __ATOMIC_RELAXED);
}

static ULONG release(struct LibraryManagerInterface *self)
{
    return __atomic_fetch_sub(&self->Data.RefCount, 1, __ATOMIC_RELAXED);
}

static struct Library *openLibrary(struct LibraryManagerInterface *self, ULONG version)
{
    struct Library *library = self->Data.LibBase;

    if (version > library->lib_Version)
        return NULL;

    ++library->lib_OpenCnt;
    return library;
}

static APTR closeLibrary(struct LibraryManagerInterface *self)
{
    --self->Data.LibBase->lib_OpenCnt;
    return NULL;
}

// As on 68k, controller registrations retain pointers into the core.
static APTR expungeLibrary(struct LibraryManagerInterface *self)
{
    (void)self;
    return NULL;
}

static const APTR managerMethods[] = {
    obtain, release, NULL, NULL, openLibrary, closeLibrary, expungeLibrary, NULL, (APTR)-1
};

static const struct TagItem managerTags[] = {
    { MIT_Name, (ULONG)"__library" },
    { MIT_VectorTable, (ULONG)managerMethods },
    { MIT_Version, 1 },
    { TAG_DONE, 0 }
};

// The PC's older "main" interface has incompatible slots. A controller
// can publish it separately while native clients use the shared interface.
static const struct TagItem interruptTags[] = {
    { MIT_Name, (ULONG)INTERRUPT_INTERFACE },
    { MIT_VectorTable, (ULONG)interruptMethods },
    { MIT_Version, INTERRUPT_VERSION },
    { TAG_DONE, 0 }
};

static const struct TagItem *const interfaces[] = { managerTags, interruptTags, NULL };

static const struct TagItem libraryTags[] = {
    { CLT_DataSize, sizeof(struct InterruptBase) },
    { CLT_Interfaces, (ULONG)interfaces },
    { CLT_NoLegacyIFace, TRUE },
    { TAG_DONE, 0 }
};

static const char name[] = LIBRARY_NAME;
static const char id[] = LIBRARY_IDSTRING;

static APTR init(APTR unused, BPTR seglist, struct ExecBase *SysBase)
{
    (void)unused;
    Forbid();
    struct Library *library = (APTR)FindName(&SysBase->LibList, name);

    if (!library) {
        library = CreateLibrary(libraryTags);
        if (library) {
            struct InterruptBase *base = (APTR)library;

            library->lib_Node.ln_Type = NT_LIBRARY;
            library->lib_Node.ln_Name = (STRPTR)name;
            library->lib_Version = LIBRARY_VERSION;
            library->lib_Revision = LIBRARY_REVISION;
            library->lib_IdString = (STRPTR)id;
            base->segList = (ULONG)seglist;
            base->sysBase = SysBase;
            base->nextNumber = INTC_FIRST_FREE_NUMBER;
            InitSemaphore(&base->lock);
            _NewMinList(&base->controllers);
            AddLibrary(library);
        }
    }

    Permit();
    return library;
}

const struct Resident interruptResident __attribute__((used)) = {
    RTC_MATCHWORD, (struct Resident *)&interruptResident, (APTR)(&interruptResident + 1),
    RTF_NATIVE | RTF_COLDSTART, LIBRARY_VERSION, NT_LIBRARY, LIBRARY_PRIORITY,
    (STRPTR)name, (STRPTR)id, (APTR)init
};
