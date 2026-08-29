/*
 * Copyright (C) 2026 ijkplayer contributors
 *
 * This file is part of ijkPlayer.
 */

#include "ffpipenode_android_mediacodec_adec.h"

#include <jni.h>
#include <string.h>

#include "ffpipeline_android.h"
#include "ijkplayer/ff_ffplay.h"
#include "ijksdl/android/ijksdl_android_jni.h"
#include "ijksdl/android/ijksdl_codec_android_mediacodec_java.h"
#include "ijksdl/android/ijksdl_codec_android_mediaformat_java.h"
#include "ijksdl/android/ijksdl_codec_android_mediadef.h"
#include "j4a/class/android/media/MediaCodec.h"

#define ADEC_INPUT_TIMEOUT_US  (10 * 1000)
#define ADEC_OUTPUT_TIMEOUT_US (10 * 1000)
#define ADEC_MAX_INPUT_SIZE    (64 * 1024)
#define ANDROID_PCM_16BIT      2

typedef struct IJKFF_Pipenode_Opaque {
    FFPlayer        *ffp;
    IJKFF_Pipeline  *pipeline;
    Decoder         *decoder;

    SDL_AMediaCodec  *acodec;
    SDL_AMediaFormat *input_aformat;
    char              codec_name[128];

    int output_sample_rate;
    int output_channels;
    int output_pcm_encoding;
    int input_packet_count;

    volatile bool flush_request;
    bool codec_started;
} IJKFF_Pipenode_Opaque;

static SDL_AMediaFormat *create_audio_format(
    JNIEnv *env,
    const char *mime,
    int sample_rate,
    int channels)
{
    jclass clazz = NULL;
    jmethodID create_audio_format = NULL;
    jstring jmime = NULL;
    jobject local_format = NULL;
    SDL_AMediaFormat *format = NULL;

    clazz = (*env)->FindClass(env, "android/media/MediaFormat");
    if (J4A_ExceptionCheck__catchAll(env) || !clazz)
        goto fail;

    create_audio_format = (*env)->GetStaticMethodID(
        env,
        clazz,
        "createAudioFormat",
        "(Ljava/lang/String;II)Landroid/media/MediaFormat;");
    if (J4A_ExceptionCheck__catchAll(env) || !create_audio_format)
        goto fail;

    jmime = (*env)->NewStringUTF(env, mime);
    if (J4A_ExceptionCheck__catchAll(env) || !jmime)
        goto fail;

    local_format = (*env)->CallStaticObjectMethod(
        env, clazz, create_audio_format, jmime, sample_rate, channels);
    if (J4A_ExceptionCheck__catchAll(env) || !local_format)
        goto fail;

    format = SDL_AMediaFormatJava_init(env, local_format);
    if (format)
        SDL_AMediaFormat_setInt32(
            format, AMEDIAFORMAT_KEY_MAX_INPUT_SIZE, ADEC_MAX_INPUT_SIZE);

fail:
    SDL_JNI_DeleteLocalRefP(env, &local_format);
    SDL_JNI_DeleteLocalRefP(env, &jmime);
    SDL_JNI_DeleteLocalRefP(env, &clazz);
    return format;
}

static int copy_output_buffer(
    JNIEnv *env,
    SDL_AMediaCodec *acodec,
    int output_index,
    int offset,
    uint8_t *dst,
    int size)
{
    jobject codec = NULL;
    jclass codec_class = NULL;
    jmethodID get_output_buffer = NULL;
    jobject output_buffer = NULL;
    int ret = -1;

    codec = SDL_AMediaCodecJava_getObject(env, acodec);
    if (!codec)
        goto fail;

    codec_class = (*env)->GetObjectClass(env, codec);
    if (J4A_ExceptionCheck__catchAll(env) || !codec_class)
        goto fail;

    get_output_buffer = (*env)->GetMethodID(
        env, codec_class, "getOutputBuffer", "(I)Ljava/nio/ByteBuffer;");
    if (J4A_ExceptionCheck__catchAll(env) || !get_output_buffer)
        goto fail;

    output_buffer = (*env)->CallObjectMethod(
        env, codec, get_output_buffer, output_index);
    if (J4A_ExceptionCheck__catchAll(env) || !output_buffer)
        goto fail;

    jlong capacity = (*env)->GetDirectBufferCapacity(env, output_buffer);
    uint8_t *address =
        (uint8_t *)(*env)->GetDirectBufferAddress(env, output_buffer);
    if (J4A_ExceptionCheck__catchAll(env) || !address ||
        offset < 0 || size < 0 || (jlong)offset + size > capacity)
        goto fail;

    memcpy(dst, address + offset, size);
    ret = size;

fail:
    SDL_JNI_DeleteLocalRefP(env, &output_buffer);
    SDL_JNI_DeleteLocalRefP(env, &codec_class);
    return ret;
}

static int update_output_format(IJKFF_Pipenode *node)
{
    IJKFF_Pipenode_Opaque *opaque = node->opaque;
    SDL_AMediaFormat *format =
        SDL_AMediaCodec_getOutputFormat(opaque->acodec);
    int32_t value = 0;

    if (!format)
        return -1;

    if (SDL_AMediaFormat_getInt32(
            format, AMEDIAFORMAT_KEY_SAMPLE_RATE, &value) &&
        value > 0)
        opaque->output_sample_rate = value;

    if (SDL_AMediaFormat_getInt32(
            format, AMEDIAFORMAT_KEY_CHANNEL_COUNT, &value) &&
        value > 0)
        opaque->output_channels = value;

    if (SDL_AMediaFormat_getInt32(
            format, AMEDIAFORMAT_KEY_PCM_ENCODING, &value))
        opaque->output_pcm_encoding = value;

    SDL_AMediaFormat_deleteP(&format);

    if (opaque->output_pcm_encoding != ANDROID_PCM_16BIT) {
        ALOGE(
            "MediaCodec audio: unsupported PCM encoding=%d",
            opaque->output_pcm_encoding);
        return -1;
    }

    ALOGI(
        "MediaCodec audio output: codec=%s sample_rate=%d channels=%d "
        "pcm_encoding=%d",
        opaque->codec_name,
        opaque->output_sample_rate,
        opaque->output_channels,
        opaque->output_pcm_encoding);
    return 0;
}

static int queue_decoded_audio(
    JNIEnv *env,
    IJKFF_Pipenode *node,
    int output_index,
    const SDL_AMediaCodecBufferInfo *buffer_info)
{
    IJKFF_Pipenode_Opaque *opaque = node->opaque;
    FFPlayer *ffp = opaque->ffp;
    VideoState *is = ffp->is;
    Decoder *d = opaque->decoder;
    AVFrame *frame = NULL;
    Frame *af = NULL;
    int bytes_per_frame;
    int ret = -1;

    if (buffer_info->size <= 0)
        return 0;
    if (opaque->output_sample_rate <= 0 || opaque->output_channels <= 0)
        return -1;

    bytes_per_frame = opaque->output_channels * 2;
    if (buffer_info->size % bytes_per_frame) {
        ALOGE(
            "MediaCodec audio: unaligned PCM buffer size=%d frame_size=%d",
            buffer_info->size,
            bytes_per_frame);
        return -1;
    }

    frame = av_frame_alloc();
    if (!frame)
        return AVERROR(ENOMEM);

    frame->format = AV_SAMPLE_FMT_S16;
    frame->sample_rate = opaque->output_sample_rate;
    frame->nb_samples = buffer_info->size / bytes_per_frame;
    av_channel_layout_default(
        &frame->ch_layout, opaque->output_channels);
    frame->pts = av_rescale_q(
        buffer_info->presentationTimeUs,
        AV_TIME_BASE_Q,
        (AVRational){1, opaque->output_sample_rate});

    ret = av_frame_get_buffer(frame, 0);
    if (ret < 0)
        goto fail;

    ret = copy_output_buffer(
        env,
        opaque->acodec,
        output_index,
        buffer_info->offset,
        frame->data[0],
        buffer_info->size);
    if (ret != buffer_info->size) {
        ret = -1;
        goto fail;
    }

    if (ffp_audio_accurate_seek_if_needed(ffp, frame)) {
        ret = 0;
        goto fail;
    }

    af = ffp_frame_queue_peek_writable(&is->sampq);
    if (!af) {
        ret = -1;
        goto fail;
    }

    af->pts = buffer_info->presentationTimeUs / 1000000.0;
    af->pos = -1;
    af->serial = d->pkt_serial;
    af->duration =
        (double)frame->nb_samples / frame->sample_rate;
    av_frame_move_ref(af->frame, frame);
    ffp_frame_queue_push(&is->sampq);

    ffp_update_dolby_audio_state(
        ffp,
        AV_CODEC_ID_EAC3,
        FF_PROFILE_EAC3_DDP_ATMOS,
        d->avctx->ch_layout.nb_channels,
        is->audio_tgt.channels,
        opaque->output_sample_rate,
        FFP_PROPV_DOLBY_AUDIO_DECODER_MEDIACODEC);
    ret = 0;

fail:
    av_frame_free(&frame);
    return ret;
}

static int flush_codec(IJKFF_Pipenode *node)
{
    IJKFF_Pipenode_Opaque *opaque = node->opaque;
    Decoder *d = opaque->decoder;

    if (opaque->codec_started && opaque->input_packet_count > 0) {
        if (SDL_AMediaCodec_flush(opaque->acodec) != SDL_AMEDIA_OK)
            return -1;
    }

    opaque->input_packet_count = 0;
    opaque->flush_request = false;
    d->finished = 0;
    d->next_pts = d->start_pts;
    d->next_pts_tb = d->start_pts_tb;
    av_packet_unref(&d->pkt);
    memset(&d->pkt_temp, 0, sizeof(d->pkt_temp));
    d->packet_pending = 0;
    return 0;
}

static int feed_input_buffer(
    IJKFF_Pipenode *node,
    int64_t timeout_us)
{
    IJKFF_Pipenode_Opaque *opaque = node->opaque;
    FFPlayer *ffp = opaque->ffp;
    VideoState *is = ffp->is;
    Decoder *d = opaque->decoder;
    AVPacket pkt;
    ssize_t input_index;
    ssize_t copy_size;
    int64_t timestamp_us;
    uint32_t flags;
    int was_flush;

    if (d->queue->abort_request)
        return -1;

    if (!d->packet_pending || d->queue->serial != d->pkt_serial) {
        do {
            if (d->queue->nb_packets == 0)
                SDL_CondSignal(d->empty_queue_cond);

            if (ffp_packet_queue_get_or_buffering(
                    ffp,
                    d->queue,
                    &pkt,
                    &d->pkt_serial,
                    &d->finished) < 0)
                return -1;

            was_flush = ffp_is_flush_packet(&pkt);
            if (was_flush || opaque->flush_request) {
                if (flush_codec(node) < 0)
                    return -1;
            }
            if (!was_flush && d->queue->serial != d->pkt_serial)
                av_packet_unref(&pkt);
        } while (was_flush || d->queue->serial != d->pkt_serial);

        av_packet_unref(&d->pkt);
        d->pkt = pkt;
        d->pkt_temp = pkt;
        d->packet_pending = 1;
    }

    input_index =
        SDL_AMediaCodec_dequeueInputBuffer(opaque->acodec, timeout_us);
    if (input_index == AMEDIACODEC__INFO_TRY_AGAIN_LATER)
        return 0;
    if (input_index < 0)
        return -1;

    flags = 0;
    copy_size = 0;
    if (d->pkt_temp.data && d->pkt_temp.size > 0) {
        copy_size = SDL_AMediaCodec_writeInputData(
            opaque->acodec,
            input_index,
            d->pkt_temp.data,
            d->pkt_temp.size);
        if (copy_size != d->pkt_temp.size) {
            ALOGE(
                "MediaCodec audio: input buffer too small %d/%d",
                (int)copy_size,
                d->pkt_temp.size);
            return -1;
        }
    } else {
        flags |= AMEDIACODEC__BUFFER_FLAG_END_OF_STREAM;
    }

    timestamp_us = d->pkt_temp.pts;
    if (timestamp_us == AV_NOPTS_VALUE)
        timestamp_us = d->pkt_temp.dts;
    if (timestamp_us != AV_NOPTS_VALUE) {
        timestamp_us = av_rescale_q(
            timestamp_us, is->audio_st->time_base, AV_TIME_BASE_Q);
    } else {
        timestamp_us = 0;
    }

    if (SDL_AMediaCodec_queueInputBuffer(
            opaque->acodec,
            input_index,
            0,
            copy_size,
            timestamp_us,
            flags) != SDL_AMEDIA_OK)
        return -1;

    opaque->input_packet_count++;
    av_packet_unref(&d->pkt);
    memset(&d->pkt_temp, 0, sizeof(d->pkt_temp));
    d->packet_pending = 0;
    return 1;
}

static int drain_output_buffer(
    JNIEnv *env,
    IJKFF_Pipenode *node,
    int64_t timeout_us)
{
    IJKFF_Pipenode_Opaque *opaque = node->opaque;
    Decoder *d = opaque->decoder;
    SDL_AMediaCodecBufferInfo info;
    ssize_t output_index;
    int ret = 0;

    memset(&info, 0, sizeof(info));
    output_index = SDL_AMediaCodec_dequeueOutputBuffer(
        opaque->acodec, &info, timeout_us);
    if (output_index == AMEDIACODEC__INFO_TRY_AGAIN_LATER)
        return 0;
    if (output_index == AMEDIACODEC__INFO_OUTPUT_FORMAT_CHANGED)
        return update_output_format(node) < 0 ? -1 : 1;
    if (output_index < 0)
        return -1;

    if (info.size > 0 &&
        !(info.flags & AMEDIACODEC__BUFFER_FLAG_CODEC_CONFIG))
        ret = queue_decoded_audio(env, node, output_index, &info);

    if (SDL_AMediaCodec_releaseOutputBuffer(
            opaque->acodec, output_index, false) != SDL_AMEDIA_OK)
        ret = -1;

    if (info.flags & AMEDIACODEC__BUFFER_FLAG_END_OF_STREAM)
        d->finished = d->pkt_serial;

    return ret < 0 ? -1 : 1;
}

static void stop_codec(IJKFF_Pipenode_Opaque *opaque)
{
    if (opaque->codec_started && opaque->acodec) {
        SDL_AMediaCodec_stop(opaque->acodec);
        opaque->codec_started = false;
    }
}

static int fallback_to_ffmpeg(
    IJKFF_Pipenode *node,
    const char *reason)
{
    IJKFF_Pipenode_Opaque *opaque = node->opaque;
    FFPlayer *ffp = opaque->ffp;
    VideoState *is = ffp->is;
    Decoder *d = opaque->decoder;

    ALOGW(
        "MediaCodec Dolby audio fallback to FFmpeg: reason=%s codec=%s",
        reason,
        opaque->codec_name);
    stop_codec(opaque);
    av_packet_unref(&d->pkt);
    memset(&d->pkt_temp, 0, sizeof(d->pkt_temp));
    d->packet_pending = 0;
    d->finished = 0;

    ffp_set_audio_codec_info(
        ffp, AVCODEC_MODULE_NAME, avcodec_get_name(d->avctx->codec_id));
    ffp_update_dolby_audio_state(
        ffp,
        d->avctx->codec_id,
        d->avctx->profile,
        d->avctx->ch_layout.nb_channels,
        is->audio_tgt.channels,
        is->audio_tgt.freq,
        FFP_PROPV_DOLBY_AUDIO_DECODER_FFMPEG);
    return ffp_audio_thread(ffp);
}

static int func_run_sync(IJKFF_Pipenode *node)
{
    IJKFF_Pipenode_Opaque *opaque = node->opaque;
    Decoder *d = opaque->decoder;
    JNIEnv *env = NULL;
    int ret;

    if (JNI_OK != SDL_JNI_SetupThreadEnv(&env))
        return fallback_to_ffmpeg(node, "jni-env");

    while (!d->queue->abort_request) {
        if (opaque->flush_request && flush_codec(node) < 0)
            return fallback_to_ffmpeg(node, "flush");

        do {
            ret = drain_output_buffer(env, node, ADEC_OUTPUT_TIMEOUT_US);
            if (ret < 0) {
                if (d->queue->abort_request)
                    break;
                return fallback_to_ffmpeg(node, "output");
            }
        } while (ret > 0 && !d->queue->abort_request);

        if (d->queue->abort_request)
            break;

        ret = feed_input_buffer(node, ADEC_INPUT_TIMEOUT_US);
        if (ret < 0) {
            if (d->queue->abort_request)
                break;
            return fallback_to_ffmpeg(node, "input");
        }
    }

    stop_codec(opaque);
    return 0;
}

static int func_flush(IJKFF_Pipenode *node)
{
    IJKFF_Pipenode_Opaque *opaque = node->opaque;

    if (!opaque)
        return -1;

    opaque->flush_request = true;
    return 0;
}

static void func_destroy(IJKFF_Pipenode *node)
{
    IJKFF_Pipenode_Opaque *opaque = node->opaque;

    if (!opaque)
        return;

    stop_codec(opaque);
    SDL_AMediaCodec_decreaseReferenceP(&opaque->acodec);
    SDL_AMediaFormat_deleteP(&opaque->input_aformat);
}

IJKFF_Pipenode *ffpipenode_create_audio_decoder_from_android_mediacodec(
    FFPlayer *ffp,
    IJKFF_Pipeline *pipeline)
{
    VideoState *is;
    Decoder *d;
    IJKFF_Pipenode *node = NULL;
    IJKFF_Pipenode_Opaque *opaque;
    ijkmp_mediacodecinfo_context mcc;
    JNIEnv *env = NULL;

    if (!ffp || !ffp->is ||
        SDL_Android_GetApiLevel() < IJK_API_21_LOLLIPOP)
        return NULL;

    is = ffp->is;
    d = &is->auddec;
    if (!d->avctx ||
        d->avctx->codec_id != AV_CODEC_ID_EAC3 ||
        d->avctx->profile != FF_PROFILE_EAC3_DDP_ATMOS)
        return NULL;

    memset(&mcc, 0, sizeof(mcc));
    av_strlcpy(
        mcc.mime_type, SDL_AMIME_AUDIO_EAC3_JOC, sizeof(mcc.mime_type));
    if (!ffpipeline_select_mediacodec_l(pipeline, &mcc) ||
        !mcc.codec_name[0]) {
        ALOGI("MediaCodec Dolby audio: no audio/eac3-joc decoder");
        return NULL;
    }

    if (JNI_OK != SDL_JNI_SetupThreadEnv(&env))
        return NULL;

    node = ffpipenode_alloc(sizeof(IJKFF_Pipenode_Opaque));
    if (!node)
        return NULL;

    node->func_destroy = func_destroy;
    node->func_run_sync = func_run_sync;
    node->func_flush = func_flush;

    opaque = node->opaque;
    opaque->ffp = ffp;
    opaque->pipeline = pipeline;
    opaque->decoder = d;
    opaque->output_sample_rate = d->avctx->sample_rate;
    opaque->output_channels = d->avctx->ch_layout.nb_channels;
    opaque->output_pcm_encoding = ANDROID_PCM_16BIT;
    av_strlcpy(
        opaque->codec_name, mcc.codec_name, sizeof(opaque->codec_name));

    opaque->input_aformat = create_audio_format(
        env,
        SDL_AMIME_AUDIO_EAC3_JOC,
        d->avctx->sample_rate,
        d->avctx->ch_layout.nb_channels);
    if (!opaque->input_aformat)
        goto fail;

    opaque->acodec = SDL_AMediaCodecJava_createByCodecName(
        env, opaque->codec_name);
    if (!opaque->acodec)
        goto fail;

    if (SDL_AMediaCodec_configure_surface(
            env,
            opaque->acodec,
            opaque->input_aformat,
            NULL,
            NULL,
            0) != SDL_AMEDIA_OK)
        goto fail;

    if (SDL_AMediaCodec_start(opaque->acodec) != SDL_AMEDIA_OK)
        goto fail;
    opaque->codec_started = true;

    ffp_set_audio_codec_info(
        ffp, MEDIACODEC_MODULE_NAME, opaque->codec_name);
    ffp_update_dolby_audio_state(
        ffp,
        d->avctx->codec_id,
        d->avctx->profile,
        d->avctx->ch_layout.nb_channels,
        is->audio_tgt.channels,
        is->audio_tgt.freq,
        FFP_PROPV_DOLBY_AUDIO_DECODER_MEDIACODEC);
    ALOGI(
        "MediaCodec Dolby audio enabled: codec=%s mime=%s",
        opaque->codec_name,
        SDL_AMIME_AUDIO_EAC3_JOC);
    return node;

fail:
    ALOGW(
        "MediaCodec Dolby audio configure failed: codec=%s",
        opaque->codec_name);
    ffpipenode_free_p(&node);
    return NULL;
}
