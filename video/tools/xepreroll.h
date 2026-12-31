// SPDX-License-Identifier: BSD-2-Clause
// Synthetic seek preroll followed by two gaps, including the IVF key at 15.
// The tag travels through VideoToolbox as the caller's sourceFrameRefCon.
#ifndef XE_PREROLL_H
#define XE_PREROLL_H
#include <VideoToolbox/VideoToolbox.h>

static char hiddenPicture;
static int hiddenCount;

static VTDecodeFrameFlags prerollFlags(int sample)
{
    if (sample == 9) return kVTDecodeFrame_DoNotOutputFrame | kVTDecodeFrame_1xRealTimePlayback;
    if (sample < 5 || (sample >= 14 && sample < 17)) return kVTDecodeFrame_DoNotOutputFrame;
    return 0;
}
#endif
