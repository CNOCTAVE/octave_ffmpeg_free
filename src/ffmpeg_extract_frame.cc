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
#include "ffmpeg_transcode_common.h"

/**
 * ffmpeg_extract_frame: grab still pictures out of a video.
 *
 * Implements 2.html (从视频中截图).  The frames are decoded with libavcodec and
 * written with the PNG / MJPEG / BMP / TIFF / WEBP encoder directly, so no
 * ffmpeg(1) process is involved and no muxer is needed for single files.
 */

static AVCodecID
ffx_codec_for_ext (const std::string &path)
{
  size_t dot = path.find_last_of ('.');
  std::string ext = dot == std::string::npos ? "" : path.substr (dot + 1);
  for (size_t i = 0; i < ext.size (); i++)
    ext[i] = (char) tolower ((unsigned char) ext[i]);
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

// Substitute "%03d" / "%d" with idx.  Returns the path unchanged when it has no
// placeholder.
static std::string
ffx_pattern (const std::string &path, int idx)
{
  size_t pct = path.find ('%');
  if (pct == std::string::npos)
    return path;

  size_t i = pct + 1;
  bool zero_pad = false;
  if (i < path.size () && path[i] == '0')
    {
      zero_pad = true;
      i++;
    }
  int width = 0;
  while (i < path.size () && path[i] >= '0' && path[i] <= '9')
    width = width * 10 + (path[i++] - '0');
  if (i >= path.size () || path[i] != 'd')
    return path;

  char num[32];
  if (width > 0)
    snprintf (num, sizeof (num), zero_pad ? "%0*d" : "%*d", width, idx);
  else
    snprintf (num, sizeof (num), "%d", idx);
  return path.substr (0, pct) + num + path.substr (i + 1);
}

DEFUN_DLD (ffmpeg_extract_frame, args, nargout, "\
-*- texinfo -*-\n\
@deftypefn  {Loadable Function} {@var{info} =} ffmpeg_extract_frame (@var{input}, @var{output})\n\
@deftypefnx {Loadable Function} {@var{info} =} ffmpeg_extract_frame (@var{input}, @var{output}, @var{opts})\n\
Write one or several still pictures taken from @var{input}.\n\
\n\
@var{output} may contain a @code{%03d}-style placeholder; without one only a\n\
single frame is written.  The image format follows the file extension:\n\
@code{.png}, @code{.jpg} / @code{.jpeg}, @code{.bmp}, @code{.tif} and\n\
@code{.webp} are supported.\n\
\n\
@table @code\n\
@item time\n\
A scalar or a vector of timestamps in seconds.  One picture is written for\n\
each timestamp (the first frame at or after it).\n\
@item interval\n\
Seconds between two pictures, e.g. 3 for \"one picture every 3 seconds\".\n\
@item fps\n\
Sampling rate as a fraction of the source rate, e.g. 1/2 means \"one picture\n\
every 2 seconds\".  @code{interval} wins when both are given.\n\
@item max_frames\n\
Stop after this many pictures.\n\
@item start, end, duration\n\
Restrict the search window, in seconds.\n\
@item quality\n\
JPEG / WEBP quality, 2 (best) to 31 (worst).  Default 2.\n\
@item width, height\n\
Scale the pictures.  Pass 0 for one of them to keep the aspect ratio.\n\
@end table\n\
\n\
@example\n\
@group\n\
% 从第 5 秒开始每 3 秒截一张，最多 20 张\n\
ffmpeg_extract_frame ('input.mp4', 'thumb%03d.png',\n\
                      struct ('start', 5, 'interval', 3, 'max_frames', 20));\n\
\n\
% 第 10 秒的单张 JPEG，质量最佳\n\
ffmpeg_extract_frame ('input.mp4', 'cover.jpg', struct ('time', 10, 'quality', 2));\n\
\n\
% 10 秒到 30 秒之间每 2 秒一张\n\
ffmpeg_extract_frame ('input.mp4', 'out%03d.png',\n\
                      struct ('start', 10, 'end', 30, 'interval', 2));\n\
@end group\n\
@end example\n\
@seealso{ffmpeg_transform, ffmpeg_clip, ffmpeg_video_to_images}\n\
@end deftypefn\n")
{
  if (args.length () < 2 || args.length () > 3
      || ! args(0).is_string () || ! args(1).is_string ())
    {
      print_usage ();
      return octave_value_list ();
    }

  std::string input = args(0).string_value ();
  std::string output = args(1).string_value ();
  octave_scalar_map o = fft_get_opts (args, 2);

  AVCodecID codec_id = ffx_codec_for_ext (output);
  if (codec_id == AV_CODEC_ID_NONE)
    error ("ffmpeg_extract_frame: unsupported image extension in '%s'", output.c_str ());

  const AVCodec *codec = avcodec_find_encoder (codec_id);
  if (! codec)
    error ("ffmpeg_extract_frame: this FFmpeg build has no encoder for '%s'",
           output.c_str ());

  double start = fft_opt_double (o, "start", 0);
  double duration = fft_opt_double (o, "duration", -1);
  double end = fft_opt_double (o, "end", -1);
  if (start < 0)
    start = 0;
  if (duration > 0 && end <= 0)
    end = start + duration;

  double interval = fft_opt_double (o, "interval", 0);
  if (interval <= 0)
    {
      double f = fft_opt_double (o, "fps", 0);
      if (f > 0)
        interval = 1.0 / f;
    }
  int max_frames = (int) fft_opt_int (o, "max_frames", 0);
  int quality = (int) fft_opt_int (o, "quality", 2);
  int want_w = (int) fft_opt_int (o, "width", 0);
  int want_h = (int) fft_opt_int (o, "height", 0);

  std::vector<double> times = fft_opt_vector (o, "time");
  bool single = ! output.empty () && output.find ('%') == std::string::npos;

  if (times.empty () && interval <= 0 && max_frames <= 0)
    {
      // No selection given: a single picture at `start`.
      times.push_back (start);
    }

  AVFormatContext *fmt = nullptr;
  if (ff_open_input (input, &fmt) < 0)
    error ("ffmpeg_extract_frame: cannot open '%s'", input.c_str ());

  int vidx = av_find_best_stream (fmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
  if (vidx >= 0
      && (fmt->streams[vidx]->disposition & AV_DISPOSITION_ATTACHED_PIC))
    vidx = -1;
  if (vidx < 0)
    {
      avformat_close_input (&fmt);
      error ("ffmpeg_extract_frame: '%s' has no video stream", input.c_str ());
    }

  AVCodecContext *dec = nullptr;
  if (ff_open_decoder (fmt, vidx, &dec) < 0)
    {
      avformat_close_input (&fmt);
      error ("ffmpeg_extract_frame: cannot open the video decoder of '%s'",
             input.c_str ());
    }

  int src_w = dec->width, src_h = dec->height;
  int dst_w = want_w > 0 ? want_w : src_w;
  int dst_h = want_h > 0 ? want_h : src_h;
  if (want_w > 0 && want_h <= 0)
    dst_h = (int) ((double) src_h * want_w / src_w + 0.5);
  if (want_h > 0 && want_w <= 0)
    dst_w = (int) ((double) src_w * want_h / src_h + 0.5);
  if (dst_w <= 0 || dst_h <= 0)
    {
      avcodec_free_context (&dec);
      avformat_close_input (&fmt);
      error ("ffmpeg_extract_frame: invalid output size");
    }

  // Even dimensions keep every encoder happy.
  if (dst_w % 2)
    dst_w++;
  if (dst_h % 2)
    dst_h++;

  AVCodecContext *enc = avcodec_alloc_context3 (codec);
  if (! enc)
    {
      avcodec_free_context (&dec);
      avformat_close_input (&fmt);
      error ("ffmpeg_extract_frame: out of memory");
    }
  enc->width = dst_w;
  enc->height = dst_h;
  enc->time_base = AVRational { 1, 25 };
  bool rgb_out = (codec_id == AV_CODEC_ID_PNG || codec_id == AV_CODEC_ID_BMP
                  || codec_id == AV_CODEC_ID_TIFF);
  enc->pix_fmt = rgb_out ? AV_PIX_FMT_RGB24 : AV_PIX_FMT_YUVJ420P;
  if (codec_id == AV_CODEC_ID_MJPEG || codec_id == AV_CODEC_ID_WEBP)
    {
      enc->flags |= AV_CODEC_FLAG_QSCALE;
      enc->global_quality = FF_QP2LAMBDA * (quality > 0 ? quality : 2);
    }
  if (avcodec_open2 (enc, codec, nullptr) < 0)
    {
      avcodec_free_context (&enc);
      avcodec_free_context (&dec);
      avformat_close_input (&fmt);
      error ("ffmpeg_extract_frame: cannot open the '%s' encoder", codec->name);
    }

  struct SwsContext *sws = sws_getContext (src_w, src_h, dec->pix_fmt,
                                           dst_w, dst_h, enc->pix_fmt,
                                           SWS_BICUBIC, nullptr, nullptr, nullptr);
  if (! sws)
    {
      avcodec_free_context (&enc);
      avcodec_free_context (&dec);
      avformat_close_input (&fmt);
      error ("ffmpeg_extract_frame: cannot set up the scaler");
    }

  if (start > 0)
    {
      int64_t ts = (int64_t) (start * AV_TIME_BASE);
      if (avformat_seek_file (fmt, -1, ts - AV_TIME_BASE, ts, ts,
                              AVSEEK_FLAG_BACKWARD) >= 0)
        avcodec_flush_buffers (dec);
    }

  std::sort (times.begin (), times.end ());

  AVPacket *pkt = av_packet_alloc ();
  AVFrame *frame = av_frame_alloc ();
  AVFrame *out_frame = av_frame_alloc ();
  out_frame->format = enc->pix_fmt;
  out_frame->width = dst_w;
  out_frame->height = dst_h;
  av_frame_get_buffer (out_frame, 32);

  AVPacket *enc_pkt = av_packet_alloc ();
  std::vector<double> written;
  size_t next_time = 0;
  double next_interval = (interval > 0) ? start : -1;
  bool done = false;
  int ret = 0;

  while (! done && (ret = av_read_frame (fmt, pkt)) >= 0)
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

      while (avcodec_receive_frame (dec, frame) >= 0)
        {
          int64_t ts = frame->best_effort_timestamp;
          double pts = ts == AV_NOPTS_VALUE
                         ? -1
                         : (double) ts * av_q2d (fmt->streams[vidx]->time_base);
          if (pts < 0)
            pts = (double) frame->pts / 25.0;
          if (start > 0 && pts < start - 0.05)
            {
              av_frame_unref (frame);
              continue;
            }
          if (end > 0 && pts >= end)
            {
              av_frame_unref (frame);
              done = true;
              break;
            }

          bool take = false;
          if (next_time < times.size ())
            {
              if (pts >= times[next_time] - 0.02)
                {
                  take = true;
                  next_time++;
                }
            }
          else if (next_interval >= 0 && pts >= next_interval - 0.02)
            {
              take = true;
              next_interval += interval;
            }

          if (! take)
            {
              av_frame_unref (frame);
              continue;
            }

          if (single && ! written.empty ())
            {
              // Only one frame fits in a fixed file name.
              av_frame_unref (frame);
              done = true;
              break;
            }

          av_frame_make_writable (out_frame);
          sws_scale (sws, (const uint8_t *const *) frame->data, frame->linesize,
                     0, src_h, out_frame->data, out_frame->linesize);
          out_frame->pts = (int64_t) written.size ();

          ret = avcodec_send_frame (enc, out_frame);
          if (ret < 0)
            {
              av_frame_unref (frame);
              done = true;
              break;
            }
          while (true)
            {
              ret = avcodec_receive_packet (enc, enc_pkt);
              if (ret == AVERROR (EAGAIN) || ret == AVERROR (EOF))
                break;
              if (ret < 0)
                break;
              std::string path = ffx_pattern (output, (int) written.size () + 1);
              FILE *fp = fopen (path.c_str (), "wb");
              if (! fp)
                {
                  av_packet_unref (enc_pkt);
                  error ("ffmpeg_extract_frame: cannot create '%s'", path.c_str ());
                }
              fwrite (enc_pkt->data, 1, (size_t) enc_pkt->size, fp);
              fclose (fp);
              av_packet_unref (enc_pkt);
              written.push_back (pts);
            }

          av_frame_unref (frame);

          if (max_frames > 0 && (int) written.size () >= max_frames)
            {
              done = true;
              break;
            }
          if (next_time >= times.size () && next_interval < 0)
            {
              done = true;
              break;
            }
        }
      av_frame_unref (frame);
    }

  sws_freeContext (sws);
  av_frame_free (&out_frame);
  av_frame_free (&frame);
  av_packet_free (&pkt);
  av_packet_free (&enc_pkt);
  avcodec_free_context (&enc);
  avcodec_free_context (&dec);
  avformat_close_input (&fmt);

  if (written.empty ())
    error ("ffmpeg_extract_frame: no frame matched the requested time window");

  NDArray t (dim_vector ((octave_idx_type) written.size (), 1));
  for (size_t i = 0; i < written.size (); i++)
    t((octave_idx_type) i) = written[i];

  octave_scalar_map info;
  info.setfield ("output", octave_value (output));
  info.setfield ("count", octave_value ((double) written.size ()));
  info.setfield ("times", octave_value (t));
  info.setfield ("width", octave_value ((double) dst_w));
  info.setfield ("height", octave_value ((double) dst_h));
  info.setfield ("codec", octave_value (codec->name ? codec->name : ""));

  octave_value_list rv;
  rv(0) = octave_value (info);
  return rv;
}
