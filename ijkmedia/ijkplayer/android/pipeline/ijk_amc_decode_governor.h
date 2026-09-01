/*
 * Copyright (c) 2026 The ijkplayer contributors
 *
 * MediaCodec admission and health coordinator.  Decoder capacity estimation
 * is composed as a separate stage; decoded-frame cadence belongs to the
 * codec-independent video frame selector.
 */

#ifndef IJK_AMC_DECODE_GOVERNOR_H
#define IJK_AMC_DECODE_GOVERNOR_H

#include <stdbool.h>
#include <stdint.h>
#include <stdatomic.h>

#include "ijk_amc_capacity_estimator.h"

typedef enum IJKAMCInputAction {
    IJK_AMC_INPUT_ADMIT = 0,
    IJK_AMC_INPUT_DROP_DISPOSABLE,
    IJK_AMC_INPUT_DROP_FOR_RECOVERY,
    IJK_AMC_INPUT_FLUSH_AND_ADMIT,
} IJKAMCInputAction;

typedef IJKAMCCapacityResult IJKAMCOutputAction;

/*
 * Input-thread fields are atomics or input-thread-owned.  The capacity
 * estimator is output-thread-owned and is quiesced by the pipeline lifecycle
 * before it is reconstructed or persisted.
 */
typedef struct IJKAMCDecodeGovernor {
    double source_rate;
    double minimum_rate;

    atomic_int playback_rate_milli;
    atomic_int target_rate_milli;
    atomic_int recovery_mode;
    atomic_uint reset_sequence;
    atomic_uint admitted_inputs;
    atomic_uint dropped_inputs;

    atomic_int profile_sustained_rate_milli;
    atomic_int profile_upper_bound_rate_milli;

    _Atomic int64_t first_input_us;
    _Atomic int64_t last_input_us;
    _Atomic int64_t last_output_us;
    atomic_uint inputs_since_output;

    double admission_phase;
    unsigned int consecutive_input_drops;
    int last_input_target_milli;

    IJKAMCCapacityEstimator capacity;
    unsigned int observed_reset_sequence;
} IJKAMCDecodeGovernor;

void ijk_amc_decode_governor_init(
    IJKAMCDecodeGovernor *governor,
    double source_rate,
    double playback_rate,
    const IJKAMCDecodeProfile *profile);

void ijk_amc_decode_governor_reset(IJKAMCDecodeGovernor *governor);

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
    IJKAMCDecodeGovernor *governor,
    int64_t now_us);

void ijk_amc_decode_governor_on_decoder_output(
    IJKAMCDecodeGovernor *governor,
    int64_t now_us);

bool ijk_amc_decode_governor_check_stall(
    IJKAMCDecodeGovernor *governor,
    int64_t now_us,
    bool suspended);

IJKAMCOutputAction ijk_amc_decode_governor_on_output(
    IJKAMCDecodeGovernor *governor,
    double output_pts,
    double master_clock,
    int64_t now_us,
    bool measurement_allowed,
    int64_t picture_queue_wait_us);

double ijk_amc_decode_governor_get_target_rate(
    const IJKAMCDecodeGovernor *governor);

double ijk_amc_decode_governor_get_playback_rate(
    const IJKAMCDecodeGovernor *governor);

bool ijk_amc_decode_governor_recovery_pending(
    const IJKAMCDecodeGovernor *governor);

void ijk_amc_decode_governor_get_profile(
    const IJKAMCDecodeGovernor *governor,
    IJKAMCDecodeProfile *profile);

#endif
