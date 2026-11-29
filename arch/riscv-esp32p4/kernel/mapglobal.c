/*
    Copyright (C) 2026, The AROS Development Team. All rights reserved.

    Desc: KrnMapGlobal() for the ESP32-P4.

    The P4's harts run in machine mode without an MMU, so every physical
    address is already reachable at itself and no other mapping can be
    made. A driver written for an MMU machine maps its register block
    where it lives before touching it; here that request is already
    satisfied, and any mapping to a different address is refused.
*/

#include <aros/kernel.h>
#include <aros/libcall.h>

#include <kernel_base.h>

#include <proto/kernel.h>

AROS_LH4I(int, KrnMapGlobal,
        AROS_LHA(void *, virt, A0),
        AROS_LHA(void *, phys, A1),
        AROS_LHA(uint32_t, length, D0),
        AROS_LHA(KRN_MapAttr, flags, D1),
        struct KernelBase *, KernelBase, 16, Kernel)
{
    AROS_LIBFUNC_INIT

    (void)length;
    (void)flags;

    return (virt == phys) ? 1 : 0;

    AROS_LIBFUNC_EXIT
}
