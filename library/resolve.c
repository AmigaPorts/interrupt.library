// SPDX-License-Identifier: MPL-2.0
/*
 * resolve.c - from the device tree's name of an interrupt to a line, and the search for the
 * module of a controller nobody has registered yet.
 *
 * A module is a library <name>.intc that registers its controllers when it is first opened.
 * <name> is one of the node's "compatible" strings without the vendor ("arm,gic-400" gives
 * gic-400.intc) or, after those, the node's name without its address ("rp1" gives rp1.intc).
 */
#include "interrupt_private.h"

#include <debug.h>

#ifdef __amigaos4__
#include <inline4/devicetree.h>
#elif defined(__INTELLISENSE__)
#include <clib/devicetree_protos.h>
#else
#include <proto/devicetree.h>
#endif

/**
 * module_name() - Make a module's name from a name of a node.
 * @buffer: receives it, MODULE_NAME_MAX bytes.
 * @name: a "compatible" string, or the node's name.
 *
 * Return: FALSE for a name that is empty or too long.
 */
static BOOL module_name(char *buffer, const char *name)
{
	static const char suffix[] = MODULE_SUFFIX;
	const char *start = name;
	ULONG length = 0;

	/* What follows the vendor's comma, up to the unit address */
	for (const char *text = name; *text != '\0' && *text != '@'; text++)
	{
		if (*text == ',')
			start = text + 1;
	}
	while (start[length] != '\0' && start[length] != '@')
		length++;
	if (length == 0 || length + sizeof(suffix) > MODULE_NAME_MAX)
		return FALSE;

	for (ULONG index = 0; index < length; index++)
		buffer[index] = start[index];
	for (ULONG index = 0; index < sizeof(suffix); index++)
		buffer[length + index] = suffix[index];
	return TRUE;
}

/**
 * module_try() - Open the module of one name and see whether it brought the controller.
 * @base: library base.
 * @key: the controller's node.
 * @name: a "compatible" string, or the node's name.
 *
 * A module that registered the controller stays open for good.
 *
 * Return: the controller, or NULL.
 */
static struct InterruptController *module_try(struct InterruptBase *base, APTR key, const char *name)
{
	struct ExecBase *SysBase = base->sysBase;
	char file[MODULE_NAME_MAX];

	if (!module_name(file, name))
		return NULL;

	/* Without the semaphore: the module registers from its own open */
	struct Library *module = OpenLibrary((CONST_STRPTR)file, 0);
	if (module == NULL)
		return NULL;

	ObtainSemaphore(&base->lock);
	struct InterruptController *controller = controller_by_key(base, key);
	ReleaseSemaphore(&base->lock);
	if (controller == NULL)
		CloseLibrary(module);
	else
		Kprintf("[int] %s for %s\n", file, name);
	return controller;
}

/**
 * module_from_node() - Look for the module of a controller's node.
 * @base: library base.
 * @key: the node.
 * @DeviceTreeBase: open resource or native device tree interface.
 *
 * Return: the controller a module registered for the node, or NULL.
 */
static struct InterruptController *module_from_node(struct InterruptBase *base, APTR key, APTR DeviceTreeBase)
{
#ifdef __amigaos4__
    struct DeviceTreeIFace *IDeviceTree = DeviceTreeBase;
#endif

	APTR property = DT_FindProperty(key, (CONST_STRPTR) "compatible");
	const char *names = property != NULL ? (const char *)DT_GetPropValue(property) : NULL;
	ULONG bytes = names != NULL ? DT_GetPropLen(property) : 0;

	/* The strings follow each other, each with its NUL */
	for (ULONG start = 0; start < bytes;)
	{
		ULONG end = start;

		while (end < bytes && names[end] != '\0')
			end++;
		if (end == bytes)
			break; /* no NUL: not a string */

		struct InterruptController *controller = module_try(base, key, names + start);
		if (controller != NULL)
			return controller;
		start = end + 1;
	}

	const char *name = (const char *)DT_GetKeyName(key);
	return name != NULL ? module_try(base, key, name) : NULL;
}

/**
 * module_load() - Hold the tree interface while looking up a controller module.
 * @base: library base.
 * @key: controller node.
 *
 * Return: the registered controller or NULL.
 */
static struct InterruptController *module_load(struct InterruptBase *base, APTR key)
{
    struct ExecBase *SysBase = base->sysBase;
    APTR tree = OpenResource((CONST_STRPTR)"devicetree.resource");

    if (!tree)
        return NULL;

#ifdef __amigaos4__
    struct Interface *api = GetInterface(tree, "main", 1, NULL);
    if (!api)
        return NULL;

    struct InterruptController *controller = module_from_node(base, key, api);
    DropInterface(api);
    return controller;
#else
    return module_from_node(base, key, tree);
#endif
}

/**
 * controller_find() - Find the controller of a node, loading its module if nobody registered one.
 * @base: library base. The caller does not hold its semaphore: a module registers from its open.
 * @key: the node.
 *
 * Return: the controller, or NULL when no module brings one.
 */
struct InterruptController *controller_find(struct InterruptBase *base, APTR key)
{
	struct ExecBase *SysBase = base->sysBase;

	ObtainSemaphore(&base->lock);
	struct InterruptController *controller = controller_by_key(base, key);
	ReleaseSemaphore(&base->lock);
	return controller != NULL ? controller : module_load(base, key);
}

/**
 * LibResolveInterrupt() - Find the line an interrupt of the device tree names.
 * @key: the node of the interrupt's controller (A0).
 * @specifier: the interrupt specifier, cells of the device tree (A1).
 * @cells: how many (D0).
 * @route: receives the line's number and INTF_ flags (A2).
 * @base: library base (A6).
 *
 * From a task. The three arguments are what devicetree.resource's DT_GetKeyInterrupt() or
 * emu68-common's DT_ResolveInterrupt() answer. Nothing is changed: the line is as it was.
 *
 * Return: INTERR_OK; INTERR_BAD_ARGUMENT; INTERR_NO_CONTROLLER when nobody registered a
 * controller for the node and no module does; INTERR_DEVTREE for a specifier the controller
 * does not understand; INTERR_BAD_NUMBER for a line it does not have. @route is untouched
 * with an error.
 */
LONG LibResolveInterrupt(APTR key INT_REG("a0"), CONST ULONG *specifier INT_REG("a1"), ULONG cells INT_REG("d0"),
						 struct InterruptRoute *route INT_REG("a2"), struct InterruptBase *base INT_REG("a6"))
{
	if (key == NULL || specifier == NULL || route == NULL)
		return INTERR_BAD_ARGUMENT;

	struct InterruptController *controller = controller_find(base, key);
	if (controller == NULL)
		return INTERR_NO_CONTROLLER;

	struct InterruptRoute found = {0, 0};
	LONG result = controller->ic_Ops->ico_Decode(controller, specifier, cells, &found);
	if (result != INTERR_OK)
		return result;
	if (found.ir_Number >= controller->ic_Lines)
		return INTERR_BAD_NUMBER;

	route->ir_Number = controller->ic_FirstNumber + found.ir_Number;
	route->ir_Flags = found.ir_Flags & INTF_TRIGGER;
	return INTERR_OK;
}
