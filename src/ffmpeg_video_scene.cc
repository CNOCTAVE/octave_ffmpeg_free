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
 * ffmpeg_video_scene: 视频场景切换检测
 * 用法: [scene_changes, scores] = ffmpeg_video_scene(frames)
 *       [scene_changes, scores] = ffmpeg_video_scene(frames, threshold)
 *
 * frames: HxWx3xN uint8 视频帧
 * threshold: (可选) 场景变化阈值, 默认0.3
 *
 * 返回:
 *   scene_changes: 场景切换的帧索引 (0-based)
 *   scores: 连续帧之间的差异分数
 *
 * 使用直方图比较法检测场景切换
 */
DEFUN_DLD (ffmpeg_video_scene, args, , "\
-*- texinfo -*-\n\
@deftypefn {Loadable Function} {[@var{scene_changes}, @var{scores}]} = ffmpeg_video_scene (@var{frames})\n\
@deftypefnx {Loadable Function} {[@var{scene_changes}, @var{scores}]} = ffmpeg_video_scene (@var{frames}, @var{threshold})\n\
Detect scene changes in video using histogram comparison.\n\
\n\
Input:\n\
@var{frames} - HxWx3xN uint8 video frames array\n\
@var{threshold} - (optional) scene change sensitivity (default: 0.3, range 0-1)\n\
\n\
Output:\n\
@var{scene_changes} - indices of frames where scene changes occur (0-based)\n\
@var{scores} - histogram difference scores between consecutive frames\n\
@end deftypefn\n\
")
{
  octave_value_list retval;

  if (args.length () < 1 || args.length () > 2)
    print_usage ();
  if (!args(0).isnumeric ())
    error ("ffmpeg_video_scene: FRAMES must be numeric");

  NDArray frames = args(0).array_value ();
  double threshold = 0.3;
  if (args.length () == 2)
    {
      if (!args(1).isnumeric ())
        error ("ffmpeg_video_scene: THRESHOLD must be numeric");
      threshold = args(1).double_value ();
    }

  dim_vector dims = frames.dims ();
  if (dims.length () < 3)
    error ("ffmpeg_video_scene: FRAMES must be HxWx3xN");

  int height = dims(0);
  int width = dims(1);
  int n_frames = (dims.length () > 3) ? dims(3) : 1;

  if (n_frames < 2)
    error ("ffmpeg_video_scene: need at least 2 frames");

  const int NUM_BINS = 64;

  // Compute histogram for each frame
  auto compute_hist = [&](int f) -> std::vector<double> {
    std::vector<double> hist (NUM_BINS * 3, 0.0);
    double total_pixels = width * height;

    for (int y = 0; y < height; y++)
      {
        for (int x = 0; x < width; x++)
          {
            for (int c = 0; c < 3; c++)
              {
                int bin = (int)(frames.elem (y + x * height + c * height * width + f * height * width * 3) * NUM_BINS / 256);
                if (bin >= NUM_BINS) bin = NUM_BINS - 1;
                if (bin < 0) bin = 0;
                hist[c * NUM_BINS + bin]++;
              }
          }
      }

    // Normalize
    for (auto &h : hist)
      h /= total_pixels;

    return hist;
  };

  // Compute histogram difference (Bhattacharyya distance)
  auto hist_diff = [](const std::vector<double> &h1, const std::vector<double> &h2) -> double {
    double dist = 0.0;
    for (size_t i = 0; i < h1.size (); i++)
      dist += sqrt (h1[i] * h2[i]);
    return 1.0 - dist; // 0 = identical, 1 = completely different
  };

  // Compute scores
  dim_vector score_dims (1, n_frames - 1);
  NDArray scores (score_dims);

  auto prev_hist = compute_hist (0);

  std::vector<int> scene_list;

  for (int f = 1; f < n_frames; f++)
    {
      auto curr_hist = compute_hist (f);
      double diff = hist_diff (prev_hist, curr_hist);
      scores (f - 1) = diff;

      if (diff > threshold)
        scene_list.push_back (f);

      prev_hist = curr_hist;
    }

  // Build scene change index array
  dim_vector scene_dims (1, (int)scene_list.size ());
  NDArray scene_changes (scene_dims);
  for (size_t i = 0; i < scene_list.size (); i++)
    scene_changes (i) = scene_list[i];

  retval(0) = octave_value (scene_changes);
  retval(1) = octave_value (scores);

  return retval;
}
