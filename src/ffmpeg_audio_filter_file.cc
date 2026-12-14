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
#include "ffmpeg_filter_common.h"

/**
 * ffmpeg_audio_filter_file: decode a file, apply an FFmpeg audio filter and
 * return the result as numeric data (no output file written).
 * Implements 12/13/20/32/41/42/45/47/48/49/50/51/52/56/57/58/61/62/63.
 *
 * [audio, fs] = ffmpeg_audio_filter_file(filename, filter)
 * [audio, fs] = ffmpeg_audio_filter_file(filename, filter, start, duration)
 */
DEFUN_DLD (ffmpeg_audio_filter_file, args, nargout, "\
-*- texinfo -*-\n\
@deftypefn {Loadable Function} {[@var{audio}, @var{fs}]} = ffmpeg_audio_filter_file (@var{filename}, @var{filter}, @var{start}, @var{duration})\n\
Decode audio from a file, apply an FFmpeg audio filtergraph and return the\n\
processed samples as an NxM double matrix plus the sample rate. Examples of\n\
@var{filter}: 'atempo=1.5', 'equalizer=f=1000:width_type=h:width=200:g=5',\n\
'aecho=0.8:0.9:500:0.5', 'pan=stereo|c0=c0-c1|c1=c1-c0', 'afftdn'.\n\
@end deftypefn\n")
{
  octave_value_list retval;
  if (args.length () < 2 || args.length () > 4 || ! args(0).is_string ()
      || ! args(1).is_string ())
    {
      print_usage ();
      return retval;
    }
  double start = 0, duration = -1;
  if (args.length () >= 3)
    start = args(2).is_string () ? ff_parse_time (args(2).string_value ())
                                 : args(2).double_value ();
  if (args.length () >= 4)
    duration = args(3).is_string () ? ff_parse_time (args(3).string_value ())
                                    : args(3).double_value ();

  AudioData in, out;
  int ret = ff_decode_audio (args(0).string_value (), start, duration, 0, 0, in);
  if (ret < 0)
    {
      error ("ffmpeg_audio_filter_file: failed to decode audio (error %d)", ret);
      return retval;
    }
  ret = ff_filter_audio (in, args(1).string_value (), out);
  if (ret < 0)
    {
      error ("ffmpeg_audio_filter_file: invalid filtergraph (error %d)", ret);
      return retval;
    }

  retval(0) = octave_value (ff_audio_to_ndarray (out));
  if (nargout > 1)
    retval(1) = octave_value ((double)out.sample_rate);
  return retval;
}
