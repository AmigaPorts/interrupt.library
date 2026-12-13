/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

// The discovery functions receive the caller's tree handle. On OS4 this
// is the acquired main interface, never the resource's library base.
#ifdef __amigaos4__
#include <inline4/devicetree.h>
#define IDeviceTree ((struct DeviceTreeIFace*)DeviceTreeBase)
#else
#define __NOLIBBASE__
#include <proto/devicetree.h>
#endif
