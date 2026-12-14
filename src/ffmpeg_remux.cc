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
 * ffmpeg_remux: move streams between containers without re-encoding.
 *
 * Covers 4.html (metadata), 5.html (rotate flag), 6.html (strip metadata),
 * 11.html / 28.html (take the video of one file and the audio of another),
 * 22.html (attach a cover picture), 23.html (pull out a subtitle stream) and
 * 37.html (rewrite timestamps without touching the codecs).
 */
DEFUN_DLD (ffmpeg_remux, args, nargout, "\
-*- texinfo -*-\n\
@deftypefn  {Loadable Function} {@var{info} =} ffmpeg_remux (@var{input}, @var{output})\n\
@deftypefnx {Loadable Function} {@var{info} =} ffmpeg_remux (@var{inputs}, @var{output}, @var{opts})\n\
Copy the streams of @var{input} into @var{output} without decoding them.\n\
@var{inputs} may also be a cell array; @code{opts.video_input} and\n\
@code{opts.audio_input} then choose which file provides each stream, which is\n\
what the tutorial's @code{-map 0:v -map 1:a} recipes do.\n\
\n\
@table @code\n\
@item video, audio\n\
Set to false to leave that stream out.  Default true.\n\
@item subtitle\n\
Default false.  When true the first subtitle stream of\n\
@code{opts.subtitle_input} is copied, which turns an MKV into an SRT when the\n\
output extension is @code{.srt}.\n\
@item video_input, audio_input, subtitle_input\n\
Zero-based index into @var{inputs}.  Default 0 for all three.\n\
@item metadata\n\
Struct of metadata entries for the output container,\n\
e.g. @code{struct ('title', '我的视频标题')}.\n\
@item keep_metadata\n\
Default true.  Set to false to drop the input metadata\n\
(@code{-map_metadata -1}).\n\
@item video_track_timescale\n\
Time base denominator written to the video track\n\
(@code{-video_track_timescale 30k} means 30000).\n\
@item start, end, duration\n\
Trim window.  Copy mode can only start on a keyframe, so the head of the\n\
result may begin slightly before @code{start}.\n\
@item loop\n\
Repeat the first input @code{loop} extra times (@code{-stream_loop}).\n\
@end table\n\
\n\
@example\n\
@group\n\
% 改标题，不重新编码\n\
ffmpeg_remux ('in.mp4', 'out.mp4', struct ('metadata', struct ('title', '我的假期视频')));\n\
\n\
% 删掉所有元数据\n\
ffmpeg_remux ('in.mp4', 'out.mp4', struct ('keep_metadata', false));\n\
\n\
% 用第二个文件的音轨替换第一个文件的音轨\n\
ffmpeg_remux (@{'video.mp4', 'audio.m4a'@}, 'out.mp4',\n\
              struct ('audio_input', 1));\n\
@end group\n\
@end example\n\
@seealso{ffmpeg_clip, ffmpeg_transform, ffmpeg_mix_audio}\n\
@end deftypefn\n")
{
  if (args.length () < 2 || args.length () > 3 || ! args(1).is_string ())
    {
      print_usage ();
      return octave_value_list ();
    }

  std::vector<std::string> inputs;
  if (args(0).iscell ())
    {
      Cell c = args(0).cell_value ();
      for (octave_idx_type i = 0; i < c.numel (); i++)
        if (c(i).is_string ())
          inputs.push_back (c(i).string_value ());
    }
  else if (args(0).is_string ())
    inputs.push_back (args(0).string_value ());

  if (inputs.empty ())
    {
      print_usage ();
      return octave_value_list ();
    }

  std::string output = args(1).string_value ();
  octave_scalar_map o = fft_get_opts (args, 2);

  FFTask t;
  t.inputs = inputs;
  t.output = output;
  fft_task_from_opts (o, t);
  t.copy = true;               // a remux never re-encodes

  if (t.start < 0)
    t.start = 0;
  if (t.duration > 0 && t.end <= 0)
    t.end = t.start + t.duration;

  return fft_finish ("ffmpeg_remux", t);
}
