#ifndef AROS_BACKLIGHT_H
#define AROS_BACKLIGHT_H

/*
    Copyright (C) 2026, The AROS Development Team. All rights reserved.

    Desc: Optional platform backlight contract behind KATTR_BacklightOps
    Lang: english
*/

/*
 * The platform owns the panel's backlight driver (PWM, enable lines, power
 * sequencing). A preferences editor or commodity reads and sets the level
 * through this table, without private kernel symbols and without going
 * through the graphics driver.
 *
 * Every call takes the table it was found in as its first argument, so a
 * platform with more than one panel can tell them apart.
 */

#include <exec/types.h>

#define KRN_BACKLIGHT_OPS_VERSION 1

struct KrnBacklightOps
{
    ULONG version;          /* KRN_BACKLIGHT_OPS_VERSION */
    ULONG levels;           /* valid levels are 0 .. levels - 1 */
    ULONG default_level;    /* the board's build-time level */

    /* The level last set, or the default, whether or not the panel is lit
       yet. Any context. */
    ULONG (*get_level)(struct KrnBacklightOps *ops);

    /*
     * Task context. Clamps to levels - 1. Before the display is up the
     * level is stored and applied when the backlight comes on. Level 0 is
     * dark; whether to allow it is the caller's decision.
     */
    BOOL (*set_level)(struct KrnBacklightOps *ops, ULONG level);
};

#endif /* AROS_BACKLIGHT_H */
