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
#include <unistd.h>
#include "ffmpeg_transcode_common.h"

/**
 * ffmpeg_concat: join several media files end to end.
 *
 * Implements 26.html (图片转视频 is handled by ffmpeg_images_to_video),
 * 27.html (合并多段视频或多段音频), 28.html and 38.html (添加片头片尾).
 */

struct FFCProbe
{
  int width = 0;
  int height = 0;
  double fps = 0;
  bool has_video = false;
  bool has_audio = false;
};

static FFCProbe
ffc_probe (const std::string &file)
{
  FFCProbe p;
  AVFormatContext *fmt = nullptr;
  if (ff_open_input (file, &fmt) < 0)
    return p;
  int v = av_find_best_stream (fmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
  if (v >= 0 && (fmt->streams[v]->disposition & AV_DISPOSITION_ATTACHED_PIC) == 0)
    {
      p.has_video = true;
      p.width = fmt->streams[v]->codecpar->width;
      p.height = fmt->streams[v]->codecpar->height;
      p.fps = av_q2d (fmt->streams[v]->avg_frame_rate);
      if (p.fps <= 0)
        p.fps = av_q2d (fmt->streams[v]->r_frame_rate);
    }
  p.has_audio = av_find_best_stream (fmt, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0) >= 0;
  avformat_close_input (&fmt);
  return p;
}

DEFUN_DLD (ffmpeg_concat, args, nargout, "\
-*- texinfo -*-\n\
@deftypefn  {Loadable Function} {@var{info} =} ffmpeg_concat (@var{files}, @var{output})\n\
@deftypefnx {Loadable Function} @var{info} = ffmpeg_concat (@var{files}, @var{output}, @var{opts})\n\
Join the files in the cell array @var{files} end to end into @var{output}.\n\
\n\
Two strategies are available:\n\
@itemize\n\
@item @code{opts.copy = true} rewrites the packets without touching the\n\
codecs (the tutorial's @code{concat} demuxer).  It is nearly instant, but all\n\
inputs must share the same codec and size.\n\
@item the default re-encodes and normalises every input first, so files with\n\
different sizes or frame rates can be joined.\n\
@end itemize\n\
\n\
@table @code\n\
@item width, height\n\
Normalise every input to this size before joining.  Default: the size of the\n\
first input.\n\
@item fps\n\
Normalise the frame rate.  Default: the frame rate of the first input.\n\
@item audio\n\
Default true.  When some inputs have no audio the result is video only.\n\
@item video_codec, audio_codec, video_bitrate, audio_bitrate, pix_fmt\n\
Encoder selection for the re-encode strategy.\n\
@item start, end, duration\n\
Applied to the joined result.\n\
@end table\n\
\n\
@example\n\
@group\n\
% 拼接片头、正片、片尾（尺寸不同也能拼）\n\
ffmpeg_concat (@{'intro.mp4', 'main.mp4', 'outro.mp4'@}, 'out.mp4');\n\
\n\
% 无损快速拼接（要求编码参数一致）\n\
ffmpeg_concat (@{'part1.mp4', 'part2.mp4'@}, 'out.mp4', struct ('copy', true));\n\
@end group\n\
@end example\n\
@seealso{ffmpeg_media_concat, ffmpeg_remux, ffmpeg_overlay}\n\
@end deftypefn\n")
{
  if (args.length () < 2 || args.length () > 3
      || ! args(0).iscell () || ! args(1).is_string ())
    {
      print_usage ();
      return octave_value_list ();
    }

  Cell c = args(0).cell_value ();
  std::vector<std::string> files;
  for (octave_idx_type i = 0; i < c.numel (); i++)
    if (c(i).is_string ())
      files.push_back (c(i).string_value ());
  if (files.size () < 2)
    error ("ffmpeg_concat: at least two input files are required");

  std::string output = args(1).string_value ();
  octave_scalar_map o = fft_get_opts (args, 2);

  FFTask t;
  t.output = output;
  fft_task_from_opts (o, t);

  if (t.start < 0)
    t.start = 0;
  if (t.duration > 0 && t.end <= 0)
    t.end = t.start + t.duration;

  // ---- fast path: the concat demuxer, straight packet copy
  if (t.copy)
    {
      char tmpl[] = "/tmp/ffmpeg_concat_XXXXXX";
      int fd = mkstemp (tmpl);
      if (fd < 0)
        error ("ffmpeg_concat: cannot create a temporary list file");
      std::string body;
      for (size_t i = 0; i < files.size (); i++)
        {
          // The concat demuxer wants single quotes escaped.
          std::string f = files[i];
          std::string esc;
          for (size_t k = 0; k < f.size (); k++)
            {
              if (f[k] == '\'')
                esc += "'\\''";
              else
                esc += f[k];
            }
          body += "file '" + esc + "'\n";
        }
      if (write (fd, body.data (), body.size ()) < 0)
        {
          close (fd);
          unlink (tmpl);
          error ("ffmpeg_concat: cannot write the temporary list file");
        }
      close (fd);

      t.inputs.clear ();
      t.inputs.push_back (tmpl);
      t.force_input_format = "concat";
      t.video_input = 0;
      t.audio_input = 0;

      octave_value_list rv = fft_finish ("ffmpeg_concat", t);
      unlink (tmpl);
      return rv;
    }

  // ---- general path: normalise with a filtergraph, then concat
  std::vector<FFCProbe> probes;
  int w = (int) fft_opt_int (o, "width", 0);
  int h = (int) fft_opt_int (o, "height", 0);
  int fps = (int) fft_opt_int (o, "fps", 0);
  bool all_video = true, all_audio = t.audio;

  bool any_video = false;
  for (size_t i = 0; i < files.size (); i++)
    {
      FFCProbe p = ffc_probe (files[i]);
      if (p.has_video)
        any_video = true;
      if (! p.has_audio)
        all_audio = false;
      if (i == 0)
        {
          if (w <= 0)
            w = p.width;
          if (h <= 0)
            h = p.height;
          if (fps <= 0)
            fps = (int) (p.fps + 0.5);
        }
      probes.push_back (p);
    }

  if (! any_video)
    {
      // Audio-only join (27.html / 38.html with mp3 files).
      if (! all_audio)
        error ("ffmpeg_concat: some inputs have no audio stream");
      std::string g;
      std::string in_labels;
      for (size_t i = 0; i < files.size (); i++)
        {
          char b[32];
          snprintf (b, sizeof (b), "[%zu:a]", i);
          in_labels += b;
        }
      char tail[128];
      snprintf (tail, sizeof (tail), "concat=n=%zu:v=0:a=1[a]", files.size ());
      g = in_labels + tail;
      t.inputs = files;
      t.filter_complex = g;
      t.vfilter.clear ();
      t.afilter.clear ();
      t.video = false;
      t.audio = true;
      return fft_finish ("ffmpeg_concat", t);
    }
  if (w <= 0 || h <= 0)
    error ("ffmpeg_concat: cannot determine the output size");
  if (w % 2)
    w++;
  if (h % 2)
    h++;
  if (fps <= 0)
    fps = 25;

  std::string graph;
  for (size_t i = 0; i < files.size (); i++)
    {
      char b[256];
      snprintf (b, sizeof (b),
                "[%zu:v]scale=%d:%d:force_original_aspect_ratio=decrease,"
                "pad=%d:%d:(ow-iw)/2:(oh-ih)/2,setsar=1,fps=%d[v%zu];",
                i, w, h, w, h, fps, i);
      graph += b;
    }

  std::string pad_args;
  for (size_t i = 0; i < files.size (); i++)
    {
      char b[32];
      snprintf (b, sizeof (b), "[v%zu]", i);
      pad_args += b;
      if (all_audio)
        {
          snprintf (b, sizeof (b), "[%zu:a]", i);
          pad_args += b;
        }
    }
  {
    char b[256];
    snprintf (b, sizeof (b), "concat=n=%zu:v=1:a=%d[v]%s",
              files.size (), all_audio ? 1 : 0, all_audio ? "[a]" : "");
    graph += pad_args + b;
  }

  t.inputs = files;
  t.filter_complex = graph;
  t.vfilter.clear ();
  t.afilter.clear ();
  t.fps = fps;
  t.width = w;
  t.height = h;
  t.video = true;
  t.audio = all_audio;
  all_video = true;
  (void) all_video;

  return fft_finish ("ffmpeg_concat", t);
}
