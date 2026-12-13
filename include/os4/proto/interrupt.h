/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include <interfaces/interrupt.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef __NOLIBBASE__
extern struct Library* InterruptBase;
#endif

#ifndef __NOGLOBALIFACE__
extern struct InterruptIFace* IInterrupt;
#endif

#ifdef __cplusplus
}
#endif

#ifdef __USE_INLINE__
#include <inline4/interrupt.h>
#endif
