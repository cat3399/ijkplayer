/*
 * Copyright (c) 2026 The ijkplayer contributors
 *
 * MediaCodec decoder-stage capacity estimation.  Surface scheduling and
 * ffplay presentation cadence are deliberately outside this module.
 */

#ifndef IJK_AMC_CAPACITY_ESTIMATOR_H
#define IJK_AMC_CAPACITY_ESTIMATOR_H

#include <stdbool.h>
#include <stdint.h>

#include "ijk_amc_decode_profile.h"

typedef enum IJKAMCCapacityAssessment {
    IJK_AMC_CAPACITY_NONE = 0,
    IJK_AMC_CAPACITY_WARMUP,
    IJK_AMC_CAPACITY_STABLE,
    IJK_AMC_CAPACITY_CONSTRAINED,
    IJK_AMC_CAPACITY_NEUTRAL,
    IJK_AMC_CAPACITY_OVERLOAD,
} IJKAMCCapacityAssessment;

typedef struct IJKAMCCapacityResult {
    IJKAMCCapacityAssessment assessment;
    bool target_changed;
    bool profile_changed;
    double target_rate;
    double admitted_rate;
    double decoder_rate;
    double measured_media_rate;
    double wall_lateness;
    double lateness_growth;
    double queue_wait_ratio;
} IJKAMCCapacityResult;

typedef struct IJKAMCCapacityEstimator {
    double source_rate;
    double minimum_rate;

    double sustained_rate;
    double fallback_rate;
    double upper_bound_rate;
    unsigned int sustained_observations;
    unsigned int upper_bound_observations;

    int64_t window_start_us;
    int64_t window_last_output_us;
    double window_first_pts;
    double window_last_pts;
    double window_first_lateness;
    double window_last_lateness;
    uint64_t window_admitted_inputs;
    uint64_t window_queue_wait_us;
    int64_t window_max_queue_wait_us;
    unsigned int window_outputs;

    unsigned int warmup_windows;
    unsigned int stable_windows;
    unsigned int overload_windows;
    unsigned int inconclusive_windows;
    unsigned int cooldown_windows;
    bool measurement_suspended;
    bool target_validated;
} IJKAMCCapacityEstimator;

void ijk_amc_capacity_estimator_init(
    IJKAMCCapacityEstimator *estimator,
    double source_rate,
    const IJKAMCDecodeProfile *profile);

void ijk_amc_capacity_estimator_reset(
    IJKAMCCapacityEstimator *estimator,
    int64_t now_us,
    uint64_t admitted_inputs);

double ijk_amc_capacity_estimator_initial_target(
    const IJKAMCCapacityEstimator *estimator,
    double required_rate);

IJKAMCCapacityResult ijk_amc_capacity_estimator_observe(
    IJKAMCCapacityEstimator *estimator,
    double target_rate,
    double required_rate,
    double playback_rate,
    double output_pts,
    double master_clock,
    int64_t now_us,
    bool measurement_allowed,
    int64_t picture_queue_wait_us,
    uint64_t admitted_inputs);

void ijk_amc_capacity_estimator_get_profile(
    const IJKAMCCapacityEstimator *estimator,
    IJKAMCDecodeProfile *profile);

#endif
