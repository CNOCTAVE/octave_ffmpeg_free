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
 * ffmpeg_images_to_video: decode image files into a numeric video frame array.
 * Implements 26.html (image sequence to video, single image loop).
 *
 * [frames, fps] = ffmpeg_images_to_video(files, loop)
 */
DEFUN_DLD (ffmpeg_images_to_video, args, nargout, "\
-*- texinfo -*-\n\
@deftypefn {Loadable Function} {[@var{frames}, @var{fps}]} = ffmpeg_images_to_video (@var{files}, @var{loop})\n\
Decode a cell array of image files into an HxWx3xN uint8 frame array.\n\
@var{loop} optionally repeats the sequence. No output file is written.\n\
@end deftypefn\n")
{
  octave_value_list retval;
  if (args.length () < 1 || args.length () > 2 || ! args(0).iscell ())
    {
      print_usage ();
      return retval;
    }
  Cell files = args(0).cell_value ();
  int loop = 1;
  if (args.length () >= 2 && args(1).isnumeric ())
    loop = std::max (1, args(1).int_value ());

  VideoData out;
  for (int l = 0; l < loop; l++)
    for (octave_idx_type i = 0; i < files.numel (); i++)
      {
        std::string fn = files(i).is_string () ? files(i).string_value () : "";
        if (fn.empty ())
          continue;
        VideoData v;
        if (ff_decode_video (fn, 0, -1, 1, v) != 0 || v.nb_frames <= 0)
          continue;
        if (out.nb_frames == 0)
          {
            out.width = v.width;
            out.height = v.height;
            out.fps = v.fps;
          }
        else if (v.width != out.width || v.height != out.height)
          continue;
        int wh = out.width * out.height;
        size_t oldsz = out.data.size ();
        out.data.resize (oldsz + (size_t)3 * wh);
        memcpy (out.data.data () + oldsz, v.data.data (), (size_t)3 * wh);
        out.nb_frames++;
      }

  retval(0) = octave_value (ff_video_to_ndarray (out));
  if (nargout > 1)
    retval(1) = octave_value (out.fps);
  return retval;
}
