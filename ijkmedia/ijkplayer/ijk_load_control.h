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

#ifndef IJK_LOAD_CONTROL_H
#define IJK_LOAD_CONTROL_H

#include <stdbool.h>
#include <stdint.h>

#define IJK_LOAD_CONTROL_DEFAULT_BUFFER_FOR_PLAYBACK_MS             100
#define IJK_LOAD_CONTROL_DEFAULT_BUFFER_AFTER_REBUFFER_MS           1000
#define IJK_LOAD_CONTROL_DEFAULT_MIN_BUFFER_MS                      5000
#define IJK_LOAD_CONTROL_DEFAULT_MAX_BUFFER_MS                      15000
#define IJK_LOAD_CONTROL_DEFAULT_MAX_BUFFER_BYTES                   (64 * 1024 * 1024)
#define IJK_LOAD_CONTROL_MAX_BUFFER_BYTES                           (256 * 1024 * 1024)
#define IJK_LOAD_CONTROL_MAX_BUFFER_DURATION_MS                     (120 * 1000)
#define IJK_LOAD_CONTROL_DEFAULT_FALLBACK_BUFFER_BYTES              (256 * 1024)
#define IJK_LOAD_CONTROL_DEFAULT_FALLBACK_MIN_PACKETS               50000
#define IJK_LOAD_CONTROL_MIN_FALLBACK_MIN_PACKETS                   2
#define IJK_LOAD_CONTROL_MAX_FALLBACK_MIN_PACKETS                   50000

typedef enum IJKLoadControlStartReason {
    IJK_LOAD_CONTROL_START_INITIAL_OR_SEEK,
    IJK_LOAD_CONTROL_START_AFTER_REBUFFER,
} IJKLoadControlStartReason;

typedef struct IJKLoadControlConfig {
    int buffer_for_playback_ms;
    int buffer_after_rebuffer_ms;
    int min_buffer_ms;
    int max_buffer_ms;
    int max_buffer_bytes;
    int fallback_buffer_bytes;
    int fallback_min_packets;
} IJKLoadControlConfig;

typedef struct IJKLoadControl {
    IJKLoadControlConfig config;
    bool is_loading;
} IJKLoadControl;

void ijk_load_control_init(IJKLoadControl *control);
void ijk_load_control_reset(IJKLoadControl *control);

int64_t ijk_load_control_start_buffer_duration_ms(
    const IJKLoadControl *control,
    IJKLoadControlStartReason reason,
    double playback_rate);

bool ijk_load_control_should_continue_loading(
    IJKLoadControl *control,
    int64_t buffered_duration_ms,
    int64_t buffered_bytes,
    bool fallback_packet_target_reached,
    double playback_rate);

bool ijk_load_control_should_start_playback(
    const IJKLoadControl *control,
    int64_t buffered_duration_ms,
    int64_t buffered_bytes,
    IJKLoadControlStartReason reason,
    double playback_rate,
    bool end_of_input);

#endif
