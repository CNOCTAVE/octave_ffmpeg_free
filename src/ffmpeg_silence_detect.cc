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
 * ffmpeg_silence_detect: detect silent intervals with silencedetect.
 * Implements 58.html and the detection half of 63.html.
 *
 * intervals = ffmpeg_silence_detect(filename, noise, min_duration)
 * intervals is an Nx3 numeric matrix [start, end, duration] in seconds.
 */
DEFUN_DLD (ffmpeg_silence_detect, args, , "\
-*- texinfo -*-\n\
@deftypefn {Loadable Function} {@var{intervals} =} ffmpeg_silence_detect (@var{filename}, @var{noise}, @var{min_duration})\n\
Detect silence using FFmpeg's silencedetect filter. @var{noise} may be a\n\
threshold in dB (e.g. '-30dB') or a linear amplitude ratio. Returns an Nx3\n\
numeric matrix of [start, end, duration] in seconds.\n\
@end deftypefn\n")
{
  octave_value_list retval;
  if (args.length () < 1 || args.length () > 3 || ! args(0).is_string ())
    {
      print_usage ();
      return retval;
    }
  std::string noise = "-30dB";
  double mind = 2.0;
  if (args.length () >= 2 && args(1).is_string ())
    noise = args(1).string_value ();
  if (args.length () >= 3 && args(2).isnumeric ())
    mind = args(2).double_value ();

  std::string filter = "silencedetect=noise=" + noise + ":d="
                       + std::to_string (mind);
  std::string log = ff_capture_filter_log (args(0).string_value (), 0, -1,
                                           filter);

  std::vector<double> starts, ends, durations;
  size_t pos = 0;
  while ((pos = log.find ("silence_start:", pos)) != std::string::npos)
    {
      starts.push_back (ff_extract_number (log.substr (pos), "silence_start:"));
      pos += 14;
    }
  pos = 0;
  while ((pos = log.find ("silence_end:", pos)) != std::string::npos)
    {
      ends.push_back (ff_extract_number (log.substr (pos), "silence_end:"));
      size_t dp = log.find ("silence_duration:", pos);
      if (dp != std::string::npos)
        durations.push_back (ff_extract_number (log.substr (dp),
                                                "silence_duration:"));
      else
        durations.push_back (0);
      pos += 12;
    }

  octave_idx_type n = std::min (starts.size (), ends.size ());
  NDArray result (dim_vector (n, 3));
  for (octave_idx_type i = 0; i < n; i++)
    {
      result (i, 0) = starts[i];
      result (i, 1) = ends[i];
      result (i, 2) = i < (octave_idx_type)durations.size ()
                        ? durations[i] : ends[i] - starts[i];
    }
  retval(0) = octave_value (result);
  return retval;
}
