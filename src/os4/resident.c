/* SPDX-License-Identifier: MPL-2.0 */
#include "apic_interface.h"
#include "apic_state.h"

#include <dos/dos.h>
#include <exec/exec.h>
#include <interfaces/exec.h>

static const char name[] = LIBRARY_NAME;
static const char alias[] = "gic400.library";
static const char id[] = VERSION_STRING;
static const char aliasId[] = COMPATIBILITY_VERSTRING " interrupt.library alias";

struct SharedController {
    struct ApicState state;
    struct Library* bases[2];
    BPTR seglist;
};

static struct SharedController* sharedController(struct Library* library)
{
    struct ApicLibraryBase* base = (struct ApicLibraryBase*)library;
    return (struct SharedController*)base->state;
}

static ULONG obtain(struct LibraryManagerInterface* self)
{
    return __atomic_fetch_add(&self->Data.RefCount, 1, __ATOMIC_RELAXED);
}

static ULONG release(struct LibraryManagerInterface* self)
{
    return __atomic_fetch_sub(&self->Data.RefCount, 1, __ATOMIC_RELAXED);
}

static struct Library* openLibrary(struct LibraryManagerInterface* self, ULONG version)
{
    struct Library* library = self->Data.LibBase;
    if (version > library->lib_Version) {
        return NULL;
    }

    struct SharedController* shared = sharedController(library);
    ++library->lib_OpenCnt;
    shared->bases[0]->lib_Flags &= (UBYTE)~LIBF_DELEXP;
    shared->bases[1]->lib_Flags &= (UBYTE)~LIBF_DELEXP;
    return library;
}

static void deleteBases(struct ExecIFace* exec, struct SharedController* shared)
{
    for (unsigned i = 0; i < 2; ++i) {
        if (shared->bases[i]) {
            exec->DeleteLibrary(shared->bases[i]);
        }
    }

    exec->FreeVec(shared);
}

static APTR expungeLibrary(struct LibraryManagerInterface* self)
{
    struct SharedController* shared = sharedController(self->Data.LibBase);
    struct ExecIFace* exec = shared->state.exec;
    struct Library* primary = shared->bases[0];
    struct Library* compatibility = shared->bases[1];
    APTR seglist = NULL;

    exec->Forbid();
    primary->lib_Flags |= LIBF_DELEXP;
    compatibility->lib_Flags |= LIBF_DELEXP;

    if (!primary->lib_OpenCnt && !compatibility->lib_OpenCnt && !closeApicState(&shared->state)) {
        seglist = (APTR)shared->seglist;
        exec->Remove(&primary->lib_Node);
        exec->Remove(&compatibility->lib_Node);
        deleteBases(exec, shared);
    }

    exec->Permit();
    return seglist;
}

static APTR closeLibrary(struct LibraryManagerInterface* self)
{
    struct Library* library = self->Data.LibBase;
    if (--library->lib_OpenCnt == 0 && (library->lib_Flags & LIBF_DELEXP)) {
        return expungeLibrary(self);
    }

    return NULL;
}

static const APTR managerMethods[] = {
    obtain, release, NULL, NULL,
    openLibrary, closeLibrary, expungeLibrary, NULL, (APTR)-1
};

static const struct TagItem managerTags[] = {
    { MIT_Name, (ULONG)"__library" },
    { MIT_VectorTable, (ULONG)managerMethods },
    { MIT_Version, 1 },
    { TAG_DONE, 0 }
};

static const struct TagItem mainTags[] = {
    { MIT_Name, (ULONG)"main" },
    { MIT_VectorTable, (ULONG)interruptMethods },
    { MIT_Version, 1 },
    { TAG_DONE, 0 }
};

static const struct TagItem* const interfaces[] = { managerTags, mainTags, NULL };

static const struct TagItem libraryTags[] = {
    { CLT_DataSize, sizeof(struct ApicLibraryBase) },
    { CLT_Interfaces, (ULONG)interfaces },
    { CLT_NoLegacyIFace, TRUE },
    { TAG_DONE, 0 }
};

static struct Library* createBase(struct ExecIFace* exec, struct ApicState* state, const char* title,
    const char* version)
{
    struct Library* library = exec->CreateLibrary(libraryTags);
    if (!library) {
        return NULL;
    }

    library->lib_Node.ln_Type = NT_LIBRARY;
    library->lib_Node.ln_Name = (STRPTR)title;
    library->lib_Version = LIBRARY_VERSION;
    library->lib_Revision = LIBRARY_REVISION;
    library->lib_IdString = (STRPTR)version;

    struct ApicLibraryBase* base = (struct ApicLibraryBase*)library;
    base->state = state;
    return library;
}

static APTR init(APTR unused, BPTR seglist, struct ExecBase* sys)
{
    (void)unused;
    struct ExecIFace* exec = (struct ExecIFace*)sys->MainInterface;
    const struct TagItem tags[] = {
        { AVT_Type, MEMF_SHARED },
        { AVT_ClearWithValue, 0 },
        { TAG_DONE, 0 }
    };

    exec->Forbid();
    struct Library* library = (struct Library*)exec->FindName(&sys->LibList, name);
    if (!library && !exec->FindName(&sys->LibList, alias)) {
        struct SharedController* shared = exec->AllocVecTagList(sizeof(*shared), tags);
        if (shared) {
            shared->seglist = seglist;
            shared->bases[0] = createBase(exec, &shared->state, name, id);
            if (shared->bases[0]) {
                shared->bases[1] = createBase(exec, &shared->state, alias, aliasId);
            }

            if (shared->bases[1] && !openApicState(sys, &shared->state)) {
                library = shared->bases[0];
                exec->AddLibrary(library);
                exec->AddLibrary(shared->bases[1]);
            } else {
                deleteBases(exec, shared);
            }
        }
    }

    exec->Permit();
    return library;
}

const struct Resident interruptResident __attribute__((used)) = {
    RTC_MATCHWORD, (struct Resident*)&interruptResident, (APTR)(&interruptResident + 1),
    RTF_NATIVE | RTF_COLDSTART, LIBRARY_VERSION, NT_LIBRARY, 102,
    (STRPTR)name, (STRPTR)id, (APTR)init
};
