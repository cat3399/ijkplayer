/*
 * Copyright (c) 2026 The ijkplayer contributors
 *
 * Deadline-based video frame release policy.  The controller is independent
 * of the decoder and renderer; a platform vout may opt into timestamped
 * release while every other renderer keeps the normal wait-and-display path.
 */

#ifndef IJK_VIDEO_FRAME_RELEASE_CONTROL_H
#define IJK_VIDEO_FRAME_RELEASE_CONTROL_H

#include <stdbool.h>
#include <stdint.h>

typedef enum IJKVideoFrameReleaseAction {
    IJK_VIDEO_FRAME_RELEASE_WAIT = 0,
    IJK_VIDEO_FRAME_RELEASE_NOW,
    IJK_VIDEO_FRAME_RELEASE_AT_TIME,
} IJKVideoFrameReleaseAction;

typedef struct IJKVideoFrameReleaseDecision {
    IJKVideoFrameReleaseAction action;
    int64_t render_time_ns;
    int64_t wait_us;
} IJKVideoFrameReleaseDecision;

typedef struct IJKVideoFrameReleaseControl {
    int serial;
    int64_t last_render_time_ns;
} IJKVideoFrameReleaseControl;

void ijk_video_frame_release_control_init(
    IJKVideoFrameReleaseControl *control);

void ijk_video_frame_release_control_reset(
    IJKVideoFrameReleaseControl *control,
    int serial);

/* now_us and deadline_us use av_gettime_relative's monotonic epoch. */
IJKVideoFrameReleaseDecision ijk_video_frame_release_control_plan(
    IJKVideoFrameReleaseControl *control,
    int serial,
    int64_t now_us,
    int64_t deadline_us,
    bool timed_release_supported);

#endif
