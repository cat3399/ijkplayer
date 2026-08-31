/*
 * Copyright (c) 2026 The ijkplayer contributors
 *
 * Adaptive MediaCodec decode controller.  Capacity estimation, frame
 * admission and codec-stall recovery share one lifecycle but have separate
 * state and signals: ordinary overload never requests a codec flush.
 */

#ifndef IJK_AMC_DECODE_GOVERNOR_H
#define IJK_AMC_DECODE_GOVERNOR_H

#include <stdbool.h>
#include <stdint.h>
#include <stdatomic.h>

#include "ijk_amc_decode_profile.h"
#include "ijk_video_telemetry.h"

typedef enum IJKAMCInputAction {
    IJK_AMC_INPUT_ADMIT = 0,
    IJK_AMC_INPUT_DROP_DISPOSABLE,
    IJK_AMC_INPUT_DROP_FOR_RECOVERY,
    IJK_AMC_INPUT_FLUSH_AND_ADMIT,
} IJKAMCInputAction;

typedef enum IJKAMCCapacityAssessment {
    IJK_AMC_CAPACITY_NONE = 0,
    IJK_AMC_CAPACITY_WARMUP,
    IJK_AMC_CAPACITY_STABLE,
    IJK_AMC_CAPACITY_NEUTRAL,
    IJK_AMC_CAPACITY_OVERLOAD,
} IJKAMCCapacityAssessment;

typedef struct IJKAMCOutputAction {
    bool drop;
    bool target_changed;
    bool profile_changed;
    IJKAMCCapacityAssessment assessment;
    double target_rate;
    double decoder_rate;
    double presentation_rate;
    double measured_media_rate;
    double presentation_interval_p95;
    double wall_lateness;
    double display_lateness;
    double late_drop_ratio;
} IJKAMCOutputAction;

/*
 * Input-thread fields are grouped before the output-thread estimator state.
 * Cross-thread values are atomics; neither the packet hot path nor the video
 * refresh thread takes the controller lifecycle mutex.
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
    atomic_int profile_fallback_rate_milli;
    atomic_int profile_failed_rate_milli;
    atomic_uint profile_sustained_observations;
    atomic_uint profile_failure_observations;

    _Atomic int64_t first_input_us;
    _Atomic int64_t last_input_us;
    _Atomic int64_t last_output_us;
    atomic_uint inputs_since_output;

    /* Input thread: evenly spaced admission, with no accumulated drop debt. */
    double admission_phase;
    unsigned int consecutive_input_drops;
    int last_input_target_milli;

    /* Output thread: proven bounds and rolling capacity window. */
    double sustained_rate;
    double fallback_rate;
    double failed_rate;
    unsigned int sustained_observations;
    unsigned int failure_observations;

    int64_t window_start_us;
    int64_t window_last_output_us;
    double window_first_pts;
    double window_last_pts;
    double window_first_lateness;
    double window_last_lateness;
    double window_max_lateness;
    unsigned int window_outputs;
    unsigned int window_admitted_inputs;
    unsigned int warmup_windows;
    unsigned int stable_windows;
    unsigned int overload_windows;
    unsigned int neutral_windows;
    unsigned int cooldown_windows;
    unsigned int observed_reset_sequence;
    uint64_t total_outputs;
    bool measurement_suspended;
    bool target_validated;
    IJKVideoPresentationSnapshot presentation_baseline;
} IJKAMCDecodeGovernor;

void ijk_amc_decode_governor_init(
    IJKAMCDecodeGovernor *governor,
    double source_rate,
    double playback_rate,
    const IJKAMCDecodeProfile *profile);

void ijk_amc_decode_governor_reset(
    IJKAMCDecodeGovernor *governor,
    int64_t now_us);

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
    bool queue_pressured,
    const IJKVideoPresentationTelemetry *presentation_telemetry);

double ijk_amc_decode_governor_get_target_rate(
    const IJKAMCDecodeGovernor *governor);

bool ijk_amc_decode_governor_recovery_pending(
    const IJKAMCDecodeGovernor *governor);

void ijk_amc_decode_governor_get_profile(
    const IJKAMCDecodeGovernor *governor,
    IJKAMCDecodeProfile *profile);

#endif
