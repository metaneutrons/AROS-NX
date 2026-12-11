/*
    Copyright (C) 2026, The AROS Development Team. All rights reserved.

    Desc: TryBoot CLI command - one-shot firmware tryboot on Raspberry Pi
*/

/******************************************************************************

    NAME

        TryBoot

    FORMAT

        TryBoot [SET | CLEAR] [REBOOT] [QUIET]

    SYNOPSIS

        SET/S,CLEAR/S,REBOOT/S,QUIET/S

    LOCATION

        C:

    FUNCTION

        Shows or changes the Raspberry Pi firmware's tryboot flag. While
        the flag is set, the next reset boots the tryboot configuration:
        the [tryboot] section of autoboot.txt (with tryboot_a_b=1) or of
        config.txt. The firmware clears the flag when it acts on it, so
        the reset after that boots the normal configuration again. This
        is what Linux does with reboot "0 tryboot".

        Without arguments TryBoot only shows the current state.

    INPUTS

        SET    -- Set the flag.

        CLEAR  -- Clear the flag.

        REBOOT -- Restart the machine once the firmware has confirmed the
                  new state. Sets the flag unless CLEAR is given. The
                  restart can be stopped with Ctrl-C during the second
                  before it; the flag is then put back as it was.

        QUIET  -- Do not show the state. Errors are still reported.

    RESULT

        RETURN_OK    -- The flag has the requested state.
        RETURN_WARN  -- Stopped with Ctrl-C.
        RETURN_ERROR -- Not a Raspberry Pi, or the firmware does not know
                        the reboot flags, or bad arguments.
        RETURN_FAIL  -- The firmware did not take the new state, or the
                        machine could not be restarted.

    EXAMPLE

        1> TryBoot REBOOT

            Restarts into the tryboot configuration, once.

        1> TryBoot
        TryBoot: the next reset boots the normal configuration

    NOTES

        The flag survives a reset that goes through the firmware, not a
        power cycle. A restart that only restarts AROS (Reboot WARM) does
        not pass the firmware and leaves the flag pending.

        Which partition or files tryboot selects is configured in
        autoboot.txt or config.txt on the boot partition, not here.

    SEE ALSO

        Reboot, Shutdown

******************************************************************************/

#include <aros/kernel.h>
#include <aros/macros.h>

#include <exec/types.h>
#include <exec/memory.h>
#include <dos/dos.h>
#include <dos/dosasl.h>

#include <proto/exec.h>
#include <proto/kernel.h>
#include <proto/mbox.h>
#include <proto/dos.h>

static IPTR periiobase;

#define ARM_PERIIOBASE periiobase
#include <hardware/bcm2708.h>
#include <hardware/videocore.h>

const TEXT version[] = "$VER: TryBoot 1.0 (" ADATE ")";

int __nocommandline;

/* The mbox.resource stubs resolve the base from a symbol of this name. */
APTR MBoxBase;

#define VCMB_OFFSET_BCM2712     0x013880
#define VCTAG_GETREBOOTFLAGS    0x00030064
#define VCTAG_SETREBOOTFLAGS    0x00038064
#define REBOOT_FLAG_TRYBOOT     0x00000001

#define MSG_SIZE                32

#define TEMPLATE "SET/S,CLEAR/S,REBOOT/S,QUIET/S"

enum { ARG_SET, ARG_CLEAR, ARG_REBOOT, ARG_QUIET, ARG_COUNT };

/* One property call with a single 4-byte value. Returns the value the
 * firmware answered, or -1 if the call or the tag failed. */
static LONG reboot_flags(IPTR vcmb, ULONG *mb, ULONG tag, ULONG value)
{
    ULONG c = 0;

    mb[c++] = 0;
    mb[c++] = AROS_LONG2LE(VCTAG_REQ);
    mb[c++] = AROS_LONG2LE(tag);
    mb[c++] = AROS_LONG2LE(4);
    mb[c++] = 0;
    mb[c++] = AROS_LONG2LE(value);
    mb[c++] = 0;
    mb[0] = AROS_LONG2LE(c * 4);

    if (MBoxCall((void *)vcmb, VCMB_PROPCHAN, mb) == (volatile unsigned int *)-1)
        return -1;
    if (mb[1] != AROS_LONG2LE(VCTAG_RESP) || !(AROS_LE2LONG(mb[4]) & 0x80000000))
        return -1;

    return (LONG)AROS_LE2LONG(mb[5]);
}

/* Set the flag to want and read it back. Returns the flag as read, or -1. */
static LONG set_tryboot(IPTR vcmb, ULONG *mb, ULONG want)
{
    LONG flags;

    /* The answer to the set call is not trusted; the read-back is. */
    reboot_flags(vcmb, mb, VCTAG_SETREBOOTFLAGS, want);
    flags = reboot_flags(vcmb, mb, VCTAG_GETREBOOTFLAGS, 0);

    return flags < 0 ? -1 : (flags & REBOOT_FLAG_TRYBOOT);
}

static void show_state(LONG flag)
{
    Printf("TryBoot: the next reset boots the %s configuration\n",
           flag ? (IPTR)"tryboot" : (IPTR)"normal");
}

/* Wait about a second, in steps, for Ctrl-C. */
static BOOL break_pending(void)
{
    int i;

    for (i = 0; i < 10; i++)
    {
        if (CheckSignal(SIGBREAKF_CTRL_C))
            return TRUE;
        Delay(5);
    }
    return CheckSignal(SIGBREAKF_CTRL_C) ? TRUE : FALSE;
}

/* Find the firmware mailbox and an aligned message buffer. Returns the
 * buffer to free, or NULL with the error reported. */
static APTR open_mailbox(IPTR *vcmb, ULONG **mb, int *rc)
{
    APTR KernelBase = OpenResource("kernel.resource");
    APTR mbbuf;

    /* The generic kernel answers -1 where there is no SoC peripheral base. */
    periiobase = KernelBase ? (IPTR)KrnGetSystemAttr(KATTR_PeripheralBase) : 0;
    if (!periiobase || periiobase == (IPTR)-1
        || !(MBoxBase = OpenResource("mbox.resource")))
    {
        PutStr("TryBoot: no Raspberry Pi firmware mailbox\n");
        SetIoErr(ERROR_NOT_IMPLEMENTED);
        *rc = RETURN_ERROR;
        return NULL;
    }

    /* MBoxWrite truncates the buffer address to 32 bits, and the tag
     * buffer must own its cache lines - see <proto/mbox.h>. */
    mbbuf = AllocMem(MBOX_MSG_ALIGN + MSG_SIZE, MEMF_31BIT | MEMF_CLEAR);
    if (!mbbuf)
    {
        PrintFault(ERROR_NO_FREE_STORE, "TryBoot");
        *rc = RETURN_FAIL;
        return NULL;
    }
    *mb = (ULONG *)(((IPTR)mbbuf + MBOX_MSG_ALIGN - 1) & ~(IPTR)(MBOX_MSG_ALIGN - 1));
    *vcmb = periiobase
          + (((UQUAD)periiobase == BCM2712_PERIIOBASE) ? VCMB_OFFSET_BCM2712 : VCMB_OFFSET);

    return mbbuf;
}

/* Restart through the firmware, unless Ctrl-C comes first. The flag is
 * put back to old if the restart does not happen. */
static int restart(IPTR vcmb, ULONG *mb, LONG old)
{
    if (break_pending())
    {
        set_tryboot(vcmb, mb, old);
        PrintFault(ERROR_BREAK, "TryBoot");
        return RETURN_WARN;
    }

    /* Only a cold reboot passes the firmware, which acts on the flag. */
    ShutdownA(SD_ACTION_COLDREBOOT);

    set_tryboot(vcmb, mb, old);
    PutStr("TryBoot: this machine cannot be restarted from here\n");
    return RETURN_FAIL;
}

/* Show or change the flag, and restart if asked. */
static int run(IPTR *args, IPTR vcmb, ULONG *mb)
{
    BOOL quiet = args[ARG_QUIET] ? TRUE : FALSE;
    ULONG want = args[ARG_CLEAR] ? 0 : REBOOT_FLAG_TRYBOOT;
    LONG old, flag;

    old = reboot_flags(vcmb, mb, VCTAG_GETREBOOTFLAGS, 0);
    if (old < 0)
    {
        PutStr("TryBoot: the firmware does not support reboot flags\n");
        SetIoErr(ERROR_NOT_IMPLEMENTED);
        return RETURN_ERROR;
    }
    old &= REBOOT_FLAG_TRYBOOT;

    if (!args[ARG_SET] && !args[ARG_CLEAR] && !args[ARG_REBOOT])
    {
        if (!quiet)
            show_state(old);
        return RETURN_OK;
    }

    flag = set_tryboot(vcmb, mb, want);
    if (flag < 0 || (ULONG)flag != want)
    {
        PutStr("TryBoot: the firmware did not take the new state\n");
        return RETURN_FAIL;
    }
    if (!quiet)
        show_state(flag);

    if (args[ARG_REBOOT])
        return restart(vcmb, mb, old);

    return RETURN_OK;
}

int main(void)
{
    IPTR args[ARG_COUNT] = { 0 };
    struct RDArgs *rda;
    APTR mbbuf;
    ULONG *mb = NULL;
    IPTR vcmb = 0;
    int rc = RETURN_ERROR;

    if (!(rda = ReadArgs(TEMPLATE, args, NULL)))
    {
        PrintFault(IoErr(), "TryBoot");
        return RETURN_ERROR;
    }

    if (args[ARG_SET] && args[ARG_CLEAR])
    {
        PutStr("TryBoot: SET and CLEAR exclude each other\n");
        SetIoErr(ERROR_TOO_MANY_ARGS);
    }
    else if ((mbbuf = open_mailbox(&vcmb, &mb, &rc)) != NULL)
    {
        rc = run(args, vcmb, mb);
        FreeMem(mbbuf, MBOX_MSG_ALIGN + MSG_SIZE);
    }

    FreeArgs(rda);
    return rc;
}
