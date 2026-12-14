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
 * ffmpeg_phase_detect: stereo phase correlation per frame (aphasemeter).
 * Implements 59.html measurement usages.
 *
 * p = ffmpeg_phase_detect(filename)
 * Returns a numeric vector of phase correlation values in [-1, 1].
 */
DEFUN_DLD (ffmpeg_phase_detect, args, , "\
-*- texinfo -*-\n\
@deftypefn {Loadable Function} {@var{p} =} ffmpeg_phase_detect (@var{filename})\n\
Measure stereo phase correlation with FFmpeg's aphasemeter filter. Returns a\n\
numeric vector of per-frame values in [-1, 1].\n\
@end deftypefn\n")
{
  octave_value_list retval;
  if (args.length () != 1 || ! args(0).is_string ())
    {
      print_usage ();
      return retval;
    }

  std::string log = ff_capture_filter_log (
    args(0).string_value (), 0, -1,
    "aphasemeter=video=0,ametadata=print:key=lavfi.aphasemeter.phase");

  std::vector<double> vals;
  size_t pos = 0;
  while ((pos = log.find ("lavfi.aphasemeter.phase=", pos)) != std::string::npos)
    {
      size_t p = pos + strlen ("lavfi.aphasemeter.phase=");
      while (p < log.size () && (log[p] == ' ' || log[p] == '\r'))
        p++;
      vals.push_back (ff_extract_number (log.substr (p), ""));
      pos = p;
    }

  NDArray out (dim_vector ((octave_idx_type)vals.size (), 1));
  for (size_t i = 0; i < vals.size (); i++)
    out((octave_idx_type)i) = vals[i];
  retval(0) = octave_value (out);
  return retval;
}
