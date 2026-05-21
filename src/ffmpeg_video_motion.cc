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

#include <iostream>
#include <vector>
#include <string>
#include <cmath>
#include <cstring>
extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/avutil.h>
#include <libavutil/frame.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}

#include <octave/oct.h>
#include <octave/ov-base.h>
#include "print_ffmpeg_error.h"

/**
 * ffmpeg_video_motion: 视频运动检测 (帧差法)
 * 用法: motion = ffmpeg_video_motion(frames)
 *       motion = ffmpeg_video_motion(frames, threshold)
 *
 * frames: HxWx3xN uint8 视频帧
 * threshold: (可选) 运动阈值 0-255, 默认30
 *
 * 返回:
 *   motion: 每帧的运动量 (N-1 行向量)
 *   diff_frames: 帧差图像 (可选)
 */
DEFUN_DLD (ffmpeg_video_motion, args, nargout, "\
-*- texinfo -*-\n\
@deftypefn {Loadable Function} {@var{motion} = ffmpeg_video_motion (@var{frames})}\n\
@deftypefnx {Loadable Function} {[@var{motion}, @var{diff_frames}] = ffmpeg_video_motion (@var{frames}, @var{threshold})}\n\
Detect motion in video frames using frame differencing.\n\
\n\
Input:\n\
@var{frames} - HxWx3xN uint8 video frames array\n\
@var{threshold} - (optional) motion sensitivity threshold (default: 30)\n\
\n\
Output:\n\
@var{motion} - motion magnitude per frame pair (N-1 elements)\n\
@var{diff_frames} - (optional) difference images (HxWxN-1 grayscale)\n\
@end deftypefn\n\
")
{
  octave_value_list retval;

  if (args.length () < 1 || args.length () > 2)
    print_usage ();
  if (!args(0).isnumeric ())
    error ("ffmpeg_video_motion: FRAMES must be numeric");

  NDArray frames = args(0).array_value ();
  double threshold = 30.0;
  if (args.length () == 2)
    {
      if (!args(1).isnumeric ())
        error ("ffmpeg_video_motion: THRESHOLD must be numeric");
      threshold = args(1).double_value ();
    }

  dim_vector dims = frames.dims ();
  if (dims.length () < 3)
    error ("ffmpeg_video_motion: FRAMES must be HxWx3xN");

  int height = dims(0);
  int width = dims(1);
  int n_frames = (dims.length () > 3) ? dims(3) : 1;

  if (n_frames < 2)
    error ("ffmpeg_video_motion: need at least 2 frames");

  // Precompute strides for linear indexing (column-major order)
  octave_idx_type stride_h = 1;
  octave_idx_type stride_w = dims(0);              // H
  octave_idx_type stride_c = dims(0) * dims(1);    // H * W
  octave_idx_type stride_n = dims(0) * dims(1) * 3; // H * W * 3

  // Convert to grayscale for comparison
  auto get_luma = [&](int f, int y, int x) -> double {
    octave_idx_type base = f * stride_n;
    double r = frames.elem (base + 0 * stride_c + x * stride_w + y * stride_h);
    double g = frames.elem (base + 1 * stride_c + x * stride_w + y * stride_h);
    double b = frames.elem (base + 2 * stride_c + x * stride_w + y * stride_h);
    return 0.299 * r + 0.587 * g + 0.114 * b;
  };

  // Compute motion
  int n_pairs = n_frames - 1;
  dim_vector motion_dims (1, n_pairs);
  NDArray motion (motion_dims);

  bool return_diff = (nargout >= 2);

  NDArray diff_frames;
  if (return_diff)
    {
      dim_vector diff_dims (height, width, 1, n_pairs);
      diff_frames.resize (diff_dims);
    }

  for (int f = 0; f < n_pairs; f++)
    {
      double total_diff = 0.0;
      int count = 0;

      for (int y = 0; y < height; y++)
        {
          for (int x = 0; x < width; x++)
            {
              double diff = std::abs (get_luma (f, y, x) - get_luma (f + 1, y, x));
              if (diff > threshold)
                total_diff += diff;
              count++;

              if (return_diff)
                {
                  // Column-major linear index: y + x*H + f*(H*W)
                  octave_idx_type diff_idx = y + x * height + f * (height * width);
                  diff_frames.elem (diff_idx) = diff;
                }
            }
        }

      motion (f) = (count > 0) ? (total_diff / count) : 0.0;
    }

  retval(0) = octave_value (motion);
  if (return_diff)
    retval(1) = octave_value (diff_frames);

  return retval;
}
