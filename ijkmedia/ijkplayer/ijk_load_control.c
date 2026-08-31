/*
 * Copyright (c) 2026
 *
 * This file is part of ijkPlayer.
 *
 * ijkPlayer is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 */

#include "ijk_load_control.h"

#include <limits.h>
#include <math.h>

static double normalized_playback_rate(double playback_rate)
{
    return isfinite(playback_rate) && playback_rate > 0.0
               ? playback_rate
               : 1.0;
}

static int64_t media_duration_for_playout_ms(
    int playout_duration_ms, double playback_rate)
{
    double duration;

    if (playout_duration_ms <= 0)
        return 0;

    duration = playout_duration_ms *
               normalized_playback_rate(playback_rate);
    if (duration >= (double)INT64_MAX)
        return INT64_MAX;

    return (int64_t)(duration + 0.999999);
}

void ijk_load_control_init(IJKLoadControl *control)
{
    if (!control)
        return;

    control->config.buffer_for_playback_ms =
        IJK_LOAD_CONTROL_DEFAULT_BUFFER_FOR_PLAYBACK_MS;
    control->config.buffer_after_rebuffer_ms =
        IJK_LOAD_CONTROL_DEFAULT_BUFFER_AFTER_REBUFFER_MS;
    control->config.min_buffer_ms =
        IJK_LOAD_CONTROL_DEFAULT_MIN_BUFFER_MS;
    control->config.max_buffer_ms =
        IJK_LOAD_CONTROL_DEFAULT_MAX_BUFFER_MS;
    control->config.max_buffer_bytes =
        IJK_LOAD_CONTROL_DEFAULT_MAX_BUFFER_BYTES;
    control->config.fallback_buffer_bytes =
        IJK_LOAD_CONTROL_DEFAULT_FALLBACK_BUFFER_BYTES;
    control->config.fallback_min_packets =
        IJK_LOAD_CONTROL_DEFAULT_FALLBACK_MIN_PACKETS;
    control->is_loading = true;
}

void ijk_load_control_reset(IJKLoadControl *control)
{
    if (control)
        control->is_loading = true;
}

int64_t ijk_load_control_start_buffer_duration_ms(
    const IJKLoadControl *control,
    IJKLoadControlStartReason reason,
    double playback_rate)
{
    int threshold_ms;

    if (!control)
        return 0;

    threshold_ms = reason == IJK_LOAD_CONTROL_START_AFTER_REBUFFER
                       ? control->config.buffer_after_rebuffer_ms
                       : control->config.buffer_for_playback_ms;
    return media_duration_for_playout_ms(threshold_ms, playback_rate);
}

bool ijk_load_control_should_continue_loading(
    IJKLoadControl *control,
    int64_t buffered_duration_ms,
    int64_t buffered_bytes,
    bool fallback_packet_target_reached,
    double playback_rate)
{
    int64_t min_buffer_ms;
    int64_t max_buffer_ms;

    if (!control)
        return true;

    if (control->config.max_buffer_bytes >= 0 &&
        buffered_bytes >= control->config.max_buffer_bytes) {
        control->is_loading = false;
        return false;
    }

    if (buffered_duration_ms >= 0) {
        min_buffer_ms = media_duration_for_playout_ms(
            control->config.min_buffer_ms, playback_rate);
        max_buffer_ms = media_duration_for_playout_ms(
            control->config.max_buffer_ms, playback_rate);
        if (max_buffer_ms < min_buffer_ms)
            max_buffer_ms = min_buffer_ms;

        if (buffered_duration_ms < min_buffer_ms)
            control->is_loading = true;
        else if (buffered_duration_ms >= max_buffer_ms)
            control->is_loading = false;
        return control->is_loading;
    }

    if (fallback_packet_target_reached) {
        control->is_loading = false;
        return false;
    }

    control->is_loading = true;
    return true;
}

bool ijk_load_control_should_start_playback(
    const IJKLoadControl *control,
    int64_t buffered_duration_ms,
    int64_t buffered_bytes,
    IJKLoadControlStartReason reason,
    double playback_rate,
    bool end_of_input)
{
    int64_t required_duration_ms;

    if (!control)
        return true;
    if (end_of_input && buffered_bytes > 0)
        return true;

    required_duration_ms = ijk_load_control_start_buffer_duration_ms(
        control, reason, playback_rate);
    if (buffered_duration_ms >= 0)
        return buffered_duration_ms >= required_duration_ms;

    return control->config.fallback_buffer_bytes <= 0 ||
           buffered_bytes >= control->config.fallback_buffer_bytes;
}
