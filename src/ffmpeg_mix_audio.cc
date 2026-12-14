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
 * ffmpeg_mix_audio: mix a second audio track into the first one.
 *
 * Implements 40.html (给视频音轨混合另一个音频), 32.html (插入空白音频 is
 * adelay/apad through ffmpeg_transform), 39.html (左右声道) and 41/42.html
 * (人声分离 uses the same engine with a pan filter).
 */
DEFUN_DLD (ffmpeg_mix_audio, args, nargout, "\
-*- texinfo -*-\n\
@deftypefn  {Loadable Function} {@var{info} =} ffmpeg_mix_audio (@var{main}, @var{extra}, @var{output})\n\
@deftypefnx {Loadable Function} {@var{info} =} ffmpeg_mix_audio (@var{main}, @var{extra}, @var{output}, @var{opts})\n\
Mix the audio of @var{extra} (background music, a second voice, ...) into the\n\
audio of @var{main}.  The video of @var{main} is kept and re-encoded.\n\
\n\
@table @code\n\
@item volume\n\
Gain applied to @var{extra} before mixing, e.g. 0.25.  Default 1.\n\
@item duration\n\
@code{'first'} (default), @code{'shortest'} or @code{'longest'} — passed to\n\
the @code{amix} filter.\n\
@item normalize\n\
Default false.  When true @code{amix} rescales the sum so it cannot clip.\n\
@item extra_filter\n\
Extra filtergraph applied to @var{extra}, e.g. @code{'afade=t=in:st=0:d=2'}.\n\
@item main_filter\n\
Extra filtergraph applied to the audio of @var{main}.\n\
@item filter_complex\n\
Full two-input filtergraph using @code{[0:a]} / @code{[1:a]} labels.  When\n\
given it replaces the default @code{amix} graph, so recipes such as\n\
@code{join}, @code{amerge} or @code{hstack} can be expressed directly.  The\n\
video of @var{main} is still mapped automatically when the graph has no\n\
video output.\n\
@item start, end, duration\n\
Trim window applied to both inputs.\n\
@item video_codec, audio_codec, video_bitrate, audio_bitrate\n\
Encoder selection.\n\
@item video\n\
Default true.  Set to false to produce an audio-only result.\n\
@end table\n\
\n\
@example\n\
@group\n\
% 把背景音乐以 25% 音量混进视频音轨，长度以视频为准\n\
ffmpeg_mix_audio ('input.mp4', 'music.mp3', 'out.mp4',\n\
                  struct ('volume', 0.25, 'duration', 'first'));\n\
\n\
% 音乐淡入 2 秒\n\
ffmpeg_mix_audio ('input.mp4', 'music.mp3', 'out.mp4',\n\
                  struct ('volume', 0.25, 'extra_filter', 'afade=t=in:st=0:d=2'));\n\
@end group\n\
@end example\n\
@seealso{ffmpeg_transform, ffmpeg_audio_mix, ffmpeg_overlay}\n\
@end deftypefn\n")
{
  if (args.length () < 3 || args.length () > 4
      || ! args(0).is_string () || ! args(1).is_string () || ! args(2).is_string ())
    {
      print_usage ();
      return octave_value_list ();
    }

  std::string main_file = args(0).string_value ();
  std::string extra_file = args(1).string_value ();
  std::string output = args(2).string_value ();
  octave_scalar_map o = fft_get_opts (args, 3);

  double volume = fft_opt_double (o, "volume", 1);
  std::string duration = fft_opt_string (o, "duration", "first");
  bool normalize = fft_opt_bool (o, "normalize", false);
  std::string extra_filter = fft_opt_string (o, "extra_filter", "");
  std::string main_filter = fft_opt_string (o, "main_filter", "");

  if (duration != "first" && duration != "shortest" && duration != "longest")
    error ("ffmpeg_mix_audio: duration must be 'first', 'shortest' or 'longest'");

  std::string graph;
  std::string main_chain = main_filter;
  graph += "[0:a]" + (main_chain.empty () ? std::string ("anull") : main_chain)
           + "[fftmain];";

  std::string extra_chain = extra_filter;
  if (volume != 1.0)
    {
      char b[64];
      snprintf (b, sizeof (b), "%svolume=%g", extra_chain.empty () ? "" : ",", volume);
      extra_chain += b;
    }
  graph += "[1:a]" + (extra_chain.empty () ? std::string ("anull") : extra_chain)
           + "[fftextra];";

  char tail[256];
  snprintf (tail, sizeof (tail),
            "[fftmain][fftextra]amix=inputs=2:duration=%s:normalize=%d[a]",
            duration.c_str (), normalize ? 1 : 0);
  graph += tail;

  FFTask t;
  t.inputs.push_back (main_file);
  t.inputs.push_back (extra_file);
  t.output = output;
  fft_task_from_opts (o, t);
  // An explicit filter_complex overrides the default amix graph; this lets
  // the two-input stereo recipes (join / amerge / hstack) be expressed.
  if (t.filter_complex.empty ())
    t.filter_complex = graph;
  t.vfilter.clear ();
  t.afilter.clear ();
  t.audio = true;
  if (t.video)
    t.map_video_from_input = 0;

  if (t.start < 0)
    t.start = 0;
  if (t.duration > 0 && t.end <= 0)
    t.end = t.start + t.duration;

  return fft_finish ("ffmpeg_mix_audio", t);
}
