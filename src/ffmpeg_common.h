// Copyright (C) 2024-2026 Yu Hongbo <yuhongbo@member.fsf.org>,
//                    CNOCTAVE <cnoctave@qq.com>
//
// This program is free software; you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free Software
// Foundation; either version 3 of the License, or (at your option) any later
// version.
//
// Shared helpers for the ffmpeg_* loadable functions that implement the
// usages described in the "FFmpeg实用宝典" tutorial collection.
//
// All helpers follow the same numeric convention:
//   audio : NxM double matrix, N samples, M channels, float in [-1, 1]
//   video : HxWx3xN uint8 array, planar RGB frames
//   images: HxWx3 uint8 array

#ifndef FFMPEG_COMMON_H
#define FFMPEG_COMMON_H

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/avutil.h>
#include <libavutil/frame.h>
#include <libavutil/channel_layout.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libavutil/mathematics.h>
#include <libavfilter/avfilter.h>
#include <libavfilter/buffersink.h>
#include <libavfilter/buffersrc.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

// ---------------------------------------------------------------------------
// Time parsing: accepts "HH:MM:SS.mmm", "MM:SS.mmm" or plain seconds.
// Returns seconds; negative on parse error.
// ---------------------------------------------------------------------------
static double
ff_parse_time (const std::string &s)
{
  if (s.empty ())
    return -1;
  // Plain number?
  bool numeric = true;
  for (size_t i = 0; i < s.size (); i++)
    {
      char c = s[i];
      if (! ((c >= '0' && c <= '9') || c == '.' || c == '-' || c == '+'))
        {
          numeric = false;
          break;
        }
    }
  if (numeric)
    return atof (s.c_str ());

  std::vector<double> parts;
  std::string cur;
  for (size_t i = 0; i <= s.size (); i++)
    {
      if (i == s.size () || s[i] == ':')
        {
          if (cur.empty ())
            return -1;
          parts.push_back (atof (cur.c_str ()));
          cur.clear ();
        }
      else
        cur += s[i];
    }
  double sec = 0;
  for (size_t i = 0; i < parts.size (); i++)
    sec = sec * 60 + parts[i];
  return sec;
}

// ---------------------------------------------------------------------------
// Open an input context and read stream information.
// ---------------------------------------------------------------------------
static int
ff_open_input (const std::string &filename, AVFormatContext **fmt_ctx)
{
  int ret = avformat_open_input (fmt_ctx, filename.c_str (), nullptr, nullptr);
  if (ret < 0)
    return ret;
  ret = avformat_find_stream_info (*fmt_ctx, nullptr);
  if (ret < 0)
    {
      avformat_close_input (fmt_ctx);
      return ret;
    }
  return 0;
}

// ---------------------------------------------------------------------------
// Open a decoder for a stream index.
// ---------------------------------------------------------------------------
static int
ff_open_decoder (AVFormatContext *fmt_ctx, int stream_idx,
                 AVCodecContext **codec_ctx)
{
  AVStream *st = fmt_ctx->streams[stream_idx];
  const AVCodec *codec = avcodec_find_decoder (st->codecpar->codec_id);
  if (! codec)
    return AVERROR_DECODER_NOT_FOUND;
  *codec_ctx = avcodec_alloc_context3 (codec);
  if (! *codec_ctx)
    return AVERROR (ENOMEM);
  int ret = avcodec_parameters_to_context (*codec_ctx, st->codecpar);
  if (ret < 0)
    {
      avcodec_free_context (codec_ctx);
      return ret;
    }
  ret = avcodec_open2 (*codec_ctx, codec, nullptr);
  if (ret < 0)
    {
      avcodec_free_context (codec_ctx);
      return ret;
    }
  return 0;
}

// ---------------------------------------------------------------------------
// Decode the best audio stream of a file into a planar float buffer.
//   start/duration : seconds (-1 = no limit)
//   out_rate       : requested sample rate (<=0 = keep source rate)
//   out_channels   : requested channel count (<=0 = keep source layout)
// Returns 0 on success; data is appended to `samples` (planar, channel-major)
// and `nb_samples`, `channels`, `sample_rate` are filled.
// ---------------------------------------------------------------------------
struct AudioData
{
  std::vector<float> data;   // channel-major planar samples
  int nb_samples = 0;
  int channels = 0;
  int sample_rate = 0;
  double duration = 0;
};

static int
ff_decode_audio (const std::string &filename, double start, double duration,
                 int out_rate, int out_channels, AudioData &out)
{
  AVFormatContext *fmt = nullptr;
  int ret = ff_open_input (filename, &fmt);
  if (ret < 0)
    return ret;

  int aidx = av_find_best_stream (fmt, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
  if (aidx < 0)
    {
      avformat_close_input (&fmt);
      return AVERROR_STREAM_NOT_FOUND;
    }

  AVCodecContext *dec = nullptr;
  ret = ff_open_decoder (fmt, aidx, &dec);
  if (ret < 0)
    {
      avformat_close_input (&fmt);
      return ret;
    }

  int src_rate = dec->sample_rate;
  int src_ch = dec->ch_layout.nb_channels;
  int dst_rate = out_rate > 0 ? out_rate : src_rate;
  int dst_ch = out_channels > 0 ? out_channels : src_ch;

  out.sample_rate = dst_rate;
  out.channels = dst_ch;

  // Seek to requested start time (accurate: decode from keyframe).
  if (start > 0)
    {
      int64_t ts = (int64_t)(start * AV_TIME_BASE);
      ret = avformat_seek_file (fmt, -1, ts - AV_TIME_BASE, ts, ts,
                               AVSEEK_FLAG_BACKWARD);
      if (ret >= 0)
        avcodec_flush_buffers (dec);
    }

  // Resampler: source FLT planer -> destination FLT planar.
  SwrContext *swr = nullptr;
  AVChannelLayout src_layout, dst_layout;
  av_channel_layout_default (&src_layout, src_ch);
  av_channel_layout_default (&dst_layout, dst_ch);
  ret = swr_alloc_set_opts2 (&swr, &dst_layout, AV_SAMPLE_FMT_FLTP, dst_rate,
                             &src_layout, dec->sample_fmt, src_rate, 0, nullptr);
  if (ret < 0 || ! swr)
    {
      if (swr)
        swr_free (&swr);
      avcodec_free_context (&dec);
      avformat_close_input (&fmt);
      return ret < 0 ? ret : AVERROR (ENOMEM);
    }
  ret = swr_init (swr);
  if (ret < 0)
    {
      swr_free (&swr);
      avcodec_free_context (&dec);
      avformat_close_input (&fmt);
      return ret;
    }

  AVPacket *pkt = av_packet_alloc ();
  AVFrame *frame = av_frame_alloc ();
  double end_time = duration > 0 ? start + duration : -1;

  while ((ret = av_read_frame (fmt, pkt)) >= 0)
    {
      if (pkt->stream_index != aidx)
        {
          av_packet_unref (pkt);
          continue;
        }
      ret = avcodec_send_packet (dec, pkt);
      av_packet_unref (pkt);
      if (ret < 0)
        continue;
      while ((ret = avcodec_receive_frame (dec, frame)) >= 0)
        {
          double pts = frame->best_effort_timestamp == AV_NOPTS_VALUE
                         ? 0
                         : (double)frame->best_effort_timestamp
                               * av_q2d (fmt->streams[aidx]->time_base);
          if (pts < start - 0.02)
            {
              av_frame_unref (frame);
              continue;
            }
          if (end_time > 0 && pts > end_time)
            {
              av_frame_unref (frame);
              avcodec_send_packet (dec, nullptr);
              while (avcodec_receive_frame (dec, frame) >= 0)
                av_frame_unref (frame);
              break;
            }

          int out_nb = swr_get_out_samples (swr, frame->nb_samples) + 8;
          std::vector<float> buf ((size_t)out_nb * dst_ch);
          uint8_t *planes_u8[AV_NUM_DATA_POINTERS] = { nullptr };
          float *planes[AV_NUM_DATA_POINTERS] = { nullptr };
          for (int c = 0; c < dst_ch; c++)
            {
              planes_u8[c] = (uint8_t *)(buf.data () + (size_t)c * out_nb);
              planes[c] = (float *)planes_u8[c];
            }
          int converted = swr_convert (swr, planes_u8, out_nb,
                                       (const uint8_t **)frame->extended_data,
                                       frame->nb_samples);
          if (converted > 0)
            {
              for (int s = 0; s < converted; s++)
                for (int c = 0; c < dst_ch; c++)
                  out.data.push_back (planes[c][s]);
              out.nb_samples += converted;
            }
          av_frame_unref (frame);
        }
      av_frame_unref (frame);
    }
  // Flush resampler
  {
    int out_nb = swr_get_out_samples (swr, 0) + 8;
    std::vector<float> buf ((size_t)out_nb * dst_ch);
    uint8_t *planes_u8[AV_NUM_DATA_POINTERS] = { nullptr };
    float *planes[AV_NUM_DATA_POINTERS] = { nullptr };
    for (int c = 0; c < dst_ch; c++)
      {
        planes_u8[c] = (uint8_t *)(buf.data () + (size_t)c * out_nb);
        planes[c] = (float *)planes_u8[c];
      }
    int converted = swr_convert (swr, planes_u8, out_nb, nullptr, 0);
    if (converted > 0)
      {
        for (int s = 0; s < converted; s++)
          for (int c = 0; c < dst_ch; c++)
            out.data.push_back (planes[c][s]);
        out.nb_samples += converted;
      }
  }

  // swr_convert hands us planar samples, but the push loops above appended
  // them interleaved (sample-major).  Every consumer of AudioData reads
  // channel-major: data[c * nb_samples + s].  For mono the two layouts are
  // identical, which hid this bug until a real stereo file was decoded.
  // Reorder the whole buffer once, here, so multi-frame input is handled too.
  if (dst_ch > 1 && out.nb_samples > 0)
    {
      std::vector<float> planar (out.data.size ());
      const size_t total = (size_t) out.nb_samples;
      for (size_t s = 0; s < total; s++)
        for (int c = 0; c < dst_ch; c++)
          planar[(size_t) c * total + s] = out.data[s * (size_t) dst_ch + (size_t) c];
      out.data.swap (planar);
    }

  out.duration = (double)out.nb_samples / dst_rate;
  swr_free (&swr);
  av_frame_free (&frame);
  av_packet_free (&pkt);
  avcodec_free_context (&dec);
  avformat_close_input (&fmt);
  return 0;
}

// ---------------------------------------------------------------------------
// Decode the best video stream of a file into RGB24 frames.
//   start/duration : seconds (-1 = no limit)
//   max_frames     : maximum frames to return (<=0 = no limit)
// Stores frames in `frames` as channel-major RGB planes (r plane, g plane,
// b plane), each of width*height; width/height/nb_frames are filled.
// ---------------------------------------------------------------------------
struct VideoData
{
  std::vector<uint8_t> data;   // channel-major: R plane, G plane, B plane
  int width = 0;
  int height = 0;
  int nb_frames = 0;
  double fps = 0;
};

static int
ff_decode_video (const std::string &filename, double start, double duration,
                 int max_frames, VideoData &out)
{
  AVFormatContext *fmt = nullptr;
  int ret = ff_open_input (filename, &fmt);
  if (ret < 0)
    return ret;

  int vidx = av_find_best_stream (fmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
  if (vidx < 0)
    {
      avformat_close_input (&fmt);
      return AVERROR_STREAM_NOT_FOUND;
    }

  AVCodecContext *dec = nullptr;
  ret = ff_open_decoder (fmt, vidx, &dec);
  if (ret < 0)
    {
      avformat_close_input (&fmt);
      return ret;
    }

  out.width = dec->width;
  out.height = dec->height;
  out.fps = av_q2d (fmt->streams[vidx]->avg_frame_rate);
  if (out.fps <= 0)
    out.fps = 25;

  if (start > 0)
    {
      int64_t ts = (int64_t)(start * AV_TIME_BASE);
      ret = avformat_seek_file (fmt, -1, ts - AV_TIME_BASE, ts, ts,
                               AVSEEK_FLAG_BACKWARD);
      if (ret >= 0)
        avcodec_flush_buffers (dec);
    }

  struct SwsContext *sws = sws_getContext (dec->width, dec->height,
                                           dec->pix_fmt,
                                           dec->width, dec->height,
                                           AV_PIX_FMT_RGB24,
                                           SWS_BILINEAR, nullptr, nullptr,
                                           nullptr);
  if (! sws)
    {
      avcodec_free_context (&dec);
      avformat_close_input (&fmt);
      return AVERROR (ENOMEM);
    }

  int frame_size = av_image_get_buffer_size (AV_PIX_FMT_RGB24, dec->width,
                                             dec->height, 1);
  std::vector<uint8_t> rgb ((size_t)frame_size);
  AVPacket *pkt = av_packet_alloc ();
  AVFrame *frame = av_frame_alloc ();
  double end_time = duration > 0 ? start + duration : -1;
  bool stop = false;

  while (! stop && (ret = av_read_frame (fmt, pkt)) >= 0)
    {
      if (pkt->stream_index != vidx)
        {
          av_packet_unref (pkt);
          continue;
        }
      ret = avcodec_send_packet (dec, pkt);
      av_packet_unref (pkt);
      if (ret < 0)
        continue;
      while ((ret = avcodec_receive_frame (dec, frame)) >= 0)
        {
          double pts = frame->best_effort_timestamp == AV_NOPTS_VALUE
                         ? 0
                         : (double)frame->best_effort_timestamp
                               * av_q2d (fmt->streams[vidx]->time_base);
          if (pts < start - 0.05)
            {
              av_frame_unref (frame);
              continue;
            }
          if (end_time > 0 && pts > end_time)
            {
              av_frame_unref (frame);
              stop = true;
              break;
            }
          uint8_t *dst[1] = { rgb.data () };
          int dst_stride[1] = { 3 * dec->width };
          sws_scale (sws, (const uint8_t *const *)frame->data, frame->linesize,
                     0, dec->height, dst, dst_stride);
          // Deinterleave RGB -> channel-major planes
          int wh = dec->width * dec->height;
          out.data.resize ((size_t)(out.nb_frames + 1) * 3 * wh);
          uint8_t *base = out.data.data () + (size_t)out.nb_frames * 3 * wh;
          for (int i = 0, p = 0; i < wh; i++, p += 3)
            {
              base[i] = rgb[p];
              base[wh + i] = rgb[p + 1];
              base[2 * wh + i] = rgb[p + 2];
            }
          out.nb_frames++;
          av_frame_unref (frame);
          if (max_frames > 0 && out.nb_frames >= max_frames)
            {
              stop = true;
              break;
            }
        }
      av_frame_unref (frame);
    }

  sws_freeContext (sws);
  av_frame_free (&frame);
  av_packet_free (&pkt);
  avcodec_free_context (&dec);
  avformat_close_input (&fmt);
  return 0;
}

// ---------------------------------------------------------------------------
// Convert a planar float AudioData to an Octave NDArray (N x channels).
// ---------------------------------------------------------------------------
static NDArray
ff_audio_to_ndarray (const AudioData &a)
{
  dim_vector dims (a.nb_samples, a.channels);
  NDArray m (dims);
  for (int s = 0; s < a.nb_samples; s++)
    for (int c = 0; c < a.channels; c++)
      m (s, c) = a.data[(size_t)c * a.nb_samples + s];
  return m;
}

// ---------------------------------------------------------------------------
// Convert a channel-major VideoData to Octave uint8 NDArray H x W x 3 x N.
// ---------------------------------------------------------------------------
static uint8NDArray
ff_video_to_ndarray (const VideoData &v)
{
  dim_vector dims (v.height, v.width, 3, v.nb_frames);
  uint8NDArray arr (dims);
  int wh = v.width * v.height;
  for (int n = 0; n < v.nb_frames; n++)
    {
      const uint8_t *base = v.data.data () + (size_t)n * 3 * wh;
      for (int c = 0; c < 3; c++)
        for (int y = 0; y < v.height; y++)
          for (int x = 0; x < v.width; x++)
            // Octave arrays are column-major: (y, x) lives at y + x * height.
            // The source buffer is row-major RGB, hence y * width + x there.
            arr ((octave_idx_type)(y + x * v.height + c * wh + n * 3 * wh)) =
              base[c * wh + y * v.width + x];
    }
  return arr;
}

// ---------------------------------------------------------------------------
// Field lookup for option structs.  Implemented through fieldnames() because
// octave_scalar_map::contains() is not available on every Octave version.
// ---------------------------------------------------------------------------
static bool
ff_struct_has_field (const octave_scalar_map &s, const std::string &name)
{
  string_vector keys = s.fieldnames ();
  for (octave_idx_type i = 0; i < keys.numel (); i++)
    if (keys(i) == name)
      return true;
  return false;
}

// ---------------------------------------------------------------------------
// Convert a vector of scalar maps into an Octave struct array (N x 1).
// ---------------------------------------------------------------------------
static octave_value
ff_maps_to_struct_array (const std::vector<octave_scalar_map> &maps)
{
  if (maps.empty ())
    return octave_value (octave_map ());
  string_vector keys = maps[0].fieldnames ();
  octave_idx_type n = keys.numel ();
  octave_map arr (dim_vector ((octave_idx_type)maps.size (), 1), keys);
  for (octave_idx_type k = 0; k < n; k++)
    {
      std::string key = keys(k);
      Cell col ((octave_idx_type)maps.size (), 1);
      for (size_t i = 0; i < maps.size (); i++)
        col((octave_idx_type)i) = maps[i].getfield (key);
      arr.setfield (key, col);
    }
  return octave_value (arr);
}

#endif // FFMPEG_COMMON_H
