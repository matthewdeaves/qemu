/*
 * ati-radeon-9700: every debug switch of this branch, in one place.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Each is an environment variable, PPCMAC_ and the name in the table.  The
 * card reads them all once, when it is realized.  Those marked "live" can
 * also be turned on and off in a running machine through the card's "trace"
 * property.  The sound chip, the CPU and r300_draw.c are built without the
 * card, so they read their own on first use.
 *
 * tests/r300/test_debug_switches.py checks the code and the table in
 * README.radeon-9700.md against this one.
 */
#ifndef HW_DISPLAY_PPC_MAC_GPU_SWITCHES_H
#define HW_DISPLAY_PPC_MAC_GPU_SWITCHES_H

/* X(name, meaning, what happens when it is not set, live) */
#define PPCMAC_SWITCHES(X) \
    X(FENCE_TRACE, "scratch register values the guest reads", "off", true) \
    X(POLL_TRACE, "registers the guest is polling", "off", true) \
    X(STALL_TRACE, "accesses before the guest stopped drawing", "off", true) \
    X(TEX_TRACE, "each texture and 2D pixel format, once", "off", true) \
    X(VP_TRACE, "vertex program inputs and results", "off", true) \
    X(YUV_TRACE, "contents of YUV textures", "off", true) \
    X(BLIT_LOG, "2D copies, to /tmp/gpu_blit_*", "off", true) \
    X(RATE, "frames and draws a second", "off", true) \
    X(PM4_DUMP, \
      "command buffers that did not parse: summary to the log, contents here", \
      "off", false) \
    X(RT_LOAD, \
      "0: copy colour buffers back to guest memory without loading them", \
      "on", false) \
    X(XLAT, \
      "old: translate card addresses by trying one table, then the other", \
      "by range", false) \
    X(SEQ_LOG, \
      "every 2D rectangle in order, to /tmp/gpu_seq.log", \
      "off", true) \
    X(TEXDUMP, "textures to files in /tmp/texdump", "off", true) \
    X(WINDOWS, \
      "the guest's windows as their copies show them (2: every copy)", \
      "off", true) \
    X(DEBUG_LOG, \
      "1: every register access, to /tmp/gpu_all_access.log (slow)", \
      "off", false) \
    X(DIAG, \
      "diagnostics, and 3D draws to /tmp/gpu_3d_draws.log", \
      "off", false) \
    X(SPOTLOG, "the first spot lights", "off", false) \
    X(TEXLOG, "each changed texture of the RV280", "off", false) \
    X(TRACETEX, \
      "fmt:w:h[:agp]: full state of draws sampling that texture", \
      "off", false) \
    X(TRAFFIC, \
      "how the guest reaches the card, once a second", \
      "off", false) \
    X(ZCHECK, "check the depth buffer", "off", false) \
    X(ZDEBUG, "show depth decisions in the picture", "off", false) \
    X(R300_DRAWLOG, "file: one line per draw, at most 200000", "off", false) \
    X(R300_DUMP, "path prefix: ring state and surfaces", "off", false) \
    X(R300_RINGDUMP, "file: the command ring", "off", false) \
    X(SCREAMER_DEBUG, "audio counters", "off", false) \
    X(WB_BE, \
      "write fences and ring pointer back big-endian", \
      "little-endian", true) \
    X(ASYNC_DRAW, "1: draw on a thread of its own", "off", false) \
    X(ASYNC_FENCE, "0: fences synchronous, 1: deferred", "hybrid", false) \
    X(CSQ, \
      "queue count the guest reads: busy or idle", \
      "busy once after work", false) \
    X(FENCE_WAIT_US, "how long a hybrid fence waits", "250", false) \
    X(NO_TILING, "1: ignore surface tiling", "tiling", false) \
    X(R200_DIRECT, \
      "0: do not draw directly to VRAM (RV280)", \
      "direct", false) \
    X(SPLIT, "0: do not split large batches (RV280)", "split", false) \
    X(VERIFY_FETCH, "1: check vertex fetches", "off", false) \
    X(VP, "0: put vertex programs aside", "on", false) \
    X(VP_MAP, "order of colour inputs: 0, 1 or 2", "2", false) \
    X(R300_CPU_VS, "run R300 vertex programs on the CPU", "GPU", false) \
    X(R300_SURFWATCH, "watch CPU access to a tiled surface", "off", false) \
    X(R300_SYNC, "no batching of draws", "batched", false) \
    X(SCREAMER_RING, "audio ring size in frames", "8192", false) \
    X(STRICT_FP, "1: all floating point in softfloat", "fast paths", false) \
    X(VMX_HOST, "0: AltiVec without the host's vector unit", "host", false)

#define PPCMAC_ID(id, meaning, unset, live) PPCMAC_##id,
typedef enum PPCMacSwitchId {
    PPCMAC_SWITCHES(PPCMAC_ID)
    PPCMAC_SWITCH_COUNT
} PPCMacSwitchId;
#undef PPCMAC_ID

typedef struct PPCMacGPUSwitch {
    const char *name;
    const char *meaning;
    const char *unset;
    bool live;
} PPCMacGPUSwitch;

#define PPCMAC_ROW(id, meaning, unset, live) \
    { "PPCMAC_" #id, meaning, unset, live },
static const PPCMacGPUSwitch ppc_mac_gpu_switches[] = {
    PPCMAC_SWITCHES(PPCMAC_ROW)
};
#undef PPCMAC_ROW

/* The values as read at realize; NULL: not set. */
extern const char *ppcmac_switch_value[PPCMAC_SWITCH_COUNT];

#define PPCMAC_SW(id) (ppcmac_switch_value[PPCMAC_##id])
#define PPCMAC_ON(id) (PPCMAC_SW(id) != NULL)

#endif
