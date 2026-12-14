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
 * ffmpeg_audio_read: decode audio into a numeric matrix.
 * Implements 9.html (PCM export), 10.html (audio cut), 43.html (PCM).
 *
 * [audio, fs] = ffmpeg_audio_read(filename)
 * [audio, fs] = ffmpeg_audio_read(filename, start, duration)
 * [audio, fs] = ffmpeg_audio_read(filename, start, duration, channels, rate)
 * audio is N x channels double in [-1,1]; fs is the sample rate in Hz.
 */
DEFUN_DLD (ffmpeg_audio_read, args, nargout, "\
-*- texinfo -*-\n\
@deftypefn {Loadable Function} {[@var{audio}, @var{fs}]} = ffmpeg_audio_read (@var{filename}, @var{start}, @var{duration}, @var{channels}, @var{rate})\n\
Decode audio into an NxM double matrix (samples x channels). @var{start} and\n\
@var{duration} may be seconds or time strings; @var{channels} and @var{rate}\n\
optionally force the output layout and sample rate.\n\
@end deftypefn\n")
{
  octave_value_list retval;
  if (args.length () < 1 || args.length () > 5 || ! args(0).is_string ())
    {
      print_usage ();
      return retval;
    }

  double start = 0, duration = -1;
  int channels = 0, rate = 0;
  if (args.length () >= 2)
    start = args(1).is_string () ? ff_parse_time (args(1).string_value ())
                                 : args(1).double_value ();
  if (args.length () >= 3)
    duration = args(2).is_string () ? ff_parse_time (args(2).string_value ())
                                    : args(2).double_value ();
  if (args.length () >= 4 && args(3).isnumeric ())
    channels = args(3).int_value ();
  if (args.length () >= 5 && args(4).isnumeric ())
    rate = args(4).int_value ();

  AudioData a;
  int ret = ff_decode_audio (args(0).string_value (), start, duration,
                             rate, channels, a);
  if (ret < 0)
    {
      error ("ffmpeg_audio_read: failed to decode audio (error %d)", ret);
      return retval;
    }

  retval(0) = octave_value (ff_audio_to_ndarray (a));
  if (nargout > 1)
    retval(1) = octave_value ((double)a.sample_rate);
  return retval;
}
