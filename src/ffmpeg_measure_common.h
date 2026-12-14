// Helper: run an FFmpeg audio filtergraph while capturing av_log output.
// Used by ebur128 / astats / volumedetect / silencedetect / aphasemeter
// measurement functions to return numeric values instead of console text.
#ifndef FFMPEG_MEASURE_COMMON_H
#define FFMPEG_MEASURE_COMMON_H

#include "ffmpeg_filter_common.h"
#include <cstdarg>

static std::string *ff_log_sink = nullptr;

static void
ff_log_callback (void *ptr, int level, const char *fmt, va_list vl)
{
  if (! ff_log_sink)
    return;
  char buf[4096];
  int n = vsnprintf (buf, sizeof (buf), fmt, vl);
  if (n > 0)
    ff_log_sink->append (buf, (size_t)std::min (n, (int)sizeof (buf) - 1));
}

// Run `filter_desc` over the decoded audio of `filename` and return all
// av_log messages produced by the filter chain as a string.
static std::string
ff_capture_filter_log (const std::string &filename, double start,
                       double duration, const std::string &filter_desc)
{
  std::string log;
  ff_log_sink = &log;
  av_log_set_callback (ff_log_callback);
  av_log_set_level (AV_LOG_INFO);

  AudioData in;
  if (ff_decode_audio (filename, start, duration, 0, 0, in) < 0)
    {
      ff_log_sink = nullptr;
      av_log_set_callback (av_log_default_callback);
      return log;
    }
  if (in.nb_samples <= 0)
    {
      ff_log_sink = nullptr;
      av_log_set_callback (av_log_default_callback);
      return log;
    }

  auto restore_log = []() {
    ff_log_sink = nullptr;
    av_log_set_callback (av_log_default_callback);
  };

  AVFilterGraph *graph = avfilter_graph_alloc ();
  if (! graph)
    {
      restore_log ();
      return log;
    }
  const AVFilter *src = avfilter_get_by_name ("abuffer");
  const AVFilter *sink = avfilter_get_by_name ("abuffersink");
  if (! src || ! sink)
    {
      avfilter_graph_free (&graph);
      restore_log ();
      return log;
    }

  AVChannelLayout layout;
  av_channel_layout_default (&layout, in.channels);
  char sa[512], sk[512];
  snprintf (sa, sizeof (sa),
            "sample_rate=%d:sample_fmt=fltp:channel_layout=0x%llx",
            in.sample_rate, (unsigned long long)layout.u.mask);
  snprintf (sk, sizeof (sk),
            "sample_formats=fltp:samplerates=%d:channel_layouts=0x%llx",
            in.sample_rate, (unsigned long long)layout.u.mask);

  AVFilterContext *src_ctx = nullptr, *sink_ctx = nullptr;
  if (avfilter_graph_create_filter (&src_ctx, src, "in", sa, nullptr, graph) < 0
      || avfilter_graph_create_filter (&sink_ctx, sink, "out", sk, nullptr,
                                       graph) < 0)
    {
      avfilter_graph_free (&graph);
      restore_log ();
      return log;
    }
  AVFilterInOut *outputs = avfilter_inout_alloc ();
  AVFilterInOut *inputs = avfilter_inout_alloc ();
  if (! outputs || ! inputs)
    {
      avfilter_inout_free (&outputs);
      avfilter_inout_free (&inputs);
      avfilter_graph_free (&graph);
      restore_log ();
      return log;
    }
  outputs->name = av_strdup ("in");
  outputs->filter_ctx = src_ctx;
  outputs->pad_idx = 0;
  outputs->next = nullptr;
  inputs->name = av_strdup ("out");
  inputs->filter_ctx = sink_ctx;
  inputs->pad_idx = 0;
  inputs->next = nullptr;
  int ret = avfilter_graph_parse_ptr (graph, filter_desc.c_str (),
                                      &inputs, &outputs, nullptr);
  avfilter_inout_free (&outputs);
  avfilter_inout_free (&inputs);
  if (ret < 0 || avfilter_graph_config (graph, nullptr) < 0)
    {
      avfilter_graph_free (&graph);
      restore_log ();
      return log;
    }

  AVFrame *frame = av_frame_alloc ();
  AVFrame *filt = av_frame_alloc ();
  const int fs = 1024;
  for (int pos = 0; pos < in.nb_samples; pos += fs)
    {
      int n = std::min (fs, in.nb_samples - pos);
      av_frame_unref (frame);
      frame->nb_samples = n;
      frame->format = AV_SAMPLE_FMT_FLTP;
      frame->sample_rate = in.sample_rate;
      frame->pts = pos;   // abuffer time_base is 1/sample_rate
      av_channel_layout_default (&frame->ch_layout, in.channels);
      if (av_frame_get_buffer (frame, 0) < 0)
        break;
      for (int c = 0; c < in.channels; c++)
        memcpy (frame->extended_data[c],
                in.data.data () + (size_t)c * in.nb_samples + pos,
                (size_t)n * sizeof (float));
      if (av_buffersrc_add_frame (src_ctx, frame) < 0)
        break;
      while (true)
        {
          av_frame_unref (filt);
          int r = av_buffersink_get_frame (sink_ctx, filt);
          if (r == AVERROR (EAGAIN) || r == AVERROR_EOF || r < 0)
            break;
        }
    }
  av_buffersrc_add_frame (src_ctx, nullptr);
  while (true)
    {
      av_frame_unref (filt);
      int r = av_buffersink_get_frame (sink_ctx, filt);
      if (r == AVERROR (EAGAIN) || r == AVERROR_EOF || r < 0)
        break;
    }

  // Free the graph first: filters such as ebur128/astats emit their
  // final summary at uninit, which must also be captured.
  av_frame_free (&frame);
  av_frame_free (&filt);
  avfilter_graph_free (&graph);

  ff_log_sink = nullptr;
  av_log_set_callback (av_log_default_callback);
  av_log_set_level (AV_LOG_INFO);
  return log;
}

// Extract a named numeric value after a "name:" or "name = " pattern.
static double
ff_extract_number (const std::string &log, const std::string &key)
{
  size_t p = log.find (key);
  if (p == std::string::npos)
    return 0;
  p += key.size ();
  while (p < log.size () && (log[p] == ' ' || log[p] == ':' || log[p] == '='))
    p++;
  std::string num;
  while (p < log.size ()
         && (isdigit ((unsigned char)log[p]) || log[p] == '-' ||
             log[p] == '+' || log[p] == '.' || log[p] == 'e'))
    {
      num += log[p];
      p++;
    }
  if (num.empty ())
    return 0;
  return atof (num.c_str ());
}

#endif // FFMPEG_MEASURE_COMMON_H
