/*
 * Copyright (c) 2026 The ijkplayer contributors
 */

#include "ijk_amc_capacity_estimator.h"

#include <math.h>

#define IJK_AMC_WINDOW_US                      2000000LL
#define IJK_AMC_OUTPUT_GAP_RESET_US            (IJK_AMC_WINDOW_US * 2)
#define IJK_AMC_SPARSE_WINDOW_US               (IJK_AMC_WINDOW_US * 2)
#define IJK_AMC_MIN_OUTPUTS_PER_WINDOW         8U
#define IJK_AMC_WARMUP_WINDOWS                 1U
#define IJK_AMC_CONFIRM_WINDOWS                3U
#define IJK_AMC_OVERLOAD_WINDOWS               2U
#define IJK_AMC_FAILURE_COOLDOWN_WINDOWS       1U
#define IJK_AMC_INCONCLUSIVE_PROBE_WINDOWS     3U

#define IJK_AMC_STABLE_DECODER_RATIO           0.95
#define IJK_AMC_STABLE_MEDIA_RATIO             0.97
#define IJK_AMC_OVERLOAD_DECODER_RATIO         0.75
#define IJK_AMC_OVERLOAD_MEDIA_RATIO           0.90
#define IJK_AMC_STABLE_LATENESS_SECONDS        0.120
#define IJK_AMC_OVERLOAD_LATENESS_SECONDS      0.250
#define IJK_AMC_HARD_LATENESS_SECONDS          0.500
#define IJK_AMC_STABLE_GROWTH_SECONDS          0.035
#define IJK_AMC_OVERLOAD_GROWTH_SECONDS        0.080
#define IJK_AMC_HARD_GROWTH_SECONDS            0.180

/* Any material wait here is downstream backpressure, not decoder evidence. */
#define IJK_AMC_QUEUE_WAIT_RATIO_LIMIT         0.005
#define IJK_AMC_QUEUE_WAIT_EVENT_LIMIT_US      5000LL

static uint64_t counter_delta(uint64_t current, uint64_t baseline)
{
    return current >= baseline ? current - baseline : 0;
}

static double probe_step(const IJKAMCCapacityEstimator *estimator)
{
    return fmax(1.0, estimator->source_rate * 0.20);
}

static void reset_window(
    IJKAMCCapacityEstimator *estimator,
    int64_t now_us,
    uint64_t admitted_inputs)
{
    estimator->window_start_us = now_us;
    estimator->window_last_output_us = 0;
    estimator->window_first_pts = NAN;
    estimator->window_last_pts = NAN;
    estimator->window_first_lateness = NAN;
    estimator->window_last_lateness = NAN;
    estimator->window_admitted_inputs = admitted_inputs;
    estimator->window_queue_wait_us = 0;
    estimator->window_max_queue_wait_us = 0;
    estimator->window_outputs = 0;
}

static void reset_measurement(
    IJKAMCCapacityEstimator *estimator,
    int64_t now_us,
    uint64_t admitted_inputs)
{
    estimator->warmup_windows = 0;
    estimator->stable_windows = 0;
    estimator->overload_windows = 0;
    estimator->inconclusive_windows = 0;
    estimator->cooldown_windows = 0;
    estimator->target_validated = false;
    reset_window(estimator, now_us, admitted_inputs);
}

void ijk_amc_capacity_estimator_init(
    IJKAMCCapacityEstimator *estimator,
    double source_rate,
    const IJKAMCDecodeProfile *profile)
{
    if (!estimator)
        return;
    *estimator = (IJKAMCCapacityEstimator){0};
    estimator->source_rate =
        isfinite(source_rate) && source_rate > 0.0 ? source_rate : 30.0;
    estimator->minimum_rate =
        fmax(8.0, estimator->source_rate * 0.40);

    if (profile && isfinite(profile->sustained_rate) &&
        profile->sustained_rate >= estimator->minimum_rate &&
        profile->sustained_observations > 0) {
        estimator->sustained_rate = profile->sustained_rate;
        estimator->sustained_observations =
            profile->sustained_observations;
        if (isfinite(profile->fallback_rate) &&
            profile->fallback_rate >= estimator->minimum_rate &&
            profile->fallback_rate <= estimator->sustained_rate) {
            estimator->fallback_rate = profile->fallback_rate;
        }
        if (isfinite(profile->upper_bound_rate) &&
            profile->upper_bound_rate > estimator->sustained_rate &&
            profile->upper_bound_observations > 0) {
            estimator->upper_bound_rate = profile->upper_bound_rate;
            estimator->upper_bound_observations =
                profile->upper_bound_observations;
        }
    }
    estimator->measurement_suspended = true;
    reset_window(estimator, 0, 0);
}

void ijk_amc_capacity_estimator_reset(
    IJKAMCCapacityEstimator *estimator,
    int64_t now_us,
    uint64_t admitted_inputs)
{
    if (!estimator)
        return;
    estimator->measurement_suspended = true;
    reset_measurement(estimator, now_us, admitted_inputs);
}

double ijk_amc_capacity_estimator_initial_target(
    const IJKAMCCapacityEstimator *estimator,
    double required_rate)
{
    double target;

    if (!estimator)
        return required_rate;
    if (!(required_rate > 0.0) || !isfinite(required_rate))
        required_rate = estimator->source_rate;
    target = estimator->sustained_rate > 0.0
        ? estimator->sustained_rate : estimator->source_rate;
    return fmin(required_rate, fmax(target, estimator->minimum_rate));
}

static void observe_output(
    IJKAMCCapacityEstimator *estimator,
    double output_pts,
    double wall_lateness,
    int64_t now_us,
    int64_t queue_wait_us)
{
    if (!isfinite(estimator->window_first_pts)) {
        estimator->window_first_pts = output_pts;
        estimator->window_first_lateness = wall_lateness;
    }
    estimator->window_last_pts = output_pts;
    estimator->window_last_lateness = wall_lateness;
    estimator->window_last_output_us = now_us;
    estimator->window_outputs++;
    if (queue_wait_us > 0) {
        estimator->window_queue_wait_us += (uint64_t)queue_wait_us;
        if (queue_wait_us > estimator->window_max_queue_wait_us)
            estimator->window_max_queue_wait_us = queue_wait_us;
    }
}

static double choose_probe_target(
    const IJKAMCCapacityEstimator *estimator,
    double target,
    double required_rate)
{
    if (target >= required_rate - 0.001 ||
        estimator->upper_bound_rate > 0.0) {
        return target;
    }
    return fmin(required_rate, target + probe_step(estimator));
}

static void confirm_target(
    IJKAMCCapacityEstimator *estimator,
    double target,
    IJKAMCCapacityResult *result)
{
    bool changed = false;

    if (!(estimator->sustained_rate > 0.0) ||
        target > estimator->sustained_rate + 0.001) {
        if (estimator->sustained_rate >= estimator->minimum_rate)
            estimator->fallback_rate = estimator->sustained_rate;
        estimator->sustained_rate = target;
        changed = true;
    }
    if (target >= estimator->sustained_rate - 0.001) {
        estimator->sustained_observations++;
        changed = true;
    }
    estimator->target_validated = true;
    result->profile_changed = changed;
}

static void apply_failure(
    IJKAMCCapacityEstimator *estimator,
    double target,
    double required_rate,
    double tested_rate,
    IJKAMCCapacityResult *result)
{
    double rollback = target;
    double workload_margin =
        fmax(1.0, estimator->source_rate * 0.02);
    bool evidence_changed = false;
    bool target_at_proven_limit =
        estimator->sustained_rate > 0.0 &&
        fabs(target - estimator->sustained_rate) <= 0.001;
    bool workload_exceeds_target =
        tested_rate > target + workload_margin;

    if (!isfinite(tested_rate) || tested_rate < target)
        tested_rate = target;
    if (estimator->sustained_rate > 0.0 &&
        target > estimator->sustained_rate + 0.001) {
        rollback = fmin(required_rate, estimator->sustained_rate);
    } else if (target_at_proven_limit && !workload_exceeds_target) {
        estimator->sustained_rate =
            estimator->fallback_rate >= estimator->minimum_rate
                ? estimator->fallback_rate
                : fmax(estimator->minimum_rate,
                       target - probe_step(estimator));
        estimator->fallback_rate = 0.0;
        estimator->sustained_observations = 1;
        rollback = fmin(required_rate, estimator->sustained_rate);
        evidence_changed = true;
    } else if (!(estimator->sustained_rate > 0.0)) {
        rollback = fmax(
            estimator->minimum_rate,
            target - probe_step(estimator));
    }

    if (tested_rate > estimator->sustained_rate + 0.001 &&
        (!(estimator->upper_bound_rate > 0.0) ||
         tested_rate < estimator->upper_bound_rate - 0.001)) {
        estimator->upper_bound_rate = tested_rate;
        evidence_changed = true;
    }
    if (evidence_changed) {
        estimator->upper_bound_observations++;
        result->profile_changed = true;
    }
    if (rollback < target - 0.001) {
        result->target_changed = true;
        result->target_rate = rollback;
    }
    estimator->target_validated =
        estimator->sustained_rate > 0.0 &&
        result->target_rate <= estimator->sustained_rate + 0.001;
    estimator->stable_windows = 0;
    estimator->overload_windows = 0;
    estimator->inconclusive_windows = 0;
    estimator->cooldown_windows =
        IJK_AMC_FAILURE_COOLDOWN_WINDOWS;
}

/*
 * Downstream pressure makes a probe inconclusive: it cannot prove decoder
 * overload, but it also must not leave the governor parked above the last
 * proven rate forever. Close that monotonic probe at its first unconfirmed
 * level and retain the level as an upper boundary for this profile.
 */
static void close_inconclusive_probe(
    IJKAMCCapacityEstimator *estimator,
    double target,
    double required_rate,
    IJKAMCCapacityResult *result)
{
    double rollback;

    if (!(estimator->sustained_rate > 0.0) ||
        target <= estimator->sustained_rate + 0.001 ||
        estimator->inconclusive_windows <
            IJK_AMC_INCONCLUSIVE_PROBE_WINDOWS) {
        return;
    }

    rollback = fmin(required_rate, estimator->sustained_rate);
    if (!(estimator->upper_bound_rate > 0.0) ||
        target < estimator->upper_bound_rate - 0.001) {
        estimator->upper_bound_rate = target;
        estimator->upper_bound_observations++;
        result->profile_changed = true;
    }
    if (rollback < target - 0.001) {
        result->target_rate = rollback;
        result->target_changed = true;
    }
    estimator->target_validated = true;
    estimator->stable_windows = 0;
    estimator->overload_windows = 0;
    estimator->inconclusive_windows = 0;
    estimator->cooldown_windows =
        IJK_AMC_FAILURE_COOLDOWN_WINDOWS;
}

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
    uint64_t admitted_inputs)
{
    IJKAMCCapacityResult result = {
        .target_rate = target_rate,
    };
    double window_seconds;
    double media_rate = 0.0;
    double lateness_growth;
    bool workload_ready;
    bool stable;
    bool overloaded;
    bool hard_overload;
    bool queue_constrained;

    if (!estimator || now_us <= 0 || !(target_rate > 0.0) ||
        !(required_rate > 0.0) || !(playback_rate > 0.0)) {
        return result;
    }
    if (!measurement_allowed || !isfinite(output_pts)) {
        if (!estimator->measurement_suspended) {
            estimator->measurement_suspended = true;
            reset_measurement(estimator, now_us, admitted_inputs);
        }
        return result;
    }
    if (estimator->measurement_suspended) {
        estimator->measurement_suspended = false;
        reset_measurement(estimator, now_us, admitted_inputs);
    }
    if (estimator->window_start_us <= 0 ||
        now_us < estimator->window_start_us ||
        (estimator->window_last_output_us > 0 &&
         now_us - estimator->window_last_output_us >
             IJK_AMC_OUTPUT_GAP_RESET_US)) {
        reset_measurement(estimator, now_us, admitted_inputs);
    }

    result.wall_lateness = isfinite(master_clock)
        ? (master_clock - output_pts) / playback_rate : 0.0;
    observe_output(
        estimator,
        output_pts,
        result.wall_lateness,
        now_us,
        picture_queue_wait_us);

    if (now_us - estimator->window_start_us < IJK_AMC_WINDOW_US ||
        (estimator->window_outputs < IJK_AMC_MIN_OUTPUTS_PER_WINDOW &&
         now_us - estimator->window_start_us < IJK_AMC_SPARSE_WINDOW_US)) {
        return result;
    }

    window_seconds =
        (double)(now_us - estimator->window_start_us) / 1000000.0;
    result.admitted_rate = counter_delta(
        admitted_inputs,
        estimator->window_admitted_inputs) / window_seconds;
    result.decoder_rate = estimator->window_outputs / window_seconds;
    if (estimator->window_last_pts >= estimator->window_first_pts) {
        media_rate =
            (estimator->window_last_pts - estimator->window_first_pts) /
            window_seconds;
    }
    result.measured_media_rate = media_rate;
    lateness_growth =
        estimator->window_last_lateness -
        estimator->window_first_lateness;
    result.lateness_growth = lateness_growth;
    result.queue_wait_ratio =
        fmin(1.0, estimator->window_queue_wait_us /
                  (window_seconds * 1000000.0));

    if (estimator->warmup_windows < IJK_AMC_WARMUP_WINDOWS) {
        estimator->warmup_windows++;
        result.assessment = IJK_AMC_CAPACITY_WARMUP;
        reset_window(estimator, now_us, admitted_inputs);
        return result;
    }
    queue_constrained =
        result.queue_wait_ratio > IJK_AMC_QUEUE_WAIT_RATIO_LIMIT ||
        estimator->window_max_queue_wait_us >
            IJK_AMC_QUEUE_WAIT_EVENT_LIMIT_US;

    workload_ready =
        result.admitted_rate >= target_rate * 0.95;
    stable =
        workload_ready &&
        result.decoder_rate >=
            target_rate * IJK_AMC_STABLE_DECODER_RATIO &&
        media_rate >= playback_rate * IJK_AMC_STABLE_MEDIA_RATIO &&
        result.wall_lateness <= IJK_AMC_STABLE_LATENESS_SECONDS &&
        lateness_growth <= IJK_AMC_STABLE_GROWTH_SECONDS;
    overloaded =
        workload_ready &&
        (result.decoder_rate <
             target_rate * IJK_AMC_OVERLOAD_DECODER_RATIO ||
         media_rate < playback_rate * IJK_AMC_OVERLOAD_MEDIA_RATIO ||
         result.wall_lateness > IJK_AMC_OVERLOAD_LATENESS_SECONDS ||
         lateness_growth > IJK_AMC_OVERLOAD_GROWTH_SECONDS);
    hard_overload =
        workload_ready &&
        (result.decoder_rate < target_rate * 0.50 ||
         result.wall_lateness > IJK_AMC_HARD_LATENESS_SECONDS ||
         lateness_growth > IJK_AMC_HARD_GROWTH_SECONDS);

    if (stable) {
        double next_target;

        result.assessment = IJK_AMC_CAPACITY_STABLE;
        estimator->overload_windows = 0;
        estimator->inconclusive_windows = 0;
        if (estimator->cooldown_windows > 0) {
            estimator->cooldown_windows--;
            estimator->stable_windows = 0;
        } else if (!estimator->target_validated) {
            estimator->stable_windows++;
            if (estimator->stable_windows >= IJK_AMC_CONFIRM_WINDOWS) {
                confirm_target(estimator, target_rate, &result);
                estimator->stable_windows = 0;
                next_target = choose_probe_target(
                    estimator, target_rate, required_rate);
                if (next_target > target_rate + 0.25) {
                    result.target_rate = next_target;
                    result.target_changed = true;
                    estimator->target_validated = false;
                }
            }
        }
    } else if (queue_constrained) {
        /*
         * Backpressure can hide decoder headroom but cannot invalidate a
         * target that the decoder has already achieved in this window.
         */
        result.assessment = IJK_AMC_CAPACITY_CONSTRAINED;
        estimator->stable_windows = 0;
        estimator->overload_windows = 0;
        estimator->inconclusive_windows++;
        close_inconclusive_probe(
            estimator, target_rate, required_rate, &result);
    } else if (overloaded) {
        result.assessment = IJK_AMC_CAPACITY_OVERLOAD;
        estimator->stable_windows = 0;
        estimator->inconclusive_windows = 0;
        estimator->overload_windows++;
        if (hard_overload ||
            estimator->overload_windows >= IJK_AMC_OVERLOAD_WINDOWS) {
            apply_failure(
                estimator,
                target_rate,
                required_rate,
                fmax(target_rate, result.admitted_rate),
                &result);
        }
    } else {
        result.assessment = IJK_AMC_CAPACITY_NEUTRAL;
        estimator->stable_windows = 0;
        if (estimator->overload_windows > 0)
            estimator->overload_windows--;
        estimator->inconclusive_windows++;
        close_inconclusive_probe(
            estimator, target_rate, required_rate, &result);
    }

    reset_window(estimator, now_us, admitted_inputs);
    return result;
}

void ijk_amc_capacity_estimator_get_profile(
    const IJKAMCCapacityEstimator *estimator,
    IJKAMCDecodeProfile *profile)
{
    if (!profile)
        return;
    *profile = (IJKAMCDecodeProfile){0};
    if (!estimator)
        return;
    profile->sustained_rate = estimator->sustained_rate;
    profile->fallback_rate = estimator->fallback_rate;
    profile->upper_bound_rate = estimator->upper_bound_rate;
    profile->sustained_observations =
        estimator->sustained_observations;
    profile->upper_bound_observations =
        estimator->upper_bound_observations;
}
