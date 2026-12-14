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
 * ffmpeg_clip: cut a piece out of a media file.
 *
 * Implements 1.html (剪视频), 10.html (截取音频) and 29.html (自身重复多次).
 * Everything goes through libavformat / libavcodec; the ffmpeg(1) program is
 * never executed.
 *
 *   info = ffmpeg_clip(input, output)
 *   info = ffmpeg_clip(input, output, opts)
 */
DEFUN_DLD (ffmpeg_clip, args, nargout, "\
-*- texinfo -*-\n\
@deftypefn  {Loadable Function} {@var{info} =} ffmpeg_clip (@var{input}, @var{output})\n\
@deftypefnx {Loadable Function} {@var{info} =} ffmpeg_clip (@var{input}, @var{output}, @var{opts})\n\
Cut the part of @var{input} delimited by @code{opts.start}, @code{opts.end} and\n\
@code{opts.duration} and write it to @var{output}.\n\
\n\
By default the streams are copied without re-encoding (@code{-c copy}), exactly\n\
like the tutorial.  As soon as an option that only a re-encode can honour is\n\
present (@code{width}, @code{height}, @code{fps}, @code{vf}, @code{af},\n\
@code{video_codec}, @code{audio_codec}, @code{video_bitrate},\n\
@code{audio_bitrate}, @code{pix_fmt}, @code{sample_rate}, @code{channels})\n\
the function re-encodes instead.  Pass @code{opts.copy = false} to force a\n\
re-encode, or @code{opts.copy = true} to refuse it.\n\
\n\
Common options (@var{opts} is a struct, every field is optional):\n\
@table @code\n\
@item start\n\
Start time in seconds, or a @code{'HH:MM:SS.mmm'} string.  Default 0.\n\
@item end\n\
Absolute end time in seconds (or a time string).\n\
@item duration\n\
Length in seconds measured from @code{start}.  When both @code{end} and\n\
@code{duration} are given, @code{duration} wins.\n\
@item copy\n\
Copy the streams instead of re-encoding.  Default true.\n\
@item loop\n\
Repeat the input @code{loop} extra times (@code{-stream_loop}).\n\
@item width, height\n\
Scale the video to this size (one of them may stay 0 to keep the aspect\n\
ratio).  Forces a re-encode.\n\
@item fps\n\
Output frame rate.  Forces a re-encode.\n\
@item vf, af\n\
Extra filtergraph for the video / audio stream, e.g. @code{'hflip'}.\n\
@item video_codec, audio_codec\n\
Encoder names, e.g. @code{'mpeg4'}, @code{'aac'}.  Empty means the container\n\
default, with an automatic fallback when that encoder is unavailable.\n\
@item video_bitrate, audio_bitrate\n\
Target bit rates.  Accepts @code{2000}, @code{'2000k'} or @code{'2M'}.\n\
@item pix_fmt\n\
Pixel format for the encoder, e.g. @code{'yuv420p'}.\n\
@item sample_rate, channels\n\
Audio sample rate and channel count.\n\
@item video, audio\n\
Set to false to drop the corresponding stream.\n\
@item metadata\n\
Struct of metadata entries written to the output container.\n\
@item keep_metadata\n\
Default true.  Set to false to strip the input metadata\n\
(@code{-map_metadata -1}).\n\
@end table\n\
\n\
@var{info} describes the file that was written: @code{input}, @code{output},\n\
@code{copy}, @code{duration}, @code{format}, @code{video_codec},\n\
@code{audio_codec}, @code{width}, @code{height}, @code{fps},\n\
@code{sample_rate}, @code{channels} and @code{size} in bytes.\n\
\n\
@example\n\
@group\n\
% 从 59 分 59 秒开始截 1 秒，不重新编码\n\
info = ffmpeg_clip ('input.mp4', 'output.mp4', struct ('start', '00:59:59', 'duration', 1));\n\
\n\
% 截 10 秒到 20 秒，并缩放到 640x360\n\
info = ffmpeg_clip ('input.mp4', 'out.mp4',\n\
                    struct ('start', 10, 'end', 20, 'width', 640, 'height', 360));\n\
@end group\n\
@end example\n\
@seealso{ffmpeg_transform, ffmpeg_remux, ffmpeg_extract_frame}\n\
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

  // A stream copy is the default; anything that needs a decoder flips it off.
  t.copy = fft_opt_bool (o, "copy", true) && ! fft_has_reencode_opts (o);

  if (t.start < 0)
    t.start = 0;
  if (t.duration > 0 && t.end <= 0)
    t.end = t.start + t.duration;

  return fft_finish ("ffmpeg_clip", t);
}
