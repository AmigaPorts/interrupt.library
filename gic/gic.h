/* SPDX-License-Identifier: MPL-2.0 */
/*
 * gic.h - gic-400.intc's own: the driver of the ARM GIC-400 (Pi 4, CM4, Pi 5), a controller of
 * interrupt.library. From emu68-gic400-library, under its MPL-2.0 option.
 *
 * The module also has the 21 calls of gic400.library at their offsets, -30 to -150: the
 * gic400.library of this component forwards to them, for drivers written before
 * interrupt.library.
 */
#ifndef GIC_H
#define GIC_H

#define __NOLIBBASE__
#define EXEC_BASE_NAME SysBase /* a local in every function, from gicBase->sysBase */

#include <exec/types.h>
#include <exec/execbase.h>
#include <exec/interrupts.h>
#include <exec/libraries.h>
#include <exec/semaphores.h>

#ifdef __INTELLISENSE__
#include <clib/exec_protos.h>
#else
#include <proto/exec.h>
#endif

#include <libraries/interrupt.h>

#include <types.h>
#include <timing.h>

/* These come from CMake */
#if !defined(LIBRARY_NAME) || !defined(LIBRARY_IDSTRING) || !defined(LIBRARY_VERSION) || !defined(LIBRARY_REVISION)
#error "LIBRARY_NAME, LIBRARY_IDSTRING, LIBRARY_VERSION and LIBRARY_REVISION come from CMake"
#endif

#define LIBRARY_PRIORITY 126

/* The library whose calls this module answers, and the first version of it that forwards here */
#define GIC400_LIBRARY_NAME "gic400.library"
#define GIC400_FORWARDER_VERSION 2

/* The codes of gic400.library's calls: INTERR_OK and INTERR_NOT_READY to INTERR_DEVTREE have
 * the same values, so a code of interrupt.library passes through but for this one */
#define GIC400_ERR_ALREADY_REGISTERED ((LONG)-5)

/* What GetControllerInfo() fills in; gic400.library's struct GICInfo */
struct GICInfo
{
	ULONG distributorIIDR;	  /* GICD_IIDR */
	ULONG distributorTyper;	  /* GICD_TYPER */
	ULONG cpuInterfaceIIDR;	  /* GICC_IIDR */
	ULONG maxIrqs;			  /* how many lines */
	UBYTE cpuCount;			  /* CPU interfaces */
	UBYTE securityExtensions; /* 1 with the Security Extensions */
	UBYTE lspiCount;		  /* lockable SPIs */
};

/*
 * The registers of the distributor (GICD), which holds each line's settings for all CPUs.
 * Offsets from its base. From GICD_ISENABLER on each is the first register of a bank, and the
 * line's number chooses the place in it.
 */
#define GICD_CTLR 0x000u		/* control */
#define GICD_TYPER 0x004u		/* what the controller has */
#define GICD_IIDR 0x008u		/* who made it */
#define GICD_ISENABLER 0x100u	/* enable: one bit a line, a 1 written sets it */
#define GICD_ICENABLER 0x180u	/* a 1 written clears it */
#define GICD_ISPENDR 0x200u		/* pending, set */
#define GICD_ICPENDR 0x280u		/* pending, clear */
#define GICD_ISACTIVER 0x300u	/* active, set */
#define GICD_ICACTIVER 0x380u	/* active, clear */
#define GICD_IPRIORITYR 0x400u	/* priority: one byte a line */
#define GICD_ITARGETSR 0x800u	/* CPUs: one byte a line, one bit a CPU */
#define GICD_ICFGR 0xC00u		/* trigger: two bits a line */

/* Masks: one bit of a register's value */
#define GICD_CTLR_ENABLE 1u /* in GICD_CTLR: the distributor passes interrupts on */
#define GICD_ICFGR_EDGE 2u	/* in a line's two bits of GICD_ICFGR, not yet shifted there: edge-triggered */

/* Field extractors: each gives one field of a value read from GICD_TYPER, as a number */
#define GICD_TYPER_IT_LINES_NUMBER(value) ((value) & 0x1Fu)			 /* the lines: 32 * (this + 1) */
#define GICD_TYPER_CPUS_NUMBER(value) (((value) >> 5) & 0x07u)		 /* the CPUs, less one */
#define GICD_TYPER_SECURITY_EXTN(value) (((value) >> 10) & 0x01u) /* 1: it has the security extensions */
#define GICD_TYPER_LSPI(value) (((value) >> 11) & 0x1Fu)			 /* the lines that can be locked */

/*
 * The registers of the CPU interface (GICC), which a CPU asks when an interrupt arrives.
 * Offsets from its base.
 */
#define GICC_CTLR 0x000u  /* control */
#define GICC_PMR 0x004u	  /* priority mask: a line is signalled if its priority is below */
#define GICC_IAR 0x00Cu	  /* acknowledge: reads the line that rings and makes it active */
#define GICC_EOIR 0x010u  /* end of interrupt */
#define GICC_RPR 0x014u	  /* the priority being served */
#define GICC_HPPIR 0x018u /* the highest pending line */
#define GICC_IIDR 0x0FCu  /* who made it */

/* Masks: one bit of GICC_CTLR's value */
#define GICC_CTLR_ENABLE_GRP1 (1UL << 0)		 /* the interface signals interrupts to its CPU */
#define GICC_CTLR_FIQ_BYPASS_DIS_GRP1 (1UL << 5) /* the FIQ input that goes around the GIC does not reach the CPU */
#define GICC_CTLR_IRQ_BYPASS_DIS_GRP1 (1UL << 6) /* nor does the IRQ input that goes around it */
#define GICC_CTLR_EOI_MODE_NS (1UL << 9)		 /* 0: GICC_EOIR drops the priority and deactivates in one write */

/*
 * GICC_PMR value that lets every interrupt through except those at the lowest level. On the Pi 4
 * and CM4 only the high four bits of a priority count (their GIC keeps five and is accessed
 * non-secure, which costs one more), so this reads back as 0xF0, and a line given 0xF0 to 0xFF
 * is never signalled.
 */
#define GICC_PMR_ALLOW_ALL 0xFFu

#define GIC_LINE_MASK 0x3FFu	   /* the line in GICC_IAR and GICC_HPPIR */
#define GIC_LINES_MAX 1020u		   /* 1020 to 1023 are never lines: 1022 and 1023 mean "none" */
#define GIC_FIRST_SPI 32u		   /* lines below are a CPU's own and go to no other */
#define GIC_FIRST_PPI 16u		   /* lines below are software interrupts, with a fixed trigger */
#define GIC_CPUS_MAX 8u
#define GIC_DEFAULT_PRIORITY 0x80u /* of a line whose server came through interrupt.library */

/* A line's byte in GicBase.guard */
#define GIC_GUARD_ON 0x01u		/* count the rings no server claims (bit 0: the dispatcher tests it) */
#define GIC_GUARD_STORMED 0x80u /* the storm guard disabled the line. Says nothing about GIC_GUARD_ON */

/* What the storm guard keeps for a line */
struct GicStorm
{
	u32 start; /* get_time() at the first unclaimed ring of the window */
	u32 count; /* unclaimed rings since; 0 when no window is open */
};

struct GicBase
{
	struct Library libNode;
	ULONG segList;						   /* the segment list; 0 for a copy in ROM */
	struct ExecBase *sysBase;			   /* from LibInit()'s A6 */
	struct Library *interruptBase;		   /* interrupt.library; NULL before the first open */
	struct SignalSemaphore openLock;	   /* serialises LibOpen(), whose first run may wait */

	UBYTE *distributor;					   /* the 68k address of GICD */
	UBYTE *cpuInterface;				   /* the 68k address of GICC; the dispatcher reads it */
	u32 distributorIIDR;				   /* read once, for GetControllerInfo() */
	u32 distributorTyper;
	u32 cpuInterfaceIIDR;
	u32 lines;							   /* how many lines; at most GIC_LINES_MAX */
	u32 lowestPriority;					   /* the first priority that is never signalled (0xF0 on a Pi 4) */

	struct Interrupt **targets;			   /* a line's target, NULL without one. Written under Disable() */

	UBYTE *guard;						   /* a line's GIC_GUARD_ bits. Written under Disable() and by the dispatcher */
	struct GicStorm *storms;			   /* a line's storm window. Written by the dispatcher */
	struct clock clock;					   /* for the storm guard */
	BOOL haveClock;						   /* FALSE: the tree names no clock, and no line is guarded */

	struct Interrupt dispatcher;		   /* the server on INTB_EXTER */
	struct InterruptController controller; /* what interrupt.library gets */
};

/* gic_hw.c: the distributor */
BOOL gicd_bit_read(const struct GicBase *gicBase, u32 bank, u32 line);
void gicd_bit_write(const struct GicBase *gicBase, u32 bank, u32 line);
u8 gicd_byte_read(const struct GicBase *gicBase, u32 bank, u32 line);
void gicd_byte_write(const struct GicBase *gicBase, u32 bank, u32 line, u8 value);
void gicd_set_trigger(const struct GicBase *gicBase, u32 line, BOOL edge);
void gicd_route(const struct GicBase *gicBase, u32 line, u8 cpus);

/* gic_controller.c */
LONG gic_init(struct GicBase *gicBase);
LONG gic_register(struct GicBase *gicBase);

/* gic_dispatch.c */
extern ULONG gic_dispatch(void);
void gic_unclaimed(struct GicBase *gicBase asm("a0"), ULONG line asm("d0"));

/* gic_legacy.c: the calls of gic400.library */
LONG AddIntServerEx(ULONG irq asm("d0"), UBYTE priority asm("d1"), BOOL edge asm("d2"),
					struct Interrupt *interrupt asm("a1"), struct GicBase *gicBase asm("a6"));
LONG RemIntServerEx(ULONG irq asm("d0"), struct Interrupt *interrupt asm("a1"), struct GicBase *gicBase asm("a6"));
LONG GetIntStatus(ULONG irq asm("d0"), BOOL *pending asm("a1"), BOOL *active asm("a2"), BOOL *enabled asm("a3"),
				  struct GicBase *gicBase asm("a6"));
LONG EnableInt(ULONG irq asm("d0"), struct GicBase *gicBase asm("a6"));
LONG DisableInt(ULONG irq asm("d0"), struct GicBase *gicBase asm("a6"));
LONG SetIntPriority(ULONG irq asm("d0"), UBYTE priority asm("d1"), struct GicBase *gicBase asm("a6"));
LONG GetIntPriority(ULONG irq asm("d0"), struct GicBase *gicBase asm("a6"));
LONG SetIntTriggerEdge(ULONG irq asm("d0"), struct GicBase *gicBase asm("a6"));
LONG SetIntTriggerLevel(ULONG irq asm("d0"), struct GicBase *gicBase asm("a6"));
LONG RouteIntToCpu(ULONG irq asm("d0"), UBYTE cpu asm("d1"), struct GicBase *gicBase asm("a6"));
LONG UnrouteIntFromCpu(ULONG irq asm("d0"), UBYTE cpu asm("d1"), struct GicBase *gicBase asm("a6"));
LONG QueryIntRoute(ULONG irq asm("d0"), struct GicBase *gicBase asm("a6"));
LONG SetIntPending(ULONG irq asm("d0"), struct GicBase *gicBase asm("a6"));
LONG ClearIntPending(ULONG irq asm("d0"), struct GicBase *gicBase asm("a6"));
LONG SetIntActive(ULONG irq asm("d0"), struct GicBase *gicBase asm("a6"));
LONG ClearIntActive(ULONG irq asm("d0"), struct GicBase *gicBase asm("a6"));
LONG SetPriorityMask(UBYTE mask asm("d0"), struct GicBase *gicBase asm("a6"));
LONG GetPriorityMask(struct GicBase *gicBase asm("a6"));
LONG GetRunningPriority(struct GicBase *gicBase asm("a6"));
LONG GetHighestPending(struct GicBase *gicBase asm("a6"));
LONG GetControllerInfo(struct GICInfo *info asm("a1"), struct GicBase *gicBase asm("a6"));

#endif /* GIC_H */
