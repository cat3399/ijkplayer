package tv.danmaku.ijk.media.player;

import org.junit.Test;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertTrue;

public class IjkDolbyVisionTest {
    @Test
    public void mapsProfile5And8ToAndroidConstants() {
        assertEquals(32, IjkDolbyVision.toAndroidProfile(5));
        assertEquals(256, IjkDolbyVision.toAndroidProfile(8));
        assertEquals(0, IjkDolbyVision.toAndroidProfile(11));
    }

    @Test
    public void mapsDolbyVisionLevelsToAndroidConstants() {
        assertEquals(1, IjkDolbyVision.toAndroidLevel(1));
        assertEquals(32, IjkDolbyVision.toAndroidLevel(6));
        assertEquals(128, IjkDolbyVision.toAndroidLevel(8));
        assertEquals(0x1000, IjkDolbyVision.toAndroidLevel(13));
        assertEquals(0, IjkDolbyVision.toAndroidLevel(0));
    }

    @Test
    public void createsRfc6381CodecString() {
        assertEquals("dvhe.05.06", IjkDolbyVision.codecString(5, 6));
        assertEquals("dvhe.08.04", IjkDolbyVision.codecString(8, 4));
    }

    @Test
    public void requiresMatchingProfileAndSufficientLevel() {
        int[] profiles = {32, 256};
        int[] levels = {64, 32};

        assertTrue(IjkDolbyVision.isProfileLevelSupported(
                profiles, levels, 32, 32));
        assertTrue(IjkDolbyVision.isProfileLevelSupported(
                profiles, levels, 256, 32));
        assertFalse(IjkDolbyVision.isProfileLevelSupported(
                profiles, levels, 256, 64));
        assertFalse(IjkDolbyVision.isProfileLevelSupported(
                profiles, levels, 128, 32));
    }

    @Test
    public void resolvesCanonicalAndKnownVendorMimeTypes() {
        assertEquals(
                IjkDolbyVision.MIME_TYPE,
                IjkDolbyVision.resolveCodecMimeType(
                        "c2.vendor.dv.decoder",
                        new String[]{IjkDolbyVision.MIME_TYPE},
                        IjkDolbyVision.MIME_TYPE));
        assertEquals(
                IjkDolbyVision.MIME_TYPE_MS_HEVCDV,
                IjkDolbyVision.resolveCodecMimeType(
                        "OMX.MS.HEVCDV.Decoder",
                        new String[]{IjkDolbyVision.MIME_TYPE_MS_HEVCDV},
                        IjkDolbyVision.MIME_TYPE));
        assertEquals(
                IjkDolbyVision.MIME_TYPE_REALTEK_DV_HEVC,
                IjkDolbyVision.resolveCodecMimeType(
                        "OMX.RTK.video.decoder",
                        new String[]{IjkDolbyVision.MIME_TYPE_REALTEK_DV_HEVC},
                        IjkDolbyVision.MIME_TYPE));
        assertNull(IjkDolbyVision.resolveCodecMimeType(
                "c2.android.hevc.decoder",
                new String[]{"video/hevc"},
                IjkDolbyVision.MIME_TYPE));
    }

    @Test
    public void exposesUnambiguousPlaybackStateNames() {
        assertEquals(
                "dolby-vision-hardware",
                IjkDolbyVision.stateName(IjkDolbyVision.STATE_HARDWARE));
        assertEquals(
                "base-layer-fallback",
                IjkDolbyVision.stateName(
                        IjkDolbyVision.STATE_BASE_LAYER_FALLBACK));
    }
}
