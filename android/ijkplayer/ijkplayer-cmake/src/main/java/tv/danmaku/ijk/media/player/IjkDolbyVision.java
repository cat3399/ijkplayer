/*
 * Copyright (C) 2026 ijkplayer contributors
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 */

package tv.danmaku.ijk.media.player;

import android.content.Context;
import android.os.Build;
import android.view.Display;
import android.view.WindowManager;

import java.util.Locale;

/**
 * Dolby Vision constants and capability helpers used by ijkplayer.
 *
 * <p>The player can prove that a Dolby Vision decoder was selected through
 * {@link IjkMediaPlayer#getDolbyVisionState()}. Applications should also use
 * {@link #isDisplaySupported(Context)} when deciding whether the current
 * display can present Dolby Vision.</p>
 */
public final class IjkDolbyVision {
    public static final String MIME_TYPE = "video/dolby-vision";
    static final String MIME_TYPE_MS_HEVCDV = "video/hevcdv";
    static final String MIME_TYPE_REALTEK_DV_HEVC = "video/dv_hevc";

    public static final int FLAG_RPU_PRESENT = 0x01;
    public static final int FLAG_EL_PRESENT = 0x02;
    public static final int FLAG_BL_PRESENT = 0x04;

    public static final int STATE_NONE = 0;
    public static final int STATE_DETECTED = 1;
    public static final int STATE_HARDWARE = 2;
    public static final int STATE_BASE_LAYER_FALLBACK = 3;
    public static final int STATE_UNSUPPORTED = 4;
    public static final int STATE_ERROR = 5;

    private IjkDolbyVision() {
    }

    /** Returns the Android DolbyVisionProfile* value for a profile number. */
    public static int toAndroidProfile(int profileNumber) {
        if (profileNumber < 0 || profileNumber > 10)
            return 0;
        return 1 << profileNumber;
    }

    /** Returns the Android DolbyVisionLevel* value for a level number. */
    public static int toAndroidLevel(int levelNumber) {
        if (levelNumber < 1 || levelNumber > 13)
            return 0;
        return 1 << (levelNumber - 1);
    }

    public static String codecString(int profileNumber, int levelNumber) {
        if (profileNumber < 0 || profileNumber > 99
                || levelNumber < 0 || levelNumber > 99) {
            return "";
        }
        return String.format(
                Locale.US, "dvhe.%02d.%02d", profileNumber, levelNumber);
    }

    public static String stateName(int state) {
        switch (state) {
            case STATE_DETECTED:
                return "detected";
            case STATE_HARDWARE:
                return "dolby-vision-hardware";
            case STATE_BASE_LAYER_FALLBACK:
                return "base-layer-fallback";
            case STATE_UNSUPPORTED:
                return "unsupported";
            case STATE_ERROR:
                return "error";
            case STATE_NONE:
            default:
                return "none";
        }
    }

    /**
     * Returns whether the current default display advertises Dolby Vision.
     * Decoder and display support are deliberately queried separately.
     */
    public static boolean isDisplaySupported(Context context) {
        if (context == null || Build.VERSION.SDK_INT < Build.VERSION_CODES.N)
            return false;

        WindowManager windowManager =
                (WindowManager) context.getSystemService(Context.WINDOW_SERVICE);
        if (windowManager == null)
            return false;

        return isDisplaySupported(windowManager.getDefaultDisplay());
    }

    public static boolean isDisplaySupported(Display display) {
        if (display == null || Build.VERSION.SDK_INT < Build.VERSION_CODES.N)
            return false;

        Display.HdrCapabilities hdrCapabilities = display.getHdrCapabilities();
        if (hdrCapabilities == null)
            return false;

        for (int hdrType : hdrCapabilities.getSupportedHdrTypes()) {
            if (hdrType == Display.HdrCapabilities.HDR_TYPE_DOLBY_VISION)
                return true;
        }
        return false;
    }

    static boolean isProfileLevelSupported(
            int[] profiles,
            int[] levels,
            int requiredProfile,
            int requiredLevel) {
        if (profiles == null || levels == null || profiles.length != levels.length)
            return false;

        for (int i = 0; i < profiles.length; i++) {
            if (profiles[i] == requiredProfile
                    && (requiredLevel <= 0 || levels[i] >= requiredLevel)) {
                return true;
            }
        }
        return false;
    }

    static String resolveCodecMimeType(
            String codecName, String[] supportedTypes, String requestedMimeType) {
        if (isEmpty(requestedMimeType))
            return null;

        if (supportedTypes != null) {
            for (String supportedType : supportedTypes) {
                if (requestedMimeType.equalsIgnoreCase(supportedType))
                    return supportedType;
            }
        }

        if (!MIME_TYPE.equalsIgnoreCase(requestedMimeType)
                || isEmpty(codecName)) {
            return null;
        }

        if ("OMX.MS.HEVCDV.Decoder".equalsIgnoreCase(codecName))
            return MIME_TYPE_MS_HEVCDV;
        if ("OMX.RTK.video.decoder".equalsIgnoreCase(codecName)
                || "OMX.realtek.video.decoder.tunneled".equalsIgnoreCase(codecName)) {
            return MIME_TYPE_REALTEK_DV_HEVC;
        }
        return null;
    }

    private static boolean isEmpty(String value) {
        return value == null || value.length() == 0;
    }
}
