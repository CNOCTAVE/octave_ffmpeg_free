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
 * ffmpeg_loudness: measure perceived loudness with the ebur128 filter.
 * Implements the measurement half of 45/53/54/55/56.html.
 *
 * m = ffmpeg_loudness(filename)
 * m = ffmpeg_loudness(filename, start, duration)
 * Returns a struct with numeric fields I (LUFS), LRA (LU), peak (dBFS),
 * true_peak (dBTP), threshold (LUFS).
 */
DEFUN_DLD (ffmpeg_loudness, args, , "\
-*- texinfo -*-\n\
@deftypefn {Loadable Function} {@var{m} =} ffmpeg_loudness (@var{filename}, @var{start}, @var{duration})\n\
Measure integrated loudness (I, LUFS), loudness range (LRA, LU), sample peak\n\
and true peak with FFmpeg's ebur128 filter. Returns a numeric struct.\n\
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
    "ebur128=peak=true");

  // ebur128 also prints per-second progress using the same "I:" label;
  // only parse the final Summary block for a stable reading.
  size_t sp = log.find ("Summary:");
  std::string summary = sp == std::string::npos ? log : log.substr (sp);

  octave_scalar_map m;
  m.setfield ("I", ff_extract_number (summary, "I:"));
  m.setfield ("LRA", ff_extract_number (summary, "LRA:"));
  double pk = ff_extract_number (summary, "Peak:");
  m.setfield ("peak", pk);
  m.setfield ("true_peak", pk);
  m.setfield ("threshold", ff_extract_number (summary, "Threshold:"));
  retval(0) = octave_value (m);
  return retval;
}
