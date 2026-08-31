#include <assert.h>
#include <math.h>
#include <stdio.h>

#include "ijk_load_control.h"

static void test_playback_threshold_scales_with_speed(void)
{
    IJKLoadControl control;

    ijk_load_control_init(&control);
    assert(ijk_load_control_start_buffer_duration_ms(
               &control, IJK_LOAD_CONTROL_START_INITIAL_OR_SEEK, 1.0) ==
           100);
    assert(ijk_load_control_start_buffer_duration_ms(
               &control, IJK_LOAD_CONTROL_START_INITIAL_OR_SEEK, 2.0) ==
           200);
    assert(ijk_load_control_start_buffer_duration_ms(
               &control, IJK_LOAD_CONTROL_START_AFTER_REBUFFER, 2.0) ==
           2000);
}

static void test_loading_uses_hysteresis(void)
{
    IJKLoadControl control;

    ijk_load_control_init(&control);
    assert(ijk_load_control_should_continue_loading(
        &control, 10000, 1024, false, 1.0));
    assert(!ijk_load_control_should_continue_loading(
        &control, 15000, 1024, false, 1.0));
    assert(!ijk_load_control_should_continue_loading(
        &control, 10000, 1024, false, 1.0));
    assert(ijk_load_control_should_continue_loading(
        &control, 4999, 1024, false, 1.0));
    assert(ijk_load_control_should_continue_loading(
        &control, 10000, 1024, false, 1.0));
}

static void test_loading_hysteresis_scales_with_speed(void)
{
    IJKLoadControl control;

    ijk_load_control_init(&control);
    assert(ijk_load_control_should_continue_loading(
        &control, 15000, 1024, false, 2.0));
    assert(!ijk_load_control_should_continue_loading(
        &control, 30000, 1024, false, 2.0));
    assert(!ijk_load_control_should_continue_loading(
        &control, 10000, 1024, false, 2.0));
    assert(ijk_load_control_should_continue_loading(
        &control, 9999, 1024, false, 2.0));
}

static void test_byte_limit_is_a_hard_safety_cap(void)
{
    IJKLoadControl control;

    ijk_load_control_init(&control);
    assert(!ijk_load_control_should_continue_loading(
        &control,
        1000,
        IJK_LOAD_CONTROL_DEFAULT_MAX_BUFFER_BYTES,
        false,
        1.0));
}

static void test_durationless_stream_uses_fallbacks(void)
{
    IJKLoadControl control;

    ijk_load_control_init(&control);
    assert(ijk_load_control_should_continue_loading(
        &control, -1, 1024, false, 1.0));
    assert(!ijk_load_control_should_continue_loading(
        &control, -1, 1024, true, 1.0));
    assert(!ijk_load_control_should_start_playback(
        &control,
        -1,
        IJK_LOAD_CONTROL_DEFAULT_FALLBACK_BUFFER_BYTES - 1,
        IJK_LOAD_CONTROL_START_INITIAL_OR_SEEK,
        1.0,
        false));
    assert(ijk_load_control_should_start_playback(
        &control,
        -1,
        IJK_LOAD_CONTROL_DEFAULT_FALLBACK_BUFFER_BYTES,
        IJK_LOAD_CONTROL_START_INITIAL_OR_SEEK,
        1.0,
        false));
}

static void test_end_of_input_does_not_hide_queued_media(void)
{
    IJKLoadControl control;

    ijk_load_control_init(&control);
    assert(ijk_load_control_should_start_playback(
        &control,
        0,
        1,
        IJK_LOAD_CONTROL_START_AFTER_REBUFFER,
        2.0,
        true));
}

static void test_invalid_rate_falls_back_to_normal_speed(void)
{
    IJKLoadControl control;

    ijk_load_control_init(&control);
    assert(ijk_load_control_start_buffer_duration_ms(
               &control, IJK_LOAD_CONTROL_START_AFTER_REBUFFER, NAN) ==
           1000);
    assert(ijk_load_control_start_buffer_duration_ms(
               &control, IJK_LOAD_CONTROL_START_AFTER_REBUFFER, 0.0) ==
           1000);
}

int main(void)
{
    test_playback_threshold_scales_with_speed();
    test_loading_uses_hysteresis();
    test_loading_hysteresis_scales_with_speed();
    test_byte_limit_is_a_hard_safety_cap();
    test_durationless_stream_uses_fallbacks();
    test_end_of_input_does_not_hide_queued_media();
    test_invalid_rate_falls_back_to_normal_speed();
    puts("ijk_load_control_test: OK");
    return 0;
}
