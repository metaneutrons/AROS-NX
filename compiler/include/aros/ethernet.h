#ifndef AROS_ETHERNET_H
#define AROS_ETHERNET_H

/* Copyright (C) 2026, The AROS Development Team. All rights reserved. */

#include <exec/types.h>

/* Optional platform operations behind KATTR_EthernetOps. A platform may
 * ignore register addresses outside its integrated controller. */
struct KrnEthernetOps
{
    VOID (*set_link_speed)(IPTR mac_base, ULONG mbps);
};

#endif /* AROS_ETHERNET_H */
