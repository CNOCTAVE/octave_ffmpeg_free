// Shared filter-graph helpers for the ffmpeg_* loadable functions.
// See ffmpeg_common.h for the numeric data conventions.
#ifndef FFMPEG_FILTER_COMMON_H
#define FFMPEG_FILTER_COMMON_H

#include "ffmpeg_common.h"

// ---------------------------------------------------------------------------
// Apply an FFmpeg audio filter graph to a planar float AudioData buffer.
// ---------------------------------------------------------------------------
static int
ff_filter_audio (const AudioData &in, const std::string &filter_desc,
                 AudioData &out)
{
  if (in.nb_samples <= 0 || in.channels <= 0)
    return AVERROR (EINVAL);

  AVFilterGraph *graph = avfilter_graph_alloc ();
  if (! graph)
    return AVERROR (ENOMEM);

  const AVFilter *src = avfilter_get_by_name ("abuffer");
  const AVFilter *sink = avfilter_get_by_name ("abuffersink");
  if (! src || ! sink)
    {
      avfilter_graph_free (&graph);
      return AVERROR_FILTER_NOT_FOUND;
    }

  AVChannelLayout layout;
  av_channel_layout_default (&layout, in.channels);

  char src_args[512], sink_args[512];
  snprintf (src_args, sizeof (src_args),
            "sample_rate=%d:sample_fmt=fltp:channel_layout=0x%llx",
            in.sample_rate, (unsigned long long)layout.u.mask);
  snprintf (sink_args, sizeof (sink_args),
            "sample_formats=fltp:samplerates=%d:channel_layouts=0x%llx",
            in.sample_rate, (unsigned long long)layout.u.mask);

  AVFilterContext *src_ctx = nullptr, *sink_ctx = nullptr;
  int ret = avfilter_graph_create_filter (&src_ctx, src, "in", src_args,
                                          nullptr, graph);
  if (ret < 0)
    {
      avfilter_graph_free (&graph);
      return ret;
    }
  ret = avfilter_graph_create_filter (&sink_ctx, sink, "out", sink_args,
                                      nullptr, graph);
  if (ret < 0)
    {
      avfilter_graph_free (&graph);
      return ret;
    }

  AVFilterInOut *outputs = avfilter_inout_alloc ();
  AVFilterInOut *inputs = avfilter_inout_alloc ();
  if (! outputs || ! inputs)
    {
      avfilter_inout_free (&outputs);
      avfilter_inout_free (&inputs);
      avfilter_graph_free (&graph);
      return AVERROR (ENOMEM);
    }
  outputs->name = av_strdup ("in");
  outputs->filter_ctx = src_ctx;
  outputs->pad_idx = 0;
  outputs->next = nullptr;
  inputs->name = av_strdup ("out");
  inputs->filter_ctx = sink_ctx;
  inputs->pad_idx = 0;
  inputs->next = nullptr;

  ret = avfilter_graph_parse_ptr (graph, filter_desc.c_str (),
                                  &inputs, &outputs, nullptr);
  avfilter_inout_free (&outputs);
  avfilter_inout_free (&inputs);
  if (ret < 0)
    {
      avfilter_graph_free (&graph);
      return ret;
    }
  ret = avfilter_graph_config (graph, nullptr);
  if (ret < 0)
    {
      avfilter_graph_free (&graph);
      return ret;
    }

  AVFrame *frame = av_frame_alloc ();
  AVFrame *filt = av_frame_alloc ();
  const int frame_size = 1024;
  int pos = 0;

  while (pos < in.nb_samples)
    {
      int n = std::min (frame_size, in.nb_samples - pos);
      av_frame_unref (frame);
      frame->nb_samples = n;
      frame->format = AV_SAMPLE_FMT_FLTP;
      frame->sample_rate = in.sample_rate;
      frame->pts = pos;   // abuffer time_base is 1/sample_rate
      av_channel_layout_default (&frame->ch_layout, in.channels);
      ret = av_frame_get_buffer (frame, 0);
      if (ret < 0)
        break;
      for (int c = 0; c < in.channels; c++)
        {
          float *plane = (float *)frame->extended_data[c];
          memcpy (plane, in.data.data () + (size_t)c * in.nb_samples + pos,
                  (size_t)n * sizeof (float));
        }
      ret = av_buffersrc_add_frame (src_ctx, frame);
      if (ret < 0)
        break;
      while (true)
        {
          av_frame_unref (filt);
          ret = av_buffersink_get_frame (sink_ctx, filt);
          if (ret == AVERROR (EAGAIN) || ret == AVERROR_EOF || ret < 0)
            break;
          int ns = filt->nb_samples;
          int nc = filt->ch_layout.nb_channels;
          for (int s = 0; s < ns; s++)
            for (int c = 0; c < nc; c++)
              out.data.push_back (((float *)filt->extended_data[c])[s]);
          out.nb_samples += ns;
          out.channels = nc;
          out.sample_rate = filt->sample_rate;
        }
      pos += n;
    }
  av_buffersrc_add_frame (src_ctx, nullptr);
  while (true)
    {
      av_frame_unref (filt);
      ret = av_buffersink_get_frame (sink_ctx, filt);
      if (ret == AVERROR (EAGAIN) || ret == AVERROR_EOF || ret < 0)
        break;
      int ns = filt->nb_samples;
      int nc = filt->ch_layout.nb_channels;
      for (int s = 0; s < ns; s++)
        for (int c = 0; c < nc; c++)
          out.data.push_back (((float *)filt->extended_data[c])[s]);
      out.nb_samples += ns;
      out.channels = nc;
      out.sample_rate = filt->sample_rate;
    }

  if (out.channels <= 0)
    out.channels = in.channels;
  if (out.sample_rate <= 0)
    out.sample_rate = in.sample_rate;
  out.duration = (double)out.nb_samples / out.sample_rate;

  av_frame_free (&frame);
  av_frame_free (&filt);
  avfilter_graph_free (&graph);
  return 0;
}

// ---------------------------------------------------------------------------
// Apply an FFmpeg video filter graph to channel-major RGB24 VideoData.
// Filters may change width/height (scale, crop, ...), so out is updated.
// ---------------------------------------------------------------------------
static int
ff_filter_video (const VideoData &in, const std::string &filter_desc,
                 VideoData &out)
{
  if (in.nb_frames <= 0 || in.width <= 0 || in.height <= 0)
    return AVERROR (EINVAL);

  AVFilterGraph *graph = avfilter_graph_alloc ();
  if (! graph)
    return AVERROR (ENOMEM);

  const AVFilter *src = avfilter_get_by_name ("buffer");
  const AVFilter *sink = avfilter_get_by_name ("buffersink");
  if (! src || ! sink)
    {
      avfilter_graph_free (&graph);
      return AVERROR_FILTER_NOT_FOUND;
    }

  int fps = in.fps > 0 ? (int)in.fps : 25;
  char src_args[512], sink_args[128];
  snprintf (src_args, sizeof (src_args),
            "video_size=%dx%d:pix_fmt=rgb24:time_base=1/%d:pixel_aspect=1/1:frame_rate=%d",
            in.width, in.height, fps, fps);
  snprintf (sink_args, sizeof (sink_args), "pixel_formats=rgb24");

  AVFilterContext *src_ctx = nullptr, *sink_ctx = nullptr;
  int ret = avfilter_graph_create_filter (&src_ctx, src, "in", src_args,
                                          nullptr, graph);
  if (ret < 0)
    {
      avfilter_graph_free (&graph);
      return ret;
    }
  ret = avfilter_graph_create_filter (&sink_ctx, sink, "out", sink_args,
                                      nullptr, graph);
  if (ret < 0)
    {
      avfilter_graph_free (&graph);
      return ret;
    }

  AVFilterInOut *outputs = avfilter_inout_alloc ();
  AVFilterInOut *inputs = avfilter_inout_alloc ();
  if (! outputs || ! inputs)
    {
      avfilter_inout_free (&outputs);
      avfilter_inout_free (&inputs);
      avfilter_graph_free (&graph);
      return AVERROR (ENOMEM);
    }
  outputs->name = av_strdup ("in");
  outputs->filter_ctx = src_ctx;
  outputs->pad_idx = 0;
  outputs->next = nullptr;
  inputs->name = av_strdup ("out");
  inputs->filter_ctx = sink_ctx;
  inputs->pad_idx = 0;
  inputs->next = nullptr;

  ret = avfilter_graph_parse_ptr (graph, filter_desc.c_str (),
                                  &inputs, &outputs, nullptr);
  avfilter_inout_free (&outputs);
  avfilter_inout_free (&inputs);
  if (ret < 0)
    {
      avfilter_graph_free (&graph);
      return ret;
    }
  ret = avfilter_graph_config (graph, nullptr);
  if (ret < 0)
    {
      avfilter_graph_free (&graph);
      return ret;
    }

  AVFrame *frame = av_frame_alloc ();
  AVFrame *filt = av_frame_alloc ();
  int wh = in.width * in.height;

  for (int n = 0; n < in.nb_frames; n++)
    {
      av_frame_unref (frame);
      frame->format = AV_PIX_FMT_RGB24;
      frame->width = in.width;
      frame->height = in.height;
      frame->pts = n;
      ret = av_frame_get_buffer (frame, 32);
      if (ret < 0)
        break;
      const uint8_t *base = in.data.data () + (size_t)n * 3 * wh;
      for (int y = 0; y < in.height; y++)
        for (int x = 0; x < in.width; x++)
          {
            int idx = y * in.width + x;
            frame->data[0][y * frame->linesize[0] + 3 * x] = base[idx];
            frame->data[0][y * frame->linesize[0] + 3 * x + 1] = base[wh + idx];
            frame->data[0][y * frame->linesize[0] + 3 * x + 2] = base[2 * wh + idx];
          }
      ret = av_buffersrc_add_frame (src_ctx, frame);
      if (ret < 0)
        break;
      while (true)
        {
          av_frame_unref (filt);
          ret = av_buffersink_get_frame (sink_ctx, filt);
          if (ret == AVERROR (EAGAIN) || ret == AVERROR_EOF || ret < 0)
            break;
          int w = filt->width, h = filt->height;
          int fwh = w * h;
          out.data.resize ((size_t)(out.nb_frames + 1) * 3 * fwh);
          uint8_t *dst = out.data.data () + (size_t)out.nb_frames * 3 * fwh;
          for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
              {
                int idx = y * w + x;
                dst[idx] = filt->data[0][y * filt->linesize[0] + 3 * x];
                dst[fwh + idx] = filt->data[0][y * filt->linesize[0] + 3 * x + 1];
                dst[2 * fwh + idx] = filt->data[0][y * filt->linesize[0] + 3 * x + 2];
              }
          out.width = w;
          out.height = h;
          out.nb_frames++;
        }
    }
  av_buffersrc_add_frame (src_ctx, nullptr);
  while (true)
    {
      av_frame_unref (filt);
      ret = av_buffersink_get_frame (sink_ctx, filt);
      if (ret == AVERROR (EAGAIN) || ret == AVERROR_EOF || ret < 0)
        break;
      int w = filt->width, h = filt->height;
      int fwh = w * h;
      out.data.resize ((size_t)(out.nb_frames + 1) * 3 * fwh);
      uint8_t *dst = out.data.data () + (size_t)out.nb_frames * 3 * fwh;
      for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
          {
            int idx = y * w + x;
            dst[idx] = filt->data[0][y * filt->linesize[0] + 3 * x];
            dst[fwh + idx] = filt->data[0][y * filt->linesize[0] + 3 * x + 1];
            dst[2 * fwh + idx] = filt->data[0][y * filt->linesize[0] + 3 * x + 2];
          }
      out.width = w;
      out.height = h;
      out.nb_frames++;
    }

  if (out.width <= 0 || out.height <= 0)
    {
      out.width = in.width;
      out.height = in.height;
    }
  out.fps = in.fps;

  av_frame_free (&frame);
  av_frame_free (&filt);
  avfilter_graph_free (&graph);
  return 0;
}

// ---------------------------------------------------------------------------
// Apply an FFmpeg filter that consumes audio and produces video frames
// (showwavespic, showspectrumpic, showwaves, showspectrum, aphasemeter=video=1).
// ---------------------------------------------------------------------------
static int
ff_audio_to_video_filter (const AudioData &in, const std::string &filter_desc,
                          VideoData &out)
{
  if (in.nb_samples <= 0 || in.channels <= 0)
    return AVERROR (EINVAL);

  AVFilterGraph *graph = avfilter_graph_alloc ();
  if (! graph)
    return AVERROR (ENOMEM);
  const AVFilter *asrc = avfilter_get_by_name ("abuffer");
  const AVFilter *vsink = avfilter_get_by_name ("buffersink");
  if (! asrc || ! vsink)
    {
      avfilter_graph_free (&graph);
      return AVERROR_FILTER_NOT_FOUND;
    }

  AVChannelLayout layout;
  av_channel_layout_default (&layout, in.channels);
  char sa[512];
  snprintf (sa, sizeof (sa),
            "sample_rate=%d:sample_fmt=fltp:channel_layout=0x%llx",
            in.sample_rate, (unsigned long long)layout.u.mask);
  AVFilterContext *src_ctx = nullptr, *sink_ctx = nullptr;
  int ret = avfilter_graph_create_filter (&src_ctx, asrc, "in", sa, nullptr,
                                          graph);
  if (ret < 0)
    {
      avfilter_graph_free (&graph);
      return ret;
    }
  ret = avfilter_graph_create_filter (&sink_ctx, vsink, "out",
                                      "pixel_formats=rgb24", nullptr, graph);
  if (ret < 0)
    {
      avfilter_graph_free (&graph);
      return ret;
    }

  AVFilterInOut *outputs = avfilter_inout_alloc ();
  AVFilterInOut *inputs = avfilter_inout_alloc ();
  if (! outputs || ! inputs)
    {
      avfilter_inout_free (&outputs);
      avfilter_inout_free (&inputs);
      avfilter_graph_free (&graph);
      return AVERROR (ENOMEM);
    }
  outputs->name = av_strdup ("in");
  outputs->filter_ctx = src_ctx;
  outputs->pad_idx = 0;
  outputs->next = nullptr;
  inputs->name = av_strdup ("out");
  inputs->filter_ctx = sink_ctx;
  inputs->pad_idx = 0;
  inputs->next = nullptr;
  ret = avfilter_graph_parse_ptr (graph, filter_desc.c_str (),
                                  &inputs, &outputs, nullptr);
  avfilter_inout_free (&outputs);
  avfilter_inout_free (&inputs);
  if (ret < 0 || avfilter_graph_config (graph, nullptr) < 0)
    {
      avfilter_graph_free (&graph);
      return ret;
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
      frame->pts = pos;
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
          int w = filt->width, h = filt->height;
          int wh = w * h;
          out.data.resize ((size_t)(out.nb_frames + 1) * 3 * wh);
          uint8_t *dst = out.data.data () + (size_t)out.nb_frames * 3 * wh;
          for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
              {
                int idx = y * w + x;
                dst[idx] = filt->data[0][y * filt->linesize[0] + 3 * x];
                dst[wh + idx] = filt->data[0][y * filt->linesize[0] + 3 * x + 1];
                dst[2 * wh + idx] = filt->data[0][y * filt->linesize[0] + 3 * x + 2];
              }
          out.width = w;
          out.height = h;
          out.nb_frames++;
        }
    }
  av_buffersrc_add_frame (src_ctx, nullptr);
  while (true)
    {
      av_frame_unref (filt);
      int r = av_buffersink_get_frame (sink_ctx, filt);
      if (r == AVERROR (EAGAIN) || r == AVERROR_EOF || r < 0)
        break;
      int w = filt->width, h = filt->height;
      int wh = w * h;
      out.data.resize ((size_t)(out.nb_frames + 1) * 3 * wh);
      uint8_t *dst = out.data.data () + (size_t)out.nb_frames * 3 * wh;
      for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
          {
            int idx = y * w + x;
            dst[idx] = filt->data[0][y * filt->linesize[0] + 3 * x];
            dst[wh + idx] = filt->data[0][y * filt->linesize[0] + 3 * x + 1];
            dst[2 * wh + idx] = filt->data[0][y * filt->linesize[0] + 3 * x + 2];
          }
      out.width = w;
      out.height = h;
      out.nb_frames++;
    }

  av_frame_free (&frame);
  av_frame_free (&filt);
  avfilter_graph_free (&graph);
  return 0;
}

#endif // FFMPEG_FILTER_COMMON_H
