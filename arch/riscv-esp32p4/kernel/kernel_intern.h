/*
    Copyright (c) 2026, The AROS Development Team. All rights reserved.
    $Id$

    Desc: esp32p4-riscv kernel internals.
*/

#ifndef KERNEL_INTERN_H_
#define KERNEL_INTERN_H_

#include <aros/libcall.h>
#include <inttypes.h>
#include <exec/lists.h>
#include <exec/execbase.h>
#include <exec/memory.h>
#include <utility/tagitem.h>
#include <stdio.h>
#include <stdarg.h>

#undef KernelBase
struct KernelBase;

#define __STR(x) #x
#define STR(x) __STR(x)

/* The hart this image was entered on, read from mhartid in startup.S */
extern unsigned long __boot_hartid;

/*
 * Which hart this is. The shared rv32 layer's getcpunumber.c calls this
 * and expects the platform to supply it. mhartid is readable here, so
 * this answers for whichever hart asks rather than for the boot one -
 * the supervisor mode ports have to cache the boot hart id instead,
 * because mhartid is out of their reach.
 */
static inline int GetCPUNumber(void)
{
    int hartid;

    __asm__ volatile("csrr %0, mhartid" : "=r"(hartid));
    return hartid;
}

/* The core local interrupt controller (kernel_clic.c) */
void krnCLICInit(void);
void krnCLICEnable(unsigned int line, int edge);
void krnCLICDisable(unsigned int line);
void krnCLICPend(unsigned int line);
void krnCLICClear(unsigned int line);
int  krnCLICPending(unsigned int line);

/* What memory there is (kernel_ram.c) */
void krnRAMInit(void);
void krnRAMReport(void);
extern struct MemHeader *__esp32p4_mh_low;
extern struct MemHeader *__esp32p4_mh_high;

/* The periodic tick and the only clock there is (kernel_timer.c) */

struct KrnBacklightOps;
struct KrnBacklightOps *krnP4BacklightOps(void);

/* What the panel bring-up claimed and where it got to. */
struct P4PanelState
{
    unsigned char claimed;          /* the four pins are ours */
    unsigned char powered;          /* LCD_PWR_EN asserted */
    unsigned char reset_released;   /* the pulse completed */
    UWORD config;                   /* the direction register, read back */
    UWORD output;                   /* the output latch, read back */
    UWORD input;                    /* the pins as found, before anything */
    UWORD found_output;             /* the output latch as found */
    UWORD found_config;             /* the direction register as found */
};

int krnP4PanelClaim(struct P4PanelState *out);
int krnP4PanelSupplyOn(struct P4PanelState *out);
int krnP4PanelResetPulse(struct P4PanelState *out);
int krnP4PanelPowerUp(struct P4PanelState *out);
int krnP4PanelSafe(void);
int krnP4PanelBacklightOn(void);
int krnP4PanelPowerOff(void);

struct P4BacklightState
{
    UWORD latch;            /* the expander latch this port believes in */
    UWORD expander_pins;    /* the expander's input port, i.e. the pins */
    unsigned long pin_level;/* GPIO14 as the input register reports it */
    unsigned long out_level;/* what the output register is driving */
    unsigned long samples;      /* how many times the pin was sampled */
    unsigned long samples_high; /* how many of those were high */
    unsigned long out_sel;  /* the matrix entry for GPIO14 */
    unsigned long iomux;    /* the pad's own configuration */
};

void krnP4PanelBacklightState(struct P4BacklightState *out);

/* DSI PHY bring-up results. */
#define P4_DSI_OK               0
#define P4_DSI_NO_LOCK          (-1)
#define P4_DSI_NO_STOPSTATE     (-2)

struct P4DsiState
{
    unsigned long ldo_reg;
    unsigned long ldo_ana;
    unsigned long status;
    unsigned char locked;
    unsigned char lanes_stopped;
    unsigned char pll_n;
    unsigned char hs_freq_sel;
    unsigned short pll_m;
};

/*
 * One entry of the panel's initialisation sequence.  A single parameter byte
 * covers every command the JD9365 sequence uses; a command needing more would
 * need this widened, and the table would say so.
 */
struct P4JD9365Cmd
{
    unsigned char cmd;
    unsigned char param;
    unsigned char param_bytes;
    unsigned short delay_ms;
};

extern const struct P4JD9365Cmd krnP4JD9365Init[];
extern const unsigned int krnP4JD9365InitCount;

/*
 * The JD9165 sequences (jd9165_init.c) send up to 14 parameter bytes in one
 * command, so their entry carries an array; otherwise the same encoding.
 */
#define P4_JD9165_MAX_PARAM     14

struct P4JD9165Cmd
{
    unsigned char cmd;
    unsigned char param[P4_JD9165_MAX_PARAM];
    unsigned char param_bytes;
    unsigned short delay_ms;
};

extern const struct P4JD9165Cmd krnP4JD9165InitOld[];
extern const unsigned int krnP4JD9165InitOldCount;
extern const struct P4JD9165Cmd krnP4JD9165InitNew[];
extern const unsigned int krnP4JD9165InitNewCount;

/* The JC1060P470C ships two panel batches; the board ID picks the table. */
#ifdef P4_JC1060_PANEL_V1
#define P4_JD9165_INIT          krnP4JD9165InitOld
#define P4_JD9165_INIT_COUNT    krnP4JD9165InitOldCount
#else
#define P4_JD9165_INIT          krnP4JD9165InitNew
#define P4_JD9165_INIT_COUNT    krnP4JD9165InitNewCount
#endif

/* DSI command-path results. */
#define P4_DSI_CMD_BUSY         (-3)
#define P4_DSI_CMD_NO_REPLY     (-4)

void krnP4DsiLdoUp(void);
int  krnP4DsiCmdModeUp(void);
int  krnP4DsiDcsWrite(unsigned char cmd, const unsigned char *param,
                      unsigned int param_bytes);
int  krnP4DsiDcsRead(unsigned char cmd, unsigned char *out,
                     unsigned int want);
int  krnP4DsiPanelInit(unsigned char *id, int *id_result);
int  krnP4DsiPanelOn(void);
/* What the pattern setup programmed, so the arithmetic can be checked. */
/*
 * What the scanout path is doing, for the report.  Every value read back from
 * hardware rather than remembered, because a configuration that did not take
 * is the failure this phase is most likely to hit.
 */
struct P4ScanoutState
{
    unsigned long chen;         /* channel enable, as the DMA reports it */
    unsigned long ch_cfg1;
    unsigned long ch_llp;
    unsigned long ch_sar;       /* moves while a transfer runs */
    unsigned long brg_flow;
    unsigned long brg_raw_num;
    unsigned long brg_misc;
    unsigned long brg_int;
    unsigned long words64;
    unsigned long fb_base;
    unsigned long brg_v_cfg0;
    unsigned long brg_v_cfg1;
    unsigned long brg_h_cfg0;
    unsigned long brg_h_cfg1;
    unsigned long brg_en;
    unsigned long brg_pixel;
    unsigned long ch_int0;      /* why the channel stopped, in its own words */
    unsigned long ch_int1;
    unsigned long brg_depth;    /* the bridge's fifo occupancy */
    unsigned long dma_frames;   /* complete frames re-armed by the ISR */
    unsigned long dma_faults;   /* non-completion status latched by the ISR */
    unsigned long active_fb;    /* descriptor source selected for next frame */
    unsigned long dma_swaps;    /* frame-boundary source changes */
    unsigned long pending_fb;   /* prepared source waiting for frame-done */
    unsigned long dirty_submits;/* bounded producer submissions */
    unsigned long dirty_rejects;/* producer ownership/bounds failures */
};

/*
 * The bridge's configuration this port has never written, read back once.
 *
 * Every one of these has a reset value that is not obviously right, and the
 * pixel format was exactly such a register: printed as a diagnostic for three
 * sessions while its zero meant RGB888.
 */
struct P4BridgeRest
{
    unsigned long credit_ctl;
    unsigned long block_intvl;
    unsigned long req_intvl;
    unsigned long lcd_ctl;
    unsigned long rsv_dpi_data;
    unsigned long int_ena;
    unsigned long blk_raw_num;
    unsigned long host_ctrl;
    unsigned long mem_clk_ctrl;
    unsigned long dma_req_cfg;
};
void krnP4ScanoutBridgeRest(struct P4BridgeRest *out);

/*
 * The bridge's fifo occupancy and raw interrupt, sampled rather than read
 * once.  A depth that changes says the bridge is working; a depth that stays
 * at zero with no underrun says it never started a frame.
 */
void krnP4ScanoutSample(unsigned long *depth, unsigned long *int_raw);

struct P4HostState
{
    unsigned long pwr_up;
    unsigned long mode_cfg;     /* bit 0 set means still command mode */
    unsigned long vid_mode;
    unsigned long lpclk;        /* bit 0 is TXREQUESTCLKHS */
    unsigned long phy_status;
    unsigned long pkt_size;
    unsigned long hsa;
    unsigned long hbp;
    unsigned long hline;
    unsigned long vactive;
    unsigned long colour;
    unsigned long dpi_clk;      /* PERI_CLK_CTRL03: source, divider and gate */
};

void krnP4HostState(struct P4HostState *out);
void krnP4ScanoutFill(unsigned long rgb);
void krnP4ScanoutCoordinatePattern(void);
void krnP4ScanoutPhaseCalibration(void);
void krnP4ScanoutTestCard(void);
void krnP4ScanoutCross(void);
void krnP4ScanoutGrid(void);
void krnP4ScanoutB6Frames(void);
struct KrnFrameBufferOps;
struct KrnFrameBufferOps *krnP4FrameBufferOps(void);
void krnP4ScanoutC1Clear(void);

/* The display, brought up before Exec and left scanning out (kernel_display.c) */
int krnP4DisplayUp(void);

/* Panel power results; the codes of the I2C driver a board with a panel
   expander uses, so a board without one reports in the same terms */
#ifndef P4_I2C_OK
#define P4_I2C_OK           0
#define P4_I2C_NACK         (-1)
#define P4_I2C_TIMEOUT      (-2)
#define P4_I2C_ARBLOST      (-3)
#define P4_I2C_STUCK        (-4)
#define P4_I2C_BUSY         (-5)
#define P4_I2C_TOOLONG      (-6)
#define P4_I2C_NOTREADY     (-7)
#define P4_I2C_MISMATCH     (-8)
#endif
extern int __p4_display_up;
void krnP4ScanoutThreeLines(void);
void krnP4ScanoutHalves(void);
void krnP4ScanoutBands(void);
unsigned long krnP4ScanoutCoherencyStep(unsigned long second);
void krnP4ScanoutBridgeUp(void);
void krnP4ScanoutDmaCreate(void);
void krnP4ScanoutDmaUp(void);
void krnP4ScanoutFeedOn(void);
void krnP4ScanoutState(struct P4ScanoutState *out);
void krnP4ScanoutDmaInterrupt(void);

struct P4DsiPattern
{
    unsigned long hsa, hbp, hfp, hact, hline;
    unsigned long htotal_px, vtotal_px;
    unsigned long frame_mhz;
    unsigned long brg_en;
};

int  krnP4DsiPatternOn(struct P4DsiPattern *out);
void krnP4DsiVideoOn(void);
void krnP4DsiPatternOff(void);

void krnP4DsiCmdStatus(unsigned long *pkt, unsigned long *int0,
                       unsigned long *int1);
unsigned long krnP4DsiVideoStatus(void);
int  krnP4DsiPhyUp(struct P4DsiState *out);

/*
 * PHY_STATUS wherever the link's direction can change.
 *
 * Bit 1 is phy_direction and it has been read set where a scanout was meant
 * to be transmitting, which stalls the video path: the host cannot send while
 * it is receiving, so the payload fifo overflows and DPI_PLD_WR_ERR stands.
 * One reading taken at the end cannot say which step turned the link around,
 * so each candidate step records one and the caller prints them together.
 */
#define P4_DSI_TRACE_MAX    8

extern unsigned long krnP4DsiPhyTrace[P4_DSI_TRACE_MAX];
extern unsigned int  krnP4DsiPhyTraceCount;
void krnP4DsiReferenceTransitionTrace(const char *stage);

void krnP4DsiPhyDown(void);
UWORD krnP4PanelStrayBits(void);

/* Reading flash from code that executes out of it (kernel_flashrw.c) */
void krnP4FlashSurvey(void);
#include "flash_ab_layout.h"
#ifdef P4_FLASH_LAYOUT_AB
#include "../tools/flashdeploy_protocol.h"
int krnP4ABLayout(struct P4ABLayout *layout);
int krnP4FlashUpdateSector(unsigned long pos, const void *data);
int krnP4OtaBoot(const struct P4ABLayout *layout);
int krnP4OtaStatus(struct P4FlashDeployStatus *status);
struct P4UpdateWriter
{
    void *context;
    int (*sector)(void *context, ULONG pos, const void *data);
};
int krnP4OtaInstall(const struct P4FlashDeployImage *image, const struct P4UpdateWriter *writer);
int krnP4OtaConfirm(const UBYTE *id, const struct P4UpdateWriter *writer);
#endif
void *krnP4FlashMap(unsigned long paddr, unsigned long len);
int krnP4FlashCopy(unsigned long paddr, void *dest, unsigned long len);
#include "flashdisk_partitions.h"
void krnP4FlashDiskInit(void);
const struct P4FlashDiskExtent *krnP4FlashDiskUnit(unsigned long unit);
int krnP4FlashDiskWriteSector(unsigned long unit, unsigned long offset, const void *src);
int krnP4FlashNvsResolve(const char *label, int writable,
                         struct P4FlashDiskExtent *region);
int krnP4FlashNvsProgram(unsigned long paddr, const void *src,
                         unsigned long length);
int krnP4FlashNvsErase(unsigned long paddr, unsigned long length);

int krnP4PartitionScan(unsigned char want_type, const char *want_label,
                       unsigned long *out_off, unsigned long *out_size,
                       int report);

/* Stop a display scanout the previous firmware left running (kernel_quiesce.c) */
void krnP4ScanoutQuiesce(void);
void krnP4ScanoutStopBridge(void);
void krnP4Reset(void) __attribute__((noreturn));
int krnP4CPUClockReset(void);

/* The SoC clock-tree root dividers, as read back from the registers. */
unsigned char krnP4SupplyLevel(void);
unsigned char krnP4SupplyUp(void);

struct P4CPUClock
{
    unsigned char source;           /* 0 XTAL, 1 CPLL, 2 fast RC */
    unsigned char cpu_div;
    unsigned char cpu_numerator;
    unsigned char cpu_denominator;
    unsigned char mem_div;
    unsigned char sys_div;
    unsigned char apb_div;
};

/* Read boot flash before starting the other hart. */
int krnP4FlashBootCopy(unsigned long offset, void *target, unsigned long size);
int krnP4BSPSHA256Matches(const void *data, unsigned long size,
                         const unsigned char expected[32]);
int krnP4BSPPartition(unsigned long *offset, unsigned long *size);
#ifdef P4_FLASH_LAYOUT_AB
unsigned long krnP4RunningFlashOffset(void);
int krnP4ABBoot(void);
void krnP4ABReady(int bsp_ready);
int krnP4ABStop(const char *reason);
void krnP4ABFail(const char *reason);
int krnP4ABFailed(void);
int krnP4ABConfirm(void);
int krnP4ABExpired(uint64_t now);
enum P4OtaConfirmResult
{
    P4_OTA_RETRY,    /* Failed before attempting to erase the record. */
    P4_OTA_CONFIRMED,
    P4_OTA_FAILED    /* Erase attempted; only the other sector is trusted. */
};
int krnP4ConfirmOtaRecord(unsigned long address, const void *before, const void *after);
#endif
int platform_boot_watchdog_armed(void);
void platform_boot_watchdog_off(void);
int krnLoadPackage(void *pkg, IPTR size, IPTR memlow, IPTR memhigh,
                   IPTR *lo, IPTR *hi, IPTR *used);
extern void *__ks_debuginfo;

void krnP4CPUClockRead(struct P4CPUClock *out);
int krnP4CPUClockSet(unsigned int mhz);

void krnTimerInit(void);
void krnTimerAck(void);
uint64_t krnTimerCount(void);
unsigned long krnTimerTicks(void);
int  krnTimerWait(unsigned long ticks);
extern volatile unsigned long __esp32p4_ticks;

/* Cache maintenance shared by Exec and the secondary-hart boot code. */
BOOL krnP4SyncCode(void *addr, unsigned long len);
BOOL krnP4CacheClearAll(void);
BOOL krnP4CacheClearData(void *addr, unsigned long len);
unsigned long krnP4CacheWritebackData(void *addr, unsigned long len);
void krnP4CacheWriteback(void);
BOOL krnP4CacheInvalidateFlash(void *addr, unsigned long len);
unsigned long krnP4CacheOff(void);
void krnP4CacheOn(unsigned long token);
unsigned long krnP4CacheSyncData(void *addr, unsigned long len);
unsigned long krnP4CacheCleanInvalidateData(void *addr, unsigned long len);
unsigned long krnP4CacheInvalidateData(void *addr, unsigned long len);
extern unsigned long __esp32p4_psram_size;

/* Machine setup that has to happen before anything else (platform_init.c) */
void platform_init(void);
int  platform_wdt_quiet(void);

/* The main watchdog and the reset cause (kernel_wdt.c) */
void krnWdtArm(void);
void krnWdtBeat(unsigned int hart);
BOOL krnWdtCanaryBeat(unsigned int hart);
void krnWdtStuck(const char *what);
void krnWdtStop(const char *reason);
void krnWdtTick(void);
int  krnWdtArmed(void);
void krnWdtReport(void);
void krnWdtReportReset(void);
uint32_t krnResetCause(void);
const char *krnResetCauseName(uint32_t cause);
/* Stop this hart with interrupts masked, so that it feeds nothing */
void krnP4Halt(void) __attribute__((noreturn));

/* Early UART0 debug console (kernel_console.c) */
/* Switch to nonblocking, lossy output before runtime tasks can print. */
void krnP4ConsoleRuntime(void);
void krnP4ConsoleSenderReady(void);
void krnP4ConsoleSenderFailed(void);
unsigned int krnP4ConsoleDrain(unsigned int budget);
void krnP4ConsoleBlocking(void);

/*
 * The second hart. Hart n raises its peer with
 * CPU_INTR_FROM_CPU_n, interrupt matrix source 79 + n; each hart's map
 * routes the source aimed at it to CLIC line 22.
 */
#define P4_SMP_IPI_LINE         22
#define P4_SMP_IPI_FROM(h)      (0x500e5010UL + (h) * 4)
#define P4_SMP_IPI_SOURCE(h)    (79 + (h))
#define P4_SMP_INTMTX_ROUTE(c, s) (0x500d6000UL + (c) * 0x800UL + (s) * 4)
#define P4_SMP_INTMTX_SOURCES   128

/* The platform under riscv-native (kernel_native.c) */
void krnP4PlatformHooks(void);
unsigned long krnP4LockTake(volatile ULONG *lock);
/*
 * Park the other hart in SRAM with its interrupts masked, for a window in
 * which the caches are off. Returns 1 when it is parked or not running,
 * 0 when it did not answer within a second. A hart that waits on a
 * krnP4LockTake() lock serves a park request meanwhile.
 */
int  krnP4ParkOthers(void);
void krnP4UnparkOthers(void);
void krnP4ParkServe(void);
void krnP4LockRelease(volatile ULONG *lock, unsigned long state);
void krnP4PutC(char c);
void krnP4PutStr(const char *s);
void krnP4PutHex32(uint32_t val);
void krnP4PutDec(uint32_t val);
/* One character from the console, or -1 if none is waiting.  Never blocks. */
int krnP4GetC(void);
void krnP4PutDecS(int32_t val);

/*
 * Code and data that must be in SRAM whatever the link script does.
 *
 * With ldscript-xip.lds the image's .text and .rodata are mapped from
 * flash through the cache, which is fine until something has to touch the
 * controller that serves that cache - reconfiguring MSPI, bringing PSRAM
 * up, changing flash timing. Such code has to be fetched from somewhere
 * else while the cache is off, and so does every byte it reads and every
 * function it calls. ESP-IDF spells this IRAM_ATTR; here it is these two.
 *
 * The discipline they cannot enforce: a P4_SRAMCODE function may only call
 * other P4_SRAMCODE functions and touch P4_SRAMDATA while the cache is
 * disabled. noinline keeps the compiler from copying the body into a
 * caller that lives in flash, which would defeat the point silently.
 */
#define P4_SRAMCODE __attribute__((section(".sramtext"), noinline, used))
#define P4_SRAMDATA __attribute__((section(".sramdata"), used))
/*
 * Constant data in SRAM.  A named section may not hold both const and
 * non-const objects - gcc derives the section's flags from what it puts there
 * first and then refuses the other kind - and the linker script globs
 * .sramdata*, so the two names land in the same output section regardless.
 */
#define P4_SRAMRODATA __attribute__((section(".sramdata.ro"), used))


/*
 * Interrupts off on this hart, and back to how they were. Used where the
 * two harts share state that interrupt handlers also touch.
 */
static inline unsigned long p4_irq_mask(void)
{
    unsigned long status;

    asm volatile("csrrci %0, mstatus, 8" : "=r"(status) :: "memory");
    return status;
}

static inline void p4_irq_unmask(unsigned long status)
{
    asm volatile("csrs mstatus, %0" :: "r"(status & 8) : "memory");
}

/* The high performance harts */
#define P4_HARTS                2

/* Bit n set once hart n runs in the kernel (kernel_native.c) */
extern volatile ULONG __p4_harts_online;

/* The Ethernet MAC's clocks, pins, PHY reset and interrupt line (kernel_ethernet.c) */
struct KrnEthernetOps;
int  krnP4EthernetUp(void);
extern const struct KrnEthernetOps __p4_ethernet_ops;

/* The boot tags' device tree (kernel_fdt.c) */
void *krnP4BuildFDT(void);

#endif /* KERNEL_INTERN_H_ */
