/*
 * h264_nal.h
 *
 * Copyright (c) 2010-2011 Bilibili
 * Copyright (c) 2010-2011 Jean-Baptiste Kempf <jb@videolan.org>
 * Copyright (c) 2014 Zhang Rui <bbcallen@gmail.com>
 *
 * This file is part of ijkPlayer.
 *
 * ijkPlayer is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * ijkPlayer is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with ijkPlayer; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA
 */

#include <stdint.h>
#include "libavcodec/avcodec.h"
#include "ijksdl/ijksdl_log.h"
/* Parse the SPS/PPS Metadata and convert it to annex b format */
static int convert_sps_pps( const uint8_t *p_buf, size_t i_buf_size,
                            uint8_t *p_out_buf, size_t i_out_buf_size,
                            size_t *p_sps_pps_size, size_t *p_nal_size)
{
    size_t i_data_size = i_buf_size, i_nal_size, i_sps_pps_size = 0;
    unsigned int i_loop_end;

    if (!p_buf || !p_sps_pps_size || i_data_size < 7)
    {
        ALOGE( "Input Metadata too small" );
        return -1;
    }

    /* Read infos in first 6 bytes */
    // i_profile    = (p_buf[1] << 16) | (p_buf[2] << 8) | p_buf[3];
    if (p_nal_size)
        *p_nal_size  = (p_buf[4] & 0x03) + 1;
    p_buf       += 5;
    i_data_size -= 5;

    for ( unsigned int j = 0; j < 2; j++ )
    {
        /* First time is SPS, Second is PPS */
        if( i_data_size < 1 )
        {
            ALOGE( "PPS too small after processing SPS/PPS %zu",
                    i_data_size );
            return -1;
        }
        i_loop_end = p_buf[0] & (j == 0 ? 0x1f : 0xff);
        p_buf++; i_data_size--;

        for ( unsigned int i = 0; i < i_loop_end; i++)
        {
            if( i_data_size < 2 )
            {
                ALOGE( "SPS is too small %zu", i_data_size );
                return -1;
            }

            i_nal_size = (p_buf[0] << 8) | p_buf[1];
            p_buf += 2;
            i_data_size -= 2;

            if( i_data_size < i_nal_size )
            {
                ALOGE( "SPS size does not match NAL specified size %zu",
                        i_data_size );
                return -1;
            }
            if (i_sps_pps_size > SIZE_MAX - 4 ||
                i_nal_size > SIZE_MAX - i_sps_pps_size - 4)
            {
                ALOGE( "SPS/PPS size overflow" );
                return -1;
            }
            if (p_out_buf && i_sps_pps_size + 4 + i_nal_size > i_out_buf_size)
            {
                ALOGE( "Output SPS/PPS buffer too small" );
                return -1;
            }

            if (p_out_buf)
            {
                p_out_buf[i_sps_pps_size + 0] = 0;
                p_out_buf[i_sps_pps_size + 1] = 0;
                p_out_buf[i_sps_pps_size + 2] = 0;
                p_out_buf[i_sps_pps_size + 3] = 1;
                memcpy(p_out_buf + i_sps_pps_size + 4, p_buf, i_nal_size);
            }
            i_sps_pps_size += 4 + i_nal_size;

            p_buf += i_nal_size;
            i_data_size -= i_nal_size;
        }
    }

    *p_sps_pps_size = i_sps_pps_size;

    return 0;
}
