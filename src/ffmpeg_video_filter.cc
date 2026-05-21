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
#include <cmath>
extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/avutil.h>
#include <libavutil/frame.h>
#include <libavutil/opt.h>
#include <libavfilter/avfilter.h>
#include <libavfilter/buffersink.h>
#include <libavfilter/buffersrc.h>
}

#include <octave/oct.h>
#include <octave/ov-base.h>
#include "print_ffmpeg_error.h"

/**
 * ffmpeg_video_filter: 应用FFmpeg视频滤镜到帧数据
 * 用法: filtered_frames = ffmpeg_video_filter(frames, filter_description)
 *
 * filter_description示例:
 *   "hflip"           - 水平翻转
 *   "vflip"           - 垂直翻转
 *   "rotate=45*PI/180" - 旋转45度
 *   "scale=iw/2:ih/2"  - 缩放到一半
 *   "hue=h=60:s=1"     - 色调调整
 *   "drawtext=text='Hello':fontsize=24:x=10:y=10" - 添加文字
 *   "fps=10"           - 改变帧率
 */
DEFUN_DLD (ffmpeg_video_filter, args, , "\
-*- texinfo -*-\n\
@deftypefn {Loadable Function} @var{filtered_frames} = ffmpeg_video_filter (@var{frames}, @var{filter_description})\n\
Apply an FFmpeg video filter to video frames.\n\
\n\
Input:\n\
@var{frames} - HxWx3xN uint8 array (height, width, RGB channels, frame index)\n\
@var{filter_description} - FFmpeg video filter graph string\n\
  e.g. 'hflip', 'vflip', 'rotate=45*PI/180', 'scale=iw/2:ih/2'\n\
\n\
Output:\n\
@var{filtered_frames} - filtered video frames (same format as input)\n\
@end deftypefn\n\
")
{
  octave_value retval;

  if (args.length () != 2)
    print_usage ();

  if (!args(0).isnumeric ())
    error ("ffmpeg_video_filter: FRAMES must be a numeric array");
  if (!args(1).is_string ())
    error ("ffmpeg_video_filter: FILTER_DESCRIPTION must be a string");

  NDArray frames = args(0).array_value ();
  std::string filter_desc = args(1).string_value ();

  dim_vector dims = frames.dims ();
  if (dims.length () < 3)
    error ("ffmpeg_video_filter: FRAMES must be a HxWx3 or HxWx3xN array");

  int height = dims(0);
  int width = dims(1);
  int channels = dims(2);
  int n_frames = (dims.length () > 3) ? dims(3) : 1;

  if (channels != 3)
    error ("ffmpeg_video_filter: FRAMES must have 3 channels (RGB)");

  // ---- 1. Initialize filter graph ----
  AVFilterGraph *filter_graph = avfilter_graph_alloc ();
  if (!filter_graph)
    {
      error ("ffmpeg_video_filter: failed to allocate filter graph");
      return retval;
    }

  const AVFilter *buffersrc = avfilter_get_by_name ("buffer");
  const AVFilter *buffersink = avfilter_get_by_name ("buffersink");
  if (!buffersrc || !buffersink)
    {
      error ("ffmpeg_video_filter: required filters not found");
      avfilter_graph_free (&filter_graph);
      return retval;
    }

  // ---- 2. Create buffer source ----
  AVFilterContext *buffersrc_ctx = nullptr;
  char args_str[256];
  snprintf (args_str, sizeof (args_str),
            "video_size=%dx%d:pix_fmt=rgb24:time_base=1/25:pixel_aspect=0/1",
            width, height);

  int ret = avfilter_graph_create_filter (&buffersrc_ctx, buffersrc, "in",
                                          args_str, nullptr, filter_graph);
  if (ret < 0)
    {
      print_ffmpeg_error (ret, "avfilter_graph_create_filter (buffersrc)");
      avfilter_graph_free (&filter_graph);
      return retval;
    }

  // ---- 3. Create buffer sink ----
  AVFilterContext *buffersink_ctx = nullptr;
  ret = avfilter_graph_create_filter (&buffersink_ctx, buffersink, "out",
                                      nullptr, nullptr, filter_graph);
  if (ret < 0)
    {
      print_ffmpeg_error (ret, "avfilter_graph_create_filter (buffersink)");
      avfilter_graph_free (&filter_graph);
      return retval;
    }

  // Set output pixel format
  enum AVPixelFormat pix_fmts[] = { AV_PIX_FMT_RGB24, AV_PIX_FMT_NONE };
  ret = av_opt_set_bin (buffersink_ctx, "pix_fmts", (const uint8_t *)pix_fmts,
                        sizeof (pix_fmts), AV_OPT_SEARCH_CHILDREN);
  if (ret < 0)
    {
      print_ffmpeg_error (ret, "av_opt_set_bin (pix_fmts)");
      avfilter_graph_free (&filter_graph);
      return retval;
    }

  // ---- 4. Parse filter description ----
  AVFilterInOut *outputs = avfilter_inout_alloc ();
  AVFilterInOut *inputs = avfilter_inout_alloc ();
  if (!outputs || !inputs)
    {
      error ("ffmpeg_video_filter: failed to allocate filter in/out");
      avfilter_inout_free (&outputs);
      avfilter_inout_free (&inputs);
      avfilter_graph_free (&filter_graph);
      return retval;
    }

  outputs->name = av_strdup ("in");
  outputs->filter_ctx = buffersrc_ctx;
  outputs->pad_idx = 0;
  outputs->next = nullptr;

  inputs->name = av_strdup ("out");
  inputs->filter_ctx = buffersink_ctx;
  inputs->pad_idx = 0;
  inputs->next = nullptr;

  ret = avfilter_graph_parse_ptr (filter_graph, filter_desc.c_str (),
                                  &inputs, &outputs, nullptr);
  if (ret < 0)
    {
      print_ffmpeg_error (ret, "avfilter_graph_parse_ptr");
      avfilter_inout_free (&outputs);
      avfilter_inout_free (&inputs);
      avfilter_graph_free (&filter_graph);
      return retval;
    }

  avfilter_inout_free (&outputs);
  avfilter_inout_free (&inputs);

  ret = avfilter_graph_config (filter_graph, nullptr);
  if (ret < 0)
    {
      print_ffmpeg_error (ret, "avfilter_graph_config");
      avfilter_graph_free (&filter_graph);
      return retval;
    }

  // ---- 5. Process frames ----
  AVFrame *frame = av_frame_alloc ();
  AVFrame *filt_frame = av_frame_alloc ();
  if (!frame || !filt_frame)
    {
      error ("ffmpeg_video_filter: failed to allocate frames");
      av_frame_free (&frame);
      av_frame_free (&filt_frame);
      avfilter_graph_free (&filter_graph);
      return retval;
    }

  // Output buffer - we need to know output dimensions
  // For simplicity, we assume same dimensions (or filter handles it)
  std::vector<uint8_t> filtered_data;
  int out_height = height;
  int out_width = width;

  for (int n = 0; n < n_frames; n++)
    {
      // Prepare input frame
      av_frame_unref (frame);
      frame->width = width;
      frame->height = height;
      frame->format = AV_PIX_FMT_RGB24;

      ret = av_frame_get_buffer (frame, 0);
      if (ret < 0)
        {
          print_ffmpeg_error (ret, "av_frame_get_buffer");
          break;
        }

      // Fill frame data from Octave array
      uint8_t *data = (uint8_t *)frame->data[0];
      for (int y = 0; y < height; y++)
        {
          for (int x = 0; x < width; x++)
            {
              for (int c = 0; c < 3; c++)
                {
                  data[y * frame->linesize[0] + x * 3 + c] =
                      (uint8_t)frames.elem (y + x * height + c * height * width + n * height * width * 3);
                }
            }
        }

      frame->pts = n;

      // Push into filter graph
      ret = av_buffersrc_add_frame (buffersrc_ctx, frame);
      if (ret < 0)
        {
          print_ffmpeg_error (ret, "av_buffersrc_add_frame");
          break;
        }

      // Pull filtered frame
      while (true)
        {
          av_frame_unref (filt_frame);
          ret = av_buffersink_get_frame (buffersink_ctx, filt_frame);
          if (ret == AVERROR (EAGAIN) || ret == AVERROR_EOF)
            break;
          if (ret < 0)
            {
              print_ffmpeg_error (ret, "av_buffersink_get_frame");
              break;
            }

          out_height = filt_frame->height;
          out_width = filt_frame->width;

          uint8_t *filt_data = (uint8_t *)filt_frame->data[0];
          int linesize = filt_frame->linesize[0];

          for (int y = 0; y < out_height; y++)
            {
              filtered_data.insert (filtered_data.end (),
                                    filt_data + y * linesize,
                                    filt_data + y * linesize + out_width * 3);
            }
        }
    }

  // Flush
  av_buffersrc_add_frame (buffersrc_ctx, NULL);
  while (true)
    {
      av_frame_unref (filt_frame);
      ret = av_buffersink_get_frame (buffersink_ctx, filt_frame);
      if (ret == AVERROR (EAGAIN) || ret == AVERROR_EOF)
        break;
      if (ret < 0)
        break;

      out_height = filt_frame->height;
      out_width = filt_frame->width;

      uint8_t *filt_data = (uint8_t *)filt_frame->data[0];
      int linesize = filt_frame->linesize[0];

      for (int y = 0; y < out_height; y++)
        {
          filtered_data.insert (filtered_data.end (),
                                filt_data + y * linesize,
                                filt_data + y * linesize + out_width * 3);
        }
    }

  // ---- 6. Build output ----
  int out_n_frames = filtered_data.size () / (out_width * out_height * 3);

  dim_vector out_dims (out_height, out_width, 3, out_n_frames);
  NDArray out_matrix (out_dims);

  int frame_size = out_width * out_height * 3;
  for (int n = 0; n < out_n_frames; n++)
    {
      int frame_offset = n * frame_size;
      for (int c = 0; c < 3; c++)
        {
          for (int y = 0; y < out_height; y++)
            {
              for (int x = 0; x < out_width; x++)
                {
                  int idx = frame_offset + y * out_width * 3 + x * 3 + c;
                  out_matrix.elem (y + x * out_height + c * out_height * out_width + n * out_height * out_width * 3) = filtered_data[idx];
                }
            }
        }
    }

  // ---- 7. Cleanup ----
  av_frame_free (&frame);
  av_frame_free (&filt_frame);
  avfilter_graph_free (&filter_graph);

  retval = octave_value (out_matrix);
  return retval;
}
