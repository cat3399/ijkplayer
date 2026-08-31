/*
 * Copyright (c) 2026 The ijkplayer contributors
 *
 * Presentation-driven adaptive admission control for Android MediaCodec.
 */

#include "ijk_amc_decode_governor.h"

#include <limits.h>
#include <math.h>
#include <stddef.h>

#define IJK_AMC_RATE_SCALE                       1000
#define IJK_AMC_WINDOW_US                        2000000LL
#define IJK_AMC_OUTPUT_GAP_RESET_US              (IJK_AMC_WINDOW_US * 2)
#define IJK_AMC_SPARSE_WINDOW_US                 (IJK_AMC_WINDOW_US * 2)
#define IJK_AMC_MIN_OUTPUTS_PER_WINDOW           8U
#define IJK_AMC_WARMUP_WINDOWS                   1U
#define IJK_AMC_CONFIRM_WINDOWS                  3U
#define IJK_AMC_OVERLOAD_WINDOWS                 2U
#define IJK_AMC_NEUTRAL_CANDIDATE_WINDOWS        3U
#define IJK_AMC_FAILURE_COOLDOWN_WINDOWS         1U

#define IJK_AMC_STABLE_DECODER_RATIO             0.88
#define IJK_AMC_STABLE_PRESENTATION_RATIO        0.88
#define IJK_AMC_STABLE_MEDIA_RATIO               0.97
#define IJK_AMC_OVERLOAD_DECODER_RATIO           0.75
#define IJK_AMC_OVERLOAD_PRESENTATION_RATIO      0.72
#define IJK_AMC_OVERLOAD_MEDIA_RATIO             0.90
#define IJK_AMC_HARD_OVERLOAD_OUTPUT_RATIO       0.50

#define IJK_AMC_STABLE_LATENESS_SECONDS          0.120
#define IJK_AMC_OVERLOAD_LATENESS_SECONDS        0.250
#define IJK_AMC_HARD_OVERLOAD_LATENESS_SECONDS   0.500
#define IJK_AMC_STABLE_GROWTH_SECONDS            0.035
#define IJK_AMC_OVERLOAD_GROWTH_SECONDS          0.080
#define IJK_AMC_HARD_OVERLOAD_GROWTH_SECONDS     0.180
#define IJK_AMC_STABLE_LATE_DROP_RATIO           0.08
#define IJK_AMC_OVERLOAD_LATE_DROP_RATIO         0.20

#define IJK_AMC_FIRST_OUTPUT_STALL_US             2500000LL
#define IJK_AMC_RUNNING_OUTPUT_STALL_US           1500000LL
#define IJK_AMC_STALL_MIN_PENDING_INPUTS          3U
#define IJK_AMC_RECOVERY_KEYFRAME_WALL_LEEWAY     0.250
#define IJK_AMC_MIN_PROBE_DELTA                   0.25

static double clamp_double(double value, double minimum, double maximum)
{
    if (value < minimum)
        return minimum;
    if (value > maximum)
        return maximum;
    return value;
}

static uint64_t counter_delta(uint64_t current, uint64_t baseline)
{
    return current >= baseline ? current - baseline : 0;
}

static int rate_to_milli(double rate)
{
    if (!isfinite(rate) || rate <= 0.0)
        return 0;
    if (rate >= (double)INT32_MAX / IJK_AMC_RATE_SCALE)
        return INT32_MAX;
    return (int)llround(rate * IJK_AMC_RATE_SCALE);
}

static double milli_to_rate(int rate_milli)
{
    return rate_milli > 0
               ? (double)rate_milli / IJK_AMC_RATE_SCALE
               : 0.0;
}

static double playback_rate(const IJKAMCDecodeGovernor *governor)
{
    return milli_to_rate(atomic_load_explicit(
        &governor->playback_rate_milli, memory_order_relaxed));
}

static double required_rate(const IJKAMCDecodeGovernor *governor)
{
    return governor->source_rate * playback_rate(governor);
}

static double probe_step(const IJKAMCDecodeGovernor *governor)
{
    return fmax(1.0, governor->source_rate * 0.10);
}

static void set_target_rate(
    IJKAMCDecodeGovernor *governor, double target_rate)
{
    double required = required_rate(governor);

    if (!(required > 0.0))
        required = governor->source_rate;
    target_rate = clamp_double(
        target_rate, governor->minimum_rate, required);
    atomic_store_explicit(
        &governor->target_rate_milli,
        rate_to_milli(target_rate),
        memory_order_relaxed);
}

static void publish_profile(IJKAMCDecodeGovernor *governor)
{
    atomic_store_explicit(
        &governor->profile_sustained_rate_milli,
        rate_to_milli(governor->sustained_rate),
        memory_order_release);
    atomic_store_explicit(
        &governor->profile_fallback_rate_milli,
        rate_to_milli(governor->fallback_rate),
        memory_order_release);
    atomic_store_explicit(
        &governor->profile_failed_rate_milli,
        rate_to_milli(governor->failed_rate),
        memory_order_release);
    atomic_store_explicit(
        &governor->profile_sustained_observations,
        governor->sustained_observations,
        memory_order_release);
    atomic_store_explicit(
        &governor->profile_failure_observations,
        governor->failure_observations,
        memory_order_release);
}

static void reset_window(
    IJKAMCDecodeGovernor *governor,
    int64_t now_us,
    const IJKVideoPresentationTelemetry *presentation_telemetry)
{
    governor->window_start_us = now_us;
    governor->window_last_output_us = 0;
    governor->window_first_pts = NAN;
    governor->window_last_pts = NAN;
    governor->window_first_lateness = NAN;
    governor->window_last_lateness = NAN;
    governor->window_max_lateness = 0.0;
    governor->window_outputs = 0;
    governor->window_admitted_inputs = atomic_load_explicit(
        &governor->admitted_inputs, memory_order_relaxed);
    ijk_video_telemetry_snapshot(
        presentation_telemetry, &governor->presentation_baseline);
}

static void reset_estimator_state(
    IJKAMCDecodeGovernor *governor,
    int64_t now_us,
    const IJKVideoPresentationTelemetry *presentation_telemetry)
{
    governor->warmup_windows = 0;
    governor->stable_windows = 0;
    governor->overload_windows = 0;
    governor->neutral_windows = 0;
    governor->cooldown_windows = 0;
    governor->target_validated = false;
    governor->total_outputs = 0;
    reset_window(governor, now_us, presentation_telemetry);
}

void ijk_amc_decode_governor_init(
    IJKAMCDecodeGovernor *governor,
    double source_rate,
    double requested_playback_rate,
    const IJKAMCDecodeProfile *profile)
{
    double initial_rate;
    double required;

    if (!governor)
        return;

    *governor = (IJKAMCDecodeGovernor){0};
    governor->source_rate =
        isfinite(source_rate) && source_rate > 0.0 ? source_rate : 30.0;
    governor->minimum_rate = fmax(8.0, governor->source_rate * 0.40);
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
    atomic_init(&governor->profile_fallback_rate_milli, 0);
    atomic_init(&governor->profile_failed_rate_milli, 0);
    atomic_init(&governor->profile_sustained_observations, 0);
    atomic_init(&governor->profile_failure_observations, 0);
    atomic_init(&governor->first_input_us, 0);
    atomic_init(&governor->last_input_us, 0);
    atomic_init(&governor->last_output_us, 0);
    atomic_init(&governor->inputs_since_output, 0);

    if (profile &&
        isfinite(profile->sustained_rate) &&
        profile->sustained_rate >= governor->minimum_rate &&
        profile->sustained_observations > 0) {
        governor->sustained_rate = profile->sustained_rate;
        governor->sustained_observations =
            profile->sustained_observations;
        if (isfinite(profile->fallback_rate) &&
            profile->fallback_rate >= governor->minimum_rate &&
            profile->fallback_rate <= governor->sustained_rate) {
            governor->fallback_rate = profile->fallback_rate;
        }
        if (isfinite(profile->failed_rate) &&
            profile->failed_rate > governor->sustained_rate &&
            profile->failure_observations > 0) {
            governor->failed_rate = profile->failed_rate;
            governor->failure_observations =
                profile->failure_observations;
        }
    }
    publish_profile(governor);

    required = required_rate(governor);
    initial_rate = governor->sustained_rate > 0.0
                       ? fmin(required, governor->sustained_rate)
                       : fmin(required, governor->source_rate);
    set_target_rate(governor, initial_rate);
    governor->last_input_target_milli = atomic_load_explicit(
        &governor->target_rate_milli, memory_order_relaxed);
    {
        double ratio = initial_rate / required;
        governor->admission_phase = 1.0 - clamp_double(ratio, 0.0, 1.0);
    }
    governor->measurement_suspended = true;
    reset_window(governor, 0, NULL);
}

void ijk_amc_decode_governor_reset(
    IJKAMCDecodeGovernor *governor,
    int64_t now_us)
{
    (void)now_us;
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
    double target;
    double sustained;

    if (!governor || !(requested_playback_rate > 0.0) ||
        !isfinite(requested_playback_rate)) {
        return;
    }

    atomic_store_explicit(
        &governor->playback_rate_milli,
        rate_to_milli(requested_playback_rate),
        memory_order_relaxed);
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
        &governor->target_rate_milli, memory_order_relaxed);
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
        /* A forced admission consumes the current cadence slot.  We never
         * carry drop debt forward into a later cluster of disposable AUs. */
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

static void observe_output(
    IJKAMCDecodeGovernor *governor,
    double output_pts,
    double wall_lateness,
    int64_t now_us)
{
    if (!isfinite(governor->window_first_pts)) {
        governor->window_first_pts = output_pts;
        governor->window_first_lateness = wall_lateness;
    }
    governor->window_last_pts = output_pts;
    governor->window_last_lateness = wall_lateness;
    governor->window_max_lateness =
        fmax(governor->window_max_lateness, wall_lateness);
    governor->window_last_output_us = now_us;
    governor->window_outputs++;
    governor->total_outputs++;
}

static double choose_probe_target(
    const IJKAMCDecodeGovernor *governor,
    double target,
    double required)
{
    if (target >= required - 0.001)
        return target;

    /* A confirmed failure terminates discovery for this profile.  Keep the
     * last proven sustained rate instead of repeatedly approaching the same
     * decoder cliff from below. */
    if (governor->failed_rate > 0.0)
        return target;

    return fmin(required, target + probe_step(governor));
}

static void confirm_target(
    IJKAMCDecodeGovernor *governor,
    double target,
    IJKAMCOutputAction *action)
{
    bool changed = false;

    if (!(governor->sustained_rate > 0.0) ||
        target > governor->sustained_rate + 0.001) {
        if (governor->sustained_rate >= governor->minimum_rate)
            governor->fallback_rate = governor->sustained_rate;
        governor->sustained_rate = target;
        changed = true;
    }
    if (target >= governor->sustained_rate - 0.001) {
        governor->sustained_observations++;
        changed = true;
    }
    if (changed) {
        publish_profile(governor);
        action->profile_changed = true;
    }
    governor->target_validated = true;
}

static void apply_capacity_failure(
    IJKAMCDecodeGovernor *governor,
    double target,
    double required,
    double tested_rate,
    IJKAMCOutputAction *action)
{
    double rollback = target;
    double workload_margin =
        fmax(1.0, governor->source_rate * 0.02);
    bool evidence_changed = false;
    bool target_at_proven_limit;
    bool workload_exceeds_target;

    if (!isfinite(tested_rate) || tested_rate < target)
        tested_rate = target;
    target_at_proven_limit =
        governor->sustained_rate > 0.0 &&
        target >= governor->sustained_rate - 0.001 &&
        target <= governor->sustained_rate + 0.001;
    workload_exceeds_target =
        tested_rate > target + workload_margin;

    if (governor->sustained_rate > 0.0 &&
        target > governor->sustained_rate + 0.001) {
        /* A probe above the proven bound failed. */
        rollback = fmin(required, governor->sustained_rate);
    } else if (target_at_proven_limit && !workload_exceeds_target) {
        /* Only demote a proven bound when that bound itself was tested.  If
         * codec dependencies forced substantially more input than requested,
         * the failure belongs to that actual workload, not to the target. */
        governor->sustained_rate =
            governor->fallback_rate >= governor->minimum_rate
                ? governor->fallback_rate
                : 0.0;
        governor->fallback_rate = 0.0;
        governor->sustained_observations =
            governor->sustained_rate > 0.0 ? 1U : 0U;
        evidence_changed = true;
        rollback = governor->sustained_rate > 0.0
                       ? fmin(required, governor->sustained_rate)
                       : fmax(
                             governor->minimum_rate,
                             target - probe_step(governor));
    } else if (!(governor->sustained_rate > 0.0)) {
        /* No bound has been proven yet.  Retreat locally and validate the
         * lower candidate before anything becomes persistent capability. */
        rollback = fmax(
            governor->minimum_rate,
            target - probe_step(governor));
    }

    if (tested_rate > governor->sustained_rate + 0.001 &&
        (!(governor->failed_rate > 0.0) ||
         tested_rate < governor->failed_rate - 0.001)) {
        governor->failed_rate = tested_rate;
        evidence_changed = true;
    }
    if (evidence_changed) {
        governor->failure_observations++;
        publish_profile(governor);
        if (governor->sustained_rate > 0.0 &&
            governor->sustained_observations > 0 &&
            (!(governor->failed_rate > 0.0) ||
             governor->failed_rate > governor->sustained_rate)) {
            action->profile_changed = true;
        }
    }

    if (rollback < target - 0.001) {
        set_target_rate(governor, rollback);
        action->target_changed = true;
        action->target_rate =
            ijk_amc_decode_governor_get_target_rate(governor);
    }
    governor->target_validated =
        governor->sustained_rate > 0.0 &&
        action->target_rate <= governor->sustained_rate + 0.001;
    governor->stable_windows = 0;
    governor->overload_windows = 0;
    governor->neutral_windows = 0;
    governor->cooldown_windows = IJK_AMC_FAILURE_COOLDOWN_WINDOWS;
}

IJKAMCOutputAction ijk_amc_decode_governor_on_output(
    IJKAMCDecodeGovernor *governor,
    double output_pts,
    double master_clock,
    int64_t now_us,
    bool measurement_allowed,
    bool queue_pressured,
    const IJKVideoPresentationTelemetry *presentation_telemetry)
{
    IJKAMCOutputAction action = {0};
    IJKVideoPresentationSnapshot presentation;
    double rate;
    double target;
    double required;
    double wall_lateness = 0.0;
    double display_lateness = 0.0;
    double admitted_rate;
    double window_seconds;
    double media_rate = 0.0;
    double decoder_rate;
    double presentation_rate;
    double presentation_age = INFINITY;
    double p95_interval;
    double lateness_growth;
    double stable_interval_limit;
    double overload_interval_limit;
    double late_drop_ratio;
    uint64_t presented_frames;
    uint64_t presentation_intervals;
    uint64_t late_drops;
    bool presentation_ready;
    bool stable;
    bool overloaded;
    bool hard_overload;

    if (!governor || now_us <= 0)
        return action;
    ijk_amc_decode_governor_on_decoder_output(governor, now_us);
    target = ijk_amc_decode_governor_get_target_rate(governor);
    action.target_rate = target;

    {
        unsigned int reset_sequence = atomic_load_explicit(
            &governor->reset_sequence, memory_order_acquire);
        if (reset_sequence != governor->observed_reset_sequence) {
            governor->observed_reset_sequence = reset_sequence;
            reset_estimator_state(
                governor, now_us, presentation_telemetry);
        }
    }

    if (!measurement_allowed) {
        if (!governor->measurement_suspended) {
            governor->measurement_suspended = true;
            reset_estimator_state(
                governor, now_us, presentation_telemetry);
        }
        return action;
    }
    if (!isfinite(output_pts))
        return action;
    if (governor->measurement_suspended) {
        governor->measurement_suspended = false;
        reset_estimator_state(governor, now_us, presentation_telemetry);
    }

    rate = playback_rate(governor);
    if (!(rate > 0.0))
        rate = 1.0;
    if (isfinite(master_clock))
        wall_lateness = (master_clock - output_pts) / rate;
    action.wall_lateness = wall_lateness;

    if (governor->window_start_us <= 0 ||
        now_us < governor->window_start_us ||
        (governor->window_last_output_us > 0 &&
         now_us - governor->window_last_output_us >
             IJK_AMC_OUTPUT_GAP_RESET_US)) {
        reset_estimator_state(
            governor, now_us, presentation_telemetry);
    }
    observe_output(governor, output_pts, wall_lateness, now_us);

    if (governor->total_outputs > 1) {
        double normal_threshold = fmax(0.050, 1.5 / target);
        double pressured_threshold = fmax(0.030, 1.0 / target);

        action.drop = wall_lateness >
            (queue_pressured ? pressured_threshold : normal_threshold);
    }

    if (now_us - governor->window_start_us < IJK_AMC_WINDOW_US ||
        (governor->window_outputs < IJK_AMC_MIN_OUTPUTS_PER_WINDOW &&
         now_us - governor->window_start_us < IJK_AMC_SPARSE_WINDOW_US)) {
        return action;
    }

    window_seconds =
        (double)(now_us - governor->window_start_us) / 1000000.0;
    admitted_rate = counter_delta(
        atomic_load_explicit(
            &governor->admitted_inputs, memory_order_relaxed),
        governor->window_admitted_inputs) / window_seconds;
    decoder_rate = governor->window_outputs / window_seconds;
    if (governor->window_last_pts >= governor->window_first_pts) {
        media_rate =
            (governor->window_last_pts - governor->window_first_pts) /
            window_seconds;
    }
    lateness_growth =
        governor->window_last_lateness -
        governor->window_first_lateness;

    ijk_video_telemetry_snapshot(
        presentation_telemetry, &presentation);
    presented_frames = counter_delta(
        presentation.presented_frames,
        governor->presentation_baseline.presented_frames);
    presentation_intervals = counter_delta(
        presentation.presentation_intervals,
        governor->presentation_baseline.presentation_intervals);
    late_drops = counter_delta(
        presentation.late_drops,
        governor->presentation_baseline.late_drops);
    presentation_rate = presented_frames / window_seconds;
    p95_interval = ijk_video_telemetry_interval_percentile(
        &presentation,
        &governor->presentation_baseline,
        0.95);
    if (presentation.last_presented_wall_us > 0 &&
        now_us >= presentation.last_presented_wall_us) {
        presentation_age =
            (double)(now_us - presentation.last_presented_wall_us) /
            1000000.0;
    }
    if (isfinite(master_clock) &&
        presentation.last_presented_pts_us != INT64_MIN) {
        display_lateness =
            (master_clock -
             (double)presentation.last_presented_pts_us / 1000000.0) /
            rate;
    }
    late_drop_ratio = presented_frames + late_drops > 0
                          ? (double)late_drops /
                                (double)(presented_frames + late_drops)
                          : 0.0;
    presentation_ready =
        presented_frames >= IJK_AMC_MIN_OUTPUTS_PER_WINDOW &&
        presentation_intervals >= 4;

    action.decoder_rate = decoder_rate;
    action.presentation_rate = presentation_rate;
    action.measured_media_rate = media_rate;
    action.presentation_interval_p95 = p95_interval;
    action.display_lateness = display_lateness;
    action.late_drop_ratio = late_drop_ratio;
    required = required_rate(governor);

    if (governor->warmup_windows < IJK_AMC_WARMUP_WINDOWS) {
        governor->warmup_windows++;
        action.assessment = IJK_AMC_CAPACITY_WARMUP;
        reset_window(governor, now_us, presentation_telemetry);
        return action;
    }

    stable_interval_limit = fmax(0.045, 1.75 / target);
    overload_interval_limit = fmax(0.080, 3.0 / target);
    stable =
        presentation_ready &&
        decoder_rate >= target * IJK_AMC_STABLE_DECODER_RATIO &&
        presentation_rate >=
            target * IJK_AMC_STABLE_PRESENTATION_RATIO &&
        media_rate >= rate * IJK_AMC_STABLE_MEDIA_RATIO &&
        display_lateness <= IJK_AMC_STABLE_LATENESS_SECONDS &&
        lateness_growth <= IJK_AMC_STABLE_GROWTH_SECONDS &&
        p95_interval <= stable_interval_limit &&
        late_drop_ratio <= IJK_AMC_STABLE_LATE_DROP_RATIO &&
        presentation_age <= fmax(0.120, 3.0 / target);
    overloaded =
        !presentation_ready ||
        decoder_rate < target * IJK_AMC_OVERLOAD_DECODER_RATIO ||
        presentation_rate <
            target * IJK_AMC_OVERLOAD_PRESENTATION_RATIO ||
        media_rate < rate * IJK_AMC_OVERLOAD_MEDIA_RATIO ||
        display_lateness > IJK_AMC_OVERLOAD_LATENESS_SECONDS ||
        lateness_growth > IJK_AMC_OVERLOAD_GROWTH_SECONDS ||
        p95_interval > overload_interval_limit ||
        late_drop_ratio > IJK_AMC_OVERLOAD_LATE_DROP_RATIO ||
        presentation_age > fmax(0.300, 6.0 / target);
    hard_overload =
        presentation_rate <
            target * IJK_AMC_HARD_OVERLOAD_OUTPUT_RATIO ||
        display_lateness > IJK_AMC_HARD_OVERLOAD_LATENESS_SECONDS ||
        lateness_growth > IJK_AMC_HARD_OVERLOAD_GROWTH_SECONDS ||
        presentation_age > 0.500;

    if (stable) {
        double next_target;

        action.assessment = IJK_AMC_CAPACITY_STABLE;
        governor->overload_windows = 0;
        governor->neutral_windows = 0;
        if (governor->cooldown_windows > 0) {
            governor->cooldown_windows--;
            governor->stable_windows = 0;
        } else if (!governor->target_validated) {
            governor->stable_windows++;
            if (governor->stable_windows >= IJK_AMC_CONFIRM_WINDOWS) {
                confirm_target(governor, target, &action);
                governor->stable_windows = 0;
                next_target = choose_probe_target(
                    governor, target, required);
                if (next_target > target + IJK_AMC_MIN_PROBE_DELTA) {
                    set_target_rate(governor, next_target);
                    governor->target_validated = false;
                    action.target_changed = true;
                    action.target_rate = next_target;
                }
            }
        }
    } else if (overloaded) {
        action.assessment = IJK_AMC_CAPACITY_OVERLOAD;
        governor->stable_windows = 0;
        governor->neutral_windows = 0;
        governor->overload_windows++;
        if (hard_overload ||
            governor->overload_windows >= IJK_AMC_OVERLOAD_WINDOWS) {
            apply_capacity_failure(
                governor,
                target,
                required,
                fmax(target, admitted_rate),
                &action);
        }
    } else {
        action.assessment = IJK_AMC_CAPACITY_NEUTRAL;
        governor->stable_windows = 0;
        if (governor->overload_windows > 0)
            governor->overload_windows--;
        governor->neutral_windows++;
        if (!governor->target_validated &&
            governor->neutral_windows >=
                IJK_AMC_NEUTRAL_CANDIDATE_WINDOWS) {
            action.assessment = IJK_AMC_CAPACITY_OVERLOAD;
            apply_capacity_failure(
                governor,
                target,
                required,
                fmax(target, admitted_rate),
                &action);
        }
    }

    reset_window(governor, now_us, presentation_telemetry);
    return action;
}

double ijk_amc_decode_governor_get_target_rate(
    const IJKAMCDecodeGovernor *governor)
{
    if (!governor)
        return 0.0;
    return milli_to_rate(atomic_load_explicit(
        &governor->target_rate_milli, memory_order_relaxed));
}

bool ijk_amc_decode_governor_recovery_pending(
    const IJKAMCDecodeGovernor *governor)
{
    return governor &&
           atomic_load_explicit(
               &governor->recovery_mode, memory_order_relaxed) != 0;
}

void ijk_amc_decode_governor_get_profile(
    const IJKAMCDecodeGovernor *governor,
    IJKAMCDecodeProfile *profile)
{
    if (!profile)
        return;
    *profile = (IJKAMCDecodeProfile){0};
    if (!governor)
        return;

    profile->sustained_rate = milli_to_rate(atomic_load_explicit(
        &governor->profile_sustained_rate_milli,
        memory_order_acquire));
    profile->fallback_rate = milli_to_rate(atomic_load_explicit(
        &governor->profile_fallback_rate_milli,
        memory_order_acquire));
    profile->failed_rate = milli_to_rate(atomic_load_explicit(
        &governor->profile_failed_rate_milli,
        memory_order_acquire));
    profile->sustained_observations = atomic_load_explicit(
        &governor->profile_sustained_observations,
        memory_order_acquire);
    profile->failure_observations = atomic_load_explicit(
        &governor->profile_failure_observations,
        memory_order_acquire);
}
