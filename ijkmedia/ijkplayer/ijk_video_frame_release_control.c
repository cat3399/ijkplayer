/*
 * Copyright (c) 2026 The ijkplayer contributors
 */

#include "ijk_video_frame_release_control.h"

#include <limits.h>

/*
 * Android recommends releasing only shortly before presentation.  Fifty
 * milliseconds covers one complete frame at 24 fps and lets MediaCodec queue
 * several 60/120 Hz frames without turning the codec into a long-term queue.
 */
#define IJK_VIDEO_MAX_TIMED_RELEASE_LEAD_US 50000LL

void ijk_video_frame_release_control_init(
    IJKVideoFrameReleaseControl *control)
{
    if (!control)
        return;
    *control = (IJKVideoFrameReleaseControl){
        .serial = -1,
    };
}

void ijk_video_frame_release_control_reset(
    IJKVideoFrameReleaseControl *control,
    int serial)
{
    if (!control)
        return;
    control->serial = serial;
    control->last_render_time_ns = 0;
}

IJKVideoFrameReleaseDecision ijk_video_frame_release_control_plan(
    IJKVideoFrameReleaseControl *control,
    int serial,
    int64_t now_us,
    int64_t deadline_us,
    bool timed_release_supported)
{
    IJKVideoFrameReleaseDecision decision = {
        .action = IJK_VIDEO_FRAME_RELEASE_NOW,
    };
    int64_t early_us;
    int64_t render_time_ns;

    if (!control || now_us <= 0 || deadline_us <= now_us)
        return decision;
    if (control->serial != serial)
        ijk_video_frame_release_control_reset(control, serial);

    early_us = deadline_us - now_us;
    if (!timed_release_supported) {
        decision.action = IJK_VIDEO_FRAME_RELEASE_WAIT;
        decision.wait_us = early_us;
        return decision;
    }
    if (early_us > IJK_VIDEO_MAX_TIMED_RELEASE_LEAD_US) {
        decision.action = IJK_VIDEO_FRAME_RELEASE_WAIT;
        decision.wait_us =
            early_us - IJK_VIDEO_MAX_TIMED_RELEASE_LEAD_US;
        return decision;
    }
    if (deadline_us > INT64_MAX / 1000)
        return decision;

    render_time_ns = deadline_us * 1000;
    if (render_time_ns <= control->last_render_time_ns) {
        if (control->last_render_time_ns == INT64_MAX)
            return decision;
        render_time_ns = control->last_render_time_ns + 1;
    }
    control->last_render_time_ns = render_time_ns;
    decision.action = IJK_VIDEO_FRAME_RELEASE_AT_TIME;
    decision.render_time_ns = render_time_ns;
    return decision;
}
