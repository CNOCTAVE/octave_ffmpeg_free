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
extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
}

#include <octave/oct.h>
#include <octave/ov-base.h>
#include "print_ffmpeg_error.h"

/**
 * ffmpeg_audio_waveform: 提取音频波形数据 (峰值/均值)
 * 用法: [waveform, time] = ffmpeg_audio_waveform(audio_data, sample_rate)
 *       [waveform, time] = ffmpeg_audio_waveform(audio_data, sample_rate, window_size)
 *
 * audio_data: NxM 矩阵
 * sample_rate: 采样率
 * window_size: (可选) 每个波形的样本数, 默认1024
 *
 * 返回:
 *   waveform: 每个窗口的RMS值
 *   time: 时间轴 (秒)
 */
DEFUN_DLD (ffmpeg_audio_waveform, args, , "\
-*- texinfo -*-\n\
@deftypefn {Loadable Function} {[@var{waveform}, @var{time}]} = ffmpeg_audio_waveform (@var{audio_data}, @var{sample_rate})\n\
@deftypefnx {Loadable Function} {[@var{waveform}, @var{time}]} = ffmpeg_audio_waveform (@var{audio_data}, @var{sample_rate}, @var{window_size})\n\
Extract waveform envelope (RMS) from audio data.\n\
\n\
Input:\n\
@var{audio_data} - NxM numeric matrix (N samples, M channels)\n\
@var{sample_rate} - sample rate in Hz\n\
@var{window_size} - (optional) samples per window (default: 1024)\n\
\n\
Output:\n\
@var{waveform} - RMS waveform envelope (num_windows x M)\n\
@var{time} - time axis vector (seconds)\n\
@end deftypefn\n\
")
{
  octave_value_list retval;

  if (args.length () < 2 || args.length () > 3)
    print_usage ();

  if (!args(0).isnumeric ())
    error ("ffmpeg_audio_waveform: AUDIO_DATA must be numeric");
  if (!args(1).isnumeric ())
    error ("ffmpeg_audio_waveform: SAMPLE_RATE must be numeric");

  NDArray audio_data = args(0).array_value ();
  int sample_rate = args(1).int_value ();

  int window_size = 1024;
  if (args.length () == 3)
    {
      if (!args(2).isnumeric ())
        error ("ffmpeg_audio_waveform: WINDOW_SIZE must be numeric");
      window_size = args(2).int_value ();
      if (window_size < 1)
        error ("ffmpeg_audio_waveform: WINDOW_SIZE must be positive");
    }

  dim_vector dims = audio_data.dims ();
  int nb_samples = dims(0);
  int nb_channels = (dims.length () > 1) ? dims(1) : 1;

  int num_windows = (nb_samples + window_size - 1) / window_size;

  dim_vector wave_dims (num_windows, nb_channels);
  NDArray waveform (wave_dims);
  waveform.fill (0.0);

  dim_vector time_dims (1, num_windows);
  NDArray time_axis (time_dims);

  for (int w = 0; w < num_windows; w++)
    {
      int start = w * window_size;
      int end = std::min (start + window_size, nb_samples);
      int n = end - start;

      for (int ch = 0; ch < nb_channels; ch++)
        {
          double sum_sq = 0.0;
          for (int i = start; i < end; i++)
            {
              double val = audio_data (i, ch);
              sum_sq += val * val;
            }
          waveform (w, ch) = (n > 0) ? sqrt (sum_sq / n) : 0.0;
        }

      time_axis (w) = (double)(start + n / 2) / sample_rate;
    }

  retval(0) = octave_value (waveform);
  retval(1) = octave_value (time_axis);

  return retval;
}
