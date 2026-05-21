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
 * ffmpeg_audio_features: 提取音频声学特征
 * 用法: features = ffmpeg_audio_features(audio_data, sample_rate)
 *
 * audio_data: NxM 矩阵
 * sample_rate: 采样率
 *
 * 返回 features 结构体:
 *   .zero_crossing_rate  - 过零率
 *   .spectral_centroid   - 谱质心 (Hz)
 *   .spectral_rolloff    - 谱滚降 (Hz, 85%能量)
 *   .rms_energy          - RMS能量
 *   .mfcc                - MFCC系数 (13维)
 */
DEFUN_DLD (ffmpeg_audio_features, args, , "\
-*- texinfo -*-\n\
@deftypefn {Loadable Function} @var{features} = ffmpeg_audio_features (@var{audio_data}, @var{sample_rate})\n\
Extract acoustic features from audio data.\n\
\n\
Input:\n\
@var{audio_data} - NxM numeric matrix (N samples, M channels)\n\
@var{sample_rate} - sample rate in Hz\n\
\n\
Output struct with fields:\n\
@var{zero_crossing_rate} - average zero crossing rate\n\
@var{spectral_centroid} - spectral centroid in Hz\n\
@var{spectral_rolloff} - spectral rolloff (85% energy)\n\
@var{rms_energy} - root mean square energy\n\
@var{mfcc} - 13 MFCC coefficients (row vector)\n\
@end deftypefn\n\
")
{
  octave_value_list retval;

  if (args.length () != 2)
    print_usage ();

  if (!args(0).isnumeric ())
    error ("ffmpeg_audio_features: AUDIO_DATA must be numeric");
  if (!args(1).isnumeric ())
    error ("ffmpeg_audio_features: SAMPLE_RATE must be numeric");

  NDArray audio_data = args(0).array_value ();
  int sample_rate = args(1).int_value ();

  dim_vector dims = audio_data.dims ();
  int nb_samples = dims(0);
  // Use first channel for features
  int ch = 0;

  // ---- 1. Zero Crossing Rate ----
  int zcr_count = 0;
  for (int i = 1; i < nb_samples; i++)
    {
      if ((audio_data (i - 1, ch) >= 0 && audio_data (i, ch) < 0) ||
          (audio_data (i - 1, ch) < 0 && audio_data (i, ch) >= 0))
        zcr_count++;
    }
  double zero_crossing_rate = (double)zcr_count / nb_samples;

  // ---- 2. RMS Energy ----
  double sum_sq = 0.0;
  for (int i = 0; i < nb_samples; i++)
    sum_sq += audio_data (i, ch) * audio_data (i, ch);
  double rms_energy = sqrt (sum_sq / nb_samples);

  // ---- 3. FFT-based features ----
  int fft_size = 1024;
  while (fft_size < nb_samples && fft_size < 8192)
    fft_size *= 2;

  int half_fft = fft_size / 2;

  // Compute magnitude spectrum
  std::vector<double> magnitude (half_fft, 0.0);
  for (int k = 0; k < half_fft; k++)
    {
      double sum_real = 0.0, sum_imag = 0.0;
      for (int n = 0; n < fft_size && n < nb_samples; n++)
        {
          double window = 0.5 * (1.0 - cos (2.0 * M_PI * n / (fft_size - 1)));
          double angle = 2.0 * M_PI * k * n / fft_size;
          sum_real += audio_data (n, ch) * window * cos (angle);
          sum_imag -= audio_data (n, ch) * window * sin (angle);
        }
      magnitude[k] = sqrt (sum_real * sum_real + sum_imag * sum_imag);
    }

  // ---- 4. Spectral Centroid ----
  double weighted_sum = 0.0;
  double mag_sum = 0.0;
  for (int k = 0; k < half_fft; k++)
    {
      double freq = (double)k * sample_rate / fft_size;
      weighted_sum += freq * magnitude[k];
      mag_sum += magnitude[k];
    }
  double spectral_centroid = (mag_sum > 0) ? (weighted_sum / mag_sum) : 0.0;

  // ---- 5. Spectral Rolloff (85%) ----
  double total_energy = 0.0;
  for (int k = 0; k < half_fft; k++)
    total_energy += magnitude[k] * magnitude[k];

  double cum_energy = 0.0;
  double spectral_rolloff = sample_rate / 2.0;
  for (int k = 0; k < half_fft; k++)
    {
      cum_energy += magnitude[k] * magnitude[k];
      if (cum_energy >= 0.85 * total_energy)
        {
          spectral_rolloff = (double)k * sample_rate / fft_size;
          break;
        }
    }

  // ---- 6. MFCC (simplified) ----
  // 13 Mel filterbank coefficients
  int num_mfcc = 13;
  std::vector<double> mfcc (num_mfcc, 0.0);

  int num_filters = 26;
  double mel_min = 0;
  double mel_max = 2595.0 * log10 (1.0 + (sample_rate / 2.0) / 700.0);
  double mel_step = (mel_max - mel_min) / (num_filters + 1);

  // Mel filterbank
  for (int m = 0; m < num_filters; m++)
    {
      double mel_center = mel_min + (m + 1) * mel_step;
      double freq_center = 700.0 * (pow (10.0, mel_center / 2595.0) - 1.0);
      int bin_center = (int)(freq_center * fft_size / sample_rate);
      if (bin_center >= half_fft) continue;

      // Triangular filter
      double mel_left = mel_center - mel_step;
      double freq_left = 700.0 * (pow (10.0, mel_left / 2595.0) - 1.0);
      int bin_left = (int)(freq_left * fft_size / sample_rate);
      if (bin_left < 0) bin_left = 0;

      double mel_right = mel_center + mel_step;
      double freq_right = 700.0 * (pow (10.0, mel_right / 2595.0) - 1.0);
      int bin_right = (int)(freq_right * fft_size / sample_rate);
      if (bin_right >= half_fft) bin_right = half_fft - 1;

      double filter_output = 0.0;
      for (int k = bin_left; k <= bin_right; k++)
        {
          double weight;
          if (k < bin_center)
            weight = (double)(k - bin_left) / (bin_center - bin_left);
          else
            weight = (double)(bin_right - k) / (bin_right - bin_center);
          filter_output += magnitude[k] * weight;
        }

      if (filter_output > 0)
        filter_output = log (filter_output);

      // Dot product with DCT basis (simplified)
      for (int i = 0; i < num_mfcc; i++)
        {
          mfcc[i] += filter_output * cos (M_PI * i * (m + 0.5) / num_filters);
        }
    }

  // ---- 7. Build output struct ----
  octave_map features;
  features.setfield ("zero_crossing_rate", Cell (octave_value (zero_crossing_rate)));
  features.setfield ("spectral_centroid", Cell (octave_value (spectral_centroid)));
  features.setfield ("spectral_rolloff", Cell (octave_value (spectral_rolloff)));
  features.setfield ("rms_energy", Cell (octave_value (rms_energy)));

  dim_vector mfcc_dims (1, num_mfcc);
  NDArray mfcc_array (mfcc_dims);
  for (int i = 0; i < num_mfcc; i++)
    mfcc_array (i) = mfcc[i];
  features.setfield ("mfcc", Cell (octave_value (mfcc_array)));

  retval(0) = octave_value (features);
  return retval;
}
