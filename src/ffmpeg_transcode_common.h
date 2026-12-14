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
//
// Shared file-to-file transcoding engine used by the ffmpeg_* functions that
// implement the "FFmpeg实用宝典" command-line usages through the FFmpeg
// libraries instead of the ffmpeg(1) program.
//
// Supported: trimming (start/end/duration), stream copy, re-encoding with
// explicit codec/bitrate/scale/fps/sample-rate/pixel-format, simple per-stream
// filtergraphs (video_filter / audio_filter) and full filter_complex graphs
// with the tutorial's "[0:v]" style labels.

#ifndef FFMPEG_TRANSCODE_COMMON_H
#define FFMPEG_TRANSCODE_COMMON_H

#include "ffmpeg_common.h"

static std::string
fft_errstr (int code)
{
  char buf[AV_ERROR_MAX_STRING_SIZE] = { 0 };
  av_strerror (code, buf, sizeof (buf));
  return std::string (buf);
}


// A decoder sometimes reports a channel count without a usable layout
// ({order NATIVE, nb_channels 1, mask 0}), which both the abuffer filter and
// the encoders reject.  Turn anything like that into a canonical layout.
static AVChannelLayout
fft_normalize_layout (const AVChannelLayout *in, int fallback_nb)
{
  AVChannelLayout out = { };
  if (in && in->nb_channels > 0)
    {
      if (in->order == AV_CHANNEL_ORDER_CUSTOM)
        {
          if (av_channel_layout_copy (&out, in) >= 0)
            return out;
        }
      else if (in->order == AV_CHANNEL_ORDER_NATIVE && in->u.mask != 0)
        {
          if (av_channel_layout_copy (&out, in) >= 0)
            return out;
        }
      av_channel_layout_default (&out, in->nb_channels);
      return out;
    }
  av_channel_layout_default (&out, fallback_nb > 0 ? fallback_nb : 2);
  return out;
}

// ---------------------------------------------------------------------------
// One transcoding job.
// ---------------------------------------------------------------------------
struct FFTask
{
  std::vector<std::string> inputs;
  std::string output;

  double start = 0;        // input seek, seconds
  double end = -1;         // absolute end time, seconds (-1 = unused)
  double duration = -1;    // duration from start, seconds (-1 = unused)
  int64_t loop = 0;        // extra repeats of the first input (0 = play once)

  // Per-input trim windows, used when the tutorials cut two inputs differently
  // (ffmpeg -ss 10 -t 5 -i a -ss 1 -t 5 -i b).  Empty = use start/duration on
  // the first input and no trimming on the others.
  std::vector<double> in_start;
  std::vector<double> in_dur;

  bool copy = false;       // stream copy, no decoding
  bool video = true;       // keep the video stream
  bool audio = true;       // keep the audio stream
  bool subtitle = false;   // copy the first subtitle stream (copy mode only)

  int video_input = 0;     // index of the input that provides the video
  int audio_input = 0;     // index of the input that provides the audio
  int subtitle_input = 0;  // index of the input that provides the subtitle

  // When a filtergraph only produces one stream the other one can still be
  // taken straight from an input and encoded separately (ffmpeg -map 0:a).
  int map_video_from_input = -1;
  int map_audio_from_input = -1;

  std::string force_input_format;   // e.g. "concat"

  bool keep_metadata = true;   // false == -map_metadata -1
  int video_track_timescale = 0;  // -video_track_timescale, 0 = keep

  std::string vfilter;     // simple video filtergraph, e.g. "hflip"
  std::string afilter;     // simple audio filtergraph, e.g. "atempo=1.5"
  std::string filter_complex;  // full graph using [0:v] / [1:a] labels

  std::string vcodec;      // encoder name, "" = container default
  std::string acodec;
  int64_t vbitrate = 0;
  int64_t abitrate = 0;

  int width = 0;           // scale (0 = keep)
  int height = 0;
  int fps = 0;             // 0 = keep
  int sample_rate = 0;     // 0 = keep
  int channels = 0;        // 0 = keep
  std::string pix_fmt;     // "" = encoder default

  bool shortest = false;
  std::vector<std::pair<std::string, std::string>> metadata;
};

// ---------------------------------------------------------------------------
// Codec helpers
// ---------------------------------------------------------------------------
static const AVCodec *
fft_choose_encoder (AVFormatContext *ofmt, AVMediaType type,
                    const std::string &name, std::string &err)
{
  if (! name.empty ())
    {
      const AVCodec *c = avcodec_find_encoder_by_name (name.c_str ());
      if (! c)
        {
          const AVCodecDescriptor *d = avcodec_descriptor_get_by_name (name.c_str ());
          if (d)
            c = avcodec_find_encoder (d->id);
        }
      if (! c)
        {
          err = "encoder '" + name + "' not found";
          return nullptr;
        }
      if (c->type != type)
        {
          err = std::string ("'") + c->name + "' is not a "
                + (type == AVMEDIA_TYPE_VIDEO ? "video" : "audio") + " encoder";
          return nullptr;
        }
      if (avformat_query_codec (ofmt->oformat, c->id, FF_COMPLIANCE_NORMAL) == 0)
        {
          err = std::string ("codec '") + c->name + "' cannot be stored in a '"
                + ofmt->oformat->name + "' container";
          return nullptr;
        }
      return c;
    }

  AVCodecID ids[8];
  int n = 0;
  if (type == AVMEDIA_TYPE_VIDEO)
    {
      ids[n++] = ofmt->oformat->video_codec;
      ids[n++] = AV_CODEC_ID_MPEG4;
      ids[n++] = AV_CODEC_ID_H264;
      ids[n++] = AV_CODEC_ID_VP8;
      ids[n++] = AV_CODEC_ID_MPEG2VIDEO;
      ids[n++] = AV_CODEC_ID_MJPEG;
    }
  else
    {
      ids[n++] = ofmt->oformat->audio_codec;
      ids[n++] = AV_CODEC_ID_AAC;
      ids[n++] = AV_CODEC_ID_MP3;
      ids[n++] = AV_CODEC_ID_OPUS;
      ids[n++] = AV_CODEC_ID_VORBIS;
      ids[n++] = AV_CODEC_ID_FLAC;
      ids[n++] = AV_CODEC_ID_PCM_S16LE;
    }

  for (int i = 0; i < n; i++)
    {
      if (ids[i] == AV_CODEC_ID_NONE)
        continue;
      const AVCodec *c = avcodec_find_encoder (ids[i]);
      if (! c)
        continue;
      int q = avformat_query_codec (ofmt->oformat, ids[i], FF_COMPLIANCE_NORMAL);
      // The container default only has to be "not refused"; every fallback has
      // to be explicitly accepted, otherwise we end up writing e.g. AAC into an
      // MP3 file and the muxer blows up with a cryptic message.
      if (i == 0 ? q == 0 : q != 1)
        continue;
      return c;
    }

  err = std::string ("no usable ") + (type == AVMEDIA_TYPE_VIDEO ? "video" : "audio")
        + " encoder for the '" + ofmt->oformat->name + "' container"
        + " (this FFmpeg build has no encoder that container accepts)";
  return nullptr;
}

static AVPixelFormat
fft_pick_pix_fmt (const AVCodec *codec, const std::string &want)
{
  const AVPixelFormat *fmts = nullptr;
  int nb = 0;
  bool have_list = avcodec_get_supported_config (nullptr, codec,
                                                 AV_CODEC_CONFIG_PIX_FORMAT, 0,
                                                 (const void **) &fmts, &nb) >= 0
                   && fmts && nb > 0;
  if (! want.empty ())
    {
      AVPixelFormat w = av_get_pix_fmt (want.c_str ());
      if (w == AV_PIX_FMT_NONE)
        return AV_PIX_FMT_NONE;
      if (! have_list)
        return w;
      for (int i = 0; i < nb; i++)
        if (fmts[i] == w)
          return w;
      return AV_PIX_FMT_NONE;   // not supported by this encoder
    }
  if (have_list)
    {
      for (int i = 0; i < nb; i++)
        if (fmts[i] == AV_PIX_FMT_YUV420P)
          return AV_PIX_FMT_YUV420P;
      for (int i = 0; i < nb; i++)
        if (fmts[i] == AV_PIX_FMT_RGB24)
          return AV_PIX_FMT_RGB24;
      for (int i = 0; i < nb; i++)
        if (fmts[i] == AV_PIX_FMT_YUVJ420P)
          return AV_PIX_FMT_YUVJ420P;
      return fmts[0];
    }
  return AV_PIX_FMT_YUV420P;
}

static AVSampleFormat
fft_pick_sample_fmt (const AVCodec *codec)
{
  const AVSampleFormat *fmts = nullptr;
  int nb = 0;
  if (avcodec_get_supported_config (nullptr, codec, AV_CODEC_CONFIG_SAMPLE_FORMAT, 0,
                                    (const void **) &fmts, &nb) >= 0
      && fmts && nb > 0)
    return fmts[0];
  return AV_SAMPLE_FMT_FLTP;
}

// Write every packet the encoder has ready.
static int
fft_drain (AVFormatContext *ofmt, AVCodecContext *enc, AVPacket *pkt,
           AVStream *st, int64_t nominal_dur)
{
  while (true)
    {
      int ret = avcodec_receive_packet (enc, pkt);
      if (ret == AVERROR (EAGAIN) || ret == AVERROR_EOF)
        return 0;
      if (ret < 0)
        return ret;
      pkt->stream_index = st->index;
      av_packet_rescale_ts (pkt, enc->time_base, st->time_base);
      if (pkt->duration <= 0 && nominal_dur > 0)
        pkt->duration = av_rescale_q (nominal_dur, enc->time_base, st->time_base);
      ret = av_interleaved_write_frame (ofmt, pkt);
      av_packet_unref (pkt);
      if (ret < 0)
        return ret;
    }
}

// ---------------------------------------------------------------------------
// Input bookkeeping
// ---------------------------------------------------------------------------
struct FFTInput
{
  AVFormatContext *fmt = nullptr;
  int vidx = -1;
  int aidx = -1;
  AVCodecContext *vdec = nullptr;
  AVCodecContext *adec = nullptr;
  AVPacket *pkt = nullptr;
  AVFrame *frame = nullptr;      // last decoded frame not yet consumed
  bool frame_ready = false;
  bool eof = false;
  double start = 0;
  double stop = -1;              // absolute stop time, -1 = none
  int64_t loop_left = 0;
  int64_t loop_us = 0;           // time already replayed, in microseconds
  std::string force_format;      // demuxer name to force, "" = autodetect
};

static void
fft_close_input (FFTInput &in)
{
  av_frame_free (&in.frame);
  av_packet_free (&in.pkt);
  avcodec_free_context (&in.vdec);
  avcodec_free_context (&in.adec);
  avformat_close_input (&in.fmt);
}

static int
fft_open_input (FFTInput &in, const std::string &file, bool want_video,
                bool want_audio, std::string &err)
{
  int ret;
  if (! in.force_format.empty ())
    {
      const AVInputFormat *ifmt = av_find_input_format (in.force_format.c_str ());
      if (! ifmt)
        {
          err = "demuxer '" + in.force_format + "' is not available";
          return AVERROR_DEMUXER_NOT_FOUND;
        }
      AVDictionary *opts = nullptr;
      // The concat demuxer refuses absolute paths unless safe=0.
      if (in.force_format == "concat")
        av_dict_set (&opts, "safe", "0", 0);
      ret = avformat_open_input (&in.fmt, file.c_str (), ifmt, &opts);
      av_dict_free (&opts);
      if (ret >= 0)
        ret = avformat_find_stream_info (in.fmt, nullptr);
      if (ret < 0 && in.fmt)
        avformat_close_input (&in.fmt);
    }
  else
    ret = ff_open_input (file, &in.fmt);
  if (ret < 0)
    {
      char buf[AV_ERROR_MAX_STRING_SIZE] = { 0 };
      av_strerror (ret, buf, sizeof (buf));
      err = "cannot open '" + file + "': " + buf;
      return ret;
    }

  in.vidx = av_find_best_stream (in.fmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
  in.aidx = av_find_best_stream (in.fmt, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
  // Skip embedded cover art pretending to be video.
  if (in.vidx >= 0
      && (in.fmt->streams[in.vidx]->disposition & AV_DISPOSITION_ATTACHED_PIC))
    in.vidx = -1;

  if (want_video && in.vidx >= 0)
    {
      ret = ff_open_decoder (in.fmt, in.vidx, &in.vdec);
      if (ret < 0)
        {
          err = "cannot open the video decoder of '" + file + "'";
          return ret;
        }
    }
  if (want_audio && in.aidx >= 0)
    {
      ret = ff_open_decoder (in.fmt, in.aidx, &in.adec);
      if (ret < 0)
        {
          err = "cannot open the audio decoder of '" + file + "'";
          return ret;
        }
    }

  in.pkt = av_packet_alloc ();
  in.frame = av_frame_alloc ();
  if (! in.pkt || ! in.frame)
    return AVERROR (ENOMEM);
  return 0;
}

// ---------------------------------------------------------------------------
// Output stream state
// ---------------------------------------------------------------------------
struct FFTOutStream
{
  AVStream *st = nullptr;
  AVCodecContext *enc = nullptr;
  int type = AVMEDIA_TYPE_VIDEO;
  SwsContext *sws = nullptr;
  SwrContext *swr = nullptr;
  AVFrame *frame = nullptr;
  AVPacket *pkt = nullptr;
  AVFilterContext *sink = nullptr;
  int64_t next_pts = 0;
  // Time base of the frames this stream is fed with, and the pts bookkeeping
  // used to carry the filtergraph's timestamps through to the encoder.
  AVRational in_tb = { 0, 1 };
  int64_t first_pts = AV_NOPTS_VALUE;
  int64_t last_pts = AV_NOPTS_VALUE;
  int nominal_dur = 0;
  std::vector<uint8_t> fifo;   // pending audio samples, planar channel-major
  int fifo_samples = 0;
  int frame_capacity = 0;      // samples o.frame can hold
};

static void
fft_free_out (FFTOutStream &o)
{
  av_frame_free (&o.frame);
  av_packet_free (&o.pkt);
  sws_freeContext (o.sws);
  o.sws = nullptr;
  swr_free (&o.swr);
  avcodec_free_context (&o.enc);
}

// ---------------------------------------------------------------------------
// Filter graph bookkeeping
// ---------------------------------------------------------------------------
struct FFTFeeder
{
  int input = 0;
  int type = AVMEDIA_TYPE_VIDEO;
  AVFilterContext *src = nullptr;
  bool eof = false;
  int64_t pushed = 0;
};

struct FFTGraph
{
  AVFilterGraph *graph = nullptr;
  std::vector<FFTFeeder> feeders;
  std::vector<AVFilterContext *> sinks;
  std::vector<int> sink_type;
};

static void
fft_free_graph (FFTGraph &g)
{
  if (g.graph)
    avfilter_graph_free (&g.graph);
  g.feeders.clear ();
  g.sinks.clear ();
  g.sink_type.clear ();
}

// Rewrite the "[0:v]" / "[1:a]" labels of a tutorial filtergraph into the
// private names used for the buffersrc filters.
static std::string
fft_rewrite_labels (const std::string &in, std::vector<std::pair<int, int>> &used)
{
  std::string out;
  size_t i = 0;
  while (i < in.size ())
    {
      if (in[i] == '[')
        {
          size_t j = in.find (']', i);
          if (j != std::string::npos)
            {
              std::string tok = in.substr (i + 1, j - i - 1);
              size_t colon = tok.find (':');
              bool numeric = colon != std::string::npos && colon > 0
                             && tok.find_first_not_of ("0123456789") == colon;
              if (numeric)
                {
                  int idx = atoi (tok.substr (0, colon).c_str ());
                  std::string kind = tok.substr (colon + 1);
                  int type = -1;
                  if (kind == "v" || kind == "V")
                    type = AVMEDIA_TYPE_VIDEO;
                  else if (kind == "a" || kind == "A")
                    type = AVMEDIA_TYPE_AUDIO;
                  if (type >= 0)
                    {
                      char buf[64];
                      snprintf (buf, sizeof (buf), "[fft%d%s]", idx,
                                type == AVMEDIA_TYPE_VIDEO ? "v" : "a");
                      out += buf;
                      bool seen = false;
                      for (size_t k = 0; k < used.size (); k++)
                        if (used[k].first == idx && used[k].second == type)
                          seen = true;
                      if (! seen)
                        used.push_back (std::make_pair (idx, type));
                      i = j + 1;
                      continue;
                    }
                }
              out += tok.empty () ? "[]" : ("[" + tok + "]");
              i = j + 1;
              continue;
            }
        }
      out += in[i];
      i++;
    }
  return out;
}

static std::string
fft_src_name (int idx, int type)
{
  char buf[64];
  snprintf (buf, sizeof (buf), "fft%d%s", idx,
            type == AVMEDIA_TYPE_VIDEO ? "v" : "a");
  return std::string (buf);
}

static int
fft_add_buffersrc (FFTGraph &g, std::vector<FFTInput> &ins, int idx, int type,
                   std::string &err)
{
  if (idx < 0 || idx >= (int) ins.size ())
    {
      err = "filtergraph refers to a missing input";
      return AVERROR (EINVAL);
    }
  FFTInput &in = ins[idx];
  AVCodecContext *dec = type == AVMEDIA_TYPE_VIDEO ? in.vdec : in.adec;
  int sidx = type == AVMEDIA_TYPE_VIDEO ? in.vidx : in.aidx;
  if (! dec || sidx < 0)
    {
      err = std::string ("input ") + std::to_string (idx) + " has no "
            + (type == AVMEDIA_TYPE_VIDEO ? "video" : "audio") + " stream";
      return AVERROR_STREAM_NOT_FOUND;
    }
  AVStream *st = in.fmt->streams[sidx];

  char args[512];
  if (type == AVMEDIA_TYPE_VIDEO)
    {
      AVRational fr = st->avg_frame_rate;
      if (fr.den <= 0 || fr.num <= 0)
        fr = AVRational { 25, 1 };
      AVRational par = st->sample_aspect_ratio;
      if (par.den <= 0)
        par = AVRational { 1, 1 };
      snprintf (args, sizeof (args),
                "video_size=%dx%d:pix_fmt=%d:time_base=%d/%d:pixel_aspect=%d/%d:frame_rate=%d/%d",
                dec->width, dec->height, dec->pix_fmt,
                st->time_base.num, st->time_base.den,
                par.num, par.den, fr.num, fr.den);
    }
  else
    {
      AVChannelLayout layout = fft_normalize_layout (&dec->ch_layout, 2);
      char layout_str[64] = { 0 };
      av_channel_layout_describe (&layout, layout_str, sizeof (layout_str));
      const char *sfmt = av_get_sample_fmt_name (dec->sample_fmt);
      snprintf (args, sizeof (args),
                "sample_rate=%d:sample_fmt=%s:channel_layout=%s:time_base=1/%d",
                dec->sample_rate, sfmt ? sfmt : "fltp", layout_str,
                dec->sample_rate);
      av_channel_layout_uninit (&layout);
    }

  AVFilterContext *ctx = nullptr;
  const char *src_filter = type == AVMEDIA_TYPE_VIDEO ? "buffer" : "abuffer";
  int ret = avfilter_graph_create_filter (&ctx, avfilter_get_by_name (src_filter),
                                          fft_src_name (idx, type).c_str (),
                                          args, nullptr, g.graph);
  if (ret < 0)
    {
      char buf[AV_ERROR_MAX_STRING_SIZE] = { 0 };
      av_strerror (ret, buf, sizeof (buf));
      err = std::string ("cannot create the filter input (") + args + "): " + buf;
      return ret;
    }
  FFTFeeder f;
  f.input = idx;
  f.type = type;
  f.src = ctx;
  g.feeders.push_back (f);
  return 0;
}

static AVFilterContext *
fft_find_src (FFTGraph &g, const std::string &name)
{
  for (size_t i = 0; i < g.feeders.size (); i++)
    if (fft_src_name (g.feeders[i].input, g.feeders[i].type) == name)
      return g.feeders[i].src;
  return nullptr;
}

// Build the filtergraph.  `simple` selects the video_filter / audio_filter
// strings instead of filter_complex.
static int
fft_build_graph (const FFTask &t, std::vector<FFTInput> &ins, FFTGraph &g,
                 bool &has_graph, std::string &err)
{
  has_graph = false;
  std::string desc;
  std::vector<std::pair<int, int>> used;

  if (! t.filter_complex.empty ())
    {
      desc = fft_rewrite_labels (t.filter_complex, used);
    }
  else
    {
      if (ins.empty ())
        return 0;

      bool want_v = t.video && ins[0].vidx >= 0 && ins[0].vdec;
      bool want_a = t.audio && ins[0].aidx >= 0 && ins[0].adec;

      std::string vchain, achain;
      if (want_v)
        {
          vchain = t.vfilter;
          if (t.width > 0 && t.height > 0)
            {
              char b[128];
              snprintf (b, sizeof (b), "%sscale=%d:%d",
                        vchain.empty () ? "" : ",", t.width, t.height);
              vchain += b;
            }
          else if (t.width > 0 || t.height > 0)
            {
              char b[128];
              std::string w = t.width > 0 ? std::to_string (t.width) : "-1";
              std::string h = t.height > 0 ? std::to_string (t.height) : "-1";
              snprintf (b, sizeof (b), "%sscale=%s:%s",
                        vchain.empty () ? "" : ",", w.c_str (), h.c_str ());
              vchain += b;
            }
          if (t.fps > 0)
            {
              char b[64];
              snprintf (b, sizeof (b), "%sfps=%d", vchain.empty () ? "" : ",", t.fps);
              vchain += b;
            }
        }
      if (want_a)
        {
          achain = t.afilter;
          if (t.sample_rate > 0)
            {
              char b[64];
              snprintf (b, sizeof (b), "%saresample=%d",
                        achain.empty () ? "" : ",", t.sample_rate);
              achain += b;
            }
          if (t.channels > 0)
            {
              char b[128];
              snprintf (b, sizeof (b), "%saformat=channel_layouts=%s",
                        achain.empty () ? "" : ",",
                        t.channels == 1 ? "mono" : (t.channels == 2 ? "stereo" : "5.1"));
              achain += b;
            }
        }

      // As soon as one stream is filtered the other one has to travel through
      // the same graph, otherwise it would silently disappear.
      if (! vchain.empty () || ! achain.empty ())
        {
          if (want_v)
            {
              desc += "[fft0v]" + (vchain.empty () ? std::string ("null") : vchain)
                      + "[fftoutv]";
              used.push_back (std::make_pair (0, AVMEDIA_TYPE_VIDEO));
            }
          if (want_a)
            {
              if (! desc.empty ())
                desc += ";";
              desc += "[fft0a]" + (achain.empty () ? std::string ("anull") : achain)
                      + "[fftouta]";
              used.push_back (std::make_pair (0, AVMEDIA_TYPE_AUDIO));
            }
        }
    }

  if (desc.empty ())
    return 0;

  g.graph = avfilter_graph_alloc ();
  if (! g.graph)
    return AVERROR (ENOMEM);

  for (size_t i = 0; i < used.size (); i++)
    {
      int ret = fft_add_buffersrc (g, ins, used[i].first, used[i].second, err);
      if (ret < 0)
        return ret;
    }

  AVFilterInOut *inouts = nullptr;
  AVFilterInOut *outs = nullptr;
  int ret = avfilter_graph_parse2 (g.graph, desc.c_str (), &inouts, &outs);
  if (ret < 0)
    {
      err = "cannot parse the filtergraph: " + desc;
      avfilter_inout_free (&inouts);
      avfilter_inout_free (&outs);
      return ret;
    }

  // Connect our buffer sources to the graph inputs (matched by name).
  for (AVFilterInOut *cur = inouts; cur; cur = cur->next)
    {
      AVFilterContext *src = fft_find_src (g, cur->name ? cur->name : "");
      if (! src)
        {
          err = "filtergraph input '" + std::string (cur->name ? cur->name : "")
                + "' has no matching stream";
          avfilter_inout_free (&inouts);
          avfilter_inout_free (&outs);
          return AVERROR (EINVAL);
        }
      ret = avfilter_link (src, 0, cur->filter_ctx, cur->pad_idx);
      if (ret < 0)
        {
          err = "cannot link the filtergraph input";
          avfilter_inout_free (&inouts);
          avfilter_inout_free (&outs);
          return ret;
        }
    }

  int idx = 0;
  for (AVFilterInOut *cur = outs; cur; cur = cur->next, idx++)
    {
      AVFilterContext *sink = nullptr;
      char name[64];
      snprintf (name, sizeof (name), "fft_out%d", idx);
      int pad_type = avfilter_pad_get_type (cur->filter_ctx->output_pads,
                                            cur->pad_idx);
      const char *sink_filter = pad_type == AVMEDIA_TYPE_AUDIO
                                  ? "abuffersink" : "buffersink";
      ret = avfilter_graph_create_filter (&sink, avfilter_get_by_name (sink_filter),
                                          name, nullptr, nullptr, g.graph);
      if (ret < 0)
        {
          err = "cannot create the filter output";
          avfilter_inout_free (&inouts);
          avfilter_inout_free (&outs);
          return ret;
        }
      ret = avfilter_link (cur->filter_ctx, cur->pad_idx, sink, 0);
      if (ret < 0)
        {
          err = "cannot link the filtergraph output";
          avfilter_inout_free (&inouts);
          avfilter_inout_free (&outs);
          return ret;
        }
      g.sinks.push_back (sink);
      g.sink_type.push_back (pad_type);
    }

  avfilter_inout_free (&inouts);
  avfilter_inout_free (&outs);

  ret = avfilter_graph_config (g.graph, nullptr);
  if (ret < 0)
    {
      err = "cannot configure the filtergraph";
      return ret;
    }

  has_graph = true;
  return 0;
}

// ---------------------------------------------------------------------------
// Encoder setup
// ---------------------------------------------------------------------------
static bool
fft_is_image_codec (AVCodecID id)
{
  return id == AV_CODEC_ID_PNG || id == AV_CODEC_ID_BMP || id == AV_CODEC_ID_TIFF
         || id == AV_CODEC_ID_MJPEG || id == AV_CODEC_ID_WEBP;
}

static int
fft_open_video_encoder (AVFormatContext *ofmt, FFTOutStream &o, const FFTask &t,
                        int width, int height, AVRational fr, int64_t src_bitrate,
                        std::string &err)
{
  const AVCodec *codec = fft_choose_encoder (ofmt, AVMEDIA_TYPE_VIDEO, t.vcodec, err);
  if (! codec)
    return AVERROR (EINVAL);

  o.type = AVMEDIA_TYPE_VIDEO;
  o.st = avformat_new_stream (ofmt, codec);
  if (! o.st)
    return AVERROR (ENOMEM);
  o.enc = avcodec_alloc_context3 (codec);
  if (! o.enc)
    return AVERROR (ENOMEM);

  o.enc->width = width;
  o.enc->height = height;
  o.enc->pix_fmt = fft_pick_pix_fmt (codec, t.pix_fmt);
  if (o.enc->pix_fmt == AV_PIX_FMT_NONE)
    {
      err = "the requested pixel format is not supported by the encoder";
      return AVERROR (EINVAL);
    }

  int fps = t.fps;
  if (fps <= 0)
    fps = (fr.num > 0 && fr.den > 0) ? (int) (av_q2d (fr) + 0.5) : 25;
  if (fps <= 0)
    fps = 25;

  // Keep the time base the frames arrive in when it is finer than 1/fps: a
  // time-warping filter (setpts) produces timestamps that do not land on the
  // nominal frame grid, and quantising them there would undo the warp.
  o.enc->time_base = AVRational { 1, fps };
  if (o.in_tb.num > 0 && o.in_tb.den > 0 && av_q2d (o.in_tb) < 1.0 / fps)
    {
      o.enc->time_base = o.in_tb;
      // MPEG-4 (and a few others) refuse any denominator above 65535, while
      // filtergraphs happily hand out 1/1000000.  Step down to the finest
      // rate they still accept.
      if (o.enc->time_base.den > 65535)
        o.enc->time_base = AVRational { 1, 65535 };
    }
  o.enc->framerate = AVRational { fps, 1 };
  o.enc->gop_size = 12;
  o.enc->max_b_frames = 0;
  if (! fft_is_image_codec (codec->id))
    {
      if (t.vbitrate > 0)
        o.enc->bit_rate = t.vbitrate;
      else if (src_bitrate > 0)
        o.enc->bit_rate = src_bitrate;
      else
        o.enc->bit_rate = 2000000;
    }

  if (ofmt->oformat->flags & AVFMT_GLOBALHEADER)
    o.enc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;

  int ret = avcodec_open2 (o.enc, codec, nullptr);
  if (ret < 0)
    {
      err = std::string ("cannot open the video encoder '") + codec->name + "'";
      return ret;
    }
  ret = avcodec_parameters_from_context (o.st->codecpar, o.enc);
  if (ret < 0)
    return ret;
  o.st->time_base = o.enc->time_base;

  o.frame = av_frame_alloc ();
  o.pkt = av_packet_alloc ();
  if (! o.frame || ! o.pkt)
    return AVERROR (ENOMEM);
  o.frame->format = o.enc->pix_fmt;
  o.frame->width = width;
  o.frame->height = height;
  ret = av_frame_get_buffer (o.frame, 32);
  if (ret < 0)
    return ret;

  o.nominal_dur = 1;
  return 0;
}

static int
fft_open_audio_encoder (AVFormatContext *ofmt, FFTOutStream &o, const FFTask &t,
                        int sample_rate, int channels, AVChannelLayout layout,
                        int64_t src_bitrate, std::string &err)
{
  const AVCodec *codec = fft_choose_encoder (ofmt, AVMEDIA_TYPE_AUDIO, t.acodec, err);
  if (! codec)
    return AVERROR (EINVAL);

  o.type = AVMEDIA_TYPE_AUDIO;
  o.st = avformat_new_stream (ofmt, codec);
  if (! o.st)
    return AVERROR (ENOMEM);
  o.enc = avcodec_alloc_context3 (codec);
  if (! o.enc)
    return AVERROR (ENOMEM);

  o.enc->sample_rate = t.sample_rate > 0 ? t.sample_rate : sample_rate;
  o.enc->sample_fmt = fft_pick_sample_fmt (codec);
  if (t.channels > 0)
    av_channel_layout_default (&o.enc->ch_layout, t.channels);
  else
    {
      AVChannelLayout norm = fft_normalize_layout (&layout, channels);
      av_channel_layout_uninit (&o.enc->ch_layout);
      av_channel_layout_copy (&o.enc->ch_layout, &norm);
      av_channel_layout_uninit (&norm);
    }

  if (t.abitrate > 0)
    o.enc->bit_rate = t.abitrate;
  else if (src_bitrate > 0)
    o.enc->bit_rate = src_bitrate;
  else
    o.enc->bit_rate = 128000;
  o.enc->time_base = AVRational { 1, o.enc->sample_rate };
  if (ofmt->oformat->flags & AVFMT_GLOBALHEADER)
    o.enc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;

  int ret = avcodec_open2 (o.enc, codec, nullptr);
  if (ret < 0)
    {
      err = std::string ("cannot open the audio encoder '") + codec->name + "'";
      return ret;
    }
  ret = avcodec_parameters_from_context (o.st->codecpar, o.enc);
  if (ret < 0)
    return ret;
  o.st->time_base = o.enc->time_base;

  o.frame = av_frame_alloc ();
  o.pkt = av_packet_alloc ();
  if (! o.frame || ! o.pkt)
    return AVERROR (ENOMEM);
  o.frame->format = o.enc->sample_fmt;
  o.frame->sample_rate = o.enc->sample_rate;
  o.frame->nb_samples = o.enc->frame_size > 0 ? o.enc->frame_size : 1024;
  ret = av_channel_layout_copy (&o.frame->ch_layout, &o.enc->ch_layout);
  if (ret < 0)
    return ret;
  ret = av_frame_get_buffer (o.frame, 0);
  if (ret < 0)
    return ret;

  o.nominal_dur = o.enc->frame_size > 0 ? o.enc->frame_size : 0;
  o.frame_capacity = o.enc->frame_size > 0 ? o.enc->frame_size : 1024;
  return 0;
}

// ---------------------------------------------------------------------------
// Frame feeding
// ---------------------------------------------------------------------------

// Encoders such as AAC only accept frames holding exactly `frame_size` samples,
// while filters hand out whatever block size they like.  The pending samples are
// kept here, planar, channel-major, in the encoder's sample format.
static int
fft_fifo_append (FFTOutStream &o, uint8_t **conv, int got)
{
  if (got <= 0)
    return 0;
  int bps = av_get_bytes_per_sample (o.enc->sample_fmt);
  int ch = o.enc->ch_layout.nb_channels;
  int total = o.fifo_samples + got;
  std::vector<uint8_t> next ((size_t) total * ch * bps);

  if (o.fifo_samples > 0)
    for (int c = 0; c < ch; c++)
      memcpy (next.data () + (size_t) c * total * bps,
              o.fifo.data () + (size_t) c * o.fifo_samples * bps,
              (size_t) o.fifo_samples * bps);

  if (av_sample_fmt_is_planar (o.enc->sample_fmt))
    {
      for (int c = 0; c < ch; c++)
        memcpy (next.data () + (size_t) c * total * bps
                  + (size_t) o.fifo_samples * bps,
                conv[c], (size_t) got * bps);
    }
  else
    {
      for (int s = 0; s < got; s++)
        for (int c = 0; c < ch; c++)
          memcpy (next.data () + ((size_t) c * total + o.fifo_samples + s) * bps,
                  conv[0] + ((size_t) s * ch + c) * bps, (size_t) bps);
    }

  o.fifo.swap (next);
  o.fifo_samples = total;
  return 0;
}

static int
fft_fifo_take (FFTOutStream &o, int n, std::string &err)
{
  int bps = av_get_bytes_per_sample (o.enc->sample_fmt);
  int ch = o.enc->ch_layout.nb_channels;

  if (n > o.frame_capacity)
    {
      // Encoders without a fixed frame size (PCM) hand us arbitrary lengths.
      av_frame_unref (o.frame);
      o.frame->format = o.enc->sample_fmt;
      o.frame->sample_rate = o.enc->sample_rate;
      o.frame->nb_samples = n;
      av_channel_layout_copy (&o.frame->ch_layout, &o.enc->ch_layout);
      int r = av_frame_get_buffer (o.frame, 0);
      if (r < 0)
        {
          err = "cannot allocate an encoder audio frame: " + fft_errstr (r);
          return r;
        }
      o.frame_capacity = n;
    }

  int ret = av_frame_make_writable (o.frame);
  if (ret < 0)
    {
      err = "cannot write the encoder audio frame: " + fft_errstr (ret);
      return ret;
    }
  o.frame->nb_samples = n;
  if (av_sample_fmt_is_planar (o.enc->sample_fmt))
    {
      for (int c = 0; c < ch; c++)
        memcpy (o.frame->data[c],
                o.fifo.data () + (size_t) c * o.fifo_samples * bps,
                (size_t) n * bps);
    }
  else
    {
      for (int s = 0; s < n; s++)
        for (int c = 0; c < ch; c++)
          memcpy (o.frame->data[0] + ((size_t) s * ch + c) * bps,
                  o.fifo.data () + ((size_t) c * o.fifo_samples + s) * bps,
                  (size_t) bps);
    }

  int left = o.fifo_samples - n;
  std::vector<uint8_t> next ((size_t) (left > 0 ? left : 0) * ch * bps);
  if (left > 0)
    for (int c = 0; c < ch; c++)
      memcpy (next.data () + (size_t) c * left * bps,
              o.fifo.data () + (size_t) c * o.fifo_samples * bps + (size_t) n * bps,
              (size_t) left * bps);
  o.fifo.swap (next);
  o.fifo_samples = left;
  return 0;
}

// Send every complete frame the FIFO can build.
static int
fft_audio_send (AVFormatContext *ofmt, FFTOutStream &o, std::string &err)
{
  while (o.fifo_samples > 0)
    {
      int n = o.enc->frame_size > 0 ? o.enc->frame_size : o.fifo_samples;
      if (n <= 0 || o.fifo_samples < n)
        break;
      int ret = fft_fifo_take (o, n, err);
      if (ret < 0)
        return ret;
      o.frame->pts = o.next_pts;
      o.next_pts += n;
      ret = avcodec_send_frame (o.enc, o.frame);
      if (ret < 0)
        {
          err = "cannot send an audio frame to the encoder: " + fft_errstr (ret);
          return ret;
        }
      ret = fft_drain (ofmt, o.enc, o.pkt, o.st, o.nominal_dur);
      if (ret < 0)
        {
          err = "cannot write an audio packet: " + fft_errstr (ret);
          return ret;
        }
    }
  return 0;
}

static int
fft_encode_video_frame (AVFormatContext *ofmt, FFTOutStream &o, const AVFrame *in,
                        std::string &err)
{
  if (! o.sws)
    {
      o.sws = sws_getContext (in->width, in->height, (AVPixelFormat) in->format,
                              o.enc->width, o.enc->height, o.enc->pix_fmt,
                              SWS_BILINEAR, nullptr, nullptr, nullptr);
      if (! o.sws)
        {
          err = "cannot create the video scaler";
          return AVERROR (ENOMEM);
        }
    }
  int ret = av_frame_make_writable (o.frame);
  if (ret < 0)
    {
      err = "cannot write the encoder frame: " + fft_errstr (ret);
      return ret;
    }
  sws_scale (o.sws, in->data, in->linesize, 0, in->height,
             o.frame->data, o.frame->linesize);

  // Carry the frame's own timestamp instead of counting frames: a filter that
  // warps time (setpts, tpad, fps, select) only shows up in the output duration
  // if its pts survive.  The first timestamp is shifted to zero, which is what
  // ffmpeg does by default without -copyts.
  if (in->pts != AV_NOPTS_VALUE && o.in_tb.num > 0 && o.in_tb.den > 0)
    {
      if (o.first_pts == AV_NOPTS_VALUE)
        o.first_pts = in->pts;
      int64_t p = av_rescale_q (in->pts - o.first_pts, o.in_tb, o.enc->time_base);
      // Encoders need strictly increasing timestamps; a padded or duplicated
      // frame may legitimately repeat one.
      if (o.last_pts != AV_NOPTS_VALUE && p <= o.last_pts)
        p = o.last_pts + 1;
      o.frame->pts = p;
      o.last_pts = p;
      o.next_pts = p + 1;
    }
  else
    o.frame->pts = o.next_pts++;

  ret = avcodec_send_frame (o.enc, o.frame);
  if (ret < 0)
    {
      err = "cannot send a video frame to the encoder: " + fft_errstr (ret);
      return ret;
    }
  ret = fft_drain (ofmt, o.enc, o.pkt, o.st, o.nominal_dur);
  if (ret < 0)
    err = "cannot write a video packet: " + fft_errstr (ret);
  return ret;
}

static int
fft_encode_audio_frame (AVFormatContext *ofmt, FFTOutStream &o, const AVFrame *in,
                        std::string &err)
{
  if (! o.swr)
    {
      AVChannelLayout in_layout = fft_normalize_layout (&in->ch_layout,
                                                       o.enc->ch_layout.nb_channels);
      int ret = swr_alloc_set_opts2 (&o.swr, &o.enc->ch_layout, o.enc->sample_fmt,
                                     o.enc->sample_rate, &in_layout,
                                     (AVSampleFormat) in->format,
                                     in->sample_rate > 0 ? in->sample_rate
                                                         : o.enc->sample_rate,
                                     0, nullptr);
      av_channel_layout_uninit (&in_layout);
      if (ret < 0 || ! o.swr)
        {
          err = "cannot create the audio resampler: " + fft_errstr (ret);
          return ret < 0 ? ret : AVERROR (ENOMEM);
        }
      ret = swr_init (o.swr);
      if (ret < 0)
        {
          err = "cannot initialise the audio resampler: " + fft_errstr (ret);
          return ret;
        }
    }

  int max_out = swr_get_out_samples (o.swr, in->nb_samples);
  if (max_out <= 0)
    max_out = in->nb_samples + 64;
  uint8_t **conv = nullptr;
  int linesize = 0;
  int ret = av_samples_alloc_array_and_samples (&conv, &linesize,
                                                o.enc->ch_layout.nb_channels,
                                                max_out, o.enc->sample_fmt, 0);
  if (ret < 0)
    {
      err = "cannot allocate the resampled buffer: " + fft_errstr (ret);
      return ret;
    }
  int got = swr_convert (o.swr, conv, max_out,
                         (const uint8_t **) in->extended_data, in->nb_samples);
  if (got < 0)
    {
      av_freep (&conv[0]);
      av_freep (&conv);
      err = "cannot resample the audio: " + fft_errstr (got);
      return got;
    }

  ret = fft_fifo_append (o, conv, got);
  av_freep (&conv[0]);
  av_freep (&conv);
  if (ret < 0)
    return ret;

  return fft_audio_send (ofmt, o, err);
}

static int
fft_flush_encoder (AVFormatContext *ofmt, FFTOutStream &o, std::string &err)
{
  if (! o.enc)
    return 0;

  if (o.type == AVMEDIA_TYPE_AUDIO && o.fifo_samples > 0)
    {
      int n = o.fifo_samples;
      int ret = fft_fifo_take (o, n, err);
      if (ret < 0)
        return ret;
      o.frame->pts = o.next_pts;
      o.next_pts += n;
      ret = avcodec_send_frame (o.enc, o.frame);
      if (ret < 0 && ret != AVERROR_EOF)
        {
          err = "cannot send the last audio frame: " + fft_errstr (ret);
          return ret;
        }
      ret = fft_drain (ofmt, o.enc, o.pkt, o.st, o.nominal_dur);
      if (ret < 0)
        {
          err = "cannot write the last audio packet: " + fft_errstr (ret);
          return ret;
        }
    }

  int ret = avcodec_send_frame (o.enc, nullptr);
  if (ret < 0 && ret != AVERROR_EOF)
    {
      err = "cannot flush the encoder: " + fft_errstr (ret);
      return ret;
    }
  ret = fft_drain (ofmt, o.enc, o.pkt, o.st, o.nominal_dur);
  if (ret < 0)
    err = "cannot write the remaining packets: " + fft_errstr (ret);
  return ret;
}

// ---------------------------------------------------------------------------
// Output container
// ---------------------------------------------------------------------------
static int
fft_open_output (AVFormatContext **ofmt, const std::string &file, std::string &err)
{
  int ret = avformat_alloc_output_context2 (ofmt, nullptr, nullptr, file.c_str ());
  if (ret < 0)
    {
      err = "cannot create the output context for '" + file + "': "
            + fft_errstr (ret);
      return ret;
    }
  if (! *ofmt)
    {
      err = "cannot guess the container format of '" + file
            + "' (unknown extension?)";
      return AVERROR (EINVAL);
    }
  return 0;
}

static void
fft_free_output (AVFormatContext **ofmt)
{
  if (! *ofmt)
    return;
  if ((*ofmt)->pb)
    avio_closep (&(*ofmt)->pb);
  avformat_free_context (*ofmt);
  *ofmt = nullptr;
}

// ---------------------------------------------------------------------------
// Per-input trim windows.  When the vectors are empty the global start/duration
// applies to the first input and nothing is trimmed on the other ones.
// ---------------------------------------------------------------------------
static double
fft_vec_at (const std::vector<double> &v, size_t i, double def)
{
  return i < v.size () ? v[i] : def;
}

// ---------------------------------------------------------------------------
// Push one decoded frame into the filtergraph (or straight to the encoder).
// ---------------------------------------------------------------------------
static int
fft_feed_frame (AVFormatContext *ofmt, FFTGraph &g, bool has_graph,
                FFTOutStream &vout, bool has_vout,
                FFTOutStream &aout, bool has_aout,
                int idx, AVFrame *frame, int type, std::string &err)
{
  if (! has_graph)
    {
      if (type == AVMEDIA_TYPE_VIDEO && has_vout)
        return fft_encode_video_frame (ofmt, vout, frame, err);
      if (type == AVMEDIA_TYPE_AUDIO && has_aout)
        return fft_encode_audio_frame (ofmt, aout, frame, err);
      return 0;
    }

  bool fed = false;
  for (size_t k = 0; k < g.feeders.size (); k++)
    if (g.feeders[k].input == idx && g.feeders[k].type == type)
      {
        int ret = av_buffersrc_add_frame_flags (g.feeders[k].src, frame,
                                                AV_BUFFERSRC_FLAG_KEEP_REF);
        if (ret < 0)
          {
            err = std::string ("cannot feed the filtergraph (")
                  + (type == AVMEDIA_TYPE_VIDEO ? "video" : "audio") + "): "
                  + fft_errstr (ret);
            return ret;
          }
        g.feeders[k].pushed++;
        fed = true;
      }
  if (fed)
    return 0;

  // The filtergraph only handles part of the streams; the rest is encoded
  // straight from the decoder (-map 0:a next to a video-only graph).
  if (type == AVMEDIA_TYPE_VIDEO && has_vout)
    return fft_encode_video_frame (ofmt, vout, frame, err);
  if (type == AVMEDIA_TYPE_AUDIO && has_aout)
    return fft_encode_audio_frame (ofmt, aout, frame, err);
  return 0;
}

// Tell the filtergraph that `idx` will not deliver anything else.
static void
fft_signal_eof (FFTGraph &g, int idx)
{
  for (size_t k = 0; k < g.feeders.size (); k++)
    if (g.feeders[k].input == idx && ! g.feeders[k].eof)
      {
        (void) av_buffersrc_add_frame_flags (g.feeders[k].src, nullptr, 0);
        g.feeders[k].eof = true;
      }
}

// Pull every frame the graph has ready and encode it.
static int
fft_pull_sinks (AVFormatContext *ofmt, FFTGraph &g,
                FFTOutStream &vout, bool has_vout,
                FFTOutStream &aout, bool has_aout, AVFrame *scratch,
                std::string &err)
{
  for (size_t k = 0; k < g.sinks.size (); k++)
    {
      FFTOutStream *o = nullptr;
      if (g.sink_type[k] == AVMEDIA_TYPE_VIDEO && has_vout)
        o = &vout;
      else if (g.sink_type[k] == AVMEDIA_TYPE_AUDIO && has_aout)
        o = &aout;
      if (! o)
        continue;

      while (true)
        {
          int ret = av_buffersink_get_frame (g.sinks[k], scratch);
          if (ret == AVERROR (EAGAIN) || ret == AVERROR_EOF)
            break;
          if (ret < 0)
            {
              err = "cannot read the filtergraph output: " + fft_errstr (ret);
              return ret;
            }
          ret = (o->type == AVMEDIA_TYPE_VIDEO)
                  ? fft_encode_video_frame (ofmt, *o, scratch, err)
                  : fft_encode_audio_frame (ofmt, *o, scratch, err);
          av_frame_unref (scratch);
          if (ret < 0)
            {
              err = std::string ("cannot encode a filtered ")
                    + (o->type == AVMEDIA_TYPE_VIDEO ? "video" : "audio")
                    + " frame: " + err;
              return ret;
            }
        }
    }
  return 0;
}

// ---------------------------------------------------------------------------
// One iteration of the decode loop for a single input.
// ---------------------------------------------------------------------------
static int
fft_step_input (AVFormatContext *ofmt, FFTInput &in, int idx,
                FFTGraph &g, bool has_graph,
                FFTOutStream &vout, bool has_vout,
                FFTOutStream &aout, bool has_aout, AVFrame *scratch,
                std::string &err)
{
  int ret = av_read_frame (in.fmt, in.pkt);
  if (ret < 0)
    {
      // Still owed some repeats: rewind and pick the timestamps up where the
      // previous pass left off, which is what -stream_loop does.
      if (in.loop_left > 0)
        {
          in.loop_left--;
          if (avformat_seek_file (in.fmt, -1, 0, 0, 0, AVSEEK_FLAG_BACKWARD) >= 0)
            {
              avformat_flush (in.fmt);
              if (in.vdec)
                avcodec_flush_buffers (in.vdec);
              if (in.adec)
                avcodec_flush_buffers (in.adec);
              in.loop_us += in.fmt->duration > 0 ? in.fmt->duration : 0;
              return 0;
            }
        }

      // End of file: flush the decoders, then close the filter inputs.
      in.eof = true;
      AVCodecContext *decs[2] = { in.vdec, in.adec };
      int types[2] = { AVMEDIA_TYPE_VIDEO, AVMEDIA_TYPE_AUDIO };
      for (int d = 0; d < 2; d++)
        {
          if (! decs[d])
            continue;
          int r = avcodec_send_packet (decs[d], nullptr);
          if (r < 0 && r != AVERROR_EOF)
            {
              err = "cannot flush the decoder: " + fft_errstr (r);
              return r;
            }
          while (true)
            {
              r = avcodec_receive_frame (decs[d], scratch);
              if (r == AVERROR (EAGAIN) || r == AVERROR_EOF)
                break;
              if (r < 0)
                {
                  err = "cannot decode the remaining frames: " + fft_errstr (r);
                  return r;
                }
              r = fft_feed_frame (ofmt, g, has_graph, vout, has_vout,
                                  aout, has_aout, idx, scratch, types[d], err);
              av_frame_unref (scratch);
              if (r < 0)
                return r;
            }
        }
      if (has_graph)
        fft_signal_eof (g, idx);
      return fft_pull_sinks (ofmt, g, vout, has_vout, aout, has_aout, scratch, err);
    }

  int sidx = in.pkt->stream_index;
  AVCodecContext *dec = nullptr;
  int type = -1;
  if (in.vdec && sidx == in.vidx)
    { dec = in.vdec; type = AVMEDIA_TYPE_VIDEO; }
  else if (in.adec && sidx == in.aidx)
    { dec = in.adec; type = AVMEDIA_TYPE_AUDIO; }
  else
    {
      av_packet_unref (in.pkt);
      return 0;
    }

  ret = avcodec_send_packet (dec, in.pkt);
  av_packet_unref (in.pkt);
  if (ret < 0 && ret != AVERROR (EAGAIN))
    return 0;      // a corrupt packet must not abort the whole job

  AVStream *st = in.fmt->streams[sidx];
  while (true)
    {
      ret = avcodec_receive_frame (dec, scratch);
      if (ret == AVERROR (EAGAIN) || ret == AVERROR_EOF)
        break;
      if (ret < 0)
        {
          err = "cannot decode a frame: " + fft_errstr (ret);
          return ret;
        }

      int64_t ts = scratch->best_effort_timestamp;
      if (ts == AV_NOPTS_VALUE)
        ts = scratch->pts;
      double pts = ts == AV_NOPTS_VALUE ? -1 : (double) ts * av_q2d (st->time_base);

      if (in.start > 0 && pts >= 0 && pts < in.start - 0.001)
        {
          av_frame_unref (scratch);
          continue;
        }
      if (in.stop > 0 && pts >= 0 && pts >= in.stop - 0.001)
        {
          av_frame_unref (scratch);
          in.eof = true;
          if (has_graph)
            fft_signal_eof (g, idx);
          break;
        }

      // Shift the frame onto the global timeline when the input is being
      // replayed; the trimming above always works on the per-pass timestamps.
      if (in.loop_us > 0)
        {
          int64_t off = av_rescale_q (in.loop_us, AV_TIME_BASE_Q, st->time_base);
          if (scratch->pts != AV_NOPTS_VALUE)
            scratch->pts += off;
          if (scratch->best_effort_timestamp != AV_NOPTS_VALUE)
            scratch->best_effort_timestamp += off;
        }

      ret = fft_feed_frame (ofmt, g, has_graph, vout, has_vout,
                            aout, has_aout, idx, scratch, type, err);
      av_frame_unref (scratch);
      if (ret < 0)
        return ret;
    }

  return fft_pull_sinks (ofmt, g, vout, has_vout, aout, has_aout, scratch, err);
}

// ---------------------------------------------------------------------------
// Open an encoder whose parameters come from a filtergraph sink.
// ---------------------------------------------------------------------------
static int
fft_open_encoder_from_sink (AVFormatContext *ofmt, FFTOutStream &o, const FFTask &t,
                            FFTGraph &g, size_t k, std::vector<FFTInput> &ins,
                            std::string &err)
{
  AVFilterContext *sink = g.sinks[k];
  int type = g.sink_type[k];

  if (type == AVMEDIA_TYPE_VIDEO)
    {
      int w = av_buffersink_get_w (sink);
      int h = av_buffersink_get_h (sink);
      if (w <= 0 || h <= 0)
        {
          if (ins.empty () || ! ins[0].vdec)
            {
              err = "the filtergraph output has no video size";
              return AVERROR (EINVAL);
            }
          w = ins[0].vdec->width;
          h = ins[0].vdec->height;
        }
      AVRational fr = av_buffersink_get_frame_rate (sink);
      if (fr.num <= 0 || fr.den <= 0)
        fr = AVRational { t.fps > 0 ? t.fps : 25, 1 };
      o.in_tb = av_buffersink_get_time_base (sink);
      int ret = fft_open_video_encoder (ofmt, o, t, w, h, fr, 0, err);
      if (ret < 0)
        return ret;
      o.sink = sink;
      return 0;
    }

  int sr = av_buffersink_get_sample_rate (sink);
  AVChannelLayout raw = { };
  if (av_buffersink_get_ch_layout (sink, &raw) < 0)
    av_channel_layout_uninit (&raw);
  AVChannelLayout layout = fft_normalize_layout (&raw, 2);
  av_channel_layout_uninit (&raw);

  int ret = fft_open_audio_encoder (ofmt, o, t, sr > 0 ? sr : 44100,
                                    layout.nb_channels, layout, 0, err);
  av_channel_layout_uninit (&layout);
  if (ret < 0)
    return ret;
  o.sink = sink;
  return 0;
}

// ---------------------------------------------------------------------------
// Stream copy (remux) path.
// ---------------------------------------------------------------------------
static int
fft_run_copy (FFTask &t, std::string &err)
{
  int ret = 0;
  AVFormatContext *ofmt = nullptr;
  std::vector<FFTInput> ins (t.inputs.size ());
  AVPacket *pkt = av_packet_alloc ();

  if (! pkt)
    return AVERROR (ENOMEM);

  for (size_t i = 0; i < t.inputs.size (); i++)
    {
      // The forced demuxer only applies to the first input (that is where the
      // concat demuxer, for instance, sits).
      if (i == 0)
        ins[i].force_format = t.force_input_format;
      ret = fft_open_input (ins[i], t.inputs[i], false, false, err);
      if (ret < 0)
        goto done;
      ins[i].loop_left = (i == 0) ? t.loop : 0;
    }

  ret = fft_open_output (&ofmt, t.output, err);
  if (ret < 0)
    goto done;

  {
    struct FFTPick
    {
      int input;
      int stream;
      int out_index;
      bool is_video;
      bool started;
      bool done;
      bool stop_pending;
      double dur;
      double stop;
    };

    std::vector<FFTPick> picks;
    const int vin = t.video_input;
    const int ain = t.audio_input;
    const int sin = t.subtitle_input;

    if (t.video && vin >= 0 && vin < (int) ins.size () && ins[vin].vidx >= 0)
      picks.push_back (FFTPick { vin, ins[vin].vidx, -1, true, false, false, false, -1, -1 });
    if (t.audio && ain >= 0 && ain < (int) ins.size () && ins[ain].aidx >= 0)
      picks.push_back (FFTPick { ain, ins[ain].aidx, -1, false, false, false, false, -1, -1 });
    if (t.subtitle && sin >= 0 && sin < (int) ins.size ())
      {
        int sub = av_find_best_stream (ins[sin].fmt, AVMEDIA_TYPE_SUBTITLE,
                                       -1, -1, nullptr, 0);
        if (sub >= 0)
          picks.push_back (FFTPick { sin, sub, -1, false, false, false, false, -1, -1 });
      }

    if (picks.empty ())
      {
        err = "nothing to copy: the input has no stream of the requested kind";
        ret = AVERROR_STREAM_NOT_FOUND;
        goto done;
      }

    for (size_t k = 0; k < picks.size (); k++)
      {
        AVStream *src = ins[picks[k].input].fmt->streams[picks[k].stream];
        AVStream *dst = avformat_new_stream (ofmt, nullptr);
        if (! dst)
          { ret = AVERROR (ENOMEM); goto done; }
        ret = avcodec_parameters_copy (dst->codecpar, src->codecpar);
        if (ret < 0)
          goto done;
        dst->codecpar->codec_tag = 0;
        dst->time_base = src->time_base;
        dst->avg_frame_rate = src->avg_frame_rate;
        dst->disposition = src->disposition;
        dst->sample_aspect_ratio = src->sample_aspect_ratio;
        if (src->metadata)
          av_dict_copy (&dst->metadata, src->metadata, 0);
        if (t.video_track_timescale > 0
            && src->codecpar->codec_type == AVMEDIA_TYPE_VIDEO)
          dst->time_base = AVRational { 1, t.video_track_timescale };

        // A stream copy cannot change the codec, so the container has to accept
        // it as-is.  Checking here turns "cannot write the header: Invalid
        // argument" into something that says what actually went wrong.
        if (avformat_query_codec (ofmt->oformat, dst->codecpar->codec_id,
                                  FF_COMPLIANCE_NORMAL) == 0)
          {
            const AVCodecDescriptor *cd =
              avcodec_descriptor_get (dst->codecpar->codec_id);
            err = std::string ("the '")
                  + (ofmt->oformat->name ? ofmt->oformat->name : "?")
                  + "' container cannot hold the '"
                  + (cd && cd->name ? cd->name : "?")
                  + "' stream without re-encoding; pass copy = false (or set "
                    "video_codec / audio_codec) to transcode it";
            ret = AVERROR_INVALIDDATA;
            goto done;
          }

        picks[k].out_index = dst->index;
        picks[k].dur = fft_vec_at (t.in_dur, picks[k].input,
                                   picks[k].input == 0 ? t.duration : -1.0);
        if (picks[k].dur > 0)
          picks[k].stop_pending = true;
        else if (picks[k].input == 0 && t.end > 0)
          picks[k].stop = t.end;
      }

    if (! t.keep_metadata && ins[0].fmt->metadata)
      av_dict_free (&ins[0].fmt->metadata);
    for (size_t m = 0; m < t.metadata.size (); m++)
      av_dict_set (&ofmt->metadata, t.metadata[m].first.c_str (),
                   t.metadata[m].second.c_str (), 0);

    if (! (ofmt->oformat->flags & AVFMT_NOFILE))
      {
        ret = avio_open (&ofmt->pb, t.output.c_str (), AVIO_FLAG_WRITE);
        if (ret < 0)
          {
            err = "cannot open '" + t.output + "' for writing";
            goto done;
          }
      }

    ret = avformat_write_header (ofmt, nullptr);
    if (ret < 0)
      {
        err = "cannot write the header of '" + t.output + "': " + fft_errstr (ret);
        goto done;
      }

    {
      bool have_shift = false;
      int64_t shift_us = 0;
      int64_t seen_loops = 0;
      int64_t span_us = ins[0].fmt->duration > 0 ? ins[0].fmt->duration : 0;

      // Last dts handed to the muxer, per output stream: used to repair the
      // backwards step at a concat join.
      std::vector<int64_t> out_last_dts (ofmt->nb_streams, AV_NOPTS_VALUE);

      // A copied stream can only start on a keyframe.  Seek backwards, then
      // ignore everything until the first keyframe of every video stream: that
      // is exactly what ffmpeg -c copy does, and it is why the head of the cut
      // may be a little earlier than requested.
      std::vector<bool> vready (ins.size (), true);
      for (size_t k = 0; k < picks.size (); k++)
        if (picks[k].is_video)
          vready[picks[k].input] = false;

      for (size_t i = 0; i < ins.size (); i++)
        {
          double st = fft_vec_at (t.in_start, i, i == 0 ? t.start : 0.0);
          ins[i].start = st;
          if (st > 0)
            {
              int64_t ts = (int64_t) (st * AV_TIME_BASE);
              if (avformat_seek_file (ins[i].fmt, -1, ts - AV_TIME_BASE, ts, ts,
                                      AVSEEK_FLAG_BACKWARD) >= 0)
                avformat_flush (ins[i].fmt);
            }
        }

      bool running = true;
      while (running)
        {
          running = false;
          for (size_t i = 0; i < ins.size (); i++)
            {
              if (ins[i].eof)
                continue;
              running = true;
              ret = av_read_frame (ins[i].fmt, pkt);
              if (ret < 0)
                {
                  if (ins[i].loop_left > 0 && i == 0)
                    {
                      ins[i].loop_left--;
                      seen_loops++;
                      if (avformat_seek_file (ins[i].fmt, -1, 0, 0, 0,
                                              AVSEEK_FLAG_BACKWARD) >= 0)
                        avformat_flush (ins[i].fmt);
                      for (size_t p = 0; p < picks.size (); p++)
                        if (picks[p].input == (int) i)
                          {
                            picks[p].started = false;
                            picks[p].stop_pending = picks[p].dur > 0;
                            picks[p].stop = (picks[p].input == 0 && t.end > 0)
                                              ? t.end : -1;
                            if (picks[p].is_video)
                              vready[i] = false;
                          }
                      ret = av_read_frame (ins[i].fmt, pkt);
                      if (ret < 0)
                        { ins[i].eof = true; continue; }
                    }
                  else
                    { ins[i].eof = true; continue; }
                }

              int k = -1;
              for (size_t p = 0; p < picks.size (); p++)
                if (picks[p].input == (int) i
                    && picks[p].stream == pkt->stream_index
                    && ! picks[p].done)
                  k = (int) p;
              if (k < 0)
                { av_packet_unref (pkt); continue; }

              if (! picks[k].started)
                {
                  if (picks[k].is_video)
                    {
                      if (! (pkt->flags & AV_PKT_FLAG_KEY))
                        { av_packet_unref (pkt); continue; }
                      vready[i] = true;
                    }
                  else if (! vready[i])
                    { av_packet_unref (pkt); continue; }
                }

              AVStream *src = ins[i].fmt->streams[pkt->stream_index];
              AVStream *dst = ofmt->streams[picks[k].out_index];
              int64_t raw_ts = pkt->pts != AV_NOPTS_VALUE ? pkt->pts : pkt->dts;
              int64_t pts_us = raw_ts == AV_NOPTS_VALUE
                                 ? -1
                                 : av_rescale_q (raw_ts, src->time_base, AV_TIME_BASE_Q);

              if (picks[k].stop_pending && pts_us >= 0)
                {
                  picks[k].stop = (double) pts_us / AV_TIME_BASE + picks[k].dur;
                  picks[k].stop_pending = false;
                }
              picks[k].started = true;

              if (picks[k].stop > 0 && pts_us >= 0
                  && pts_us >= (int64_t) (picks[k].stop * AV_TIME_BASE))
                {
                  av_packet_unref (pkt);
                  picks[k].done = true;
                  bool all_done = true;
                  for (size_t p = 0; p < picks.size (); p++)
                    if (picks[p].input == (int) i && ! picks[p].done)
                      all_done = false;
                  if (all_done)
                    ins[i].eof = true;
                  continue;
                }

              if (! have_shift && pkt->pts != AV_NOPTS_VALUE)
                {
                  shift_us = av_rescale_q (pkt->pts, src->time_base, AV_TIME_BASE_Q);
                  have_shift = true;
                }
              int64_t off_us = shift_us - span_us * seen_loops;
              int64_t off = av_rescale_q (off_us, AV_TIME_BASE_Q, dst->time_base);

              if (pkt->pts != AV_NOPTS_VALUE)
                pkt->pts = av_rescale_q (pkt->pts, src->time_base, dst->time_base) - off;
              if (pkt->dts != AV_NOPTS_VALUE)
                pkt->dts = av_rescale_q (pkt->dts, src->time_base, dst->time_base) - off;
              if (pkt->duration > 0)
                pkt->duration = av_rescale_q (pkt->duration, src->time_base,
                                              dst->time_base);
              pkt->pos = -1;
              pkt->stream_index = picks[k].out_index;
              if (pkt->pts != AV_NOPTS_VALUE && pkt->pts < 0)
                pkt->pts = 0;
              if (pkt->dts != AV_NOPTS_VALUE && pkt->dts < 0)
                pkt->dts = 0;

              // Where two files meet, the concat demuxer can hand us timestamps
              // that step backwards (the join is rounded to whole frames while
              // the audio stream keeps its own grid).  ffmpeg's CLI repairs this
              // in the muxer and prints "Non-monotonic DTS ... changing to N";
              // the mp4 muxer itself refuses the packet with EINVAL, so we have
              // to do the same repair here.
              int64_t &last_dts = out_last_dts[picks[k].out_index];
              if (pkt->dts != AV_NOPTS_VALUE && last_dts != AV_NOPTS_VALUE
                  && pkt->dts <= last_dts)
                {
                  pkt->dts = last_dts + 1;
                  if (pkt->pts != AV_NOPTS_VALUE && pkt->pts < pkt->dts)
                    pkt->pts = pkt->dts;
                }
              if (pkt->dts != AV_NOPTS_VALUE)
                last_dts = pkt->dts;

              ret = av_interleaved_write_frame (ofmt, pkt);
              av_packet_unref (pkt);
              if (ret < 0)
                {
                  err = "cannot write a packet to '" + t.output + "': "
                        + fft_errstr (ret);
                  goto done;
                }
            }
        }
    }

    ret = av_write_trailer (ofmt);
    if (ret < 0)
      {
        err = "cannot finalise '" + t.output + "': " + fft_errstr (ret);
        goto done;
      }
  }

done:
  if (pkt)
    av_packet_free (&pkt);
  fft_free_output (&ofmt);
  for (size_t i = 0; i < ins.size (); i++)
    fft_close_input (ins[i]);
  return ret;
}

// ---------------------------------------------------------------------------
// Full re-encode path.
// ---------------------------------------------------------------------------
static int
fft_run (FFTask &t, std::string &err)
{
  if (t.inputs.empty ())
    {
      err = "no input file given";
      return AVERROR (EINVAL);
    }
  if (t.output.empty ())
    {
      err = "no output file given";
      return AVERROR (EINVAL);
    }

  if (t.copy)
    return fft_run_copy (t, err);

  int ret = 0;
  AVFormatContext *ofmt = nullptr;
  std::vector<FFTInput> ins (t.inputs.size ());
  FFTGraph graph;
  FFTOutStream vout, aout;
  bool has_vout = false, has_aout = false;
  bool header_written = false;
  AVFrame *scratch = av_frame_alloc ();

  if (! scratch)
    return AVERROR (ENOMEM);

  for (size_t i = 0; i < ins.size (); i++)
    {
      ins[i].loop_left = (i == 0) ? t.loop : 0;
      if (i == 0 && ! t.force_input_format.empty ())
        ins[i].force_format = t.force_input_format;
    }

  for (size_t i = 0; i < t.inputs.size (); i++)
    {
      ret = fft_open_input (ins[i], t.inputs[i], t.video, t.audio, err);
      if (ret < 0)
        goto cleanup;
    }

  ret = fft_open_output (&ofmt, t.output, err);
  if (ret < 0)
    goto cleanup;

  {
    bool has_graph = false;
    ret = fft_build_graph (t, ins, graph, has_graph, err);
    if (ret < 0)
      goto cleanup;

    if (has_graph)
      {
        for (size_t k = 0; k < graph.sinks.size (); k++)
          {
            if (graph.sink_type[k] == AVMEDIA_TYPE_VIDEO && ! has_vout)
              {
                ret = fft_open_encoder_from_sink (ofmt, vout, t, graph, k, ins, err);
                if (ret < 0)
                  goto cleanup;
                has_vout = true;
              }
            else if (graph.sink_type[k] == AVMEDIA_TYPE_AUDIO && ! has_aout)
              {
                ret = fft_open_encoder_from_sink (ofmt, aout, t, graph, k, ins, err);
                if (ret < 0)
                  goto cleanup;
                has_aout = true;
              }
          }
      }
    else
      {
        if (t.video && ins[0].vdec)
          {
            AVStream *st = ins[0].fmt->streams[ins[0].vidx];
            vout.in_tb = st->time_base;
            ret = fft_open_video_encoder (ofmt, vout, t, ins[0].vdec->width,
                                          ins[0].vdec->height, st->avg_frame_rate,
                                          st->codecpar->bit_rate, err);
            if (ret < 0)
              goto cleanup;
            has_vout = true;
          }
        if (t.audio && ins[0].adec)
          {
            AVStream *st = ins[0].fmt->streams[ins[0].aidx];
            ret = fft_open_audio_encoder (ofmt, aout, t, ins[0].adec->sample_rate,
                                          ins[0].adec->ch_layout.nb_channels,
                                          ins[0].adec->ch_layout,
                                          st->codecpar->bit_rate, err);
            if (ret < 0)
              goto cleanup;
            has_aout = true;
          }
      }

    // Streams that bypass the filtergraph are encoded from their own input.
    if (has_graph && ! has_vout && t.video && t.map_video_from_input >= 0
        && t.map_video_from_input < (int) ins.size ()
        && ins[t.map_video_from_input].vdec)
      {
        int mi = t.map_video_from_input;
        AVStream *st = ins[mi].fmt->streams[ins[mi].vidx];
        vout.in_tb = st->time_base;
        ret = fft_open_video_encoder (ofmt, vout, t, ins[mi].vdec->width,
                                      ins[mi].vdec->height, st->avg_frame_rate,
                                      st->codecpar->bit_rate, err);
        if (ret < 0)
          goto cleanup;
        has_vout = true;
      }
    if (has_graph && ! has_aout && t.audio && t.map_audio_from_input >= 0
        && t.map_audio_from_input < (int) ins.size ()
        && ins[t.map_audio_from_input].adec)
      {
        int mi = t.map_audio_from_input;
        AVStream *st = ins[mi].fmt->streams[ins[mi].aidx];
        ret = fft_open_audio_encoder (ofmt, aout, t, ins[mi].adec->sample_rate,
                                      ins[mi].adec->ch_layout.nb_channels,
                                      ins[mi].adec->ch_layout,
                                      st->codecpar->bit_rate, err);
        if (ret < 0)
          goto cleanup;
        has_aout = true;
      }

    if (! has_vout && ! has_aout)
      {
        err = "nothing to write: the input has no usable stream";
        ret = AVERROR_STREAM_NOT_FOUND;
        goto cleanup;
      }

    for (size_t m = 0; m < t.metadata.size (); m++)
      av_dict_set (&ofmt->metadata, t.metadata[m].first.c_str (),
                   t.metadata[m].second.c_str (), 0);

    if (! (ofmt->oformat->flags & AVFMT_NOFILE))
      {
        ret = avio_open (&ofmt->pb, t.output.c_str (), AVIO_FLAG_WRITE);
        if (ret < 0)
          {
            err = "cannot open '" + t.output + "' for writing";
            goto cleanup;
          }
      }

    ret = avformat_write_header (ofmt, nullptr);
    if (ret < 0)
      {
        err = "cannot write the header of '" + t.output + "': " + fft_errstr (ret);
        goto cleanup;
      }
    header_written = true;

    // ---- per-input trim windows
    for (size_t i = 0; i < ins.size (); i++)
      {
        double st = fft_vec_at (t.in_start, i, i == 0 ? t.start : 0.0);
        double du = fft_vec_at (t.in_dur, i, i == 0 ? t.duration : -1.0);
        ins[i].start = st;
        if (du > 0)
          ins[i].stop = st + du;
        else if (i == 0 && t.end > 0)
          ins[i].stop = t.end;
        else
          ins[i].stop = -1;
        if (st > 0)
          {
            int64_t ts = (int64_t) (st * AV_TIME_BASE);
            if (avformat_seek_file (ins[i].fmt, -1, ts - AV_TIME_BASE, ts, ts,
                                    AVSEEK_FLAG_BACKWARD) >= 0)
              avformat_flush (ins[i].fmt);
          }
      }

    bool progress = true;
    while (progress)
      {
        progress = false;
        for (size_t i = 0; i < ins.size (); i++)
          {
            if (ins[i].eof)
              continue;
            progress = true;
            ret = fft_step_input (ofmt, ins[i], (int) i, graph, has_graph,
                                  vout, has_vout, aout, has_aout, scratch, err);
            if (ret < 0)
              {
                err = "decoding '" + t.inputs[i] + "' failed: " + err;
                goto cleanup;
              }
          }
      }

    // ---- final drain
    if (has_graph)
      {
        for (size_t i = 0; i < ins.size (); i++)
          fft_signal_eof (graph, (int) i);
        ret = fft_pull_sinks (ofmt, graph, vout, has_vout, aout, has_aout,
                              scratch, err);
        if (ret < 0)
          {
            err = "cannot drain the filtergraph: " + err;
            goto cleanup;
          }
      }
    if (has_vout)
      {
        ret = fft_flush_encoder (ofmt, vout, err);
        if (ret < 0)
          {
            err = "cannot flush the video encoder: " + err;
            goto cleanup;
          }
      }
    if (has_aout)
      {
        ret = fft_flush_encoder (ofmt, aout, err);
        if (ret < 0)
          {
            err = "cannot flush the audio encoder: " + err;
            goto cleanup;
          }
      }

    ret = av_write_trailer (ofmt);
    if (ret < 0)
      {
        err = "cannot finalise '" + t.output + "': " + fft_errstr (ret);
        goto cleanup;
      }
  }

cleanup:
  av_frame_free (&scratch);
  if (header_written && ret < 0 && ofmt)
    av_write_trailer (ofmt);
  fft_free_out (vout);
  fft_free_out (aout);
  fft_free_graph (graph);
  fft_free_output (&ofmt);
  for (size_t i = 0; i < ins.size (); i++)
    fft_close_input (ins[i]);
  return ret;
}

// ---------------------------------------------------------------------------
// Octave option-struct helpers, shared by every ffmpeg_* wrapper.
// ---------------------------------------------------------------------------
static double
fft_opt_double (const octave_scalar_map &s, const std::string &name, double def)
{
  if (! ff_struct_has_field (s, name))
    return def;
  octave_value v = s.getfield (name);
  if (v.isempty ())
    return def;
  if (v.is_string ())
    return ff_parse_time (v.string_value ());
  if (v.isnumeric () || v.islogical ())
    return v.double_value ();
  return def;
}

static int64_t
fft_opt_int (const octave_scalar_map &s, const std::string &name, int64_t def)
{
  double d = fft_opt_double (s, name, (double) def);
  return (int64_t) (d < 0 ? d - 0.5 : d + 0.5);
}

static std::string
fft_opt_string (const octave_scalar_map &s, const std::string &name,
                const std::string &def)
{
  if (! ff_struct_has_field (s, name))
    return def;
  octave_value v = s.getfield (name);
  if (! v.is_string ())
    return def;
  std::string r = v.string_value ();
  return r.empty () ? def : r;
}

static bool
fft_opt_bool (const octave_scalar_map &s, const std::string &name, bool def)
{
  if (! ff_struct_has_field (s, name))
    return def;
  octave_value v = s.getfield (name);
  if (v.isempty ())
    return def;
  if (v.is_string ())
    {
      std::string t = v.string_value ();
      return t == "true" || t == "on" || t == "yes" || t == "1";
    }
  if (v.isnumeric () || v.islogical ())
    return v.double_value () != 0;
  return def;
}

static std::vector<double>
fft_opt_vector (const octave_scalar_map &s, const std::string &name)
{
  std::vector<double> out;
  if (! ff_struct_has_field (s, name))
    return out;
  octave_value v = s.getfield (name);
  if (v.isempty () || ! v.isnumeric ())
    return out;
  NDArray a = v.array_value ();
  for (octave_idx_type i = 0; i < a.numel (); i++)
    out.push_back (a(i));
  return out;
}

// "2000k" / "2M" / 128000
static int64_t
fft_parse_bitrate (const std::string &s)
{
  if (s.empty ())
    return 0;
  std::string t = s;
  double mult = 1;
  char last = t[t.size () - 1];
  if (last == 'k' || last == 'K')
    {
      mult = 1000;
      t = t.substr (0, t.size () - 1);
    }
  else if (last == 'm' || last == 'M')
    {
      mult = 1000000;
      t = t.substr (0, t.size () - 1);
    }
  return (int64_t) (atof (t.c_str ()) * mult);
}

static int64_t
fft_opt_bitrate (const octave_scalar_map &s, const std::string &name, int64_t def)
{
  if (! ff_struct_has_field (s, name))
    return def;
  octave_value v = s.getfield (name);
  if (v.isempty ())
    return def;
  if (v.is_string ())
    return fft_parse_bitrate (v.string_value ());
  if (v.isnumeric ())
    return (int64_t) v.double_value ();
  return def;
}

// Fill the common part of an FFTask from an Octave options struct.
static void
fft_task_from_opts (const octave_scalar_map &o, FFTask &t)
{
  t.start = fft_opt_double (o, "start", 0);
  t.end = fft_opt_double (o, "end", -1);
  t.duration = fft_opt_double (o, "duration", -1);
  t.loop = fft_opt_int (o, "loop", 0);
  t.copy = fft_opt_bool (o, "copy", false);
  t.video = fft_opt_bool (o, "video", true);
  t.audio = fft_opt_bool (o, "audio", true);
  t.subtitle = fft_opt_bool (o, "subtitle", false);

  t.vfilter = fft_opt_string (o, "vf", "");
  t.afilter = fft_opt_string (o, "af", "");
  t.filter_complex = fft_opt_string (o, "filter_complex", "");

  t.vcodec = fft_opt_string (o, "video_codec", "");
  t.acodec = fft_opt_string (o, "audio_codec", "");
  t.vbitrate = fft_opt_bitrate (o, "video_bitrate", 0);
  t.abitrate = fft_opt_bitrate (o, "audio_bitrate", 0);

  t.width = (int) fft_opt_int (o, "width", 0);
  t.height = (int) fft_opt_int (o, "height", 0);
  t.fps = (int) fft_opt_int (o, "fps", 0);
  t.sample_rate = (int) fft_opt_int (o, "sample_rate", 0);
  t.channels = (int) fft_opt_int (o, "channels", 0);
  t.pix_fmt = fft_opt_string (o, "pix_fmt", "");

  t.in_start = fft_opt_vector (o, "input_start");
  t.in_dur = fft_opt_vector (o, "input_duration");

  t.video_input = (int) fft_opt_int (o, "video_input", 0);
  t.audio_input = (int) fft_opt_int (o, "audio_input", 0);
  t.subtitle_input = (int) fft_opt_int (o, "subtitle_input", 0);

  t.keep_metadata = fft_opt_bool (o, "keep_metadata", true);
  t.video_track_timescale = (int) fft_opt_int (o, "video_track_timescale", 0);

  if (ff_struct_has_field (o, "metadata"))
    {
      octave_value mv = o.getfield ("metadata");
      if (mv.isstruct ())
        {
          octave_scalar_map m = mv.scalar_map_value ();
          string_vector keys = m.fieldnames ();
          for (octave_idx_type i = 0; i < keys.numel (); i++)
            {
              octave_value fv = m.getfield (keys(i));
              if (! fv.is_string ())
                continue;
              std::string val = fv.string_value ();
              if (! val.empty ())
                t.metadata.push_back (std::make_pair (std::string (keys(i)), val));
            }
        }
    }
}

// True when the options ask for anything a stream copy cannot deliver.
static bool
fft_has_reencode_opts (const octave_scalar_map &o)
{
  return ! fft_opt_string (o, "vf", "").empty ()
         || ! fft_opt_string (o, "af", "").empty ()
         || ! fft_opt_string (o, "filter_complex", "").empty ()
         || fft_opt_int (o, "width", 0) > 0
         || fft_opt_int (o, "height", 0) > 0
         || fft_opt_int (o, "fps", 0) > 0
         || fft_opt_int (o, "sample_rate", 0) > 0
         || fft_opt_int (o, "channels", 0) > 0
         || ! fft_opt_string (o, "video_codec", "").empty ()
         || ! fft_opt_string (o, "audio_codec", "").empty ()
         || fft_opt_bitrate (o, "video_bitrate", 0) > 0
         || fft_opt_bitrate (o, "audio_bitrate", 0) > 0
         || ! fft_opt_string (o, "pix_fmt", "").empty ();
}

// ---------------------------------------------------------------------------
// Describe the file that was just written.
// ---------------------------------------------------------------------------
static octave_scalar_map
fft_make_info (const std::string &input, const FFTask &t)
{
  octave_scalar_map s;
  s.setfield ("input", octave_value (input));
  s.setfield ("output", octave_value (t.output));
  s.setfield ("copy", octave_value (t.copy));
  s.setfield ("duration", octave_value (0.0));
  s.setfield ("format", octave_value (""));
  s.setfield ("video_codec", octave_value (""));
  s.setfield ("audio_codec", octave_value (""));
  s.setfield ("width", octave_value (0.0));
  s.setfield ("height", octave_value (0.0));
  s.setfield ("fps", octave_value (0.0));
  s.setfield ("sample_rate", octave_value (0.0));
  s.setfield ("channels", octave_value (0.0));
  s.setfield ("size", octave_value (0.0));

  AVFormatContext *fmt = nullptr;
  if (ff_open_input (t.output, &fmt) < 0)
    return s;

  s.setfield ("duration",
              octave_value (fmt->duration > 0 ? (double) fmt->duration / AV_TIME_BASE : 0.0));
  s.setfield ("format",
              octave_value (fmt->iformat && fmt->iformat->name ? fmt->iformat->name : ""));
  if (fmt->pb)
    s.setfield ("size", octave_value ((double) avio_size (fmt->pb)));

  for (unsigned i = 0; i < fmt->nb_streams; i++)
    {
      AVStream *st = fmt->streams[i];
      const AVCodecDescriptor *d = avcodec_descriptor_get (st->codecpar->codec_id);
      std::string name = d && d->name ? d->name : "unknown";
      if (st->codecpar->codec_type == AVMEDIA_TYPE_VIDEO
          && (st->disposition & AV_DISPOSITION_ATTACHED_PIC) == 0)
        {
          s.setfield ("video_codec", octave_value (name));
          s.setfield ("width", octave_value ((double) st->codecpar->width));
          s.setfield ("height", octave_value ((double) st->codecpar->height));
          double fps = av_q2d (st->avg_frame_rate);
          if (fps <= 0)
            fps = av_q2d (st->r_frame_rate);
          s.setfield ("fps", octave_value (fps));
        }
      else if (st->codecpar->codec_type == AVMEDIA_TYPE_AUDIO)
        {
          s.setfield ("audio_codec", octave_value (name));
          s.setfield ("sample_rate", octave_value ((double) st->codecpar->sample_rate));
          s.setfield ("channels", octave_value ((double) st->codecpar->ch_layout.nb_channels));
        }
    }
  avformat_close_input (&fmt);
  return s;
}

// One-call convenience: run the task and describe the result.
static octave_value_list
fft_finish (const char *fname, FFTask &t)
{
  std::string input = t.inputs.empty () ? std::string ("") : t.inputs[0];
  std::string err;
  int ret = fft_run (t, err);
  if (ret < 0)
    error ("%s: %s", fname, err.c_str ());

  octave_value_list rv;
  rv(0) = octave_value (fft_make_info (input, t));
  return rv;
}

// Read the trailing options struct of an argument list.
static octave_scalar_map
fft_get_opts (const octave_value_list &args, int idx)
{
  octave_scalar_map o;
  if (args.length () > idx && args(idx).isstruct () && ! args(idx).isempty ())
    o = args(idx).scalar_map_value ();
  return o;
}

#endif // FFMPEG_TRANSCODE_COMMON_H
