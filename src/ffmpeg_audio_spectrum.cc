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
#include <complex>
extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/avutil.h>
}

#include <octave/oct.h>
#include <octave/ov-base.h>
#include "print_ffmpeg_error.h"

/**
 * ffmpeg_audio_spectrum: 计算音频频谱
 * 用法: [magnitude, frequency] = ffmpeg_audio_spectrum(audio_data, sample_rate)
 *       [magnitude, frequency] = ffmpeg_audio_spectrum(audio_data, sample_rate, fft_size)
 *
 * audio_data: NxM 矩阵 (N个样本, M个声道)
 * sample_rate: 采样率 (Hz)
 * fft_size: (可选) FFT点数, 默认1024
 *
 * 返回:
 *   magnitude: 幅度谱 (FFT点数/2+1 行 x M 列)
 *   frequency: 频率轴 (行向量)
 */

DEFUN_DLD (ffmpeg_audio_spectrum, args, , "\
-*- texinfo -*-\n\
@deftypefn {Loadable Function} {[@var{magnitude}, @var{frequency}]} = ffmpeg_audio_spectrum (@var{audio_data}, @var{sample_rate})\n\
@deftypefnx {Loadable Function} {[@var{magnitude}, @var{frequency}]} = ffmpeg_audio_spectrum (@var{audio_data}, @var{sample_rate}, @var{fft_size})\n\
Compute the magnitude spectrum of audio data using FFT.\n\
\n\
Input:\n\
@var{audio_data} - NxM numeric matrix (N samples, M channels)\n\
@var{sample_rate} - sample rate in Hz\n\
@var{fft_size} - (optional) FFT size (default: 1024, must be power of 2)\n\
\n\
Output:\n\
@var{magnitude} - magnitude spectrum matrix (fft_size/2+1 rows x M columns)\n\
@var{frequency} - frequency axis vector (Hz)\n\
@end deftypefn\n\
")
{
  octave_value_list retval;

  if (args.length () < 2 || args.length () > 3)
    print_usage ();

  if (!args(0).isnumeric ())
    error ("ffmpeg_audio_spectrum: AUDIO_DATA must be numeric");
  if (!args(1).isnumeric ())
    error ("ffmpeg_audio_spectrum: SAMPLE_RATE must be numeric");

  NDArray audio_data = args(0).array_value ();
  int sample_rate = args(1).int_value ();

  int fft_size = 1024;
  if (args.length () == 3)
    {
      if (!args(2).isnumeric ())
        error ("ffmpeg_audio_spectrum: FFT_SIZE must be numeric");
      fft_size = args(2).int_value ();
      // Ensure power of 2
      if (fft_size < 2 || (fft_size & (fft_size - 1)) != 0)
        error ("ffmpeg_audio_spectrum: FFT_SIZE must be a power of 2");
    }

  dim_vector dims = audio_data.dims ();
  int nb_samples = dims(0);
  int nb_channels = (dims.length () > 1) ? dims(1) : 1;

  if (nb_samples < fft_size)
    {
      warning ("ffmpeg_audio_spectrum: audio samples (%d) < FFT size (%d), "
               "zero-padding", nb_samples, fft_size);
    }

  int half_fft = fft_size / 2 + 1;

  // Output: magnitude per channel
  dim_vector mag_dims (half_fft, nb_channels);
  NDArray magnitude (mag_dims);
  magnitude.fill (0.0);

  // Frequency axis
  dim_vector freq_dims (1, half_fft);
  NDArray freq_axis (freq_dims);
  for (int i = 0; i < half_fft; i++)
    freq_axis (i) = (double)i * sample_rate / fft_size;

  // Process each channel
  for (int ch = 0; ch < nb_channels; ch++)
    {
      // Prepare windowed samples
      std::vector<std::complex<double>> fft_input (fft_size, 0.0);

      // Apply Hann window
      int n = std::min (nb_samples, fft_size);
      for (int i = 0; i < n; i++)
        {
          double window = 0.5 * (1.0 - cos (2.0 * M_PI * i / (fft_size - 1)));
          fft_input[i] = std::complex<double> (audio_data (i, ch) * window, 0.0);
        }

      // Manual DFT (simple but slow - for production, use FFTW)
      // This is a direct implementation for portability
      for (int k = 0; k < half_fft; k++)
        {
          std::complex<double> sum (0.0, 0.0);
          for (int n = 0; n < fft_size; n++)
            {
              double angle = 2.0 * M_PI * k * n / fft_size;
              sum += fft_input[n] * std::complex<double> (cos (angle), -sin (angle));
            }
          magnitude (k, ch) = std::abs (sum) / fft_size;
        }
    }

  retval(0) = octave_value (magnitude);
  retval(1) = octave_value (freq_axis);

  return retval;
}
