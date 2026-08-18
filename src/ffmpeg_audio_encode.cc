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
#include <cstring>
extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/avutil.h>
#include <libavutil/frame.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
}

#include <octave/oct.h>
#include <octave/ov-base.h>
#include "print_ffmpeg_error.h"

/**
 * ffmpeg_audio_encode: 将音频数据编码写入文件
 * 用法: ffmpeg_audio_encode(audio_data, sample_rate, output_filename)
 *       ffmpeg_audio_encode(audio_data, sample_rate, output_filename, codec_name)
 *
 * audio_data: NxM 矩阵 (N个样本, M个声道)
 * sample_rate: 采样率 (Hz)
 * output_filename: 输出文件路径
 * codec_name: (可选) 编码器名称, 默认 libmp3lame
 */
DEFUN_DLD (ffmpeg_audio_encode, args, , "\
-*- texinfo -*-\n\
@deftypefn {Loadable Function} ffmpeg_audio_encode (@var{audio_data}, @var{sample_rate}, @var{output_filename})\n\
@deftypefnx {Loadable Function} ffmpeg_audio_encode (@var{audio_data}, @var{sample_rate}, @var{output_filename}, @var{codec_name})\n\
Encode audio data and write to a file.\n\
\n\
Input:\n\
@var{audio_data} - NxM numeric matrix (N samples, M channels)\n\
@var{sample_rate} - sample rate in Hz\n\
@var{output_filename} - output file path (string)\n\
@var{codec_name} - (optional) encoder name, e.g. 'libmp3lame', 'aac', 'pcm_s16le' (default: libmp3lame)\n\
@end deftypefn\n\
")
{
  octave_value retval;

  if (args.length () < 3 || args.length () > 4)
    print_usage ();

  if (!args(0).isnumeric ())
    error ("ffmpeg_audio_encode: AUDIO_DATA must be a numeric matrix");
  if (!args(1).isnumeric ())
    error ("ffmpeg_audio_encode: SAMPLE_RATE must be numeric");
  if (!args(2).is_string ())
    error ("ffmpeg_audio_encode: OUTPUT_FILENAME must be a string");

  NDArray audio_data = args(0).array_value ();
  int sample_rate = args(1).int_value ();
  std::string output_filename = args(2).string_value ();

  std::string codec_name = "libmp3lame";
  if (args.length () == 4)
    {
      if (!args(3).is_string ())
        error ("ffmpeg_audio_encode: CODEC_NAME must be a string");
      codec_name = args(3).string_value ();
    }

  // Validate audio data dimensions
  dim_vector dims = audio_data.dims ();
  int nb_samples = dims(0);
  int nb_channels = (dims.length () > 1) ? dims(1) : 1;

  if (nb_samples < 1 || nb_channels < 1)
    error ("ffmpeg_audio_encode: audio_data must have at least 1 sample and 1 channel");

  AVFormatContext *ofmt_ctx = nullptr;
  AVCodecContext *codec_ctx = nullptr;
  const AVCodec *codec = nullptr;
  AVStream *stream = nullptr;
  SwrContext *swr_ctx = nullptr;
  AVFrame *frame = nullptr;
  AVPacket *pkt = nullptr;
  int ret = 0;

  // ---- 1. Allocate output format context ----
  ret = avformat_alloc_output_context2 (&ofmt_ctx, nullptr, nullptr,
                                        output_filename.c_str ());
  if (ret < 0)
    {
      print_ffmpeg_error (ret, "avformat_alloc_output_context2");
      return retval;
    }

  // ---- 2. Find encoder ----
  codec = avcodec_find_encoder_by_name (codec_name.c_str ());
  if (!codec)
    {
      // Fall back to guessing from output extension
      codec = avcodec_find_encoder (ofmt_ctx->oformat->audio_codec);
      if (!codec)
        {
          error ("ffmpeg_audio_encode: encoder '%s' not found",
                 codec_name.c_str ());
          avformat_free_context (ofmt_ctx);
          return retval;
        }
    }

  // ---- 3. Create stream and codec context ----
  stream = avformat_new_stream (ofmt_ctx, codec);
  if (!stream)
    {
      error ("ffmpeg_audio_encode: failed to create new stream");
      avformat_free_context (ofmt_ctx);
      return retval;
    }

  codec_ctx = avcodec_alloc_context3 (codec);
  if (!codec_ctx)
    {
      error ("ffmpeg_audio_encode: failed to allocate codec context");
      avformat_free_context (ofmt_ctx);
      return retval;
    }

  // ---- 4. Set codec parameters ----
  codec_ctx->sample_rate = sample_rate;
  // FFmpeg 9 removed the sample_fmts field from AVCodec. Query the supported
  // sample formats through avcodec_get_supported_config instead.
  {
    const AVSampleFormat *fmts = nullptr;
    int nb_fmts = 0;
    if (avcodec_get_supported_config (nullptr, codec,
                                      AV_CODEC_CONFIG_SAMPLE_FORMAT, 0,
                                      (const void **)&fmts, &nb_fmts) >= 0
        && fmts && nb_fmts > 0)
      codec_ctx->sample_fmt = fmts[0];
    else
      codec_ctx->sample_fmt = AV_SAMPLE_FMT_FLTP;
  }
  av_channel_layout_default (&codec_ctx->ch_layout, nb_channels);
  codec_ctx->bit_rate = 128000; // default 128 kbps

  // Set quality for encoders that support it
  if (codec_ctx->codec_id == AV_CODEC_ID_MP3)
    {
      av_opt_set_int (codec_ctx->priv_data, "quality", 2, 0);
    }

  // Set time base
  stream->time_base = (AVRational){1, sample_rate};
  codec_ctx->time_base = stream->time_base;

  if (ofmt_ctx->oformat->flags & AVFMT_GLOBALHEADER)
    codec_ctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;

  // ---- 5. Open encoder ----
  ret = avcodec_open2 (codec_ctx, codec, nullptr);
  if (ret < 0)
    {
      print_ffmpeg_error (ret, "avcodec_open2");
      avcodec_free_context (&codec_ctx);
      avformat_free_context (ofmt_ctx);
      return retval;
    }

  // Copy codec parameters to stream
  ret = avcodec_parameters_from_context (stream->codecpar, codec_ctx);
  if (ret < 0)
    {
      print_ffmpeg_error (ret, "avcodec_parameters_from_context");
      avcodec_free_context (&codec_ctx);
      avformat_free_context (ofmt_ctx);
      return retval;
    }

  // ---- 6. Open output file ----
  if (!(ofmt_ctx->oformat->flags & AVFMT_NOFILE))
    {
      ret = avio_open (&ofmt_ctx->pb, output_filename.c_str (), AVIO_FLAG_WRITE);
      if (ret < 0)
        {
          print_ffmpeg_error (ret, "avio_open");
          avcodec_free_context (&codec_ctx);
          avformat_free_context (ofmt_ctx);
          return retval;
        }
    }

  // ---- 7. Write header ----
  ret = avformat_write_header (ofmt_ctx, nullptr);
  if (ret < 0)
    {
      print_ffmpeg_error (ret, "avformat_write_header");
      avcodec_free_context (&codec_ctx);
      if (ofmt_ctx && !(ofmt_ctx->oformat->flags & AVFMT_NOFILE))
        avio_closep (&ofmt_ctx->pb);
      avformat_free_context (ofmt_ctx);
      return retval;
    }

  // ---- 8. Prepare resampler (float -> encoder format) ----
  AVSampleFormat src_fmt = AV_SAMPLE_FMT_FLT;
  AVChannelLayout src_ch_layout;
  av_channel_layout_default (&src_ch_layout, nb_channels);

  // Declare encode-loop variables here (before any goto cleanup)
  int frame_size = 0;
  int total_samples = nb_samples;
  int sample_idx = 0;

  swr_ctx = swr_alloc ();
  if (!swr_ctx)
    {
      error ("ffmpeg_audio_encode: failed to allocate SwrContext");
      goto cleanup;
    }

  ret = swr_alloc_set_opts2 (&swr_ctx,
                             &codec_ctx->ch_layout, codec_ctx->sample_fmt, codec_ctx->sample_rate,
                             &src_ch_layout, src_fmt, sample_rate,
                             0, nullptr);
  if (ret < 0)
    {
      print_ffmpeg_error (ret, "swr_alloc_set_opts2");
      goto cleanup;
    }

  ret = swr_init (swr_ctx);
  if (ret < 0)
    {
      print_ffmpeg_error (ret, "swr_init");
      goto cleanup;
    }

  // ---- 9. Allocate frame and packet ----
  frame = av_frame_alloc ();
  pkt = av_packet_alloc ();
  if (!frame || !pkt)
    {
      error ("ffmpeg_audio_encode: failed to allocate frame/packet");
      goto cleanup;
    }

  frame->nb_samples = codec_ctx->frame_size ? codec_ctx->frame_size : 1024;
  frame->format = codec_ctx->sample_fmt;
  frame->sample_rate = codec_ctx->sample_rate;
  ret = av_channel_layout_copy (&frame->ch_layout, &codec_ctx->ch_layout);
  if (ret < 0)
    {
      print_ffmpeg_error (ret, "av_channel_layout_copy");
      goto cleanup;
    }

  ret = av_frame_get_buffer (frame, 0);
  if (ret < 0)
    {
      print_ffmpeg_error (ret, "av_frame_get_buffer");
      goto cleanup;
    }

  // ---- 10. Encode audio data ----
  frame_size = frame->nb_samples;
  total_samples = nb_samples;
  sample_idx = 0;

  while (sample_idx < total_samples)
    {
      int samples_to_process = std::min (frame_size, total_samples - sample_idx);

      // Fill the input frame with float data (interleaved -> planar)
      // We need to convert the interleaved data to planar for swr_convert
      float *src_ptr = (float *)malloc (samples_to_process * nb_channels * sizeof (float));
      for (int s = 0; s < samples_to_process; s++)
        {
          for (int c = 0; c < nb_channels; c++)
            {
              src_ptr[s * nb_channels + c] = audio_data (sample_idx + s, c);
            }
        }

      // Convert to planar float for swr
      uint8_t **src_planes = nullptr;
      int src_linesize = 0;
      av_samples_alloc_array_and_samples (&src_planes, &src_linesize,
                                          nb_channels, samples_to_process,
                                          AV_SAMPLE_FMT_FLT, 0);

      float *float_plane[8];
      for (int c = 0; c < nb_channels; c++)
        {
          float_plane[c] = (float *)src_planes[c];
          for (int s = 0; s < samples_to_process; s++)
            {
              float_plane[c][s] = audio_data (sample_idx + s, c);
            }
        }

      // Resample to encoder format
      int dst_nb_samples = av_rescale_rnd (
          swr_get_delay (swr_ctx, sample_rate) + samples_to_process,
          codec_ctx->sample_rate, sample_rate, AV_ROUND_UP);

      if (dst_nb_samples > frame_size)
        {
          av_frame_unref (frame);
          frame->nb_samples = dst_nb_samples;
          frame->format = codec_ctx->sample_fmt;
          frame->sample_rate = codec_ctx->sample_rate;
          av_channel_layout_copy (&frame->ch_layout, &codec_ctx->ch_layout);
          av_frame_get_buffer (frame, 0);
          frame_size = dst_nb_samples;
        }

      int converted = swr_convert (swr_ctx, frame->data, frame->nb_samples,
                                   (const uint8_t **)src_planes, samples_to_process);
      if (converted < 0)
        {
          print_ffmpeg_error (converted, "swr_convert");
          av_freep (&src_planes[0]);
          av_freep (&src_planes);
          free (src_ptr);
          break;
        }

      frame->pts = av_rescale_q (sample_idx,
                                  (AVRational){1, sample_rate},
                                  codec_ctx->time_base);
      frame->nb_samples = converted;

      // Send frame to encoder
      ret = avcodec_send_frame (codec_ctx, frame);
      if (ret < 0)
        {
          print_ffmpeg_error (ret, "avcodec_send_frame");
          av_freep (&src_planes[0]);
          av_freep (&src_planes);
          free (src_ptr);
          break;
        }

      // Receive packets
      while (ret >= 0)
        {
          ret = avcodec_receive_packet (codec_ctx, pkt);
          if (ret == AVERROR (EAGAIN) || ret == AVERROR_EOF)
            break;
          if (ret < 0)
            {
              print_ffmpeg_error (ret, "avcodec_receive_packet");
              break;
            }

          pkt->stream_index = stream->index;
          av_packet_rescale_ts (pkt, codec_ctx->time_base, stream->time_base);

          ret = av_interleaved_write_frame (ofmt_ctx, pkt);
          if (ret < 0)
            {
              print_ffmpeg_error (ret, "av_interleaved_write_frame");
            }
          av_packet_unref (pkt);
        }

      av_freep (&src_planes[0]);
      av_freep (&src_planes);
      free (src_ptr);

      sample_idx += samples_to_process;
    }

  // ---- 11. Flush encoder ----
  ret = avcodec_send_frame (codec_ctx, nullptr);
  while (ret >= 0)
    {
      ret = avcodec_receive_packet (codec_ctx, pkt);
      if (ret == AVERROR (EAGAIN) || ret == AVERROR_EOF)
        break;
      if (ret < 0)
        break;

      pkt->stream_index = stream->index;
      av_packet_rescale_ts (pkt, codec_ctx->time_base, stream->time_base);

      av_interleaved_write_frame (ofmt_ctx, pkt);
      av_packet_unref (pkt);
    }

  // ---- 12. Write trailer ----
  av_write_trailer (ofmt_ctx);

cleanup:
  // ---- 13. Cleanup ----
  av_frame_free (&frame);
  av_packet_free (&pkt);
  swr_free (&swr_ctx);
  avcodec_free_context (&codec_ctx);
  if (ofmt_ctx)
    {
      if (!(ofmt_ctx->oformat->flags & AVFMT_NOFILE))
        avio_closep (&ofmt_ctx->pb);
      avformat_free_context (ofmt_ctx);
    }

  retval = octave_value (0);
  return retval;
}
