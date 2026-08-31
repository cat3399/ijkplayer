/*
 * Copyright (c) 2026 The ijkplayer contributors
 */

#include "ijk_video_frame_selector.h"

#include <limits.h>
#include <math.h>

#define IJK_VIDEO_RATE_SCALE 1000
#define IJK_VIDEO_CADENCE_DISCONTINUITY_SECONDS 1.0
#define IJK_VIDEO_CADENCE_EPSILON 0.000001

static int rate_to_milli(double rate)
{
    if (!isfinite(rate) || rate <= 0.0)
        return 0;
    if (rate >= (double)INT_MAX / IJK_VIDEO_RATE_SCALE)
        return INT_MAX;
    return (int)llround(rate * IJK_VIDEO_RATE_SCALE);
}

void ijk_video_frame_selector_init(IJKVideoFrameSelector *selector)
{
    if (!selector)
        return;
    *selector = (IJKVideoFrameSelector){
        .last_pts = NAN,
        .serial = -1,
    };
}

void ijk_video_frame_selector_reset(
    IJKVideoFrameSelector *selector,
    int serial)
{
    if (!selector)
        return;
    selector->phase = 0.0;
    selector->last_pts = NAN;
    selector->serial = serial;
    selector->target_rate_milli = 0;
    selector->playback_rate_milli = 0;
    selector->consecutive_drops = 0;
}

bool ijk_video_frame_selector_should_drop(
    IJKVideoFrameSelector *selector,
    int serial,
    double output_pts,
    double source_rate,
    double target_rate,
    double playback_rate)
{
    double required_rate;
    double delta;
    double credit;
    double keep_ratio;
    unsigned int maximum_consecutive_drops;
    int target_rate_milli;
    int playback_rate_milli;

    if (!selector || !isfinite(output_pts) ||
        !(source_rate > 0.0) || !(target_rate > 0.0) ||
        !(playback_rate > 0.0)) {
        return false;
    }

    required_rate = source_rate * playback_rate;
    if (!isfinite(required_rate) ||
        target_rate >= required_rate - 0.001) {
        ijk_video_frame_selector_reset(selector, serial);
        return false;
    }

    target_rate_milli = rate_to_milli(target_rate);
    playback_rate_milli = rate_to_milli(playback_rate);
    if (selector->serial != serial ||
        selector->target_rate_milli != target_rate_milli ||
        selector->playback_rate_milli != playback_rate_milli ||
        !isfinite(selector->last_pts)) {
        ijk_video_frame_selector_reset(selector, serial);
        selector->last_pts = output_pts;
        selector->target_rate_milli = target_rate_milli;
        selector->playback_rate_milli = playback_rate_milli;
        return false;
    }

    delta = output_pts - selector->last_pts;
    selector->last_pts = output_pts;
    if (!(delta > 0.0) ||
        delta > IJK_VIDEO_CADENCE_DISCONTINUITY_SECONDS) {
        selector->phase = 0.0;
        selector->consecutive_drops = 0;
        return false;
    }

    credit = delta * target_rate / playback_rate;
    selector->phase += credit;
    if (selector->phase + IJK_VIDEO_CADENCE_EPSILON >= 1.0) {
        if (selector->phase < 1.0)
            selector->phase = 0.0;
        else
            selector->phase -= floor(selector->phase);
        selector->consecutive_drops = 0;
        return false;
    }

    keep_ratio = target_rate / required_rate;
    maximum_consecutive_drops =
        keep_ratio > 0.0 ? (unsigned int)ceil(1.0 / keep_ratio) - 1U : 1U;
    if (maximum_consecutive_drops < 1U)
        maximum_consecutive_drops = 1U;
    if (maximum_consecutive_drops > 4U)
        maximum_consecutive_drops = 4U;
    if (selector->consecutive_drops >= maximum_consecutive_drops) {
        selector->phase = 0.0;
        selector->consecutive_drops = 0;
        return false;
    }

    selector->consecutive_drops++;
    return true;
}
