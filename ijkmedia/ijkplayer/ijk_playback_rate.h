/*
 * Copyright (c) 2026 The ijkplayer contributors
 *
 * Playback-rate coordination.  A requested rate is not a timeline rate until
 * the audio actuator has accepted it.  Consumers therefore read only the
 * committed rate and its epoch.
 */

#ifndef IJK_PLAYBACK_RATE_H
#define IJK_PLAYBACK_RATE_H

#include <stdbool.h>
#include <stdint.h>
#include <stdatomic.h>

typedef struct IJKPlaybackRateRequest {
    unsigned int sequence;
    float rate;
} IJKPlaybackRateRequest;

typedef struct IJKPlaybackRateCoordinator {
    _Atomic uint64_t requested_state;
    _Atomic uint64_t committed_state;
} IJKPlaybackRateCoordinator;

void ijk_playback_rate_init(
    IJKPlaybackRateCoordinator *coordinator,
    float initial_rate);

bool ijk_playback_rate_request(
    IJKPlaybackRateCoordinator *coordinator,
    float requested_rate);

IJKPlaybackRateRequest ijk_playback_rate_requested(
    const IJKPlaybackRateCoordinator *coordinator);

IJKPlaybackRateRequest ijk_playback_rate_committed(
    const IJKPlaybackRateCoordinator *coordinator);

/*
 * Commits only the request represented by request.  A stale audio callback
 * cannot overwrite a newer request.
 */
bool ijk_playback_rate_commit(
    IJKPlaybackRateCoordinator *coordinator,
    IJKPlaybackRateRequest request,
    float effective_rate);

float ijk_playback_rate_get_requested(
    const IJKPlaybackRateCoordinator *coordinator);

float ijk_playback_rate_get_effective(
    const IJKPlaybackRateCoordinator *coordinator);

#endif
