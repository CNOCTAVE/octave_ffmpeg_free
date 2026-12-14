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
 * ffmpeg_transform: apply a video and/or audio filter chain to one file.
 *
 * Covers 5.html (rotate), 12.html (speed), 14.html (distortion), 15.html
 * (scale), 16.html (frame rate), 17.html (video bit rate), 19.html (pixel
 * format), 20.html (timbre), 24.html (burn-in subtitles), 25.html / 35.html
 * (drawtext), 30.html (drawbox), 31.html (mosaic), 33.html (tpad), 36.html
 * (crop), 37.html (timestamp repair) and 41..53.html (audio filters).
 */
DEFUN_DLD (ffmpeg_transform, args, nargout, "\
-*- texinfo -*-\n\
@deftypefn  {Loadable Function} {@var{info} =} ffmpeg_transform (@var{input}, @var{output})\n\
@deftypefnx {Loadable Function} {@var{info} =} ffmpeg_transform (@var{input}, @var{output}, @var{opts})\n\
Decode @var{input}, run a filter chain over it and encode the result into\n\
@var{output}.  This is the general-purpose entry point: almost every\n\
@code{ffmpeg -vf ...} or @code{ffmpeg -af ...} recipe of the tutorial is a call\n\
to this function.\n\
\n\
@table @code\n\
@item vf, af\n\
Video / audio filtergraph strings, e.g. @code{'transpose=1'},\n\
@code{'equalizer=f=1000:width_type=h:width=200:g=5'}.  The filters run in the\n\
order they appear.\n\
@item crop\n\
@code{[w h x y]} shortcut for @code{crop=w:h:x:y}.  Missing values default to\n\
the full frame / zero offset.\n\
@item pad\n\
@code{[w h x y]} shortcut for @code{pad=w:h:x:y}.\n\
@item rotate\n\
90, 180 or 270.  90 becomes @code{transpose=1}, 180 becomes a double transpose,\n\
270 becomes @code{transpose=2}.\n\
@item width, height\n\
Scale target.  Pass 0 for one of them to keep the aspect ratio.\n\
@item fps\n\
Output frame rate (@code{fps} filter).\n\
@item start, end, duration\n\
Trim window, in seconds or @code{'HH:MM:SS'} strings.\n\
@item video_codec, audio_codec, video_bitrate, audio_bitrate, pix_fmt\n\
Encoder selection, same meaning as in @code{ffmpeg_clip}.\n\
@item sample_rate, channels\n\
Audio sample rate and channel count (@code{aresample} / @code{aformat}).\n\
@item video, audio\n\
Set to false to drop a stream.\n\
@item filter_complex\n\
Escape hatch: a full filtergraph using the tutorial's @code{[0:v]} /\n\
@code{[0:a]} labels.  When given, @code{vf} and @code{af} are ignored.\n\
@end table\n\
\n\
@example\n\
@group\n\
% 顺时针旋转 90 度\n\
ffmpeg_transform ('in.mp4', 'out.mp4', struct ('vf', 'transpose=1'));\n\
\n\
% 缩放 + 改帧率 + 改像素格式\n\
ffmpeg_transform ('in.mp4', 'out.mp4',\n\
                  struct ('width', 1280, 'height', 720, 'fps', 30, 'pix_fmt', 'yuv420p'));\n\
\n\
% 音频 EQ\n\
ffmpeg_transform ('in.wav', 'out.wav',\n\
                  struct ('af', 'equalizer=f=1000:width_type=h:width=200:g=5'));\n\
@end group\n\
@end example\n\
@seealso{ffmpeg_clip, ffmpeg_overlay, ffmpeg_concat}\n\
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

  FFTask t;
  t.inputs.push_back (input);
  t.output = output;
  fft_task_from_opts (o, t);

  // ---- crop / pad shortcuts
  std::string pre;
  std::vector<double> crop = fft_opt_vector (o, "crop");
  if (! crop.empty ())
    {
      char b[128];
      double w = crop.size () > 0 ? crop[0] : 0;
      double h = crop.size () > 1 ? crop[1] : 0;
      double x = crop.size () > 2 ? crop[2] : 0;
      double y = crop.size () > 3 ? crop[3] : 0;
      snprintf (b, sizeof (b), "crop=%s:%s:%s:%s",
                w > 0 ? std::to_string ((int) w).c_str () : "iw",
                h > 0 ? std::to_string ((int) h).c_str () : "ih",
                std::to_string ((int) x).c_str (),
                std::to_string ((int) y).c_str ());
      pre += b;
    }
  std::vector<double> pad = fft_opt_vector (o, "pad");
  if (! pad.empty ())
    {
      char b[128];
      double w = pad.size () > 0 ? pad[0] : 0;
      double h = pad.size () > 1 ? pad[1] : 0;
      double x = pad.size () > 2 ? pad[2] : 0;
      double y = pad.size () > 3 ? pad[3] : 0;
      snprintf (b, sizeof (b), "%spad=%s:%s:%s:%s",
                pre.empty () ? "" : ",", std::to_string ((int) w).c_str (),
                std::to_string ((int) h).c_str (),
                std::to_string ((int) x).c_str (),
                std::to_string ((int) y).c_str ());
      pre += b;
    }
  int64_t rot = fft_opt_int (o, "rotate", 0);
  if (rot != 0)
    {
      const char *f = nullptr;
      if (rot == 90)
        f = "transpose=1";
      else if (rot == 180)
        f = "transpose=2,transpose=2";
      else if (rot == 270)
        f = "transpose=2";
      if (! f)
        error ("ffmpeg_transform: rotate must be 90, 180 or 270");
      if (! pre.empty ())
        pre += ",";
      pre += f;
    }
  if (! pre.empty ())
    t.vfilter = t.vfilter.empty () ? pre : (pre + "," + t.vfilter);

  if (t.start < 0)
    t.start = 0;
  if (t.duration > 0 && t.end <= 0)
    t.end = t.start + t.duration;

  return fft_finish ("ffmpeg_transform", t);
}
