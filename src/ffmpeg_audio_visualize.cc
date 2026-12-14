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
 * ffmpeg_audio_visualize: render waveform / spectrum images as numeric arrays.
 * Implements 7.html, 43.html, 44.html and the phase scope of 59.html.
 *
 * img = ffmpeg_audio_visualize(filename, mode)
 * img = ffmpeg_audio_visualize(filename, mode, width, height)
 * mode: 'waves' (showwavespic), 'spectrum' (showspectrumpic),
 *       'spectrum_log' (log scale), 'waves_split' (per channel),
 *       'phase' (aphasemeter vectorscope).
 * Returns an HxWx3 uint8 image (first frame).
 */
DEFUN_DLD (ffmpeg_audio_visualize, args, , "\
-*- texinfo -*-\n\
@deftypefn {Loadable Function} {@var{img} =} ffmpeg_audio_visualize (@var{filename}, @var{mode}, @var{width}, @var{height})\n\
Render an audio visualization to an HxWx3 uint8 image. @var{mode} may be\n\
'waves', 'waves_split', 'spectrum', 'spectrum_log', 'spectrum_separate' or\n\
'phase'. Default canvas is 640x240. No file is written.\n\
@end deftypefn\n")
{
  octave_value_list retval;
  if (args.length () < 2 || args.length () > 4 || ! args(0).is_string ()
      || ! args(1).is_string ())
    {
      print_usage ();
      return retval;
    }
  int w = 640, h = 240;
  if (args.length () >= 3 && args(2).isnumeric ())
    w = args(2).int_value ();
  if (args.length () >= 4 && args(3).isnumeric ())
    h = args(3).int_value ();

  std::string mode = args(1).string_value ();
  std::string filter;
  if (mode == "waves")
    filter = "showwavespic=s=" + std::to_string (w) + "x"
             + std::to_string (h);
  else if (mode == "waves_split")
    filter = "showwavespic=s=" + std::to_string (w) + "x"
             + std::to_string (h) + ":split_channels=1";
  else if (mode == "spectrum")
    filter = "showspectrumpic=s=" + std::to_string (w) + "x"
             + std::to_string (h);
  else if (mode == "spectrum_log")
    filter = "showspectrumpic=s=" + std::to_string (w) + "x"
             + std::to_string (h) + ":scale=log";
  else if (mode == "spectrum_separate")
    filter = "showspectrumpic=s=" + std::to_string (w) + "x"
             + std::to_string (h) + ":mode=separate";
  else if (mode == "phase")
    filter = "aphasemeter=video=1:rate=25:s=" + std::to_string (w) + "x"
             + std::to_string (h);
  else
    {
      error ("ffmpeg_audio_visualize: unknown mode '%s'", mode.c_str ());
      return retval;
    }

  AudioData in;
  int ret = ff_decode_audio (args(0).string_value (), 0, -1, 0, 0, in);
  if (ret < 0)
    {
      error ("ffmpeg_audio_visualize: failed to decode audio (error %d)", ret);
      return retval;
    }
  VideoData out;
  ret = ff_audio_to_video_filter (in, filter, out);
  if (ret < 0 || out.nb_frames <= 0)
    {
      error ("ffmpeg_audio_visualize: filter produced no image (error %d)", ret);
      return retval;
    }

  VideoData first;
  first.width = out.width;
  first.height = out.height;
  first.nb_frames = 1;
  first.data.assign (out.data.begin (),
                     out.data.begin () + (size_t)3 * out.width * out.height);
  retval(0) = octave_value (ff_video_to_ndarray (first));
  return retval;
}
