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
#include <libavutil/avutil.h>
#include <libavutil/frame.h>
#include <libavutil/imgutils.h>
#include <libswscale/swscale.h>
}

#include <octave/oct.h>
#include <octave/ov-base.h>
#include "print_ffmpeg_error.h"

/**
 * ffmpeg_video_open: 打开视频文件，返回视频流信息
 * 用法: [info, frames] = ffmpeg_video_open(filename)
 *       [info, frames, fps] = ffmpeg_video_open(filename, max_frames)
 *
 * info: 结构体(宽度/高度/编码/时长/帧率等)
 * frames: 视频帧数据 (HxWxCxN 四维数组, C=3 RGB)
 * fps: 帧率
 */

// 辅助函数：AVPixelFormat 转可读字符串
static std::string pix_fmt_to_string (AVPixelFormat fmt)
{
  const char *name = av_get_pix_fmt_name (fmt);
  return name ? std::string (name) : "unknown";
}

DEFUN_DLD (ffmpeg_video_open, args, nargout, "\
-*- texinfo -*-\n\
@deftypefn {Loadable Function} {[@var{info}, @var{frames}, @var{fps}]} = ffmpeg_video_open (@var{filename})\n\
@deftypefnx {Loadable Function} {[@var{info}, @var{frames}, @var{fps}]} = ffmpeg_video_open (@var{filename}, @var{max_frames})\n\
Open a video file and return stream information and optionally decoded frames.\n\
\n\
Input:\n\
@var{filename} - path to video file (string)\n\
@var{max_frames} - (optional) maximum number of frames to decode (default: all)\n\
\n\
Output (1 output):\n\
@var{info} - struct with fields: width, height, codec, duration, fps, pixel_format\n\
\n\
Output (2+ outputs):\n\
@var{info} - struct with stream information\n\
@var{frames} - HxWx3xN uint8 array (height, width, RGB channels, frame index)\n\
@var{fps} - frame rate (double)\n\
@end deftypefn\n\
")
{
  octave_value_list retval;

  if (args.length () < 1 || args.length () > 2)
    print_usage ();
  if (!args(0).is_string ())
    error ("ffmpeg_video_open: FILENAME must be a string");

  std::string filename = args(0).string_value ();

  int max_frames = -1; // decode all frames
  if (args.length () == 2)
    {
      if (!args(1).isnumeric ())
        error ("ffmpeg_video_open: MAX_FRAMES must be numeric");
      max_frames = args(1).int_value ();
    }

  AVFormatContext *fmt_ctx = nullptr;
  AVCodecContext *codec_ctx = nullptr;
  const AVCodec *codec = nullptr;
  SwsContext *sws_ctx = nullptr;
  AVFrame *frame = nullptr;
  AVFrame *rgb_frame = nullptr;
  AVPacket *pkt = nullptr;
  int ret = 0;

  // ---- 1. Open input file ----
  ret = avformat_open_input (&fmt_ctx, filename.c_str (), nullptr, nullptr);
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

  // ---- 2. Find best video stream ----
  int video_stream_idx = av_find_best_stream (fmt_ctx, AVMEDIA_TYPE_VIDEO,
                                              -1, -1, nullptr, 0);
  if (video_stream_idx < 0)
    {
      error ("ffmpeg_video_open: no video stream found in '%s'",
             filename.c_str ());
      avformat_close_input (&fmt_ctx);
      return retval;
    }

  AVStream *video_stream = fmt_ctx->streams[video_stream_idx];
  AVCodecParameters *codecpar = video_stream->codecpar;

  // ---- 3. Find and open decoder ----
  codec = avcodec_find_decoder (codecpar->codec_id);
  if (!codec)
    {
      error ("ffmpeg_video_open: decoder not found for codec %d",
             codecpar->codec_id);
      avformat_close_input (&fmt_ctx);
      return retval;
    }

  codec_ctx = avcodec_alloc_context3 (codec);
  if (!codec_ctx)
    {
      error ("ffmpeg_video_open: failed to allocate codec context");
      avformat_close_input (&fmt_ctx);
      return retval;
    }

  ret = avcodec_parameters_to_context (codec_ctx, codecpar);
  if (ret < 0)
    {
      print_ffmpeg_error (ret, "avcodec_parameters_to_context");
      avcodec_free_context (&codec_ctx);
      avformat_close_input (&fmt_ctx);
      return retval;
    }

  ret = avcodec_open2 (codec_ctx, codec, nullptr);
  if (ret < 0)
    {
      print_ffmpeg_error (ret, "avcodec_open2");
      avcodec_free_context (&codec_ctx);
      avformat_close_input (&fmt_ctx);
      return retval;
    }

  // ---- 4. Build info struct ----
  int width = codec_ctx->width;
  int height = codec_ctx->height;
  double fps = av_q2d (video_stream->avg_frame_rate);
  if (fps <= 0)
    fps = av_q2d (video_stream->r_frame_rate);
  if (fps <= 0)
    fps = 25.0; // default

  octave_map info;
  info.setfield ("filename", Cell (octave_value (filename)));
  info.setfield ("width", Cell (octave_value (width)));
  info.setfield ("height", Cell (octave_value (height)));
  info.setfield ("codec", Cell (octave_value (codec->name)));
  info.setfield ("pixel_format", Cell (octave_value (pix_fmt_to_string (codec_ctx->pix_fmt))));
  info.setfield ("fps", Cell (octave_value (fps)));

  if (fmt_ctx->duration != AV_NOPTS_VALUE)
    info.setfield ("duration", Cell (octave_value (fmt_ctx->duration / (double)AV_TIME_BASE)));
  else
    info.setfield ("duration", Cell (octave_value (0.0)));

  info.setfield ("bit_rate", Cell (octave_value ((int64_t)codec_ctx->bit_rate)));
  info.setfield ("stream_index", Cell (octave_value (video_stream_idx)));

  // If only 1 output, return info
  if (nargout <= 1)
    {
      retval(0) = octave_value (info);
      avcodec_free_context (&codec_ctx);
      avformat_close_input (&fmt_ctx);
      return retval;
    }

  // ---- 5. Decode video frames ----
  frame = av_frame_alloc ();
  rgb_frame = av_frame_alloc ();
  pkt = av_packet_alloc ();
  if (!frame || !rgb_frame || !pkt)
    {
      error ("ffmpeg_video_open: failed to allocate frame/packet");
      av_frame_free (&frame);
      av_frame_free (&rgb_frame);
      av_packet_free (&pkt);
      avcodec_free_context (&codec_ctx);
      avformat_close_input (&fmt_ctx);
      return retval;
    }

  // Allocate RGB frame buffer
  int rgb_size = av_image_get_buffer_size (AV_PIX_FMT_RGB24, width, height, 1);
  std::vector<uint8_t> rgb_buffer (rgb_size, 0);
  ret = av_image_fill_arrays (rgb_frame->data, rgb_frame->linesize,
                              rgb_buffer.data (), AV_PIX_FMT_RGB24,
                              width, height, 1);
  if (ret < 0)
    {
      print_ffmpeg_error (ret, "av_image_fill_arrays");
      av_frame_free (&frame);
      av_frame_free (&rgb_frame);
      av_packet_free (&pkt);
      avcodec_free_context (&codec_ctx);
      avformat_close_input (&fmt_ctx);
      return retval;
    }

  rgb_frame->width = width;
  rgb_frame->height = height;
  rgb_frame->format = AV_PIX_FMT_RGB24;

  // Set up sws scaler for RGB conversion
  sws_ctx = sws_getContext (width, height, codec_ctx->pix_fmt,
                            width, height, AV_PIX_FMT_RGB24,
                            SWS_BILINEAR, nullptr, nullptr, nullptr);
  if (!sws_ctx)
    {
      error ("ffmpeg_video_open: failed to create SwsContext");
      av_frame_free (&frame);
      av_frame_free (&rgb_frame);
      av_packet_free (&pkt);
      avcodec_free_context (&codec_ctx);
      avformat_close_input (&fmt_ctx);
      return retval;
    }

  // Read and decode frames
  std::vector<uint8_t> all_frames_data;
  int frame_count = 0;

  while (av_read_frame (fmt_ctx, pkt) >= 0)
    {
      if (pkt->stream_index != video_stream_idx)
        {
          av_packet_unref (pkt);
          continue;
        }

      ret = avcodec_send_packet (codec_ctx, pkt);
      if (ret < 0)
        {
          print_ffmpeg_error (ret, "avcodec_send_packet");
          av_packet_unref (pkt);
          break;
        }

      while (ret >= 0)
        {
          ret = avcodec_receive_frame (codec_ctx, frame);
          if (ret == AVERROR (EAGAIN) || ret == AVERROR_EOF)
            break;
          if (ret < 0)
            {
              print_ffmpeg_error (ret, "avcodec_receive_frame");
              break;
            }

          // Convert to RGB
          sws_scale (sws_ctx, frame->data, frame->linesize,
                     0, height, rgb_frame->data, rgb_frame->linesize);

          // Store frame data: interleaved RGB pixels
          int row_size = width * 3;
          for (int y = 0; y < height; y++)
            {
              uint8_t *row = rgb_frame->data[0] + y * rgb_frame->linesize[0];
              all_frames_data.insert (all_frames_data.end (), row, row + row_size);
            }

          frame_count++;
          av_frame_unref (frame);

          if (max_frames > 0 && frame_count >= max_frames)
            break;
        }

      av_packet_unref (pkt);

      if (max_frames > 0 && frame_count >= max_frames)
        break;
    }

  // Flush decoder
  ret = avcodec_send_packet (codec_ctx, nullptr);
  while (ret >= 0)
    {
      ret = avcodec_receive_frame (codec_ctx, frame);
      if (ret == AVERROR (EAGAIN) || ret == AVERROR_EOF)
        break;
      if (ret < 0)
        break;

      sws_scale (sws_ctx, frame->data, frame->linesize,
                 0, height, rgb_frame->data, rgb_frame->linesize);

      int row_size = width * 3;
      for (int y = 0; y < height; y++)
        {
          uint8_t *row = rgb_frame->data[0] + y * rgb_frame->linesize[0];
          all_frames_data.insert (all_frames_data.end (), row, row + row_size);
        }

      frame_count++;
      av_frame_unref (frame);

      if (max_frames > 0 && frame_count >= max_frames)
        break;
    }

  // ---- 6. Build output 4D array (H x W x 3 x N) ----
  int n_frames = frame_count;
  dim_vector out_dims (height, width, 3, n_frames);
  NDArray frames_matrix (out_dims);

  int frame_size = width * height * 3;
  for (int n = 0; n < n_frames; n++)
    {
      int frame_offset = n * frame_size;
      for (int c = 0; c < 3; c++)
        {
          for (int y = 0; y < height; y++)
            {
              for (int x = 0; x < width; x++)
                {
                  int idx = frame_offset + y * width * 3 + x * 3 + c;
                  frames_matrix.elem (y + x * height + c * height * width + n * height * width * 3) = all_frames_data[idx];
                }
            }
        }
    }

  // ---- 7. Cleanup ----
  sws_freeContext (sws_ctx);
  av_frame_free (&frame);
  av_frame_free (&rgb_frame);
  av_packet_free (&pkt);
  avcodec_free_context (&codec_ctx);
  avformat_close_input (&fmt_ctx);

  retval(0) = octave_value (info);
  retval(1) = octave_value (frames_matrix);
  retval(2) = octave_value (fps);

  return retval;
}
