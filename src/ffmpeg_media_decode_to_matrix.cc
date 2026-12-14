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
#include "ffmpeg_common.h"

// Demuxers that describe a single still image instead of a video stream.
static bool
ff_is_image_demuxer (const char *name)
{
  if (! name)
    return false;
  std::string n (name);
  if (n.find ("image2") != std::string::npos)
    return true;
  // Every still-image demuxer is a *_pipe demuxer (png_pipe, jpeg_pipe, ...).
  if (n.find ("pipe") != std::string::npos)
    return true;
  return false;
}

/**
 * ffmpeg_media_decode_to_matrix: decode any media file into numeric data.
 *
 * The shape of the returned matrix depends on the kind of media:
 *   audio file  -> NxM double (samples x channels) in [-1, 1]
 *   video file  -> HxWx3xN uint8 (RGB frames)
 *   still image -> HxWx3 uint8
 *
 * [data, info] = ffmpeg_media_decode_to_matrix(filename)
 * [data, info] = ffmpeg_media_decode_to_matrix(filename, start, duration)
 * [data, info] = ffmpeg_media_decode_to_matrix(filename, start, duration, max_frames)
 * [data, info] = ffmpeg_media_decode_to_matrix(filename, start, duration, max_frames, opts)
 */
DEFUN_DLD (ffmpeg_media_decode_to_matrix, args, nargout, "\
-*- texinfo -*-\n\
@deftypefn {Loadable Function} {[@var{data}, @var{info}]} = ffmpeg_media_decode_to_matrix (@var{filename}, @var{start}, @var{duration}, @var{max_frames}, @var{opts})\n\
Decode a media file into numeric Octave data.  The shape of @var{data}\n\
depends on the kind of media:\n\
@itemize\n\
@item audio file: @var{data} is NxM double (samples x channels) in [-1, 1]\n\
@item video file: @var{data} is HxWx3xN uint8 (RGB frames)\n\
@item still image: @var{data} is HxWx3 uint8\n\
@end itemize\n\
\n\
@var{info} is a struct with the fields kind, filename, format, codec,\n\
duration, has_video, has_audio, width, height, fps, nb_frames, fs,\n\
channels, nb_samples and audio (the embedded audio track of a video file).\n\
\n\
@var{opts} is an optional scalar struct: kind ('auto', 'audio', 'video' or\n\
'image'), channels, rate and audio (logical, also decode the embedded\n\
audio track of a video file; default true).\n\
@end deftypefn\n")
{
  octave_value_list retval;
  if (args.length () < 1 || args.length () > 5 || ! args(0).is_string ())
    {
      print_usage ();
      return retval;
    }

  std::string filename = args(0).string_value ();

  double start = 0, duration = -1;
  int max_frames = 0;
  if (args.length () >= 2 && ! args(1).isempty ())
    start = args(1).is_string () ? ff_parse_time (args(1).string_value ())
                                 : args(1).double_value ();
  if (args.length () >= 3 && ! args(2).isempty ())
    duration = args(2).is_string () ? ff_parse_time (args(2).string_value ())
                                    : args(2).double_value ();
  if (args.length () >= 4 && ! args(3).isempty () && args(3).isnumeric ())
    max_frames = args(3).int_value ();

  bool have_opts = false;
  octave_scalar_map opts;
  if (args.length () >= 5 && ! args(4).isempty ())
    {
      if (! args(4).isstruct () || args(4).numel () != 1)
        error ("ffmpeg_media_decode_to_matrix: OPTS must be a scalar struct");
      opts = args(4).scalar_map_value ();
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

  // ---- 1. Inspect the container -------------------------------------------
  AVFormatContext *fmt = nullptr;
  int ret = ff_open_input (filename, &fmt);
  if (ret < 0)
    {
      error ("ffmpeg_media_decode_to_matrix: cannot open '%s' (error %d)",
             filename.c_str (), ret);
      return retval;
    }

  // Best video stream, skipping embedded cover art (attached_pic).
  int vidx = -1;
  for (unsigned int i = 0; i < fmt->nb_streams; i++)
    {
      AVStream *st = fmt->streams[i];
      if (st->codecpar->codec_type == AVMEDIA_TYPE_VIDEO
          && ! (st->disposition & AV_DISPOSITION_ATTACHED_PIC))
        {
          vidx = (int) i;
          break;
        }
    }
  int aidx = av_find_best_stream (fmt, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);

  bool has_video = vidx >= 0;
  bool has_audio = aidx >= 0;

  std::string format_name = fmt->iformat->name ? fmt->iformat->name : "";
  size_t comma = format_name.find (',');
  if (comma != std::string::npos)
    format_name = format_name.substr (0, comma);

  double file_duration = fmt->duration != AV_NOPTS_VALUE
                           ? (double) fmt->duration / AV_TIME_BASE : 0.0;

  std::string codec_name, acodec_name;
  double vfps = 0;
  int vw = 0, vh = 0;
  int64_t vnb_frames = 0;
  int arate = 0, ach = 0;

  if (has_video)
    {
      AVStream *st = fmt->streams[vidx];
      codec_name = avcodec_get_name (st->codecpar->codec_id);
      vw = st->codecpar->width;
      vh = st->codecpar->height;
      vnb_frames = st->nb_frames;
      AVRational fr = st->avg_frame_rate;
      vfps = fr.den > 0 ? av_q2d (fr) : 0;
      if (vfps <= 0)
        {
          fr = st->r_frame_rate;
          vfps = fr.den > 0 ? av_q2d (fr) : 0;
        }
    }
  else if (has_audio)
    {
      AVStream *st = fmt->streams[aidx];
      codec_name = avcodec_get_name (st->codecpar->codec_id);
    }
  if (has_audio)
    {
      arate = fmt->streams[aidx]->codecpar->sample_rate;
      ach = fmt->streams[aidx]->codecpar->ch_layout.nb_channels;
      acodec_name = avcodec_get_name (fmt->streams[aidx]->codecpar->codec_id);
    }

  bool image_like = has_video && ff_is_image_demuxer (fmt->iformat->name);
  // An animated gif is a video, a single frame gif is an image.
  if (image_like && format_name == "gif" && vnb_frames > 1)
    image_like = false;

  avformat_close_input (&fmt);

  // ---- 2. Decide which data shape to produce ------------------------------
  std::string kind = opt_string ("kind");
  if (kind.empty ())
    kind = "auto";
  if (kind == "auto")
    {
      if (image_like)
        kind = "image";
      else if (has_video)
        kind = "video";
      else if (has_audio)
        kind = "audio";
      else
        {
          error ("ffmpeg_media_decode_to_matrix: '%s' has no audio or video stream",
                 filename.c_str ());
          return retval;
        }
    }
  else if (kind != "audio" && kind != "video" && kind != "image")
    {
      error ("ffmpeg_media_decode_to_matrix: OPTS.kind must be 'auto', 'audio', 'video' or 'image'");
      return retval;
    }

  // info.codec 应该描述真正被解码的那条流。
  if (kind == "audio" && has_audio)
    codec_name = acodec_name;

  if (kind == "audio" && ! has_audio)
    {
      error ("ffmpeg_media_decode_to_matrix: '%s' has no audio stream",
             filename.c_str ());
      return retval;
    }
  if (kind != "audio" && ! has_video)
    {
      error ("ffmpeg_media_decode_to_matrix: '%s' has no video stream",
             filename.c_str ());
      return retval;
    }

  int req_ch = (int) opt_number ("channels", 0);
  int req_rate = (int) opt_number ("rate", 0);
  bool want_audio = opt_number ("audio", 1) != 0;

  octave_scalar_map info;
  octave_value data;

  double out_fs = 0, out_duration = 0;
  int out_ch = 0, out_samples = 0;

  // ---- 3. Decode ----------------------------------------------------------
  if (kind == "audio")
    {
      AudioData a;
      ret = ff_decode_audio (filename, start, duration, req_rate, req_ch, a);
      if (ret < 0 || a.nb_samples <= 0)
        {
          error ("ffmpeg_media_decode_to_matrix: failed to decode audio (error %d)",
                 ret);
          return retval;
        }
      data = octave_value (ff_audio_to_ndarray (a));
      out_fs = a.sample_rate;
      out_ch = a.channels;
      out_samples = a.nb_samples;
      out_duration = a.duration;
    }
  else
    {
      VideoData v;
      int want_frames = (kind == "image") ? 1 : max_frames;
      ret = ff_decode_video (filename, start, duration, want_frames, v);
      if (ret < 0 || v.nb_frames <= 0)
        {
          error ("ffmpeg_media_decode_to_matrix: failed to decode video (error %d)",
                 ret);
          return retval;
        }

      uint8NDArray all = ff_video_to_ndarray (v);
      if (kind == "image")
        {
          octave_idx_type n = (octave_idx_type) v.width * v.height * 3;
          uint8NDArray img (dim_vector (v.height, v.width, 3));
          for (octave_idx_type i = 0; i < n; i++)
            img (i) = all (i);
          data = octave_value (img);
        }
      else
        data = octave_value (all);

      vw = v.width;
      vh = v.height;
      if (kind == "image")
        vfps = 0;
      else if (! (vfps > 0))
        // NaN-safe: avg_frame_rate is 0/0 for some containers.
        vfps = (v.fps > 0) ? v.fps : 25;
      vnb_frames = (kind == "image") ? 1 : v.nb_frames;
      out_duration = (kind == "image") ? 0
                     : (vfps > 0 ? (double) v.nb_frames / vfps : 0);

      // Embedded audio track of a video file.
      if (kind == "video" && has_audio && want_audio)
        {
          AudioData a;
          if (ff_decode_audio (filename, start, duration, 0, 0, a) == 0
              && a.nb_samples > 0)
            {
              info.setfield ("audio", octave_value (ff_audio_to_ndarray (a)));
              out_fs = a.sample_rate;
              out_ch = a.channels;
              out_samples = a.nb_samples;
            }
        }
    }

  // ---- 4. Build the info struct ------------------------------------------
  if (! ff_struct_has_field (info, "audio"))
    info.setfield ("audio", NDArray ());

  if (file_duration <= 0)
    file_duration = out_duration;

  info.setfield ("kind", kind);
  info.setfield ("filename", filename);
  info.setfield ("format", format_name);
  info.setfield ("codec", codec_name);
  info.setfield ("duration", octave_value (file_duration));
  info.setfield ("has_video", octave_value (has_video));
  info.setfield ("has_audio", octave_value (has_audio));
  info.setfield ("width", octave_value ((double) vw));
  info.setfield ("height", octave_value ((double) vh));
  info.setfield ("fps", octave_value (vfps));
  info.setfield ("nb_frames", octave_value ((double) vnb_frames));
  info.setfield ("fs", octave_value ((double) out_fs));
  info.setfield ("channels", octave_value ((double) out_ch));
  info.setfield ("nb_samples", octave_value ((double) out_samples));
  if (arate > 0 && out_fs <= 0)
    {
      info.setfield ("fs", octave_value ((double) arate));
      info.setfield ("channels", octave_value ((double) ach));
    }

  retval(0) = data;
  retval(1) = octave_value (info);
  (void) nargout;
  return retval;
}
