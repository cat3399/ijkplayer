/*
 * Copyright (c) 2026 The ijkplayer contributors
 */

#include "ijk_amc_decode_governor.h"

#include <limits.h>
#include <math.h>
#include <stddef.h>

#define IJK_AMC_RATE_SCALE                      1000
#define IJK_AMC_FIRST_OUTPUT_STALL_US            2500000LL
#define IJK_AMC_RUNNING_OUTPUT_STALL_US          1500000LL
#define IJK_AMC_STALL_MIN_PENDING_INPUTS         3U
#define IJK_AMC_RECOVERY_KEYFRAME_WALL_LEEWAY    0.250

static double clamp_double(double value, double minimum, double maximum)
{
    if (value < minimum)
        return minimum;
    if (value > maximum)
        return maximum;
    return value;
}

static int rate_to_milli(double rate)
{
    if (!isfinite(rate) || rate <= 0.0)
        return 0;
    if (rate >= (double)INT_MAX / IJK_AMC_RATE_SCALE)
        return INT_MAX;
    return (int)llround(rate * IJK_AMC_RATE_SCALE);
}

static double milli_to_rate(int rate_milli)
{
    return rate_milli > 0
        ? (double)rate_milli / IJK_AMC_RATE_SCALE : 0.0;
}

static double playback_rate(const IJKAMCDecodeGovernor *governor)
{
    return governor
        ? milli_to_rate(atomic_load_explicit(
              &governor->playback_rate_milli,
              memory_order_relaxed))
        : 0.0;
}

static double required_rate(const IJKAMCDecodeGovernor *governor)
{
    double rate = playback_rate(governor);
    return governor && rate > 0.0 ? governor->source_rate * rate : 0.0;
}

static double set_target_rate(
    IJKAMCDecodeGovernor *governor,
    double target_rate)
{
    double required = required_rate(governor);
    double minimum;

    if (!(required > 0.0) || !isfinite(required))
        required = governor->source_rate;
    minimum = fmin(governor->minimum_rate, required);
    target_rate = clamp_double(target_rate, minimum, required);
    atomic_store_explicit(
        &governor->target_rate_milli,
        rate_to_milli(target_rate),
        memory_order_release);
    return target_rate;
}

static void publish_profile(IJKAMCDecodeGovernor *governor)
{
    atomic_store_explicit(
        &governor->profile_sustained_rate_milli,
        rate_to_milli(governor->capacity.sustained_rate),
        memory_order_release);
    atomic_store_explicit(
        &governor->profile_upper_bound_rate_milli,
        rate_to_milli(governor->capacity.upper_bound_rate),
        memory_order_release);
}

void ijk_amc_decode_governor_init(
    IJKAMCDecodeGovernor *governor,
    double source_rate,
    double requested_playback_rate,
    const IJKAMCDecodeProfile *profile)
{
    double required;
    double initial_target;

    if (!governor)
        return;
    *governor = (IJKAMCDecodeGovernor){0};
    governor->source_rate =
        isfinite(source_rate) && source_rate > 0.0 ? source_rate : 30.0;
    governor->minimum_rate =
        fmax(8.0, governor->source_rate * 0.40);
    if (!(requested_playback_rate > 0.0) ||
        !isfinite(requested_playback_rate)) {
        requested_playback_rate = 1.0;
    }

    atomic_init(
        &governor->playback_rate_milli,
        rate_to_milli(requested_playback_rate));
    atomic_init(&governor->target_rate_milli, 0);
    atomic_init(&governor->recovery_mode, 0);
    atomic_init(&governor->reset_sequence, 0);
    atomic_init(&governor->admitted_inputs, 0);
    atomic_init(&governor->dropped_inputs, 0);
    atomic_init(&governor->profile_sustained_rate_milli, 0);
    atomic_init(&governor->profile_upper_bound_rate_milli, 0);
    atomic_init(&governor->first_input_us, 0);
    atomic_init(&governor->last_input_us, 0);
    atomic_init(&governor->last_output_us, 0);
    atomic_init(&governor->inputs_since_output, 0);

    ijk_amc_capacity_estimator_init(
        &governor->capacity, governor->source_rate, profile);
    publish_profile(governor);
    required = required_rate(governor);
    initial_target = ijk_amc_capacity_estimator_initial_target(
        &governor->capacity, required);
    set_target_rate(governor, initial_target);
    governor->last_input_target_milli = atomic_load_explicit(
        &governor->target_rate_milli, memory_order_relaxed);
    governor->admission_phase = 1.0 - clamp_double(
        initial_target / required, 0.0, 1.0);
    ijk_amc_capacity_estimator_reset(
        &governor->capacity, 0, 0);
}

void ijk_amc_decode_governor_reset(IJKAMCDecodeGovernor *governor)
{
    if (!governor)
        return;
    governor->consecutive_input_drops = 0;
    governor->last_input_target_milli = atomic_load_explicit(
        &governor->target_rate_milli, memory_order_relaxed);
    governor->admission_phase = 0.0;
    atomic_store_explicit(
        &governor->recovery_mode, 0, memory_order_relaxed);
    atomic_store_explicit(
        &governor->first_input_us, 0, memory_order_relaxed);
    atomic_store_explicit(
        &governor->last_input_us, 0, memory_order_relaxed);
    atomic_store_explicit(
        &governor->last_output_us, 0, memory_order_relaxed);
    atomic_store_explicit(
        &governor->inputs_since_output, 0, memory_order_relaxed);
    ijk_amc_decode_governor_reset_estimator(governor);
}

void ijk_amc_decode_governor_reset_estimator(
    IJKAMCDecodeGovernor *governor)
{
    if (!governor)
        return;
    atomic_fetch_add_explicit(
        &governor->reset_sequence, 1, memory_order_release);
}

void ijk_amc_decode_governor_set_playback_rate(
    IJKAMCDecodeGovernor *governor,
    double requested_playback_rate)
{
    double required;
    double sustained;
    double target;
    int requested_rate_milli;

    if (!governor || !(requested_playback_rate > 0.0) ||
        !isfinite(requested_playback_rate)) {
        return;
    }
    requested_rate_milli = rate_to_milli(requested_playback_rate);
    if (requested_rate_milli == atomic_load_explicit(
            &governor->playback_rate_milli,
            memory_order_relaxed)) {
        return;
    }

    atomic_store_explicit(
        &governor->playback_rate_milli,
        requested_rate_milli,
        memory_order_release);
    required = required_rate(governor);
    sustained = milli_to_rate(atomic_load_explicit(
        &governor->profile_sustained_rate_milli,
        memory_order_acquire));
    target = sustained > 0.0
        ? fmin(required, sustained)
        : fmin(required, governor->source_rate);
    set_target_rate(governor, target);
    ijk_amc_decode_governor_reset_estimator(governor);
}

IJKAMCInputAction ijk_amc_decode_governor_plan_input(
    IJKAMCDecodeGovernor *governor,
    bool key_frame,
    bool disposable,
    double packet_pts,
    double master_clock)
{
    double target;
    double required;
    double keep_ratio;
    double recovery_leeway;
    unsigned int maximum_consecutive_drops;
    int target_milli;
    bool scheduled_admit;

    if (!governor)
        return IJK_AMC_INPUT_ADMIT;
    if (atomic_load_explicit(
            &governor->recovery_mode, memory_order_relaxed)) {
        recovery_leeway =
            IJK_AMC_RECOVERY_KEYFRAME_WALL_LEEWAY *
            fmax(1.0, playback_rate(governor));
        if (key_frame &&
            (!isfinite(packet_pts) || !isfinite(master_clock) ||
             packet_pts >= master_clock - recovery_leeway)) {
            atomic_store_explicit(
                &governor->recovery_mode, 0, memory_order_relaxed);
            governor->consecutive_input_drops = 0;
            return IJK_AMC_INPUT_FLUSH_AND_ADMIT;
        }
        atomic_fetch_add_explicit(
            &governor->dropped_inputs, 1, memory_order_relaxed);
        return IJK_AMC_INPUT_DROP_FOR_RECOVERY;
    }

    required = required_rate(governor);
    target_milli = atomic_load_explicit(
        &governor->target_rate_milli, memory_order_acquire);
    target = milli_to_rate(target_milli);
    if (!(required > 0.0) || target >= required - 0.001) {
        governor->consecutive_input_drops = 0;
        return IJK_AMC_INPUT_ADMIT;
    }

    keep_ratio = clamp_double(target / required, 0.01, 1.0);
    if (target_milli != governor->last_input_target_milli) {
        governor->admission_phase = 1.0 - keep_ratio;
        governor->consecutive_input_drops = 0;
        governor->last_input_target_milli = target_milli;
    }
    governor->admission_phase += keep_ratio;
    scheduled_admit = governor->admission_phase >= 1.0;
    if (scheduled_admit)
        governor->admission_phase -= 1.0;

    if (key_frame || !disposable) {
        if (!scheduled_admit)
            governor->admission_phase = 0.0;
        governor->consecutive_input_drops = 0;
        return IJK_AMC_INPUT_ADMIT;
    }
    if (scheduled_admit) {
        governor->consecutive_input_drops = 0;
        return IJK_AMC_INPUT_ADMIT;
    }

    maximum_consecutive_drops =
        (unsigned int)ceil(required / target) - 1U;
    if (maximum_consecutive_drops < 1U)
        maximum_consecutive_drops = 1U;
    if (maximum_consecutive_drops > 4U)
        maximum_consecutive_drops = 4U;
    if (governor->consecutive_input_drops >=
        maximum_consecutive_drops) {
        governor->admission_phase = 0.0;
        governor->consecutive_input_drops = 0;
        return IJK_AMC_INPUT_ADMIT;
    }

    governor->consecutive_input_drops++;
    atomic_fetch_add_explicit(
        &governor->dropped_inputs, 1, memory_order_relaxed);
    return IJK_AMC_INPUT_DROP_DISPOSABLE;
}

void ijk_amc_decode_governor_on_input_submitted(
    IJKAMCDecodeGovernor *governor,
    int64_t now_us)
{
    int64_t expected = 0;

    if (!governor || now_us <= 0)
        return;
    atomic_compare_exchange_strong_explicit(
        &governor->first_input_us,
        &expected,
        now_us,
        memory_order_relaxed,
        memory_order_relaxed);
    atomic_store_explicit(
        &governor->last_input_us, now_us, memory_order_relaxed);
    atomic_fetch_add_explicit(
        &governor->inputs_since_output, 1, memory_order_relaxed);
    atomic_fetch_add_explicit(
        &governor->admitted_inputs, 1, memory_order_relaxed);
}

void ijk_amc_decode_governor_on_decoder_output(
    IJKAMCDecodeGovernor *governor,
    int64_t now_us)
{
    if (!governor || now_us <= 0)
        return;
    atomic_store_explicit(
        &governor->last_output_us, now_us, memory_order_relaxed);
    atomic_store_explicit(
        &governor->inputs_since_output, 0, memory_order_relaxed);
}

bool ijk_amc_decode_governor_check_stall(
    IJKAMCDecodeGovernor *governor,
    int64_t now_us,
    bool suspended)
{
    int expected_recovery = 0;
    int64_t first_input;
    int64_t last_output;
    int64_t reference_time;
    int64_t timeout_us;
    unsigned int pending_inputs;

    if (!governor || suspended || now_us <= 0 ||
        atomic_load_explicit(
            &governor->recovery_mode, memory_order_relaxed)) {
        return false;
    }
    pending_inputs = atomic_load_explicit(
        &governor->inputs_since_output, memory_order_relaxed);
    if (pending_inputs < IJK_AMC_STALL_MIN_PENDING_INPUTS)
        return false;
    first_input = atomic_load_explicit(
        &governor->first_input_us, memory_order_relaxed);
    last_output = atomic_load_explicit(
        &governor->last_output_us, memory_order_relaxed);
    reference_time = last_output > 0 ? last_output : first_input;
    timeout_us = last_output > 0
        ? IJK_AMC_RUNNING_OUTPUT_STALL_US
        : IJK_AMC_FIRST_OUTPUT_STALL_US;
    if (reference_time <= 0 || now_us - reference_time <= timeout_us)
        return false;
    if (!atomic_compare_exchange_strong_explicit(
            &governor->recovery_mode,
            &expected_recovery,
            1,
            memory_order_acq_rel,
            memory_order_relaxed)) {
        return false;
    }
    ijk_amc_decode_governor_reset_estimator(governor);
    return true;
}

IJKAMCOutputAction ijk_amc_decode_governor_on_output(
    IJKAMCDecodeGovernor *governor,
    double output_pts,
    double master_clock,
    int64_t now_us,
    bool measurement_allowed,
    int64_t picture_queue_wait_us)
{
    IJKAMCOutputAction action = {0};
    double target;
    double required;
    double rate;
    unsigned int reset_sequence;
    uint64_t admitted_inputs;

    if (!governor || now_us <= 0)
        return action;
    reset_sequence = atomic_load_explicit(
        &governor->reset_sequence, memory_order_acquire);
    admitted_inputs = atomic_load_explicit(
        &governor->admitted_inputs, memory_order_relaxed);
    if (reset_sequence != governor->observed_reset_sequence) {
        governor->observed_reset_sequence = reset_sequence;
        ijk_amc_capacity_estimator_reset(
            &governor->capacity, now_us, admitted_inputs);
    }

    target = ijk_amc_decode_governor_get_target_rate(governor);
    required = required_rate(governor);
    rate = playback_rate(governor);
    action = ijk_amc_capacity_estimator_observe(
        &governor->capacity,
        target,
        required,
        rate,
        output_pts,
        master_clock,
        now_us,
        measurement_allowed,
        picture_queue_wait_us,
        admitted_inputs);
    if (action.target_changed)
        action.target_rate = set_target_rate(
            governor, action.target_rate);
    if (action.profile_changed)
        publish_profile(governor);
    return action;
}

double ijk_amc_decode_governor_get_target_rate(
    const IJKAMCDecodeGovernor *governor)
{
    return governor
        ? milli_to_rate(atomic_load_explicit(
              &governor->target_rate_milli, memory_order_acquire))
        : 0.0;
}

double ijk_amc_decode_governor_get_playback_rate(
    const IJKAMCDecodeGovernor *governor)
{
    return playback_rate(governor);
}

bool ijk_amc_decode_governor_recovery_pending(
    const IJKAMCDecodeGovernor *governor)
{
    return governor && atomic_load_explicit(
        &governor->recovery_mode, memory_order_relaxed) != 0;
}

void ijk_amc_decode_governor_get_profile(
    const IJKAMCDecodeGovernor *governor,
    IJKAMCDecodeProfile *profile)
{
    ijk_amc_capacity_estimator_get_profile(
        governor ? &governor->capacity : NULL, profile);
}
