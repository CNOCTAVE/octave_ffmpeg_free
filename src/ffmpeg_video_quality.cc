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
}

#include <octave/oct.h>
#include <octave/ov-base.h>
#include "print_ffmpeg_error.h"

/**
 * ffmpeg_video_quality: 计算视频质量指标 (PSNR, SSIM)
 * 用法: [psnr, ssim] = ffmpeg_video_quality(original_frames, processed_frames)
 *
 * original_frames: 原始视频帧 HxWx3xN
 * processed_frames: 处理后的视频帧 HxWx3xN
 *
 * 返回:
 *   psnr: PSNR 值 (dB), 每帧
 *   ssim: SSIM 值 (0-1), 每帧
 */
DEFUN_DLD (ffmpeg_video_quality, args, , "\
-*- texinfo -*-\n\
@deftypefn {Loadable Function} {[@var{psnr}, @var{ssim}]} = ffmpeg_video_quality (@var{original_frames}, @var{processed_frames})\n\
Compute video quality metrics PSNR and SSIM between two sets of frames.\n\
\n\
Input:\n\
@var{original_frames} - reference video frames (HxWx3xN uint8)\n\
@var{processed_frames} - processed video frames (HxWx3xN uint8)\n\
\n\
Output:\n\
@var{psnr} - Peak Signal-to-Noise Ratio in dB (1xN vector)\n\
@var{ssim} - Structural Similarity Index (1xN vector, 0-1)\n\
@end deftypefn\n\
")
{
  octave_value_list retval;

  if (args.length () != 2)
    print_usage ();
  if (!args(0).isnumeric () || !args(1).isnumeric ())
    error ("ffmpeg_video_quality: both arguments must be numeric");

  NDArray orig = args(0).array_value ();
  NDArray proc = args(1).array_value ();

  dim_vector dims = orig.dims ();
  if (dims.length () < 3)
    error ("ffmpeg_video_quality: frames must be HxWx3xN");

  int height = dims(0);
  int width = dims(1);
  int channels = dims(2);
  int n_frames = (dims.length () > 3) ? dims(3) : 1;

  if (channels != 3)
    error ("ffmpeg_video_quality: frames must have 3 channels (RGB)");

  // Check dimensions match
  dim_vector proc_dims = proc.dims ();
  if (proc_dims(0) != height || proc_dims(1) != width ||
      proc_dims.length () < 3 || proc_dims(2) != 3)
    error ("ffmpeg_video_quality: frame dimensions must match");

  dim_vector psnr_dims (1, n_frames);
  NDArray psnr (psnr_dims);
  NDArray ssim (psnr_dims);

  // SSIM constants
  const double C1 = (0.01 * 255) * (0.01 * 255);
  const double C2 = (0.03 * 255) * (0.03 * 255);

  for (int f = 0; f < n_frames; f++)
    {
      // Compute MSE
      double mse = 0.0;

      // SSIM components
      double mu_x = 0.0, mu_y = 0.0;
      double sigma_xx = 0.0, sigma_yy = 0.0, sigma_xy = 0.0;
      double n_pixels = width * height * 3;

      for (int c = 0; c < 3; c++)
        {
          for (int y = 0; y < height; y++)
            {
              for (int x = 0; x < width; x++)
                {
                  double val_orig = orig.elem (y + x * height + c * height * width + f * height * width * 3);
                  double val_proc = proc.elem (y + x * height + c * height * width + f * height * width * 3);
                  double diff = val_orig - val_proc;

                  mse += diff * diff;
                  mu_x += val_orig;
                  mu_y += val_proc;
                }
            }
        }

      mse /= n_pixels;
      mu_x /= n_pixels;
      mu_y /= n_pixels;

      // PSNR
      psnr (f) = (mse > 0) ? (10.0 * log10 (255.0 * 255.0 / mse)) : 100.0;

      // SSIM
      for (int c = 0; c < 3; c++)
        {
          for (int y = 0; y < height; y++)
            {
              for (int x = 0; x < width; x++)
                {
                  double vx = orig.elem (y + x * height + c * height * width + f * height * width * 3) - mu_x;
                  double vy = proc.elem (y + x * height + c * height * width + f * height * width * 3) - mu_y;
                  sigma_xx += vx * vx;
                  sigma_yy += vy * vy;
                  sigma_xy += vx * vy;
                }
            }
        }

      sigma_xx /= n_pixels;
      sigma_yy /= n_pixels;
      sigma_xy /= n_pixels;

      ssim (f) = ((2.0 * mu_x * mu_y + C1) * (2.0 * sigma_xy + C2))
               / ((mu_x * mu_x + mu_y * mu_y + C1) * (sigma_xx + sigma_yy + C2));
    }

  retval(0) = octave_value (psnr);
  retval(1) = octave_value (ssim);

  return retval;
}
