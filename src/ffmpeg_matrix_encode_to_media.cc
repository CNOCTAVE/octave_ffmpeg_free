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

#include <octave/oct.h>
#include <cctype>
#include "ffmpeg_common.h"

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------
static std::string
ff_ext_lower (const std::string &fn)
{
  size_t dot = fn.find_last_of ('.');
  if (dot == std::string::npos)
    return std::string ();
  std::string e = fn.substr (dot + 1);
  for (size_t i = 0; i < e.size (); i++)
    e[i] = (char) tolower ((unsigned char) e[i]);
  return e;
}

// The image2 muxer maps every image extension to itself and its default codec
// is MJPEG, so the extension has to pick the codec explicitly.
static AVCodecID
ff_image_codec_for_ext (const std::string &ext)
{
  if (ext == "png")
    return AV_CODEC_ID_PNG;
  if (ext == "jpg" || ext == "jpeg")
    return AV_CODEC_ID_MJPEG;
  if (ext == "bmp")
    return AV_CODEC_ID_BMP;
  if (ext == "tif" || ext == "tiff")
    return AV_CODEC_ID_TIFF;
  if (ext == "webp")
    return AV_CODEC_ID_WEBP;
  return AV_CODEC_ID_NONE;
}

// Pick an encoder for `type`.  With `name` empty the container default is
// tried first, then a short chain of encoders that ship with ffmpeg-free.
static const AVCodec *
ff_choose_encoder (AVFormatContext *ofmt, AVMediaType type,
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
      // 1 = supported, 0 = not supported, < 0 = muxer cannot answer.
      if (avformat_query_codec (ofmt->oformat, ids[i], FF_COMPLIANCE_NORMAL) == 0)
        continue;
      return c;
    }

  err = std::string ("no usable ") + (type == AVMEDIA_TYPE_VIDEO ? "video" : "audio")
        + " encoder for the '" + ofmt->oformat->name + "' container";
  return nullptr;
}

static AVPixelFormat
ff_pick_pix_fmt (const AVCodec *codec)
{
  const AVPixelFormat *fmts = nullptr;
  int nb = 0;
  if (avcodec_get_supported_config (nullptr, codec, AV_CODEC_CONFIG_PIX_FORMAT, 0,
                                    (const void **) &fmts, &nb) >= 0
      && fmts && nb > 0)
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
ff_pick_sample_fmt (const AVCodec *codec)
{
  const AVSampleFormat *fmts = nullptr;
  int nb = 0;
  if (avcodec_get_supported_config (nullptr, codec, AV_CODEC_CONFIG_SAMPLE_FORMAT, 0,
                                    (const void **) &fmts, &nb) >= 0
      && fmts && nb > 0)
    return fmts[0];
  return AV_SAMPLE_FMT_FLTP;
}

// Drain every packet the encoder has ready and write it.
static int
ff_drain_packets (AVFormatContext *ofmt, AVCodecContext *ctx, AVPacket *pkt,
                  AVStream *st, int64_t nominal_dur)
{
  while (true)
    {
      int ret = avcodec_receive_packet (ctx, pkt);
      if (ret == AVERROR (EAGAIN) || ret == AVERROR_EOF)
        return 0;
      if (ret < 0)
        return ret;

      pkt->stream_index = st->index;
      av_packet_rescale_ts (pkt, ctx->time_base, st->time_base);
      // mpeg4 (and a few other encoders) leave pkt->duration at 0.  The mov
      // muxer then treats the last sample as zero length and drops it, so fall
      // back to the nominal duration of one encoded unit.
      if (pkt->duration <= 0 && nominal_dur > 0)
        pkt->duration = av_rescale_q (nominal_dur, ctx->time_base, st->time_base);
      ret = av_interleaved_write_frame (ofmt, pkt);
      av_packet_unref (pkt);
      if (ret < 0)
        return ret;
    }
}

// ---------------------------------------------------------------------------
// Audio encoder state (NxM double -> one output stream)
// ---------------------------------------------------------------------------
struct AudioEnc
{
  AVStream *st = nullptr;
  AVCodecContext *ctx = nullptr;
  SwrContext *swr = nullptr;
  AVFrame *frame = nullptr;
  AVPacket *pkt = nullptr;
  const NDArray *src = nullptr;
  int src_rate = 0;
  int src_ch = 0;
  int cap = 0;              // frame capacity in samples
  int64_t consumed = 0;     // source samples consumed so far
  int64_t next_pts = 0;     // next output pts in ctx->time_base
  bool ok = false;
};

static void
ff_audio_enc_free (AudioEnc &e)
{
  av_frame_free (&e.frame);
  av_packet_free (&e.pkt);
  swr_free (&e.swr);
  avcodec_free_context (&e.ctx);
  e.ok = false;
}

static int
ff_audio_enc_init (AVFormatContext *ofmt, const NDArray &audio,
                   int nb_samples, int nb_ch, int rate, const AVCodec *codec,
                   int bitrate, AudioEnc &e)
{
  if (nb_samples < 1 || nb_ch < 1)
    return AVERROR (EINVAL);

  e.src = &audio;
  e.src_rate = rate;
  e.src_ch = nb_ch;

  e.st = avformat_new_stream (ofmt, codec);
  if (! e.st)
    return AVERROR (ENOMEM);
  e.ctx = avcodec_alloc_context3 (codec);
  if (! e.ctx)
    return AVERROR (ENOMEM);

  e.ctx->sample_rate = rate;
  e.ctx->sample_fmt = ff_pick_sample_fmt (codec);
  av_channel_layout_default (&e.ctx->ch_layout, nb_ch);
  e.ctx->bit_rate = bitrate > 0 ? bitrate : 128000;
  e.ctx->time_base = AVRational { 1, rate };
  if (ofmt->oformat->flags & AVFMT_GLOBALHEADER)
    e.ctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;

  int ret = avcodec_open2 (e.ctx, codec, nullptr);
  if (ret < 0)
    return ret;
  ret = avcodec_parameters_from_context (e.st->codecpar, e.ctx);
  if (ret < 0)
    return ret;
  e.st->time_base = e.ctx->time_base;

  AVChannelLayout src_layout, dst_layout;
  av_channel_layout_default (&src_layout, nb_ch);
  av_channel_layout_default (&dst_layout, nb_ch);
  ret = swr_alloc_set_opts2 (&e.swr, &dst_layout, e.ctx->sample_fmt,
                             e.ctx->sample_rate, &src_layout, AV_SAMPLE_FMT_FLT,
                             rate, 0, nullptr);
  if (ret < 0 || ! e.swr)
    return ret < 0 ? ret : AVERROR (ENOMEM);
  ret = swr_init (e.swr);
  if (ret < 0)
    return ret;

  e.frame = av_frame_alloc ();
  e.pkt = av_packet_alloc ();
  if (! e.frame || ! e.pkt)
    return AVERROR (ENOMEM);

  e.cap = e.ctx->frame_size > 0 ? e.ctx->frame_size : 1024;
  e.frame->nb_samples = e.cap;
  e.frame->format = e.ctx->sample_fmt;
  e.frame->sample_rate = e.ctx->sample_rate;
  ret = av_channel_layout_copy (&e.frame->ch_layout, &e.ctx->ch_layout);
  if (ret < 0)
    return ret;
  ret = av_frame_get_buffer (e.frame, 0);
  if (ret < 0)
    return ret;

  e.ok = true;
  return 0;
}

static int
ff_audio_enc_chunk (AVFormatContext *ofmt, AudioEnc &e, int total)
{
  if (! e.ok)
    return AVERROR (EINVAL);

  int chunk = e.ctx->frame_size > 0 ? e.ctx->frame_size : 1024;
  int nb = std::min (chunk, total - (int) e.consumed);
  if (nb <= 0)
    return 0;

  // Interleaved float source buffer (AV_SAMPLE_FMT_FLT).
  std::vector<float> in ((size_t) nb * e.src_ch);
  for (int s = 0; s < nb; s++)
    for (int c = 0; c < e.src_ch; c++)
      in[(size_t) s * e.src_ch + c] =
        (float) (*e.src) ((octave_idx_type) (e.consumed + s), c);

  int dst_nb = (int) av_rescale_rnd (swr_get_delay (e.swr, e.src_rate) + nb,
                                     e.ctx->sample_rate, e.src_rate,
                                     AV_ROUND_UP);
  if (dst_nb > e.cap)
    {
      av_frame_unref (e.frame);
      e.frame->nb_samples = dst_nb;
      e.frame->format = e.ctx->sample_fmt;
      e.frame->sample_rate = e.ctx->sample_rate;
      int r = av_channel_layout_copy (&e.frame->ch_layout, &e.ctx->ch_layout);
      if (r < 0)
        return r;
      r = av_frame_get_buffer (e.frame, 0);
      if (r < 0)
        return r;
      e.cap = dst_nb;
    }

  const uint8_t *in_planes[1] = { (const uint8_t *) in.data () };
  int converted = swr_convert (e.swr, e.frame->data, e.cap, in_planes, nb);
  if (converted < 0)
    return converted;

  e.consumed += nb;
  if (converted == 0)
    return 0;

  e.frame->nb_samples = converted;
  e.frame->pts = e.next_pts;
  e.next_pts += converted;

  int ret = avcodec_send_frame (e.ctx, e.frame);
  if (ret < 0)
    return ret;
  return ff_drain_packets (ofmt, e.ctx, e.pkt, e.st, converted);
}

static int
ff_audio_enc_flush (AVFormatContext *ofmt, AudioEnc &e)
{
  if (! e.ok)
    return 0;
  int ret = avcodec_send_frame (e.ctx, nullptr);
  if (ret < 0 && ret != AVERROR_EOF)
    return ret;
  return ff_drain_packets (ofmt, e.ctx, e.pkt, e.st,
                           e.ctx->frame_size > 0 ? e.ctx->frame_size : 0);
}

// ---------------------------------------------------------------------------
// Video encoder state (HxWx3xN uint8 -> one output stream)
// ---------------------------------------------------------------------------
struct VideoEnc
{
  AVStream *st = nullptr;
  AVCodecContext *ctx = nullptr;
  struct SwsContext *sws = nullptr;
  AVFrame *frame = nullptr;
  AVPacket *pkt = nullptr;
  const uint8NDArray *src = nullptr;
  int width = 0;
  int height = 0;
  std::vector<uint8_t> rgb;
  bool ok = false;
};

static void
ff_video_enc_free (VideoEnc &e)
{
  av_frame_free (&e.frame);
  av_packet_free (&e.pkt);
  sws_freeContext (e.sws);
  e.sws = nullptr;
  avcodec_free_context (&e.ctx);
  e.ok = false;
}

static int
ff_video_enc_init (AVFormatContext *ofmt, const uint8NDArray &frames,
                   int width, int height, int fps, const AVCodec *codec,
                   int bitrate, VideoEnc &e)
{
  if (width < 1 || height < 1)
    return AVERROR (EINVAL);

  e.src = &frames;
  e.width = width;
  e.height = height;

  e.st = avformat_new_stream (ofmt, codec);
  if (! e.st)
    return AVERROR (ENOMEM);
  e.ctx = avcodec_alloc_context3 (codec);
  if (! e.ctx)
    return AVERROR (ENOMEM);

  e.ctx->width = width;
  e.ctx->height = height;
  e.ctx->pix_fmt = ff_pick_pix_fmt (codec);
  e.ctx->time_base = AVRational { 1, fps };
  e.ctx->framerate = AVRational { fps, 1 };
  e.ctx->gop_size = 12;
  e.ctx->max_b_frames = 0;

  bool image_codec = (codec->id == AV_CODEC_ID_PNG || codec->id == AV_CODEC_ID_BMP
                      || codec->id == AV_CODEC_ID_TIFF
                      || codec->id == AV_CODEC_ID_MJPEG
                      || codec->id == AV_CODEC_ID_WEBP);
  if (! image_codec)
    e.ctx->bit_rate = bitrate > 0 ? bitrate : 2000000;

  if (ofmt->oformat->flags & AVFMT_GLOBALHEADER)
    e.ctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;

  int ret = avcodec_open2 (e.ctx, codec, nullptr);
  if (ret < 0)
    return ret;
  ret = avcodec_parameters_from_context (e.st->codecpar, e.ctx);
  if (ret < 0)
    return ret;
  e.st->time_base = e.ctx->time_base;

  e.sws = sws_getContext (width, height, AV_PIX_FMT_RGB24,
                          width, height, e.ctx->pix_fmt,
                          SWS_BILINEAR, nullptr, nullptr, nullptr);
  if (! e.sws)
    return AVERROR (ENOMEM);

  e.frame = av_frame_alloc ();
  e.pkt = av_packet_alloc ();
  if (! e.frame || ! e.pkt)
    return AVERROR (ENOMEM);

  e.frame->format = e.ctx->pix_fmt;
  e.frame->width = width;
  e.frame->height = height;
  ret = av_frame_get_buffer (e.frame, 32);
  if (ret < 0)
    return ret;

  e.rgb.resize ((size_t) width * height * 3);
  e.ok = true;
  return 0;
}

static int
ff_video_enc_frame (AVFormatContext *ofmt, VideoEnc &e, int n)
{
  if (! e.ok)
    return AVERROR (EINVAL);

  // Planar RGB planes -> interleaved RGB24.
  // The Octave array is column-major (p = y + x * height) while the RGB24
  // buffer is row-major (o = y * width + x); uint8NDArray stores
  // octave_int<unsigned char>, hence the .value () calls.
  int wh = e.width * e.height;
  const auto *base = e.src->data () + (size_t) n * 3 * wh;
  for (int y = 0; y < e.height; y++)
    for (int x = 0; x < e.width; x++)
      {
        octave_idx_type p = (octave_idx_type) y + (octave_idx_type) x * e.height;
        size_t o = (size_t) 3 * ((size_t) y * e.width + x);
        e.rgb[o] = base[p].value ();
        e.rgb[o + 1] = base[wh + p].value ();
        e.rgb[o + 2] = base[2 * wh + p].value ();
      }

  int ret = av_frame_make_writable (e.frame);
  if (ret < 0)
    return ret;

  const uint8_t *src_data[1] = { e.rgb.data () };
  int src_linesize[1] = { 3 * e.width };
  sws_scale (e.sws, (const uint8_t *const *) src_data, src_linesize, 0,
             e.height, e.frame->data, e.frame->linesize);

  e.frame->pts = n;
  ret = avcodec_send_frame (e.ctx, e.frame);
  if (ret < 0)
    return ret;
  // One frame lasts one tick of the 1/fps time base.
  return ff_drain_packets (ofmt, e.ctx, e.pkt, e.st, 1);
}

static int
ff_video_enc_flush (AVFormatContext *ofmt, VideoEnc &e)
{
  if (! e.ok)
    return 0;
  int ret = avcodec_send_frame (e.ctx, nullptr);
  if (ret < 0 && ret != AVERROR_EOF)
    return ret;
  return ff_drain_packets (ofmt, e.ctx, e.pkt, e.st, 1);
}

/**
 * ffmpeg_matrix_encode_to_media: encode numeric Octave data back into a media
 * file, so that data decoded with ffmpeg_media_decode_to_matrix can be
 * modified in Octave and written out again.
 *
 * ffmpeg_matrix_encode_to_media(data, filename)
 * ffmpeg_matrix_encode_to_media(data, filename, opts)
 */
DEFUN_DLD (ffmpeg_matrix_encode_to_media, args, , "\
-*- texinfo -*-\n\
@deftypefn {Loadable Function} ffmpeg_matrix_encode_to_media (@var{data}, @var{filename}, @var{opts})\n\
Encode numeric data into a media file.  @var{data} is interpreted by shape:\n\
@itemize\n\
@item NxM numeric matrix: audio, N samples in M channels, values in [-1, 1]\n\
@item HxWx3xN numeric array: video, N RGB frames (converted to uint8)\n\
@item HxWx3 numeric array: a single still image (converted to uint8)\n\
@end itemize\n\
\n\
@var{opts} is an optional scalar struct: kind ('auto', 'audio', 'video',\n\
'image'), fs (sample rate, default 44100), fps (default 25), encoder,\n\
audio_encoder, bitrate, audio_bitrate and audio (an NxM matrix muxed together\n\
with the video frames).  The info struct returned by\n\
ffmpeg_media_decode_to_matrix can be passed directly as @var{opts}: its fs, fps\n\
and audio fields are reused, while its codec field stays informational.\n\
@end deftypefn\n")
{
  octave_value retval;

  if (args.length () < 2 || args.length () > 3 || ! args(1).is_string ())
    {
      print_usage ();
      return retval;
    }

  octave_value data = args(0);
  std::string filename = args(1).string_value ();

  bool have_opts = false;
  octave_scalar_map opts;
  if (args.length () >= 3 && ! args(2).isempty ())
    {
      if (! args(2).isstruct () || args(2).numel () != 1)
        error ("ffmpeg_matrix_encode_to_media: OPTS must be a scalar struct");
      opts = args(2).scalar_map_value ();
      have_opts = true;
    }

  auto opt_string = [&] (const char *name) -> std::string
    {
      if (have_opts && ff_struct_has_field (opts, name))
        {
          octave_value v = opts.getfield (name);
          if (v.is_string ())
            return v.string_value ();
        }
      return std::string ();
    };
  auto opt_number = [&] (const char *name, double def) -> double
    {
      if (have_opts && ff_struct_has_field (opts, name))
        {
          octave_value v = opts.getfield (name);
          if (! v.isempty () && v.numel () == 1
              && (v.isnumeric () || v.islogical ()))
            return v.double_value ();
        }
      return def;
    };

  std::string kind = opt_string ("kind");
  if (kind == "auto")
    kind.clear ();
  int fs = (int) opt_number ("fs", 44100);
  int fps = (int) opt_number ("fps", 25);
  int bitrate = (int) opt_number ("bitrate", 0);
  int audio_bitrate = (int) opt_number ("audio_bitrate", 0);
  // info.codec 描述的是源编码器，不能当作目标编码器用，所以目标编码器单独命名。
  std::string encoder_name = opt_string ("encoder");
  std::string audio_encoder_name = opt_string ("audio_encoder");
  if (fs <= 0)
    fs = 44100;
  if (fps <= 0)
    fps = 25;

  // ---- 1. Work out the data shape ----------------------------------------
  if (kind.empty ())
    {
      if (data.isnumeric () && data.ndims () == 4)
        kind = "video";
      else if (data.isnumeric () && data.ndims () == 3)
        kind = "image";
      else if (data.isnumeric () && data.ndims () <= 2)
        kind = "audio";
      else
        {
          error ("ffmpeg_matrix_encode_to_media: DATA must be an NxM numeric matrix (audio), an HxWx3 image or an HxWx3xN video array");
          return retval;
        }
    }
  if (kind != "audio" && kind != "video" && kind != "image")
    {
      error ("ffmpeg_matrix_encode_to_media: OPTS.kind must be 'auto', 'audio', 'video' or 'image'");
      return retval;
    }

  NDArray audio;
  bool has_audio = false;
  if (kind == "audio")
    {
      audio = data.array_value ();
      has_audio = true;
    }
  else if (have_opts && ff_struct_has_field (opts, "audio"))
    {
      octave_value av = opts.getfield ("audio");
      if (! av.isempty ())
        {
          audio = av.array_value ();
          has_audio = true;
        }
    }

  int nb_audio_samples = 0, nb_audio_ch = 1;
  if (has_audio)
    {
      dim_vector ad = audio.dims ();
      nb_audio_samples = ad.length () > 0 ? (int) ad(0) : 0;
      nb_audio_ch = ad.length () > 1 ? (int) ad(1) : 1;
      if (nb_audio_samples < 1 || nb_audio_ch < 1)
        {
          error ("ffmpeg_matrix_encode_to_media: AUDIO must have at least one sample and one channel");
          return retval;
        }
      if (nb_audio_samples == 1 && nb_audio_ch > 1)
        {
          error ("ffmpeg_matrix_encode_to_media: AUDIO must be NxM (samples x channels), did you mean to transpose it?");
          return retval;
        }
    }

  uint8NDArray frames;
  int fw = 0, fh = 0, fn = 0;
  if (kind != "audio")
    {
      if (! data.isnumeric () || (data.ndims () != 3 && data.ndims () != 4))
        {
          error ("ffmpeg_matrix_encode_to_media: video data must be an HxWx3 or HxWx3xN numeric array");
          return retval;
        }
      // Anything that is not uint8 already is converted (saturating) here, so
      // that processed frames such as 255 - frames or frames * 0.5 still work.
      frames = data.uint8_array_value ();
      dim_vector d = frames.dims ();
      fh = (int) d(0);
      fw = (int) d(1);
      if (d.length () > 2 && d(2) != 3)
        {
          error ("ffmpeg_matrix_encode_to_media: the third dimension must be 3 (RGB)");
          return retval;
        }
      fn = d.length () > 3 ? (int) d(3) : 1;
      if (fw < 1 || fh < 1 || fn < 1)
        {
          error ("ffmpeg_matrix_encode_to_media: frame array is empty");
          return retval;
        }
    }

  // ---- 2. Output container and codecs ------------------------------------
  AVFormatContext *ofmt = nullptr;
  int ret = avformat_alloc_output_context2 (&ofmt, nullptr, nullptr,
                                            filename.c_str ());
  if (ret < 0 || ! ofmt)
    {
      error ("ffmpeg_matrix_encode_to_media: cannot guess the output format of '%s'",
             filename.c_str ());
      return retval;
    }

  std::string fmt_name = ofmt->oformat->name ? ofmt->oformat->name : "";
  bool image_container = fmt_name.find ("image2") != std::string::npos;
  if (image_container && kind == "video")
    {
      warning ("ffmpeg_matrix_encode_to_media: '%s' holds a single image, only the first frame is written",
               filename.c_str ());
      kind = "image";
      fn = 1;
    }

  const AVCodec *vcodec = nullptr;
  const AVCodec *acodec = nullptr;
  std::string err;

  if (kind == "audio")
    {
      acodec = ff_choose_encoder (ofmt, AVMEDIA_TYPE_AUDIO, audio_encoder_name,
                                  err);
      if (! acodec)
        {
          avformat_free_context (ofmt);
          error ("ffmpeg_matrix_encode_to_media: %s", err.c_str ());
          return retval;
        }
    }
  else
    {
      if (image_container)
        {
          AVCodecID id = ff_image_codec_for_ext (ff_ext_lower (filename));
          if (id != AV_CODEC_ID_NONE)
            {
              vcodec = avcodec_find_encoder (id);
              if (! vcodec)
                {
                  avformat_free_context (ofmt);
                  error ("ffmpeg_matrix_encode_to_media: no '%s' encoder is available for '%s'",
                         avcodec_get_name (id), filename.c_str ());
                  return retval;
                }
            }
          else
            {
              if (! encoder_name.empty ())
                vcodec = ff_choose_encoder (ofmt, AVMEDIA_TYPE_VIDEO,
                                            encoder_name, err);
              if (! vcodec)
                vcodec = ff_choose_encoder (ofmt, AVMEDIA_TYPE_VIDEO,
                                            std::string (), err);
            }
        }
      else
        vcodec = ff_choose_encoder (ofmt, AVMEDIA_TYPE_VIDEO, encoder_name, err);

      if (! vcodec)
        {
          avformat_free_context (ofmt);
          error ("ffmpeg_matrix_encode_to_media: %s", err.c_str ());
          return retval;
        }

      if (has_audio)
        {
          acodec = ff_choose_encoder (ofmt, AVMEDIA_TYPE_AUDIO,
                                      audio_encoder_name, err);
          if (! acodec)
            {
              warning ("ffmpeg_matrix_encode_to_media: %s; writing video only",
                       err.c_str ());
              has_audio = false;
            }
        }
    }

  // ---- 3. Encode ---------------------------------------------------------
  VideoEnc venc;
  AudioEnc aenc;
  int status = 0;
  bool io_opened = false;

  if (kind != "audio")
    {
      status = ff_video_enc_init (ofmt, frames, fw, fh, fps, vcodec, bitrate,
                                  venc);
      if (status < 0)
        goto cleanup;
    }
  if (has_audio)
    {
      status = ff_audio_enc_init (ofmt, audio, nb_audio_samples, nb_audio_ch,
                                  fs, acodec, audio_bitrate, aenc);
      if (status < 0)
        goto cleanup;
    }

  if (! (ofmt->oformat->flags & AVFMT_NOFILE))
    {
      status = avio_open (&ofmt->pb, filename.c_str (), AVIO_FLAG_WRITE);
      if (status < 0)
        goto cleanup;
      io_opened = true;
    }

  status = avformat_write_header (ofmt, nullptr);
  if (status < 0)
    goto cleanup;

  if (kind != "audio")
    {
      for (int n = 0; n < fn; n++)
        {
          status = ff_video_enc_frame (ofmt, venc, n);
          if (status < 0)
            goto cleanup;
          // Keep audio roughly in step with the video timeline.
          if (has_audio)
            {
              double t = (double) (n + 1) / fps;
              while (aenc.consumed < nb_audio_samples
                     && (double) aenc.consumed / fs < t)
                {
                  status = ff_audio_enc_chunk (ofmt, aenc, nb_audio_samples);
                  if (status < 0)
                    goto cleanup;
                }
            }
        }
      status = ff_video_enc_flush (ofmt, venc);
      if (status < 0)
        goto cleanup;
    }

  if (has_audio)
    {
      while (aenc.consumed < nb_audio_samples)
        {
          status = ff_audio_enc_chunk (ofmt, aenc, nb_audio_samples);
          if (status < 0)
            goto cleanup;
        }
      status = ff_audio_enc_flush (ofmt, aenc);
      if (status < 0)
        goto cleanup;
    }

  status = av_write_trailer (ofmt);

cleanup:
  ff_video_enc_free (venc);
  ff_audio_enc_free (aenc);
  if (ofmt)
    {
      if (io_opened && ! (ofmt->oformat->flags & AVFMT_NOFILE))
        avio_closep (&ofmt->pb);
      avformat_free_context (ofmt);
    }

  if (status < 0)
    {
      char buf[AV_ERROR_MAX_STRING_SIZE] = { 0 };
      av_strerror (status, buf, sizeof (buf));
      error ("ffmpeg_matrix_encode_to_media: encoding failed (%s, error %d)",
             buf, status);
    }

  retval = octave_value (0);
  return retval;
}
