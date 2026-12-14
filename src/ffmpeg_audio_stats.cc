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
#include "ffmpeg_measure_common.h"

/**
 * ffmpeg_audio_stats: peak / RMS / DC / clipping statistics.
 * Implements 54/55/56/57/60/61/63.html measurement usages.
 *
 * s = ffmpeg_audio_stats(filename)
 * Returns a numeric struct combining astats and volumedetect results.
 */
DEFUN_DLD (ffmpeg_audio_stats, args, , "\
-*- texinfo -*-\n\
@deftypefn {Loadable Function} {@var{s} =} ffmpeg_audio_stats (@var{filename}, @var{start}, @var{duration})\n\
Measure sample peaks, RMS level, DC offset, clipping count and dynamic range\n\
using FFmpeg's astats and volumedetect filters. Returns a numeric struct.\n\
@end deftypefn\n")
{
  octave_value_list retval;
  if (args.length () < 1 || args.length () > 3 || ! args(0).is_string ())
    {
      print_usage ();
      return retval;
    }
  double start = 0, duration = -1;
  if (args.length () >= 2)
    start = args(1).is_string () ? ff_parse_time (args(1).string_value ())
                                 : args(1).double_value ();
  if (args.length () >= 3)
    duration = args(2).is_string () ? ff_parse_time (args(2).string_value ())
                                    : args(2).double_value ();

  std::string log = ff_capture_filter_log (
    args(0).string_value (), start, duration,
    "astats=metadata=1:reset=0,volumedetect");

  octave_scalar_map s;
  s.setfield ("peak_level_db", ff_extract_number (log, "Peak level dB:"));
  s.setfield ("rms_level_db", ff_extract_number (log, "RMS level dB:"));
  s.setfield ("mean_volume", ff_extract_number (log, "mean_volume:"));
  s.setfield ("max_volume", ff_extract_number (log, "max_volume:"));
  s.setfield ("dc_offset", ff_extract_number (log, "DC offset:"));
  s.setfield ("clipped_samples",
              ff_extract_number (log, "Number of clipped samples:"));
  s.setfield ("dynamic_range",
              s.getfield("peak_level_db").double_value ()
                - s.getfield("rms_level_db").double_value ());
  retval(0) = octave_value (s);
  return retval;
}
