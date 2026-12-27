/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include <exec/exec.h>
#include <interfaces/exec.h>

struct InterruptDataBlock {
    ULONG upper;
    ULONG lower;
};

static inline BOOL identityIoBlock(const struct InterruptDataBlock* block, ULONG address)
{
    // Classic 6xx/7xx DBAT. A valid block spans a power of two in 128 KiB units.
    ULONG length = (block->upper >> 2) & 0x7ff;
    ULONG mask = ~((length << 17) | 0x1ffffUL);
    if ((length & (length + 1)) || (block->upper & 3) != 3) {
        return FALSE;
    }

    enum { CACHE_INHIBIT = 0x20, GUARDED = 0x08, PROTECTION = 3, READ_WRITE = 2 };
    ULONG attributes = block->lower & (CACHE_INHIBIT | GUARDED | PROTECTION);
    return attributes == (CACHE_INHIBIT | GUARDED | READ_WRITE) && (address & mask) == (block->upper & 0xfffe0000UL) &&
        (address & mask) == (block->lower & 0xfffe0000UL);
}

static inline APTR physicalPageAddress(struct ExecIFace* exec, struct MMUIFace* mmu, APTR page)
{
    // Classic Exec reads the segment register in the caller's privilege mode.
    APTR stack = exec->SuperState();
    APTR physical = mmu->GetPhysicalAddress(page);
    if (stack) {
        exec->UserState(stack);
    }

    return physical;
}

static inline BOOL identityIoPage(struct ExecIFace* exec, struct MMUIFace* mmu, APTR page, BOOL borrowed)
{
    // Call only after GetMemoryAttrs confirmed a mapped, guarded, uncached RW page.
    // Classic Exec checks BATs for attributes, but GetPhysicalAddress walks only PTEs.
    APTR physical = physicalPageAddress(exec, mmu, page);
    if (physical || !borrowed) {
        return physical == page;
    }

    ULONG family = CPUFAMILY_UNKNOWN;
    const struct TagItem tags[] = {
        { GCIT_Family, (ULONG)&family },
        { TAG_DONE, 0 }
    };
    exec->GetCPUInfo(tags);
    if (family != CPUFAMILY_60X && family != CPUFAMILY_7X0 && family != CPUFAMILY_74XX) {
        return FALSE;
    }

    struct InterruptDataBlock blocks[4];
    APTR stack = exec->SuperState();
    __asm__ volatile ("mfdbatu %0,0\n\tmfdbatl %1,0\n\t"
                      "mfdbatu %2,1\n\tmfdbatl %3,1\n\t"
                      "mfdbatu %4,2\n\tmfdbatl %5,2\n\t"
                      "mfdbatu %6,3\n\tmfdbatl %7,3"
                      : "=r"(blocks[0].upper), "=r"(blocks[0].lower),
                        "=r"(blocks[1].upper), "=r"(blocks[1].lower),
                        "=r"(blocks[2].upper), "=r"(blocks[2].lower),
                        "=r"(blocks[3].upper), "=r"(blocks[3].lower));
    if (stack) {
        exec->UserState(stack);
    }

    for (unsigned i = 0; i < 4; ++i) {
        if (identityIoBlock(&blocks[i], (ULONG)page)) {
            return TRUE;
        }
    }

    return FALSE;
}
