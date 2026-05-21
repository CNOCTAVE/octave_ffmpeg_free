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
 * ffmpeg_video_to_images: 从视频中提取帧并保存为图像文件
 * 用法: ffmpeg_video_to_images(filename, output_pattern, max_frames)
 * 示例: ffmpeg_video_to_images('input.mp4', 'frame_%04d.png', 100)
 *
 * 或返回帧数据:
 *   frames = ffmpeg_video_to_images(filename)
 *
 * 帧数据格式: HxWx3xN uint8 数组
 */
DEFUN_DLD (ffmpeg_video_to_images, args, nargout, "\
-*- texinfo -*-\n\
@deftypefn {Loadable Function} {[@var{frames}, @var{info}]} = ffmpeg_video_to_images (@var{filename})\n\
@deftypefnx {Loadable Function} ffmpeg_video_to_images (@var{filename}, @var{output_pattern})\n\
@deftypefnx {Loadable Function} ffmpeg_video_to_images (@var{filename}, @var{output_pattern}, @var{max_frames})\n\
Extract frames from a video file.\n\
\n\
Input:\n\
@var{filename} - input video file\n\
@var{output_pattern} - (optional) output filename pattern (e.g. 'frame_%%04d.png')\n\
  If provided, frames are saved to disk and function returns count.\n\
  If omitted, frames are returned as HxWx3xN uint8 array.\n\
@var{max_frames} - (optional) maximum number of frames to extract\n\
\n\
Output:\n\
@var{frames} - HxWx3xN uint8 array (if no output_pattern)\n\
@var{info} - struct with extraction information\n\
@end deftypefn\n\
")
{
  octave_value_list retval;

  if (args.length () < 1 || args.length () > 3)
    print_usage ();
  if (!args(0).is_string ())
    error ("ffmpeg_video_to_images: FILENAME must be a string");

  std::string filename = args(0).string_value ();
  bool save_to_disk = false;
  std::string output_pattern;
  int max_frames = -1;

  if (args.length () >= 2)
    {
      if (!args(1).is_string ())
        error ("ffmpeg_video_to_images: OUTPUT_PATTERN must be a string");
      output_pattern = args(1).string_value ();
      save_to_disk = true;
    }

  if (args.length () == 3)
    {
      if (!args(2).isnumeric ())
        error ("ffmpeg_video_to_images: MAX_FRAMES must be numeric");
      max_frames = args(2).int_value ();
    }

  AVFormatContext *fmt_ctx = nullptr;
  AVCodecContext *codec_ctx = nullptr;
  const AVCodec *codec = nullptr;
  SwsContext *sws_ctx = nullptr;
  AVFrame *frame = nullptr;
  AVFrame *rgb_frame = nullptr;
  AVPacket *pkt = nullptr;
  int ret = 0;

  // ---- 1. Open input ----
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

  int video_stream_idx = av_find_best_stream (fmt_ctx, AVMEDIA_TYPE_VIDEO,
                                              -1, -1, nullptr, 0);
  if (video_stream_idx < 0)
    {
      error ("ffmpeg_video_to_images: no video stream found");
      avformat_close_input (&fmt_ctx);
      return retval;
    }

  AVCodecParameters *codecpar = fmt_ctx->streams[video_stream_idx]->codecpar;

  codec = avcodec_find_decoder (codecpar->codec_id);
  if (!codec)
    {
      error ("ffmpeg_video_to_images: decoder not found");
      avformat_close_input (&fmt_ctx);
      return retval;
    }

  codec_ctx = avcodec_alloc_context3 (codec);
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

  int width = codec_ctx->width;
  int height = codec_ctx->height;

  // ---- 2. Prepare RGB conversion ----
  frame = av_frame_alloc ();
  rgb_frame = av_frame_alloc ();
  pkt = av_packet_alloc ();
  if (!frame || !rgb_frame || !pkt)
    {
      error ("ffmpeg_video_to_images: failed to allocate frame/packet");
      av_frame_free (&frame);
      av_frame_free (&rgb_frame);
      av_packet_free (&pkt);
      avcodec_free_context (&codec_ctx);
      avformat_close_input (&fmt_ctx);
      return retval;
    }

  int rgb_size = av_image_get_buffer_size (AV_PIX_FMT_RGB24, width, height, 1);
  std::vector<uint8_t> rgb_buffer (rgb_size, 0);
  av_image_fill_arrays (rgb_frame->data, rgb_frame->linesize,
                        rgb_buffer.data (), AV_PIX_FMT_RGB24,
                        width, height, 1);
  rgb_frame->width = width;
  rgb_frame->height = height;
  rgb_frame->format = AV_PIX_FMT_RGB24;

  sws_ctx = sws_getContext (width, height, codec_ctx->pix_fmt,
                            width, height, AV_PIX_FMT_RGB24,
                            SWS_BILINEAR, nullptr, nullptr, nullptr);
  if (!sws_ctx)
    {
      error ("ffmpeg_video_to_images: failed to create SwsContext");
      av_frame_free (&frame);
      av_frame_free (&rgb_frame);
      av_packet_free (&pkt);
      avcodec_free_context (&codec_ctx);
      avformat_close_input (&fmt_ctx);
      return retval;
    }

  // ---- 3. Decode frames ----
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

          // Store raw RGB data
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

  // Flush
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

  // ---- 4. Output ----
  octave_map info_map;
  info_map.setfield ("frame_count", Cell (octave_value (frame_count)));
  info_map.setfield ("width", Cell (octave_value (width)));
  info_map.setfield ("height", Cell (octave_value (height)));

  if (save_to_disk)
    {
      // Save each frame as PPM (simplest format, no extra deps)
      // Note: For PNG/JPEG, you'd need libavcodec encoders
      // Here we use a simple PPM binary format
      for (int n = 0; n < frame_count; n++)
        {
          char outname[1024];
          snprintf (outname, sizeof (outname), output_pattern.c_str (), n);

          FILE *f = fopen (outname, "wb");
          if (!f)
            {
              warning ("ffmpeg_video_to_images: could not open '%s' for writing",
                       outname);
              continue;
            }

          // Write PPM header
          fprintf (f, "P6\n%d %d\n255\n", width, height);

          // Write pixel data
          int frame_offset = n * width * height * 3;
          for (int y = 0; y < height; y++)
            {
              for (int x = 0; x < width; x++)
                {
                  int idx = frame_offset + (y * width + x) * 3;
                  fwrite (&all_frames_data[idx], 1, 3, f);
                }
            }

          fclose (f);
        }

      retval(0) = octave_value (frame_count);
      retval(1) = octave_value (info_map);
    }
  else
    {
      // Return as 4D array
      dim_vector out_dims (height, width, 3, frame_count);
      NDArray frames_matrix (out_dims);

      int frame_size = width * height * 3;
      for (int n = 0; n < frame_count; n++)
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

      retval(0) = octave_value (frames_matrix);
      retval(1) = octave_value (info_map);
    }

  // ---- 5. Cleanup ----
  sws_freeContext (sws_ctx);
  av_frame_free (&frame);
  av_frame_free (&rgb_frame);
  av_packet_free (&pkt);
  avcodec_free_context (&codec_ctx);
  avformat_close_input (&fmt_ctx);

  return retval;
}
