// Copyright (C) 2024-2026 Yu Hongbo <yuhongbo@member.fsf.org>, 
//                    CNOCTAVE <cnoctave@qq.com>
//
// This program is free software; you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free Software
// Foundation; either version 3 of the License, or (at your option) any later
// version.
//
// This program is distributed in the hope that it will be useful, but WITHOUT
// ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
// FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for more
// details.
//
// You should have received a copy of the GNU General Public License along with
// this program; if not, see <http://www.gnu.org/licenses/>.

#include <iostream>
#include <vector>
#include <string>
extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/dict.h>
}

#include <octave/oct.h>
#include <octave/ov-base.h>
#include "print_ffmpeg_error.h"

/**
 * ffmpeg_side_data: 读取视频帧的边数据 (Side Data)
 * 用法: side_data = ffmpeg_side_data(input_filename, stream_type)
 *
 * input_filename: 输入媒体文件
 * stream_type: 流类型 ('video' 或 'audio', 默认 'video')
 *
 * 返回结构体数组，包含每帧的边数据:
 *   .type - 边数据类型
 *   .data - 边数据 (数值数组)
 *   .size - 数据大小
 */
DEFUN_DLD (ffmpeg_side_data, args, , "\
-*- texinfo -*-\n\
@deftypefn {Loadable Function} @var{side_data} = ffmpeg_side_data (@var{input_filename})\n\
@deftypefnx {Loadable Function} @var{side_data} = ffmpeg_side_data (@var{input_filename}, @var{stream_type})\n\
Read packet side data from media file.\n\
\n\
Input:\n\
@var{input_filename} - path to media file\n\
@var{stream_type} - (optional) 'video' (default) or 'audio'\n\
\n\
Output:\n\
@var{side_data} - struct array with fields: type, data, size, pts\n\
@end deftypefn\n\
")
{
  octave_value retval;

  if (args.length () < 1 || args.length () > 2)
    print_usage ();
  if (!args(0).is_string ())
    error ("ffmpeg_side_data: INPUT_FILENAME must be a string");

  std::string filename = args(0).string_value ();
  AVMediaType media_type = AVMEDIA_TYPE_VIDEO;

  if (args.length () == 2)
    {
      if (!args(1).is_string ())
        error ("ffmpeg_side_data: STREAM_TYPE must be a string");
      std::string st = args(1).string_value ();
      if (st == "audio")
        media_type = AVMEDIA_TYPE_AUDIO;
      else if (st == "video")
        media_type = AVMEDIA_TYPE_VIDEO;
      else
        error ("ffmpeg_side_data: STREAM_TYPE must be 'video' or 'audio'");
    }

  AVFormatContext *fmt_ctx = nullptr;

  int ret = avformat_open_input (&fmt_ctx, filename.c_str (), nullptr, nullptr);
  if (ret < 0)
    {
      print_ffmpeg_error (ret, "avformat_open_input");
      return retval;
    }

  ret = avformat_find_stream_info (fmt_ctx, nullptr);
  if (ret < 0)
    {
      print_ffmpeg_error (ret, "avformat_find_stream_info");
      avformat_close_input (&fmt_ctx);
      return retval;
    }

  int stream_idx = av_find_best_stream (fmt_ctx, media_type, -1, -1, nullptr, 0);
  if (stream_idx < 0)
    {
      error ("ffmpeg_side_data: no %s stream found",
             (media_type == AVMEDIA_TYPE_VIDEO) ? "video" : "audio");
      avformat_close_input (&fmt_ctx);
      return retval;
    }

  // Read packets and collect side data
  AVPacket *pkt = av_packet_alloc ();
  if (!pkt)
    {
      error ("ffmpeg_side_data: failed to allocate packet");
      avformat_close_input (&fmt_ctx);
      return retval;
    }

  std::vector<octave_map> side_data_list;

  while (av_read_frame (fmt_ctx, pkt) >= 0)
    {
      if (pkt->stream_index != stream_idx)
        {
          av_packet_unref (pkt);
          continue;
        }

      if (pkt->side_data_elems > 0)
        {
          for (int i = 0; i < pkt->side_data_elems; i++)
            {
              octave_map entry;
              AVPacketSideData *sd = &pkt->side_data[i];

              // Type name
              const char *type_name = av_packet_side_data_name (sd->type);
              entry.setfield ("type", Cell (octave_value (
                  type_name ? std::string (type_name) : "unknown")));
              entry.setfield ("type_id", Cell (octave_value ((int)sd->type)));
              entry.setfield ("size", Cell (octave_value ((int)sd->size)));
              entry.setfield ("pts", Cell (octave_value ((double)pkt->pts)));

              // Data as uint8 array
              dim_vector data_dims (1, sd->size);
              NDArray data_array (data_dims);
              for (size_t j = 0; j < sd->size; j++)
                data_array (j) = (uint8_t)sd->data[j];
              entry.setfield ("data", Cell (octave_value (data_array)));

              side_data_list.push_back (entry);
            }
        }

      av_packet_unref (pkt);
    }

  av_packet_free (&pkt);
  avformat_close_input (&fmt_ctx);

  // Build struct array
  int n_entries = (int)side_data_list.size ();
  if (n_entries == 0)
    {
      // Return empty struct
      octave_map empty;
      retval = octave_value (empty);
      return retval;
    }

  // Build cell arrays for each field
  string_vector keys = side_data_list[0].keys ();
  octave_map result;

  for (int k = 0; k < keys.numel (); k++)
    {
      std::string key = keys(k);
      Cell field_cell (dim_vector (n_entries, 1));
      for (int i = 0; i < n_entries; i++)
        field_cell (i) = side_data_list[i].getfield (key).elem (0, 0);
      result.setfield (key, field_cell);
    }

  retval = octave_value (result);
  return retval;
}
