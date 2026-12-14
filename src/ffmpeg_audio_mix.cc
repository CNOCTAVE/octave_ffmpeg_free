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
 * ffmpeg_audio_mix: decode two audio files and mix them numerically.
 * Implements the amix usages of 11.html, 28.html and 40.html
 * (voice + background music, optional gain, replacement).
 *
 * [audio, fs] = ffmpeg_audio_mix(file1, file2)
 * [audio, fs] = ffmpeg_audio_mix(file1, file2, gain1, gain2)
 */
DEFUN_DLD (ffmpeg_audio_mix, args, nargout, "\
-*- texinfo -*-\n\
@deftypefn {Loadable Function} {[@var{audio}, @var{fs}]} = ffmpeg_audio_mix (@var{file1}, @var{file2}, @var{gain1}, @var{gain2})\n\
Decode two audio files, resample both to the first file's rate/channels and\n\
mix them sample by sample with optional gains (default 1.0). Returns the\n\
mixed NxM double matrix and the sample rate. No output file is written.\n\
@end deftypefn\n")
{
  octave_value_list retval;
  if (args.length () < 2 || args.length () > 4 || ! args(0).is_string ()
      || ! args(1).is_string ())
    {
      print_usage ();
      return retval;
    }
  double g1 = 1.0, g2 = 1.0;
  if (args.length () >= 3 && args(3 - 1).isnumeric ())
    g1 = args(2).double_value ();
  if (args.length () >= 4 && args(3).isnumeric ())
    g2 = args(3).double_value ();

  AudioData a, b;
  int ra = ff_decode_audio (args(0).string_value (), 0, -1, 0, 0, a);
  int rb = ff_decode_audio (args(1).string_value (), 0, -1, a.sample_rate,
                            a.channels, b);
  if (ra < 0 || rb < 0)
    {
      error ("ffmpeg_audio_mix: failed to decode input audio");
      return retval;
    }

  size_t n = std::max (a.nb_samples, b.nb_samples);
  NDArray out (dim_vector ((octave_idx_type)n, a.channels));
  for (size_t s = 0; s < n; s++)
    for (int c = 0; c < a.channels; c++)
      {
        double v = 0;
        if (s < (size_t)a.nb_samples)
          v += g1 * a.data[(size_t)c * a.nb_samples + s];
        if (s < (size_t)b.nb_samples)
          v += g2 * b.data[(size_t)c * b.nb_samples + s];
        out ((octave_idx_type)s, c) = v;
      }

  retval(0) = octave_value (out);
  if (nargout > 1)
    retval(1) = octave_value ((double)a.sample_rate);
  return retval;
}
