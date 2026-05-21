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
extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/avutil.h>
#include <libavutil/frame.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
#include <libavfilter/avfilter.h>
#include <libavfilter/buffersink.h>
#include <libavfilter/buffersrc.h>
#include <libswresample/swresample.h>
}

#include <octave/oct.h>
#include <octave/ov-base.h>
#include "print_ffmpeg_error.h"

/**
 * ffmpeg_audio_filter: 应用FFmpeg音频滤镜到音频数据
 * 用法: filtered_audio = ffmpeg_audio_filter(audio_data, sample_rate, filter_description)
 *
 * filter_description示例:
 *   "ahighpass=frequency=300"  - 高通滤波
 *   "alowpass=frequency=3000"   - 低通滤波
 *   "aecho=0.8:0.9:1000:0.3"    - 回声效果
 *   "equalizer=f=1000:t=q:w=1:g=5" - 均衡器
 *   "volume=0.5"                 - 音量调整
 *   "atempo=1.5"                 - 变速不变调
 *   "aeval=val(0)*0.5|val(1)*0.5" - 声道混合
 *   "areverse"                   - 反向音频
 */
DEFUN_DLD (ffmpeg_audio_filter, args, , "\
-*- texinfo -*-\n\
@deftypefn {Loadable Function} @var{filtered_audio} = ffmpeg_audio_filter (@var{audio_data}, @var{sample_rate}, @var{filter_description})\n\
Apply an FFmpeg audio filter to audio data.\n\
\n\
Input:\n\
@var{audio_data} - NxM numeric matrix (N samples, M channels)\n\
@var{sample_rate} - sample rate in Hz\n\
@var{filter_description} - FFmpeg audio filter graph string\n\
  e.g. 'ahighpass=frequency=300', 'volume=0.5', 'aecho=0.8:0.9:1000:0.3'\n\
\n\
Output:\n\
@var{filtered_audio} - filtered audio data matrix\n\
@end deftypefn\n\
")
{
  octave_value retval;

  if (args.length () != 3)
    print_usage ();
  if (!args(0).isnumeric ())
    error ("ffmpeg_audio_filter: AUDIO_DATA must be a numeric matrix");
  if (!args(1).isnumeric ())
    error ("ffmpeg_audio_filter: SAMPLE_RATE must be numeric");
  if (!args(2).is_string ())
    error ("ffmpeg_audio_filter: FILTER_DESCRIPTION must be a string");

  NDArray audio_data = args(0).array_value ();
  int sample_rate = args(1).int_value ();
  std::string filter_desc = args(2).string_value ();

  dim_vector dims = audio_data.dims ();
  int nb_samples = dims(0);
  int nb_channels = (dims.length () > 1) ? dims(1) : 1;

  if (nb_samples < 1 || nb_channels < 1)
    error ("ffmpeg_audio_filter: audio_data must have at least 1 sample and 1 channel");

  // ---- 1. Initialize filter graph ----
  AVFilterGraph *filter_graph = avfilter_graph_alloc ();
  if (!filter_graph)
    {
      error ("ffmpeg_audio_filter: failed to allocate filter graph");
      return retval;
    }

  // Buffer source: input audio
  const AVFilter *buffersrc = avfilter_get_by_name ("abuffer");
  if (!buffersrc)
    {
      error ("ffmpeg_audio_filter: abuffer filter not found");
      avfilter_graph_free (&filter_graph);
      return retval;
    }

  // Buffer sink: output filtered audio
  const AVFilter *buffersink = avfilter_get_by_name ("abuffersink");
  if (!buffersink)
    {
      error ("ffmpeg_audio_filter: abuffersink filter not found");
      avfilter_graph_free (&filter_graph);
      return retval;
    }

  // ---- 2. Create buffer source ----
  AVFilterContext *buffersrc_ctx = nullptr;
  char args_str[512];
  AVChannelLayout ch_layout;
  av_channel_layout_default (&ch_layout, nb_channels);

  snprintf (args_str, sizeof (args_str),
            "sample_rate=%d:sample_fmt=flt:channel_layout=0x%llx",
            sample_rate,
            (unsigned long long)ch_layout.u.mask);

  int ret = avfilter_graph_create_filter (&buffersrc_ctx, buffersrc, "in",
                                          args_str, nullptr, filter_graph);
  if (ret < 0)
    {
      print_ffmpeg_error (ret, "avfilter_graph_create_filter (buffersrc)");
      avfilter_graph_free (&filter_graph);
      return retval;
    }

  // ---- 3. Create buffer sink ----
  AVFilterContext *buffersink_ctx = nullptr;
  ret = avfilter_graph_create_filter (&buffersink_ctx, buffersink, "out",
                                      nullptr, nullptr, filter_graph);
  if (ret < 0)
    {
      print_ffmpeg_error (ret, "avfilter_graph_create_filter (buffersink)");
      avfilter_graph_free (&filter_graph);
      return retval;
    }

  // Set output sample format for sink - float
  // Note: av_buffersink_set_sample_fmts was removed in FFmpeg 5.0+,
  // use av_opt_set_int_list instead
  enum AVSampleFormat sample_fmts[] = { AV_SAMPLE_FMT_FLT, AV_SAMPLE_FMT_NONE };
  av_opt_set_int_list (buffersink_ctx, "sample_fmts", (const int *)sample_fmts,
                       AV_SAMPLE_FMT_NONE, AV_OPT_SEARCH_CHILDREN);

  // Set output sample rates
  int sample_rates[] = { sample_rate, -1 };
  av_opt_set_int_list (buffersink_ctx, "sample_rates", (const int *)sample_rates,
                       -1, AV_OPT_SEARCH_CHILDREN);

  // Set output channel layouts
  int64_t ch_layouts[] = { (int64_t)ch_layout.u.mask, -1 };
  av_opt_set_int_list (buffersink_ctx, "channel_layouts", (const int64_t *)ch_layouts,
                       -1, AV_OPT_SEARCH_CHILDREN);

  // ---- 4. Parse filter description and link ----
  // Create a filter chain: [in] -> filter_desc -> [out]
  AVFilterInOut *outputs = avfilter_inout_alloc ();
  AVFilterInOut *inputs = avfilter_inout_alloc ();

  if (!outputs || !inputs)
    {
      error ("ffmpeg_audio_filter: failed to allocate filter in/out");
      avfilter_inout_free (&outputs);
      avfilter_inout_free (&inputs);
      avfilter_graph_free (&filter_graph);
      return retval;
    }

  outputs->name = av_strdup ("in");
  outputs->filter_ctx = buffersrc_ctx;
  outputs->pad_idx = 0;
  outputs->next = nullptr;

  inputs->name = av_strdup ("out");
  inputs->filter_ctx = buffersink_ctx;
  inputs->pad_idx = 0;
  inputs->next = nullptr;

  ret = avfilter_graph_parse_ptr (filter_graph, filter_desc.c_str (),
                                  &inputs, &outputs, nullptr);
  if (ret < 0)
    {
      print_ffmpeg_error (ret, "avfilter_graph_parse_ptr");
      avfilter_inout_free (&outputs);
      avfilter_inout_free (&inputs);
      avfilter_graph_free (&filter_graph);
      return retval;
    }

  avfilter_inout_free (&outputs);
  avfilter_inout_free (&inputs);

  ret = avfilter_graph_config (filter_graph, nullptr);
  if (ret < 0)
    {
      print_ffmpeg_error (ret, "avfilter_graph_config");
      avfilter_graph_free (&filter_graph);
      return retval;
    }

  // ---- 5. Process audio frames ----
  AVFrame *frame = av_frame_alloc ();
  AVFrame *filt_frame = av_frame_alloc ();
  if (!frame || !filt_frame)
    {
      error ("ffmpeg_audio_filter: failed to allocate frames");
      av_frame_free (&frame);
      av_frame_free (&filt_frame);
      avfilter_graph_free (&filter_graph);
      return retval;
    }

  std::vector<float> filtered_samples;
  int frame_size = 1024;

  int sample_idx = 0;
  while (sample_idx < nb_samples)
    {
      int samples_to_process = std::min (frame_size, nb_samples - sample_idx);

      // Prepare input frame (float planar)
      av_frame_unref (frame);
      frame->nb_samples = samples_to_process;
      frame->format = AV_SAMPLE_FMT_FLT;
      frame->sample_rate = sample_rate;
      av_channel_layout_default (&frame->ch_layout, nb_channels);

      ret = av_frame_get_buffer (frame, 0);
      if (ret < 0)
        {
          print_ffmpeg_error (ret, "av_frame_get_buffer");
          break;
        }

      // Fill frame data (interleaved -> planar)
      for (int c = 0; c < nb_channels; c++)
        {
          float *plane = (float *)frame->extended_data[c];
          for (int s = 0; s < samples_to_process; s++)
            {
              plane[s] = audio_data (sample_idx + s, c);
            }
        }

      // Push frame into filter graph
      ret = av_buffersrc_add_frame (buffersrc_ctx, frame);
      if (ret < 0)
        {
          print_ffmpeg_error (ret, "av_buffersrc_add_frame");
          break;
        }

      // Pull filtered frames
      while (true)
        {
          av_frame_unref (filt_frame);
          ret = av_buffersink_get_frame (buffersink_ctx, filt_frame);
          if (ret == AVERROR (EAGAIN) || ret == AVERROR_EOF)
            break;
          if (ret < 0)
            {
              print_ffmpeg_error (ret, "av_buffersink_get_frame");
              break;
            }

          int n_samples = filt_frame->nb_samples;
          int n_channels = filt_frame->ch_layout.nb_channels;

          for (int s = 0; s < n_samples; s++)
            {
              for (int c = 0; c < n_channels; c++)
                {
                  float *plane = (float *)filt_frame->extended_data[c];
                  filtered_samples.push_back (plane[s]);
                }
            }
        }

      sample_idx += samples_to_process;
    }

  // Flush: send NULL to signal end
  av_buffersrc_add_frame (buffersrc_ctx, nullptr);

  // Pull remaining frames
  while (true)
    {
      av_frame_unref (filt_frame);
      ret = av_buffersink_get_frame (buffersink_ctx, filt_frame);
      if (ret == AVERROR (EAGAIN) || ret == AVERROR_EOF)
        break;
      if (ret < 0)
        break;

      int n_samples = filt_frame->nb_samples;
      int n_channels = filt_frame->ch_layout.nb_channels;

      for (int s = 0; s < n_samples; s++)
        {
          for (int c = 0; c < n_channels; c++)
            {
              float *plane = (float *)filt_frame->extended_data[c];
              filtered_samples.push_back (plane[s]);
            }
        }
    }

  // ---- 6. Build output matrix ----
  int out_channels = nb_channels;
  int out_samples = filtered_samples.size () / out_channels;

  dim_vector out_dims (out_samples, out_channels);
  NDArray out_matrix (out_dims);

  for (int s = 0; s < out_samples; s++)
    {
      for (int c = 0; c < out_channels; c++)
        {
          out_matrix (s, c) = filtered_samples[s * out_channels + c];
        }
    }

  // ---- 7. Cleanup ----
  av_frame_free (&frame);
  av_frame_free (&filt_frame);
  avfilter_graph_free (&filter_graph);

  retval = octave_value (out_matrix);
  return retval;
}
