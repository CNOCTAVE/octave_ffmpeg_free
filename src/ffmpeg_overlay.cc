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
 * ffmpeg_overlay: put a picture (logo, watermark, mosaic patch) on top of a
 * video.
 *
 * Implements 34.html (给视频添加水印), 25.html / 35.html (文字水印是 drawtext,
 * 用 ffmpeg_transform 即可) and the overlay halves of 30.html / 31.html.
 */
DEFUN_DLD (ffmpeg_overlay, args, nargout, "\
-*- texinfo -*-\n\
@deftypefn  {Loadable Function} {@var{info} =} ffmpeg_overlay (@var{base}, @var{overlay}, @var{output})\n\
@deftypefnx {Loadable Function} {@var{info} =} ffmpeg_overlay (@var{base}, @var{overlay}, @var{output}, @var{opts})\n\
Composite @var{overlay} (a picture or a video) on top of @var{base}.\n\
The audio of @var{base} is kept and re-encoded.\n\
\n\
@table @code\n\
@item position\n\
@code{'br'} (bottom right, default), @code{'tr'}, @code{'bl'}, @code{'tl'},\n\
@code{'center'}, or a two element vector @code{[x y]}.\n\
@item margin\n\
Distance from the border for the corner positions.  Default 20.\n\
@item scale\n\
Width of the overlay.  A value in (0, 1] is read as a fraction of the\n\
overlay's own width, anything larger as pixels.  Height follows the aspect\n\
ratio.\n\
@item opacity\n\
0..1, applied through @code{colorchannelmixer=aa=}.\n\
@item enable\n\
Timeline expression, e.g. @code{'between(t,10,20)'}.\n\
@item start, end, duration, width, height, fps\n\
Same meaning as in @code{ffmpeg_transform}.\n\
@item video_codec, audio_codec, video_bitrate, audio_bitrate, pix_fmt\n\
Encoder selection.\n\
@item audio\n\
Default true.  Set to false to drop the audio of @var{base}.\n\
@end table\n\
\n\
@example\n\
@group\n\
% 右下角水印，缩放到 1/4 宽\n\
ffmpeg_overlay ('in.mp4', 'logo.png', 'out.mp4', struct ('scale', 0.25));\n\
\n\
% 半透明水印，只在 10 到 20 秒之间显示\n\
ffmpeg_overlay ('in.mp4', 'logo.png', 'out.mp4',\n\
                struct ('position', 'tl', 'opacity', 0.5, 'enable', 'between(t,10,20)'));\n\
@end group\n\
@end example\n\
@seealso{ffmpeg_transform, ffmpeg_concat}\n\
@end deftypefn\n")
{
  if (args.length () < 3 || args.length () > 4
      || ! args(0).is_string () || ! args(1).is_string () || ! args(2).is_string ())
    {
      print_usage ();
      return octave_value_list ();
    }

  std::string base = args(0).string_value ();
  std::string over = args(1).string_value ();
  std::string output = args(2).string_value ();
  octave_scalar_map o = fft_get_opts (args, 3);

  std::string chain;
  double scale = fft_opt_double (o, "scale", 0);
  if (scale > 0)
    {
      char b[96];
      if (scale <= 1.0)
        snprintf (b, sizeof (b), "scale=iw*%g:-1", scale);
      else
        snprintf (b, sizeof (b), "scale=%d:-1", (int) (scale + 0.5));
      chain = b;
    }
  double opacity = fft_opt_double (o, "opacity", -1);
  if (opacity >= 0)
    {
      char b[96];
      snprintf (b, sizeof (b), "%sformat=rgba,colorchannelmixer=aa=%g",
                chain.empty () ? "" : ",", opacity);
      chain += b;
    }

  std::string ovl_label = "[1:v]";
  std::string graph;
  if (! chain.empty ())
    {
      graph += "[1:v]" + chain + "[fftovl];";
      ovl_label = "[fftovl]";
    }

  std::string pos = fft_opt_string (o, "position", "br");
  int margin = (int) fft_opt_int (o, "margin", 20);
  std::string xy;
  std::vector<double> vec = fft_opt_vector (o, "position");
  if (vec.size () >= 2)
    {
      char b[64];
      snprintf (b, sizeof (b), "%d:%d", (int) vec[0], (int) vec[1]);
      xy = b;
    }
  else if (pos == "br")
    xy = "main_w-overlay_w-" + std::to_string (margin) + ":main_h-overlay_h-"
         + std::to_string (margin);
  else if (pos == "tr")
    xy = "main_w-overlay_w-" + std::to_string (margin) + ":" + std::to_string (margin);
  else if (pos == "bl")
    xy = std::to_string (margin) + ":main_h-overlay_h-" + std::to_string (margin);
  else if (pos == "tl")
    xy = std::to_string (margin) + ":" + std::to_string (margin);
  else if (pos == "center")
    xy = "(main_w-overlay_w)/2:(main_h-overlay_h)/2";
  else
    error ("ffmpeg_overlay: unknown position '%s'", pos.c_str ());

  graph += "[0:v]" + ovl_label + "overlay=" + xy;

  std::string enable = fft_opt_string (o, "enable", "");
  if (! enable.empty ())
    graph += ":enable='" + enable + "'";
  graph += "[v]";

  FFTask t;
  t.inputs.push_back (base);
  t.inputs.push_back (over);
  t.output = output;
  fft_task_from_opts (o, t);
  t.filter_complex = graph;
  t.vfilter.clear ();
  t.afilter.clear ();
  if (t.audio)
    t.map_audio_from_input = 0;
  t.video = true;

  if (t.start < 0)
    t.start = 0;
  if (t.duration > 0 && t.end <= 0)
    t.end = t.start + t.duration;

  return fft_finish ("ffmpeg_overlay", t);
}
