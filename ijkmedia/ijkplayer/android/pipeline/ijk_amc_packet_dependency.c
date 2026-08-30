/*
 * Copyright (c) 2026 The ijkplayer contributors
 */

#include "ijk_amc_packet_dependency.h"

static bool is_start_code3(const uint8_t *data, size_t size)
{
    return size >= 3 && data[0] == 0 && data[1] == 0 && data[2] == 1;
}

static bool is_start_code4(const uint8_t *data, size_t size)
{
    return size >= 4 && data[0] == 0 && data[1] == 0 &&
           data[2] == 0 && data[3] == 1;
}

void ijk_amc_packet_dependency_init(
    IJKAMCPacketDependency *dependency,
    IJKAMCNalCodec codec)
{
    if (!dependency)
        return;
    *dependency = (IJKAMCPacketDependency){
        .codec = codec,
        .all_vcl_non_reference = true,
    };
}

static void observe_avc_nal(
    IJKAMCPacketDependency *dependency,
    const uint8_t *nal,
    size_t nal_size)
{
    unsigned int nal_type;
    unsigned int nal_ref_idc;

    if (nal_size < 1) {
        dependency->must_keep = true;
        return;
    }
    nal_type = nal[0] & 0x1f;
    nal_ref_idc = (nal[0] >> 5) & 0x03;

    if (nal_type == 1) {
        dependency->saw_vcl = true;
        if (nal_ref_idc != 0) {
            dependency->all_vcl_non_reference = false;
            dependency->must_keep = true;
        }
        return;
    }

    /* AUD and filler do not carry state beyond this access unit. */
    if (nal_type == 9 || nal_type == 12)
        return;

    /*
     * IDR, partitioned/extension slices, parameter sets, SEI and all
     * reserved NAL types are kept.  The classifier deliberately proves
     * disposability instead of trying to prove every possible dependency.
     */
    if ((nal_type >= 2 && nal_type <= 5) ||
        (nal_type >= 19 && nal_type <= 21)) {
        dependency->saw_vcl = true;
        dependency->all_vcl_non_reference = false;
    }
    dependency->must_keep = true;
}

static void observe_hevc_nal(
    IJKAMCPacketDependency *dependency,
    const uint8_t *nal,
    size_t nal_size)
{
    unsigned int nal_type;

    if (nal_size < 2) {
        dependency->must_keep = true;
        return;
    }
    nal_type = (nal[0] >> 1) & 0x3f;
    if (nal_type <= 31) {
        dependency->saw_vcl = true;
        /*
         * HEVC types 0..9 alternate _N (even, non-reference) and _R
         * (odd, reference).  IRAP and all reserved VCL types are kept.
         */
        if (nal_type > 9 || (nal_type & 1) != 0) {
            dependency->all_vcl_non_reference = false;
            dependency->must_keep = true;
        }
        return;
    }

    /* AUD and filler are safe companions of a non-reference VCL NAL. */
    if (nal_type == 35 || nal_type == 38)
        return;

    /* VPS/SPS/PPS, EOS/EOB, SEI and reserved non-VCL types are kept. */
    dependency->must_keep = true;
}

void ijk_amc_packet_dependency_observe_nal(
    IJKAMCPacketDependency *dependency,
    const uint8_t *nal,
    size_t nal_size)
{
    if (!dependency || !nal || nal_size == 0)
        return;
    dependency->saw_nal = true;
    if (dependency->codec == IJK_AMC_NAL_CODEC_HEVC)
        observe_hevc_nal(dependency, nal, nal_size);
    else
        observe_avc_nal(dependency, nal, nal_size);
}

bool ijk_amc_packet_dependency_is_disposable(
    const IJKAMCPacketDependency *dependency)
{
    return dependency && dependency->saw_vcl &&
           dependency->all_vcl_non_reference &&
           !dependency->must_keep;
}

bool ijk_amc_packet_dependency_can_drop(
    const IJKAMCPacketDependency *dependency,
    bool container_disposable)
{
    if (!dependency || !dependency->saw_nal || dependency->must_keep)
        return false;
    return container_disposable ||
           ijk_amc_packet_dependency_is_disposable(dependency);
}

void ijk_amc_packet_dependency_analyze_annexb(
    IJKAMCNalCodec codec,
    const uint8_t *data,
    size_t size,
    IJKAMCPacketDependency *dependency)
{
    size_t offset = 0;

    if (!dependency)
        return;
    ijk_amc_packet_dependency_init(dependency, codec);
    while (offset < size) {
        size_t prefix_size;
        size_t nal_start;
        size_t nal_end;

        while (offset < size &&
               !is_start_code3(data + offset, size - offset) &&
               !is_start_code4(data + offset, size - offset)) {
            offset++;
        }
        if (offset >= size)
            break;
        prefix_size = is_start_code4(data + offset, size - offset) ? 4 : 3;
        nal_start = offset + prefix_size;
        nal_end = nal_start;
        while (nal_end < size &&
               !is_start_code3(data + nal_end, size - nal_end) &&
               !is_start_code4(data + nal_end, size - nal_end)) {
            nal_end++;
        }
        if (nal_end > nal_start) {
            ijk_amc_packet_dependency_observe_nal(
                dependency, data + nal_start, nal_end - nal_start);
        }
        offset = nal_end;
    }
}
