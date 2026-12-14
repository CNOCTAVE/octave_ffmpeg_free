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

/**
 * ffmpeg_video_read: decode a video file into numeric frames.
 * Implements 1.html (video cut), 2.html (screenshot), 16.html (fps),
 * 37.html (timestamp rebuild via frame selection).
 *
 * [frames, fps] = ffmpeg_video_read(filename)
 * [frames, fps] = ffmpeg_video_read(filename, start, duration)
 * [frames, fps] = ffmpeg_video_read(filename, start, duration, max_frames)
 * frames is H x W x 3 x N uint8 (RGB); start/duration accept seconds or
 * "HH:MM:SS.mmm" strings; duration <= 0 means until end of file.
 */
DEFUN_DLD (ffmpeg_video_read, args, nargout, "\
-*- texinfo -*-\n\
@deftypefn {Loadable Function} {[@var{frames}, @var{fps}]} = ffmpeg_video_read (@var{filename}, @var{start}, @var{duration}, @var{max_frames})\n\
Decode video frames into an HxWx3xN uint8 array. @var{start} and @var{duration}\n\
may be seconds or time strings; @var{duration} <= 0 means to EOF.\n\
@end deftypefn\n")
{
  octave_value_list retval;
  if (args.length () < 1 || args.length () > 4 || ! args(0).is_string ())
    {
      print_usage ();
      return retval;
    }

  double start = 0, duration = -1;
  int max_frames = 0;
  if (args.length () >= 2)
    {
      if (args(1).is_string ())
        start = ff_parse_time (args(1).string_value ());
      else if (args(1).isnumeric ())
        start = args(1).double_value ();
    }
  if (args.length () >= 3)
    {
      if (args(2).is_string ())
        duration = ff_parse_time (args(2).string_value ());
      else if (args(2).isnumeric ())
        duration = args(2).double_value ();
    }
  if (args.length () >= 4 && args(3).isnumeric ())
    max_frames = args(3).int_value ();

  VideoData v;
  int ret = ff_decode_video (args(0).string_value (), start, duration,
                             max_frames, v);
  if (ret < 0)
    {
      error ("ffmpeg_video_read: failed to decode video (error %d)", ret);
      return retval;
    }

  retval(0) = octave_value (ff_video_to_ndarray (v));
  if (nargout > 1)
    retval(1) = octave_value (v.fps);
  return retval;
}
