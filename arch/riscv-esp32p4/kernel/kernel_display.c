/*
    Copyright (C) 2026, The AROS Development Team. All rights reserved.

    Desc: Bring the MIPI-DSI panel up before Exec and leave it scanning out.

    The production path of the earlier bring-up (B3 to C1), without its
    diagnostics. The order is the working reference's and it matters:

    - panel supply on with reset still asserted, then the D-PHY locked
      with its lanes in stop state, and only then the reset pulse, so the
      panel never leaves reset against floating lanes;
    - the controller's init table in command mode;
    - two black surfaces in PSRAM, written back from the cache, before
      the host is staged for video, the bridge configured, the DMA armed,
      the host switched to video and the bridge allowed to pull: a host in
      video mode with nothing behind its DPI input latches a payload error
      it does not recover from;
    - display on after the video has started, and the backlight last, so a
      failure anywhere leaves a dark panel, not a lit one showing whatever
      the controller held.

    The scanout is then left running for fbgfx.hidd, which reaches it
    through KATTR_FrameBufferOps. The GDMA survives a CPU reset, so the
    next boot stops it first (kernel_quiesce.c).
*/

#include <exec/types.h>
#include <inttypes.h>

#include "hardware.h"
#include "kernel_intern.h"
#include "psram.h"

int __p4_display_up;

static void say(const char *what)
{
    krnP4PutStr("[display] ");
    krnP4PutStr(what);
    krnP4PutStr("\n");
}

int krnP4DisplayUp(void)
{
    struct P4PanelState st;
    struct P4DsiState dsi;
    struct P4DsiPattern pat;
    unsigned char id[3] = { 0, 0, 0 };
    int id_result = 0;

    if (P4_PSRAM_WINDOW_BASE + __esp32p4_psram_size
        < P4_FB_BASE + P4_FB_RESERVE_BYTES)
    {
        say("not enough PSRAM for the framebuffer; panel left dark");
        return 0;
    }

    if (krnP4PanelClaim(&st) != P4_I2C_OK
        || krnP4PanelSupplyOn(&st) != P4_I2C_OK)
    {
        say("the panel supply would not come up");
        goto safe;
    }

    if (krnP4DsiPhyUp(&dsi) != P4_DSI_OK)
    {
        say(dsi.locked ? "a DSI lane never reached stop state"
                       : "the DSI PLL never locked");
        krnP4DsiPhyDown();
        goto safe;
    }

    (void)krnP4DsiCmdModeUp();

    if (krnP4PanelResetPulse(&st) != P4_I2C_OK)
    {
        say("the panel reset pulse failed");
        krnP4DsiPhyDown();
        goto safe;
    }

    if (krnP4DsiPanelInit(id, &id_result) != P4_DSI_OK)
    {
        say("the panel init sequence failed");
        krnP4DsiPhyDown();
        goto safe;
    }

    krnP4ScanoutC1Clear();
#ifdef P4_DISPLAY_TESTCARD
    krnP4ScanoutTestCard();         /* colour bars on the shown surface */
#endif
    krnP4CacheWriteback();

    (void)krnP4DsiPatternOn(&pat);
    krnP4ScanoutBridgeUp();
    krnP4ScanoutDmaUp();
    krnP4DsiVideoOn();
    krnP4ScanoutFeedOn();

    if (krnP4DsiPanelOn() != P4_DSI_OK)
    {
        say("display-on after video start failed");
        krnP4ScanoutQuiesce();
        goto safe;
    }

    krnTimerWait(P4_TICK_HZ / 10);              /* 100 ms of frames */

    if (krnP4PanelBacklightOn() != P4_I2C_OK)
        say("the backlight did not switch on");

    __p4_display_up = 1;

    krnP4PutStr("[display] ");
    krnP4PutDec(P4_PANEL_H_RES);
    krnP4PutStr(" x ");
    krnP4PutDec(P4_TX_V_RES);
    krnP4PutStr(" RGB565, two surfaces at ");
    krnP4PutHex32((uint32_t)P4_FB_BASE);
    krnP4PutStr(", panel id");
    {
        int k;

        for (k = 0; k < id_result && k < 3; ++k)
        {
            krnP4PutStr(" ");
            krnP4PutHex32(id[k]);
        }
    }
    krnP4PutStr("\n");
    return 1;

safe:
    (void)krnP4PanelSafe();
    say("panel returned to safe, backlight off");
    return 0;
}
