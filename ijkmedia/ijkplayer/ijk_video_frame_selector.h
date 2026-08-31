/*
 * Copyright (c) 2026 The ijkplayer contributors
 *
 * Codec-independent decoded-frame cadence selection.
 */

#ifndef IJK_VIDEO_FRAME_SELECTOR_H
#define IJK_VIDEO_FRAME_SELECTOR_H

#include <stdbool.h>

typedef struct IJKVideoFrameSelector {
    double phase;
    double last_pts;
    int serial;
    int target_rate_milli;
    int playback_rate_milli;
    unsigned int consecutive_drops;
} IJKVideoFrameSelector;

void ijk_video_frame_selector_init(IJKVideoFrameSelector *selector);

void ijk_video_frame_selector_reset(
    IJKVideoFrameSelector *selector,
    int serial);

/*
 * Returns true when a decoded frame may be discarded before it enters the
 * picture queue.  The decision uses media timestamps, so it works for AVC,
 * HEVC and every other decoder without knowledge of codec dependencies.
 */
bool ijk_video_frame_selector_should_drop(
    IJKVideoFrameSelector *selector,
    int serial,
    double output_pts,
    double source_rate,
    double target_rate,
    double playback_rate);

#endif
