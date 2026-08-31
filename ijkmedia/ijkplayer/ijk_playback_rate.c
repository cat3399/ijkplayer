/*
 * Copyright (c) 2026 The ijkplayer contributors
 */

#include "ijk_playback_rate.h"

#include <limits.h>
#include <math.h>

#define IJK_PLAYBACK_RATE_SCALE 1000U

static uint32_t rate_to_milli(float rate)
{
    double scaled;

    if (!isfinite(rate) || rate <= 0.0f)
        return 0;
    scaled = (double)rate * IJK_PLAYBACK_RATE_SCALE;
    if (scaled >= UINT32_MAX)
        return UINT32_MAX;
    return (uint32_t)llround(scaled);
}

static float milli_to_rate(uint32_t rate_milli)
{
    return rate_milli > 0
               ? (float)rate_milli / IJK_PLAYBACK_RATE_SCALE
               : 1.0f;
}

static uint64_t pack_state(unsigned int sequence, uint32_t rate_milli)
{
    return ((uint64_t)sequence << 32) | rate_milli;
}

static IJKPlaybackRateRequest unpack_state(uint64_t state)
{
    IJKPlaybackRateRequest request = {
        .sequence = (unsigned int)(state >> 32),
        .rate = milli_to_rate((uint32_t)state),
    };

    return request;
}

void ijk_playback_rate_init(
    IJKPlaybackRateCoordinator *coordinator,
    float initial_rate)
{
    uint32_t rate_milli;
    uint64_t initial_state;

    if (!coordinator)
        return;
    rate_milli = rate_to_milli(initial_rate);
    if (rate_milli == 0)
        rate_milli = IJK_PLAYBACK_RATE_SCALE;
    initial_state = pack_state(1U, rate_milli);
    atomic_init(&coordinator->requested_state, initial_state);
    atomic_init(&coordinator->committed_state, initial_state);
}

bool ijk_playback_rate_request(
    IJKPlaybackRateCoordinator *coordinator,
    float requested_rate)
{
    uint64_t old_state;
    uint64_t new_state;
    uint32_t rate_milli = rate_to_milli(requested_rate);
    unsigned int next_sequence;

    if (!coordinator || rate_milli == 0)
        return false;
    old_state = atomic_load_explicit(
        &coordinator->requested_state, memory_order_relaxed);
    if ((uint32_t)old_state == rate_milli)
        return false;

    do {
        next_sequence = (unsigned int)(old_state >> 32) + 1U;
        if (next_sequence == 0)
            next_sequence = 1U;
        new_state = pack_state(next_sequence, rate_milli);
    } while (!atomic_compare_exchange_weak_explicit(
        &coordinator->requested_state,
        &old_state,
        new_state,
        memory_order_release,
        memory_order_relaxed));
    return true;
}

IJKPlaybackRateRequest ijk_playback_rate_requested(
    const IJKPlaybackRateCoordinator *coordinator)
{
    if (!coordinator)
        return (IJKPlaybackRateRequest){.sequence = 0, .rate = 1.0f};
    return unpack_state(atomic_load_explicit(
        &coordinator->requested_state, memory_order_acquire));
}

IJKPlaybackRateRequest ijk_playback_rate_committed(
    const IJKPlaybackRateCoordinator *coordinator)
{
    if (!coordinator)
        return (IJKPlaybackRateRequest){.sequence = 0, .rate = 1.0f};
    return unpack_state(atomic_load_explicit(
        &coordinator->committed_state, memory_order_acquire));
}

bool ijk_playback_rate_commit(
    IJKPlaybackRateCoordinator *coordinator,
    IJKPlaybackRateRequest request,
    float effective_rate)
{
    uint32_t effective_milli = rate_to_milli(effective_rate);
    uint64_t expected_request;

    if (!coordinator || request.sequence == 0 || effective_milli == 0)
        return false;
    expected_request = pack_state(
        request.sequence, rate_to_milli(request.rate));
    if (atomic_load_explicit(
            &coordinator->requested_state, memory_order_acquire) !=
        expected_request) {
        return false;
    }
    atomic_store_explicit(
        &coordinator->committed_state,
        pack_state(request.sequence, effective_milli),
        memory_order_release);
    return true;
}

float ijk_playback_rate_get_requested(
    const IJKPlaybackRateCoordinator *coordinator)
{
    return ijk_playback_rate_requested(coordinator).rate;
}

float ijk_playback_rate_get_effective(
    const IJKPlaybackRateCoordinator *coordinator)
{
    return ijk_playback_rate_committed(coordinator).rate;
}
