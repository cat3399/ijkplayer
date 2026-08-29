/*
 * Copyright (C) 2026 ijkplayer contributors
 *
 * This file is part of ijkPlayer.
 */

#ifndef IJKPLAYER_ANDROID__FFPIPENODE_ANDROID_MEDIACODEC_ADEC_H
#define IJKPLAYER_ANDROID__FFPIPENODE_ANDROID_MEDIACODEC_ADEC_H

#include "ijkplayer/ff_ffpipenode.h"
#include "ijkplayer/ff_ffpipeline.h"

IJKFF_Pipenode *ffpipenode_create_audio_decoder_from_android_mediacodec(
    FFPlayer *ffp,
    IJKFF_Pipeline *pipeline);

#endif
