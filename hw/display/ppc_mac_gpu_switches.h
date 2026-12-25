/*
 * ati-radeon-9700: every debug switch, in one place.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Each is an environment variable.  Those marked "live" can also be turned
 * on and off in a running machine through the card's "trace" property; the
 * others are read once, so set them before QEMU starts.
 *
 * tests/r300/test_debug_switches.py checks this table against the getenv()
 * calls and against the list in README.radeon-9700.md.
 */
#ifndef HW_DISPLAY_PPC_MAC_GPU_SWITCHES_H
#define HW_DISPLAY_PPC_MAC_GPU_SWITCHES_H

typedef struct PPCMacGPUSwitch {
    const char *name;
    const char *meaning;
    const char *unset;          /* what happens when it is not set */
    bool live;
} PPCMacGPUSwitch;

static const PPCMacGPUSwitch ppc_mac_gpu_switches[] = {
    /* Logs.  "live" ones can be switched from the monitor. */
    { "POWEREMU_FENCE_TRACE", "scratch register values the guest reads", "off",
     true },
    { "POWEREMU_POLL_TRACE", "registers the guest is polling", "off", true },
    { "POWEREMU_STALL_TRACE", "accesses before the guest stopped drawing",
     "off", true },
    { "POWEREMU_TEX_TRACE", "each texture and 2D pixel format, once", "off",
     true },
    { "POWEREMU_VP_TRACE", "vertex program inputs and results", "off", true },
    { "POWEREMU_YUV_TRACE", "contents of YUV textures", "off", true },
    { "PPCGPU_BLIT_LOG", "2D copies, to /tmp/gpu_blit_*", "off", true },
    { "PPCGPU_RATE", "frames and draws a second", "off", true },
    { "PPCGPU_PM4_DUMP",
     "command buffers that did not parse: summary to the log, contents here",
     "off", false },
    { "PPCGPU_RT_LOAD",
     "0: copy colour buffers back to guest memory without loading them",
     "on", false },
    { "PPCGPU_XLAT",
     "old: translate card addresses by trying one table, then the other",
     "by range", false },
    { "PPCGPU_SEQ_LOG", "every 2D rectangle in order, to /tmp/gpu_seq.log",
     "off", true },
    { "PPCGPU_TEXDUMP", "textures to files in /tmp/texdump", "off", true },
    { "PPCGPU_WINDOWS",
     "the guest's windows as their copies show them (2: every copy)", "off",
         true },
    { "PPCGPU_DEBUG_LOG",
     "1: every register access, to /tmp/gpu_all_access.log (slow)", "off",
         false },
    { "PPCGPU_DIAG", "diagnostics, and 3D draws to /tmp/gpu_3d_draws.log",
     "off", false },
    { "PPCGPU_SPOTLOG", "the first spot lights", "off", false },
    { "PPCGPU_TEXLOG", "each changed texture of the RV280", "off", false },
    { "PPCGPU_TRACETEX",
     "fmt:w:h[:agp]: full state of draws sampling that texture", "off", false },
    { "PPCGPU_TRAFFIC", "how the guest reaches the card, once a second", "off",
     false },
    { "PPCGPU_ZCHECK", "check the depth buffer", "off", false },
    { "PPCGPU_ZDEBUG", "show depth decisions in the picture", "off", false },
    { "R300_DRAWLOG", "file: one line per draw, at most 200000", "off", false },
    { "R300_DUMP", "path prefix: ring state and surfaces", "off", false },
    { "R300_RINGDUMP", "file: the command ring", "off", false },
    { "SCREAMER_DEBUG", "audio counters", "off", false },

    /* Behaviour, for comparing one way with another. */
    { "POWEREMU_WB_BE", "write fences and ring pointer back big-endian",
     "little-endian", true },
    { "PPCGPU_ASYNC_DRAW", "1: draw on a thread of its own", "off", false },
    { "PPCGPU_ASYNC_FENCE", "0: fences synchronous, 1: deferred", "hybrid",
     false },
    { "PPCGPU_CSQ", "queue count the guest reads: busy or idle",
     "busy once after work", false },
    { "PPCGPU_FENCE_WAIT_US", "how long a hybrid fence waits", "250", false },
    { "PPCGPU_NO_TILING", "1: ignore surface tiling", "tiling", false },
    { "PPCGPU_R200_DIRECT", "0: do not draw directly to VRAM (RV280)", "direct",
     false },
    { "PPCGPU_SPLIT", "0: do not split large batches (RV280)", "split", false },
    { "PPCGPU_VERIFY_FETCH", "1: check vertex fetches", "off", false },
    { "PPCGPU_VP", "0: put vertex programs aside", "on", false },
    { "PPCGPU_VP_MAP", "order of colour inputs: 0, 1 or 2", "2", false },
    { "R300_CPU_VS", "run R300 vertex programs on the CPU", "GPU", false },
    { "R300_SURFWATCH", "watch CPU access to a tiled surface", "off", false },
    { "R300_SYNC", "no batching of draws", "batched", false },
    { "SCREAMER_RING", "audio ring size in frames", "8192", false },
    { "PPC_STRICT_FP", "1: all floating point in softfloat", "fast paths",
     false },
    { "PPC_VMX_HOST", "0: AltiVec without the host's vector unit", "host",
     false },
};

#endif
