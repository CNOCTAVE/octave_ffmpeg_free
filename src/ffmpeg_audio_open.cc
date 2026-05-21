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
#include <libavutil/channel_layout.h>
#include <libswresample/swresample.h>
}

#include <octave/oct.h>
#include <octave/ov-base.h>
#include "print_ffmpeg_error.h"

/**
 * ffmpeg_audio_open: 打开音频文件，返回音频流信息
 * 用法: [info, audio_data, sample_rate] = ffmpeg_audio_open(filename)
 * 返回: info结构体(采样率/声道/格式/时长), audio_data矩阵(帧数据), sample_rate
 *
 * 如果只有1个输出参数，只返回info信息，不读取音频数据
 * 如果有2+个输出参数，读取并解码全部音频数据
 */

// 辅助函数：AVSampleFormat 转 Octave 可读字符串
static std::string sample_fmt_to_string (AVSampleFormat fmt)
{
  switch (fmt)
    {
    case AV_SAMPLE_FMT_U8:   return "u8";
    case AV_SAMPLE_FMT_S16:  return "s16";
    case AV_SAMPLE_FMT_S32:  return "s32";
    case AV_SAMPLE_FMT_FLT:  return "flt";
    case AV_SAMPLE_FMT_DBL:  return "dbl";
    case AV_SAMPLE_FMT_U8P:  return "u8p";
    case AV_SAMPLE_FMT_S16P: return "s16p";
    case AV_SAMPLE_FMT_S32P: return "s32p";
    case AV_SAMPLE_FMT_FLTP: return "fltp";
    case AV_SAMPLE_FMT_DBLP: return "dblp";
    default:                 return "unknown";
    }
}

DEFUN_DLD (ffmpeg_audio_open, args, nargout, "\
-*- texinfo -*-\n\
@deftypefn {Loadable Function} {[@var{info}, @var{audio_data}, @var{sample_rate}]} = ffmpeg_audio_open (@var{filename})\n\
Open an audio file and return stream information and optionally decoded audio data.\n\
\n\
Input:\n\
@var{filename} - path to audio file (string)\n\
\n\
Output (1 output):\n\
@var{info} - struct with fields: sample_rate, channels, format, duration, bit_rate, codec\n\
\n\
Output (2+ outputs):\n\
@var{info} - struct with stream information\n\
@var{audio_data} - Nx2 matrix of decoded audio samples (N samples, interleaved channels)\n\
@var{sample_rate} - sample rate in Hz\n\
@end deftypefn\n\
")
{
  octave_value_list retval;

  if (args.length () != 1)
    print_usage ();
  if (!args(0).is_string ())
    error ("ffmpeg_audio_open: FILENAME must be a string");
  if (args(0).isempty ())
    error ("ffmpeg_audio_open: FILENAME must not be empty");

  std::string filename = args(0).string_value ();

  AVFormatContext *fmt_ctx = nullptr;
  AVCodecContext *codec_ctx = nullptr;
  const AVCodec *codec = nullptr;
  SwrContext *swr_ctx = nullptr;
  AVFrame *frame = nullptr;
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

  // ---- 2. Find best audio stream ----
  int audio_stream_idx = av_find_best_stream (fmt_ctx, AVMEDIA_TYPE_AUDIO,
                                              -1, -1, nullptr, 0);
  if (audio_stream_idx < 0)
    {
      error ("ffmpeg_audio_open: no audio stream found in '%s'",
             filename.c_str ());
      avformat_close_input (&fmt_ctx);
      return retval;
    }

  AVStream *audio_stream = fmt_ctx->streams[audio_stream_idx];
  AVCodecParameters *codecpar = audio_stream->codecpar;

  // ---- 3. Find and open decoder ----
  codec = avcodec_find_decoder (codecpar->codec_id);
  if (!codec)
    {
      error ("ffmpeg_audio_open: decoder not found for codec %d",
             codecpar->codec_id);
      avformat_close_input (&fmt_ctx);
      return retval;
    }

  codec_ctx = avcodec_alloc_context3 (codec);
  if (!codec_ctx)
    {
      error ("ffmpeg_audio_open: failed to allocate codec context");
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
  octave_map info;
  info.setfield ("filename", Cell (octave_value (filename)));
  info.setfield ("sample_rate", Cell (octave_value (codec_ctx->sample_rate)));
  info.setfield ("channels", Cell (octave_value (codec_ctx->ch_layout.nb_channels)));
  info.setfield ("format", Cell (octave_value (sample_fmt_to_string (codec_ctx->sample_fmt))));
  info.setfield ("codec", Cell (octave_value (codec->name)));

  if (fmt_ctx->duration != AV_NOPTS_VALUE)
    {
      double duration_sec = fmt_ctx->duration / (double)AV_TIME_BASE;
      info.setfield ("duration", Cell (octave_value (duration_sec)));
    }
  else
    {
      info.setfield ("duration", Cell (octave_value (0.0)));
    }

  info.setfield ("bit_rate", Cell (octave_value ((int64_t)codec_ctx->bit_rate)));
  info.setfield ("stream_index", Cell (octave_value (audio_stream_idx)));

  // If only 1 output, return info and clean up
  if (nargout <= 1)
    {
      retval(0) = octave_value (info);
      avcodec_free_context (&codec_ctx);
      avformat_close_input (&fmt_ctx);
      return retval;
    }

  // ---- 5. Decode all audio data ----
  // Target format: FLTP (float planar) for Octave compatibility
  int dst_nb_channels = 2;
  int dst_sample_rate = codec_ctx->sample_rate;
  AVSampleFormat dst_sample_fmt = AV_SAMPLE_FMT_FLT;

  // Use input channel layout if available
  if (codec_ctx->ch_layout.nb_channels > 0)
    {
      dst_nb_channels = codec_ctx->ch_layout.nb_channels;
      av_channel_layout_default (&codec_ctx->ch_layout, dst_nb_channels);
    }

  // Create resampler context for converting to FLT planar
  swr_ctx = swr_alloc ();
  if (!swr_ctx)
    {
      error ("ffmpeg_audio_open: failed to allocate SwrContext");
      avcodec_free_context (&codec_ctx);
      avformat_close_input (&fmt_ctx);
      return retval;
    }

  AVChannelLayout src_ch_layout = codec_ctx->ch_layout;
  AVChannelLayout dst_ch_layout_obj;

  av_channel_layout_default (&dst_ch_layout_obj, dst_nb_channels);

  ret = swr_alloc_set_opts2 (&swr_ctx,
                             &dst_ch_layout_obj, dst_sample_fmt, dst_sample_rate,
                             &src_ch_layout, codec_ctx->sample_fmt, codec_ctx->sample_rate,
                             0, nullptr);
  if (ret < 0)
    {
      print_ffmpeg_error (ret, "swr_alloc_set_opts2");
      swr_free (&swr_ctx);
      avcodec_free_context (&codec_ctx);
      avformat_close_input (&fmt_ctx);
      return retval;
    }

  ret = swr_init (swr_ctx);
  if (ret < 0)
    {
      print_ffmpeg_error (ret, "swr_init");
      swr_free (&swr_ctx);
      avcodec_free_context (&codec_ctx);
      avformat_close_input (&fmt_ctx);
      return retval;
    }

  frame = av_frame_alloc ();
  pkt = av_packet_alloc ();
  if (!frame || !pkt)
    {
      error ("ffmpeg_audio_open: failed to allocate frame or packet");
      av_frame_free (&frame);
      av_packet_free (&pkt);
      swr_free (&swr_ctx);
      avcodec_free_context (&codec_ctx);
      avformat_close_input (&fmt_ctx);
      return retval;
    }

  // Buffer for decoded samples
  std::vector<float> all_samples;
  uint8_t **dst_data = nullptr;
  int dst_linesize = 0;
  int dst_nb_samples_max = 1024;

  ret = av_samples_alloc_array_and_samples (&dst_data, &dst_linesize,
                                            dst_nb_channels, dst_nb_samples_max,
                                            dst_sample_fmt, 0);
  if (ret < 0)
    {
      print_ffmpeg_error (ret, "av_samples_alloc_array_and_samples");
      av_frame_free (&frame);
      av_packet_free (&pkt);
      swr_free (&swr_ctx);
      avcodec_free_context (&codec_ctx);
      avformat_close_input (&fmt_ctx);
      return retval;
    }

  // Read packets and decode
  while (av_read_frame (fmt_ctx, pkt) >= 0)
    {
      if (pkt->stream_index != audio_stream_idx)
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

          // Convert to float planar
          int dst_nb_samples = av_rescale_rnd (
              swr_get_delay (swr_ctx, frame->sample_rate) + frame->nb_samples,
              dst_sample_rate, frame->sample_rate, AV_ROUND_UP);

          if (dst_nb_samples > dst_nb_samples_max)
            {
              av_freep (&dst_data[0]);
              ret = av_samples_alloc_array_and_samples (
                  &dst_data, &dst_linesize, dst_nb_channels,
                  dst_nb_samples, dst_sample_fmt, 0);
              if (ret < 0)
                {
                  print_ffmpeg_error (ret, "av_samples_alloc_array_and_samples");
                  break;
                }
              dst_nb_samples_max = dst_nb_samples;
            }

          int converted = swr_convert (swr_ctx, dst_data, dst_nb_samples,
                                       (const uint8_t **)frame->extended_data,
                                       frame->nb_samples);
          if (converted < 0)
            {
              print_ffmpeg_error (converted, "swr_convert");
              break;
            }

          // Interleave channels: write as [sample1_ch1, sample1_ch2, sample2_ch1, sample2_ch2, ...]
          float *dst_ptr = (float *)dst_data[0];
          for (int s = 0; s < converted; s++)
            {
              for (int c = 0; c < dst_nb_channels; c++)
                {
                  all_samples.push_back (dst_ptr[s + c * converted]);
                }
            }

          av_frame_unref (frame);
        }

      av_packet_unref (pkt);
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

      int dst_nb_samples = av_rescale_rnd (
          swr_get_delay (swr_ctx, frame->sample_rate) + frame->nb_samples,
          dst_sample_rate, frame->sample_rate, AV_ROUND_UP);

      if (dst_nb_samples > dst_nb_samples_max)
        {
          av_freep (&dst_data[0]);
          ret = av_samples_alloc_array_and_samples (
              &dst_data, &dst_linesize, dst_nb_channels,
              dst_nb_samples, dst_sample_fmt, 0);
          if (ret < 0)
            break;
          dst_nb_samples_max = dst_nb_samples;
        }

      int converted = swr_convert (swr_ctx, dst_data, dst_nb_samples,
                                   (const uint8_t **)frame->extended_data,
                                   frame->nb_samples);
      if (converted > 0)
        {
          float *dst_ptr = (float *)dst_data[0];
          for (int s = 0; s < converted; s++)
            {
              for (int c = 0; c < dst_nb_channels; c++)
                {
                  all_samples.push_back (dst_ptr[s + c * converted]);
                }
            }
        }
      av_frame_unref (frame);
    }

  // ---- 6. Build output matrices ----
  int total_samples = all_samples.size () / dst_nb_channels;
  dim_vector dim (total_samples, dst_nb_channels);
  NDArray audio_matrix (dim);

  for (int s = 0; s < total_samples; s++)
    {
      for (int c = 0; c < dst_nb_channels; c++)
        {
          audio_matrix (s, c) = all_samples[s * dst_nb_channels + c];
        }
    }

  // ---- 7. Cleanup ----
  if (dst_data)
    av_freep (&dst_data[0]);
  av_freep (&dst_data);
  av_frame_free (&frame);
  av_packet_free (&pkt);
  swr_free (&swr_ctx);
  avcodec_free_context (&codec_ctx);
  avformat_close_input (&fmt_ctx);

  retval(0) = octave_value (info);
  retval(1) = octave_value (audio_matrix);
  retval(2) = octave_value (dst_sample_rate);

  return retval;
}
