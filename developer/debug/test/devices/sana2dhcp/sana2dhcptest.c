/*
    Copyright (C) 2026, The AROS Development Team. All rights reserved.

    Desc: Ask a SANA-II Ethernet device's network for a DHCP offer.

    A test of the driver alone, without a TCP/IP stack: open the device,
    configure and bring it online, broadcast one DHCPDISCOVER and wait for
    an answer. An OFFER addressed to this station proves transmit, receive,
    the interrupt and the buffer handling in one go. The DISCOVER is sent
    again every two seconds, as a DHCP client would: frames sent before
    the link has come up after the driver's PHY reset are lost.

    Usage: sana2dhcptest [DEVICE=<name>] [UNIT=<n>] [TIMEOUT=<seconds>]
    Default device: Networks/dwmac3.device, unit 0, 10 seconds.
*/

#include <exec/types.h>
#include <exec/memory.h>
#include <exec/errors.h>
#include <devices/sana2.h>
#include <devices/timer.h>
#include <dos/dos.h>
#include <dos/rdargs.h>
#include <proto/exec.h>
#include <proto/dos.h>

#include <string.h>

#define ETH_ALEN        6
#define ETHERTYPE_IP    0x0800
#define BOOTP_SIZE      300
#define IP_HDR          20
#define UDP_HDR         8
#define FRAME_MAX       1514

static UBYTE txbuf[IP_HDR + UDP_HDR + BOOTP_SIZE];
static UBYTE rxbuf[FRAME_MAX];

/* The copy functions the driver calls; plain memory here */
static BOOL copy_to(APTR to, APTR from, ULONG n)
{
    CopyMem(from, to, n);
    return TRUE;
}

static BOOL copy_from(APTR to, APTR from, ULONG n)
{
    CopyMem(from, to, n);
    return TRUE;
}

static struct TagItem buffer_tags[] =
{
    { S2_CopyToBuff,   (IPTR)copy_to   },
    { S2_CopyFromBuff, (IPTR)copy_from },
    { TAG_DONE,        0               }
};

static UWORD ip_checksum(const UBYTE *p, ULONG len)
{
    ULONG sum = 0;
    ULONG i;

    for (i = 0; i + 1 < len; i += 2)
        sum += ((ULONG)p[i] << 8) | p[i + 1];
    if (len & 1)
        sum += (ULONG)p[len - 1] << 8;
    while (sum >> 16)
        sum = (sum & 0xffff) + (sum >> 16);
    return (UWORD)~sum;
}

static void put16(UBYTE *p, UWORD v)
{
    p[0] = v >> 8;
    p[1] = v & 0xff;
}

static void put32(UBYTE *p, ULONG v)
{
    p[0] = v >> 24;
    p[1] = v >> 16;
    p[2] = v >> 8;
    p[3] = v;
}

static ULONG get32(const UBYTE *p)
{
    return ((ULONG)p[0] << 24) | ((ULONG)p[1] << 16) |
           ((ULONG)p[2] << 8) | p[3];
}

/* IPv4/UDP/BOOTP DHCPDISCOVER from 0.0.0.0:68 to 255.255.255.255:67 */
static ULONG build_discover(const UBYTE *mac, ULONG xid)
{
    UBYTE *ip = txbuf, *udp = ip + IP_HDR, *bootp = udp + UDP_HDR, *opt;
    ULONG total = sizeof(txbuf);

    memset(txbuf, 0, sizeof(txbuf));

    ip[0] = 0x45;
    put16(ip + 2, total);
    ip[8] = 64;
    ip[9] = 17;
    put32(ip + 16, 0xffffffff);
    put16(ip + 10, ip_checksum(ip, IP_HDR));

    put16(udp + 0, 68);
    put16(udp + 2, 67);
    put16(udp + 4, UDP_HDR + BOOTP_SIZE);      /* checksum 0: none */

    bootp[0] = 1;                               /* BOOTREQUEST */
    bootp[1] = 1;                               /* Ethernet */
    bootp[2] = ETH_ALEN;
    put32(bootp + 4, xid);
    put16(bootp + 10, 0x8000);                  /* answer by broadcast */
    CopyMem((APTR)mac, bootp + 28, ETH_ALEN);
    put32(bootp + 236, 0x63825363);             /* magic cookie */
    opt = bootp + 240;
    *opt++ = 53; *opt++ = 1; *opt++ = 1;        /* DHCPDISCOVER */
    *opt++ = 55; *opt++ = 3; *opt++ = 1; *opt++ = 3; *opt++ = 6;
    *opt++ = 255;

    return total;
}

static void print_ip(CONST_STRPTR label, ULONG a)
{
    Printf("%s%lu.%lu.%lu.%lu\n", label, (a >> 24) & 0xff, (a >> 16) & 0xff,
           (a >> 8) & 0xff, a & 0xff);
}

int main(void)
{
    IPTR args[3] = { (IPTR)"Networks/dwmac3.device", 0, 0 };
    struct RDArgs *rda;
    struct MsgPort *port = NULL, *tport = NULL;
    struct IOSana2Req *ctl = NULL, *rd = NULL;
    struct timerequest *tr = NULL;
    UBYTE mac[SANA2_MAX_ADDR_BYTES];
    ULONG unitnum = 0, timeout = 10, xid = 0x41524f53, len;
    ULONG frames = 0, tick;
    BOOL opened = FALSE, timer_open = FALSE, done = FALSE;
    int rc = RETURN_FAIL;

    rda = ReadArgs("DEVICE/K,UNIT/K/N,TIMEOUT/K/N", args, NULL);
    if (!rda)
    {
        PrintFault(IoErr(), "sana2dhcptest");
        return RETURN_FAIL;
    }
    if (args[1])
        unitnum = *(LONG *)args[1];
    if (args[2])
        timeout = *(LONG *)args[2];

    port = CreateMsgPort();
    tport = CreateMsgPort();
    ctl = port ? (struct IOSana2Req *)CreateIORequest(port,
                                     sizeof(struct IOSana2Req)) : NULL;
    rd = port ? (struct IOSana2Req *)CreateIORequest(port,
                                     sizeof(struct IOSana2Req)) : NULL;
    tr = tport ? (struct timerequest *)CreateIORequest(tport,
                                     sizeof(struct timerequest)) : NULL;
    if (!ctl || !rd || !tr)
    {
        Printf("out of memory\n");
        goto out;
    }

    ctl->ios2_BufferManagement = buffer_tags;
    if (OpenDevice((STRPTR)args[0], unitnum, (struct IORequest *)ctl, 0))
    {
        Printf("cannot open %s unit %lu (error %ld)\n", (STRPTR)args[0],
               unitnum, (LONG)ctl->ios2_Req.io_Error);
        goto out;
    }
    opened = TRUE;
    *rd = *ctl;
    rd->ios2_Req.io_Message.mn_ReplyPort = port;

    if (OpenDevice((STRPTR)TIMERNAME, UNIT_VBLANK, (struct IORequest *)tr, 0))
    {
        Printf("cannot open timer.device\n");
        goto out;
    }
    timer_open = TRUE;

    ctl->ios2_Req.io_Command = S2_GETSTATIONADDRESS;
    if (DoIO((struct IORequest *)ctl))
    {
        Printf("S2_GETSTATIONADDRESS failed: %ld/%ld\n",
               (LONG)ctl->ios2_Req.io_Error, (LONG)ctl->ios2_WireError);
        goto out;
    }
    CopyMem(ctl->ios2_DstAddr, mac, ETH_ALEN);
    Printf("station %02lx:%02lx:%02lx:%02lx:%02lx:%02lx\n",
           mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

    CopyMem(mac, ctl->ios2_SrcAddr, ETH_ALEN);
    ctl->ios2_Req.io_Command = S2_CONFIGINTERFACE;
    if (DoIO((struct IORequest *)ctl) &&
        ctl->ios2_WireError != S2WERR_IS_CONFIGURED)
    {
        Printf("S2_CONFIGINTERFACE failed: %ld/%ld\n",
               (LONG)ctl->ios2_Req.io_Error, (LONG)ctl->ios2_WireError);
        goto out;
    }

    ctl->ios2_Req.io_Command = S2_ONLINE;
    if (DoIO((struct IORequest *)ctl))
    {
        Printf("S2_ONLINE failed: %ld/%ld\n",
               (LONG)ctl->ios2_Req.io_Error, (LONG)ctl->ios2_WireError);
        goto out;
    }

    /* Give the link a moment after the PHY reset */
    Delay(3 * TICKS_PER_SECOND);

    rd->ios2_Req.io_Command = CMD_READ;
    rd->ios2_PacketType = ETHERTYPE_IP;
    rd->ios2_Data = rxbuf;
    rd->ios2_DataLength = sizeof(rxbuf);
    SendIO((struct IORequest *)rd);

    len = build_discover(mac, xid);
    Printf("sending DHCPDISCOVER (%lu bytes) every 2 s for %lu s\n", len,
           timeout);

    /* One tick every two seconds: resend, and count down the timeout */
    for (tick = 0; !done && tick * 2 < timeout; tick++)
    {
        memset(ctl->ios2_DstAddr, 0xff, ETH_ALEN);
        ctl->ios2_Req.io_Command = S2_BROADCAST;
        ctl->ios2_Req.io_Flags = 0;
        ctl->ios2_PacketType = ETHERTYPE_IP;
        ctl->ios2_Data = txbuf;
        ctl->ios2_DataLength = len;
        if (DoIO((struct IORequest *)ctl))
        {
            Printf("sending DHCPDISCOVER failed: %ld/%ld\n",
                   (LONG)ctl->ios2_Req.io_Error, (LONG)ctl->ios2_WireError);
            break;
        }

        tr->tr_node.io_Command = TR_ADDREQUEST;
        tr->tr_time.tv_secs = 2;
        tr->tr_time.tv_micro = 0;
        SendIO((struct IORequest *)tr);

        while (!done)
        {
            ULONG sigs = Wait((1UL << port->mp_SigBit) |
                              (1UL << tport->mp_SigBit) | SIGBREAKF_CTRL_C);

            if (sigs & SIGBREAKF_CTRL_C)
            {
                tick = timeout;
                break;
            }

            if (CheckIO((struct IORequest *)rd))
            {
                WaitIO((struct IORequest *)rd);
                if (rd->ios2_Req.io_Error == 0)
                {
                    const UBYTE *ip = rxbuf;
                    const UBYTE *udp = ip + ((ip[0] & 0x0f) * 4);
                    const UBYTE *bootp = udp + UDP_HDR;

                    frames++;
                    if (frames <= 8)
                        Printf("  rx %lu bytes: %lu.%lu.%lu.%lu -> "
                               "%lu.%lu.%lu.%lu proto %lu port %lu\n",
                               rd->ios2_DataLength, ip[12], ip[13], ip[14],
                               ip[15], ip[16], ip[17], ip[18], ip[19],
                               ip[9], ((ULONG)udp[2] << 8) | udp[3]);
                    if (ip[9] == 17 && udp[2] == 0 && udp[3] == 68 &&
                        bootp[0] == 2 && get32(bootp + 4) == xid)
                    {
                        Printf("DHCPOFFER after %lu DISCOVER(s), %lu IPv4 "
                               "frame(s)\n", tick + 1, frames);
                        print_ip("  offered address ", get32(bootp + 16));
                        print_ip("  from server     ", get32(bootp + 20));
                        print_ip("  sent by         ", get32(ip + 12));
                        rc = RETURN_OK;
                        done = TRUE;
                    }
                }
                else
                    Printf("CMD_READ failed: %ld/%ld\n",
                           (LONG)rd->ios2_Req.io_Error,
                           (LONG)rd->ios2_WireError);

                if (!done)
                {
                    rd->ios2_DataLength = sizeof(rxbuf);
                    SendIO((struct IORequest *)rd);
                }
            }

            if (CheckIO((struct IORequest *)tr))
                break;
        }

        if (!CheckIO((struct IORequest *)tr))
            AbortIO((struct IORequest *)tr);
        WaitIO((struct IORequest *)tr);
    }

    if (!done)
        Printf("no DHCPOFFER within %lu s (%lu other IPv4 frames)\n",
               timeout, frames);

    /*
     * One full-size frame, for the transmit path's fifo handling: 1500
     * bytes of payload under the local experimental Ethertype, broadcast.
     * Whether it arrived is for the other end to say.
     */
    {
        static UBYTE big[1500];
        ULONG i;

        for (i = 0; i < sizeof(big); i++)
            big[i] = (UBYTE)i;
        memset(ctl->ios2_DstAddr, 0xff, ETH_ALEN);
        ctl->ios2_Req.io_Command = S2_BROADCAST;
        ctl->ios2_Req.io_Flags = 0;
        ctl->ios2_PacketType = 0x88b5;
        ctl->ios2_Data = big;
        ctl->ios2_DataLength = sizeof(big);
        if (DoIO((struct IORequest *)ctl))
            Printf("full-size frame failed: %ld/%ld\n",
                   (LONG)ctl->ios2_Req.io_Error, (LONG)ctl->ios2_WireError);
        else
            Printf("full-size frame sent (1514 bytes, type 88b5)\n");
    }

    if (!done)
    {
        if (!CheckIO((struct IORequest *)rd))
            AbortIO((struct IORequest *)rd);
        WaitIO((struct IORequest *)rd);
    }

    /* The device's own counters, for the log */
    {
        struct Sana2DeviceStats stats;

        memset(&stats, 0, sizeof(stats));
        ctl->ios2_Req.io_Command = S2_GETGLOBALSTATS;
        ctl->ios2_StatData = &stats;
        if (DoIO((struct IORequest *)ctl) == 0)
            Printf("stats: sent %lu received %lu bad %lu overruns %lu\n",
                   stats.PacketsSent, stats.PacketsReceived, stats.BadData,
                   stats.Overruns);
    }

out:
    if (timer_open)
        CloseDevice((struct IORequest *)tr);
    if (opened)
        CloseDevice((struct IORequest *)ctl);
    if (tr)
        DeleteIORequest((struct IORequest *)tr);
    if (rd)
        DeleteIORequest((struct IORequest *)rd);
    if (ctl)
        DeleteIORequest((struct IORequest *)ctl);
    if (tport)
        DeleteMsgPort(tport);
    if (port)
        DeleteMsgPort(port);
    FreeArgs(rda);

    return rc;
}
