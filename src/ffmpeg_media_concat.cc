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
 * ffmpeg_media_concat: concatenate the decoded audio (and video frames when
 * dimensions match) of several files, returning numeric data.
 * Implements 27.html, 29.html (finite loop) and 38.html concat usages.
 *
 * [frames, audio, fs] = ffmpeg_media_concat(files, repeat)
 * `files` is a cell array of file names; repeat is an optional repeat count.
 */
DEFUN_DLD (ffmpeg_media_concat, args, nargout, "\
-*- texinfo -*-\n\
@deftypefn {Loadable Function} {[@var{frames}, @var{audio}, @var{fs}]} = ffmpeg_media_concat (@var{files}, @var{repeat})\n\
Decode and concatenate media files numerically. @var{files} is a cell array\n\
of file names. Returns concatenated video frames (empty when sizes differ),\n\
concatenated audio and the sample rate. No output file is written.\n\
@end deftypefn\n")
{
  octave_value_list retval;
  if (args.length () < 1 || args.length () > 2 || ! args(0).iscell ())
    {
      print_usage ();
      return retval;
    }
  Cell files = args(0).cell_value ();
  int repeat = 1;
  if (args.length () >= 2 && args(1).isnumeric ())
    repeat = std::max (1, args(1).int_value ());

  std::vector<AudioData> audios;
  std::vector<VideoData> videos;
  int rate = 0, channels = 0;
  int vw = 0, vh = 0;
  bool video_compatible = true;

  for (int rep = 0; rep < repeat; rep++)
    for (octave_idx_type i = 0; i < files.numel (); i++)
      {
        std::string fn = files(i).is_string () ? files(i).string_value () : "";
        if (fn.empty ())
          continue;
        AudioData a;
        if (ff_decode_audio (fn, 0, -1, rate, channels, a) == 0
            && a.nb_samples > 0)
          {
            if (rate == 0)
              {
                rate = a.sample_rate;
                channels = a.channels;
              }
            audios.push_back (a);
          }
        VideoData v;
        if (ff_decode_video (fn, 0, -1, 0, v) == 0 && v.nb_frames > 0)
          {
            if (vw == 0)
              {
                vw = v.width;
                vh = v.height;
              }
            else if (v.width != vw || v.height != vh)
              video_compatible = false;
            videos.push_back (v);
          }
      }

  // concatenate audio
  size_t total = 0;
  for (size_t i = 0; i < audios.size (); i++)
    total += audios[i].nb_samples;
  NDArray audio (dim_vector ((octave_idx_type)total, channels));
  size_t pos = 0;
  for (size_t i = 0; i < audios.size (); i++)
    {
      for (int s = 0; s < audios[i].nb_samples; s++)
        for (int c = 0; c < channels; c++)
          audio ((octave_idx_type)(pos + s), c) =
            audios[i].data[(size_t)c * audios[i].nb_samples + s];
      pos += audios[i].nb_samples;
    }

  // concatenate video frames (only if all sizes match)
  uint8NDArray frames (dim_vector (1, 1, 3, 1));
  if (video_compatible && vw > 0)
    {
      int total_frames = 0;
      for (size_t i = 0; i < videos.size (); i++)
        total_frames += videos[i].nb_frames;
      frames.resize (dim_vector (vh, vw, 3, total_frames));
      int n = 0;
      int wh = vw * vh;
      for (size_t i = 0; i < videos.size (); i++)
        for (int f = 0; f < videos[i].nb_frames; f++, n++)
          for (int c = 0; c < 3; c++)
            for (int p = 0; p < wh; p++)
              frames ((octave_idx_type)(n * 3 * wh + c * wh + p)) =
                videos[i].data[(size_t)f * 3 * wh + c * wh + p];
    }

  retval(0) = octave_value (frames);
  if (nargout > 1)
    retval(1) = octave_value (audio);
  if (nargout > 2)
    retval(2) = octave_value ((double)rate);
  return retval;
}
