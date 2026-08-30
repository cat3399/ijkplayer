/*
 * Copyright (c) 2026 The ijkplayer contributors
 *
 * This file is part of ijkPlayer.
 *
 * ijkPlayer is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 */

#ifndef IJK_AMC_DECODE_GOVERNOR_H
#define IJK_AMC_DECODE_GOVERNOR_H

#include <stdbool.h>
#include <stdint.h>
#include <stdatomic.h>

typedef struct IJKAMCDecodeProfile {
    double stable_rate;
    double unstable_rate;
    unsigned int stable_observations;
} IJKAMCDecodeProfile;

typedef enum IJKAMCInputAction {
    IJK_AMC_INPUT_ADMIT = 0,
    IJK_AMC_INPUT_DROP_DISPOSABLE,
    IJK_AMC_INPUT_DROP_FOR_RECOVERY,
    IJK_AMC_INPUT_FLUSH_AND_ADMIT,
} IJKAMCInputAction;

typedef struct IJKAMCOutputAction {
    bool drop;
    bool target_changed;
    bool profile_changed;
    bool recovery_requested;
    double target_rate;
    double measured_media_rate;
    double wall_lateness;
} IJKAMCOutputAction;

/*
 * The input thread owns drop_credit and last_input_target_milli.  The output
 * thread owns the estimator window.  The few values shared between those
 * threads are integral atomics, so the packet hot path never takes a lock.
 */
typedef struct IJKAMCDecodeGovernor {
    double source_rate;
    double minimum_rate;
    double stable_rate;
    double unstable_rate;
    unsigned int stable_observations;

    atomic_int playback_rate_milli;
    atomic_int target_rate_milli;
    atomic_int recovery_mode;
    atomic_uint reset_sequence;
    atomic_uint admitted_inputs;
    atomic_uint dropped_inputs;
    atomic_int profile_stable_rate_milli;
    atomic_int profile_unstable_rate_milli;
    atomic_uint profile_stable_observations;

    double drop_credit;
    int last_input_target_milli;

    int64_t window_start_us;
    double window_first_pts;
    double window_last_pts;
    double window_first_lateness;
    double window_last_lateness;
    double window_max_lateness;
    unsigned int window_outputs;
    unsigned int warmup_windows;
    unsigned int consecutive_stable_windows;
    unsigned int consecutive_overload_windows;
    unsigned int observed_reset_sequence;
    uint64_t total_outputs;
} IJKAMCDecodeGovernor;

void ijk_amc_decode_governor_init(
    IJKAMCDecodeGovernor *governor,
    double source_rate,
    double playback_rate,
    const IJKAMCDecodeProfile *profile);

void ijk_amc_decode_governor_reset(
    IJKAMCDecodeGovernor *governor,
    int64_t now_us);

/* Reset only output-owned measurements; safe from the output thread. */
void ijk_amc_decode_governor_reset_estimator(
    IJKAMCDecodeGovernor *governor);

void ijk_amc_decode_governor_set_playback_rate(
    IJKAMCDecodeGovernor *governor,
    double playback_rate);

IJKAMCInputAction ijk_amc_decode_governor_plan_input(
    IJKAMCDecodeGovernor *governor,
    bool key_frame,
    bool disposable,
    double packet_pts,
    double master_clock);

void ijk_amc_decode_governor_on_input_submitted(
    IJKAMCDecodeGovernor *governor);

IJKAMCOutputAction ijk_amc_decode_governor_on_output(
    IJKAMCDecodeGovernor *governor,
    double output_pts,
    double master_clock,
    int64_t now_us,
    bool queue_pressured);

double ijk_amc_decode_governor_get_target_rate(
    const IJKAMCDecodeGovernor *governor);

bool ijk_amc_decode_governor_recovery_pending(
    const IJKAMCDecodeGovernor *governor);

void ijk_amc_decode_governor_get_profile(
    const IJKAMCDecodeGovernor *governor,
    IJKAMCDecodeProfile *profile);

#endif
