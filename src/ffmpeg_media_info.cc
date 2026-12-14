// Copyright (C) 2024-2026 Yu Hongbo <yuhongbo@member.fsf.org>,
//                    CNOCTAVE <cnoctave@qq.com>
//
// This program is free software; you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free Software
// Foundation; either version 3 of the License, or (at your option) any later
// version.

#include <octave/oct.h>
#include <octave/ov.h>
#include "ffmpeg_common.h"

/**
 * ffmpeg_media_info: read structured media information (ffprobe equivalent).
 * Implements the usages of 3.html, 5.html, 23.html, 39.html, 46.html, 48.html.
 *
 * Usage: info = ffmpeg_media_info(filename)
 * Returns a scalar struct with numeric fields:
 *   .duration, .bit_rate, .size, .format_name, .nb_streams
 *   .streams  - struct array with per-stream numeric fields
 *   .tags     - struct with metadata key/value strings
 */
DEFUN_DLD (ffmpeg_media_info, args, , "\
-*- texinfo -*-\n\
@deftypefn {Loadable Function} {@var{info} =} ffmpeg_media_info (@var{filename})\n\
Read structured media information, equivalent to `ffprobe -show_format -show_streams`.\n\
Returns a struct with numeric fields (duration, bit_rate, size, nb_streams),\n\
a @var{streams} struct array (index, type, codec, width, height, sample_rate,\n\
channels, frame_rate, duration, bit_rate) and a @var{tags} struct.\n\
@end deftypefn\n")
{
  octave_value_list retval;
  if (args.length () != 1 || ! args(0).is_string ())
    {
      print_usage ();
      return retval;
    }

  AVFormatContext *fmt = nullptr;
  int ret = ff_open_input (args(0).string_value (), &fmt);
  if (ret < 0)
    {
      error ("ffmpeg_media_info: cannot open input (error %d)", ret);
      return retval;
    }

  octave_scalar_map info;
  info.setfield ("filename", args(0).string_value ());
  info.setfield ("format_name", fmt->iformat ? fmt->iformat->name : "");
  info.setfield ("duration",
                 fmt->duration == AV_NOPTS_VALUE
                   ? 0.0
                   : (double)fmt->duration / AV_TIME_BASE);
  info.setfield ("bit_rate", (double)fmt->bit_rate);
  info.setfield ("size", (double)(fmt->pb ? avio_size (fmt->pb) : 0));
  info.setfield ("nb_streams", (double)fmt->nb_streams);

  // ---- metadata tags ----
  octave_scalar_map tags;
  AVDictionaryEntry *tag = nullptr;
  while ((tag = av_dict_get (fmt->metadata, "", tag, AV_DICT_IGNORE_SUFFIX)))
    tags.setfield (tag->key, tag->value ? tag->value : "");
  info.setfield ("tags", octave_value (tags));

  // ---- streams (struct array backed by Cell fields) ----
  const char *field_names[] = { "index", "codec_type", "codec", "width",
    "height", "sample_rate", "channels", "channel_layout", "frame_rate",
    "duration", "bit_rate", "nb_frames" };
  const int nfields = sizeof (field_names) / sizeof (field_names[0]);
  std::vector<Cell> cols;
  for (int f = 0; f < nfields; f++)
    cols.push_back (Cell ((octave_idx_type)fmt->nb_streams, 1));

  for (unsigned i = 0; i < fmt->nb_streams; i++)
    {
      AVStream *st = fmt->streams[i];
      const char *type = av_get_media_type_string (st->codecpar->codec_type);
      const AVCodecDescriptor *cd =
        avcodec_descriptor_get (st->codecpar->codec_id);
      char layout[128] = "";
      if (st->codecpar->ch_layout.nb_channels > 0)
        av_channel_layout_describe (&st->codecpar->ch_layout, layout,
                                    sizeof (layout));
      cols[0](i) = octave_value ((double)i);
      cols[1](i) = octave_value (type ? type : "unknown");
      cols[2](i) = octave_value (cd ? cd->name : "unknown");
      cols[3](i) = octave_value ((double)st->codecpar->width);
      cols[4](i) = octave_value ((double)st->codecpar->height);
      cols[5](i) = octave_value ((double)st->codecpar->sample_rate);
      cols[6](i) = octave_value ((double)st->codecpar->ch_layout.nb_channels);
      cols[7](i) = octave_value (std::string (layout));
      cols[8](i) = octave_value (st->avg_frame_rate.den
                                   ? av_q2d (st->avg_frame_rate) : 0.0);
      cols[9](i) = octave_value (st->duration == AV_NOPTS_VALUE
                                   ? 0.0
                                   : (double)st->duration
                                         * av_q2d (st->time_base));
      cols[10](i) = octave_value ((double)st->codecpar->bit_rate);
      cols[11](i) = octave_value ((double)st->nb_frames);
    }
  string_vector keys (field_names, nfields);
  octave_map streams (dim_vector ((octave_idx_type)fmt->nb_streams, 1), keys);
  for (int f = 0; f < nfields; f++)
    streams.setfield (field_names[f], cols[f]);
  info.setfield ("streams", octave_value (streams));

  avformat_close_input (&fmt);
  retval(0) = octave_value (info);
  return retval;
}
