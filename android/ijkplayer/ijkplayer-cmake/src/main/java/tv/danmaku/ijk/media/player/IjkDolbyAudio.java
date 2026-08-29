/*
 * Copyright (C) 2026 Cat3399
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

package tv.danmaku.ijk.media.player;

/**
 * Dolby audio runtime state exposed by {@link IjkMediaPlayer}.
 *
 * <p>JOC sources use the vendor {@code audio/eac3-joc} MediaCodec when one is
 * available, with a safe FFmpeg fallback. Both paths write PCM to AudioTrack;
 * neither state claims encoded Atmos passthrough.</p>
 */
public final class IjkDolbyAudio {
    public static final String MIME_TYPE_EAC3 = "audio/eac3";
    public static final String MIME_TYPE_EAC3_JOC = "audio/eac3-joc";

    public static final int STATE_NONE = 0;
    public static final int STATE_AC3_PCM = 1;
    public static final int STATE_EAC3_PCM = 2;
    public static final int STATE_EAC3_JOC_PCM = 3;
    public static final int STATE_EAC3_JOC_MEDIACODEC = 4;

    public static final int FORMAT_NONE = 0;
    public static final int FORMAT_AC3 = 1;
    public static final int FORMAT_EAC3 = 2;

    public static final int DECODER_NONE = 0;
    public static final int DECODER_FFMPEG = 1;
    public static final int DECODER_MEDIACODEC = 2;

    public static final int PROFILE_EAC3_DDP_ATMOS = 30;

    private IjkDolbyAudio() {
    }

    public static boolean isDolby(int state) {
        return state == STATE_AC3_PCM
                || state == STATE_EAC3_PCM
                || state == STATE_EAC3_JOC_PCM
                || state == STATE_EAC3_JOC_MEDIACODEC;
    }

    public static boolean isAtmosSource(int state, int profile) {
        return state == STATE_EAC3_JOC_PCM
                || state == STATE_EAC3_JOC_MEDIACODEC
                || profile == PROFILE_EAC3_DDP_ATMOS;
    }

    public static String stateName(int state) {
        switch (state) {
            case STATE_AC3_PCM:
                return "dolby-digital-pcm";
            case STATE_EAC3_PCM:
                return "dolby-digital-plus-pcm";
            case STATE_EAC3_JOC_PCM:
                return "atmos-source-pcm";
            case STATE_EAC3_JOC_MEDIACODEC:
                return "atmos-mediacodec-pcm";
            case STATE_NONE:
            default:
                return "none";
        }
    }

    public static String formatName(int format) {
        switch (format) {
            case FORMAT_AC3:
                return "ac3";
            case FORMAT_EAC3:
                return "eac3";
            case FORMAT_NONE:
            default:
                return "none";
        }
    }

    public static String decoderName(int decoder) {
        switch (decoder) {
            case DECODER_FFMPEG:
                return "ffmpeg";
            case DECODER_MEDIACODEC:
                return "mediacodec";
            case DECODER_NONE:
            default:
                return "none";
        }
    }
}
