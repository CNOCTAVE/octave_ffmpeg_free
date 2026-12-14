// Copyright (C) 2024-2026 Yu Hongbo <yuhongbo@member.fsf.org>,
// CNOCTAVE <cnoctave@qq.com>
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

#include <octave/oct.h>
#include "ffmpeg_transcode_common.h"

/**
 * ffmpeg_pcm: decode the audio of a file into a header-less PCM file.
 *
 * Implements 9.html (解码PCM数据) and 43.html (提取PCM波形).  The ffmpeg(1)
 * program is never executed: the samples come straight out of libavcodec and
 * are written with libswresample.
 */
DEFUN_DLD (ffmpeg_pcm, args, nargout, "\
-*- texinfo -*-\n\
@deftypefn  {Loadable Function} {@var{info} =} ffmpeg_pcm (@var{input}, @var{output})\n\
@deftypefnx {Loadable Function} {@var{info} =} ffmpeg_pcm (@var{input}, @var{output}, @var{opts})\n\
Decode the best audio stream of @var{input} and write the raw samples to\n\
@var{output}, without any container header.\n\
\n\
@table @code\n\
@item format\n\
Sample layout of the file.  One of @code{'f32le'} (default),\n\
@code{'f64le'}, @code{'s16le'}, @code{'s32le'}, @code{'u8'}.\n\
@item sample_rate\n\
Target rate.  Default: keep the source rate.\n\
@item channels\n\
Target channel count.  Default: keep the source layout.\n\
@item start, end, duration\n\
Trim window in seconds (or @code{'HH:MM:SS'} strings).\n\
@end table\n\
\n\
The samples are interleaved: @code{[L0 R0 L1 R1 ...]}, exactly as documented\n\
in 9.html.  Use @code{fread} with the matching precision to read them back.\n\
\n\
@var{info} contains @code{samples}, @code{channels}, @code{sample_rate},\n\
@code{bytes} and @code{format}.\n\
\n\
@example\n\
@group\n\
% 从 1 分 30 秒开始，导出 10 秒 44.1 kHz 单声道 float32\n\
info = ffmpeg_pcm ('input.mp3', 'output.pcm',\n\
                   struct ('start', 90, 'duration', 10, 'sample_rate', 44100,\n\
                           'channels', 1, 'format', 'f32le'));\n\
fid = fopen ('output.pcm', 'rb');\n\
x = fread (fid, [info.channels, info.samples], 'float32=>double');\n\
fclose (fid);\n\
@end group\n\
@end example\n\
@seealso{ffmpeg_audio_read, ffmpeg_transform}\n\
@end deftypefn\n")
{
  if (args.length () < 2 || args.length () > 3
      || ! args(0).is_string () || ! args(1).is_string ())
    {
      print_usage ();
      return octave_value_list ();
    }

  std::string input = args(0).string_value ();
  std::string output = args(1).string_value ();
  octave_scalar_map o = fft_get_opts (args, 2);

  double start = fft_opt_double (o, "start", 0);
  double duration = fft_opt_double (o, "duration", -1);
  double end = fft_opt_double (o, "end", -1);
  if (start < 0)
    start = 0;
  if (duration <= 0 && end > start)
    duration = end - start;

  std::string fmt = fft_opt_string (o, "format", "f32le");
  AVSampleFormat sf;
  int bytes_per_sample;
  if (fmt == "f32le")
    { sf = AV_SAMPLE_FMT_FLT; bytes_per_sample = 4; }
  else if (fmt == "f64le")
    { sf = AV_SAMPLE_FMT_DBL; bytes_per_sample = 8; }
  else if (fmt == "s16le")
    { sf = AV_SAMPLE_FMT_S16; bytes_per_sample = 2; }
  else if (fmt == "s32le")
    { sf = AV_SAMPLE_FMT_S32; bytes_per_sample = 4; }
  else if (fmt == "u8")
    { sf = AV_SAMPLE_FMT_U8; bytes_per_sample = 1; }
  else
    error ("ffmpeg_pcm: unsupported format '%s' (use f32le, f64le, s16le, s32le or u8)",
           fmt.c_str ());

  int want_rate = (int) fft_opt_int (o, "sample_rate", 0);
  int want_ch = (int) fft_opt_int (o, "channels", 0);

  AVFormatContext *fmt_ctx = nullptr;
  if (ff_open_input (input, &fmt_ctx) < 0)
    error ("ffmpeg_pcm: cannot open '%s'", input.c_str ());

  int aidx = av_find_best_stream (fmt_ctx, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
  if (aidx < 0)
    {
      avformat_close_input (&fmt_ctx);
      error ("ffmpeg_pcm: '%s' has no audio stream", input.c_str ());
    }

  AVCodecContext *dec = nullptr;
  if (ff_open_decoder (fmt_ctx, aidx, &dec) < 0)
    {
      avformat_close_input (&fmt_ctx);
      error ("ffmpeg_pcm: cannot open the audio decoder of '%s'", input.c_str ());
    }

  int out_rate = want_rate > 0 ? want_rate : dec->sample_rate;
  int out_ch = want_ch > 0 ? want_ch : dec->ch_layout.nb_channels;
  if (out_rate <= 0 || out_ch <= 0)
    {
      avcodec_free_context (&dec);
      avformat_close_input (&fmt_ctx);
      error ("ffmpeg_pcm: cannot determine the output audio layout");
    }

  AVChannelLayout src_layout = { };
  if (dec->ch_layout.nb_channels > 0)
    av_channel_layout_copy (&src_layout, &dec->ch_layout);
  else
    av_channel_layout_default (&src_layout, out_ch);
  AVChannelLayout dst_layout = { };
  av_channel_layout_default (&dst_layout, out_ch);

  SwrContext *swr = nullptr;
  int ret = swr_alloc_set_opts2 (&swr, &dst_layout, sf, out_rate,
                                 &src_layout, dec->sample_fmt, dec->sample_rate,
                                 0, nullptr);
  if (ret < 0 || ! swr || swr_init (swr) < 0)
    {
      if (swr)
        swr_free (&swr);
      av_channel_layout_uninit (&src_layout);
      av_channel_layout_uninit (&dst_layout);
      avcodec_free_context (&dec);
      avformat_close_input (&fmt_ctx);
      error ("ffmpeg_pcm: cannot set up the resampler");
    }

  FILE *fp = fopen (output.c_str (), "wb");
  if (! fp)
    {
      swr_free (&swr);
      av_channel_layout_uninit (&src_layout);
      av_channel_layout_uninit (&dst_layout);
      avcodec_free_context (&dec);
      avformat_close_input (&fmt_ctx);
      error ("ffmpeg_pcm: cannot create '%s'", output.c_str ());
    }

  if (start > 0)
    {
      int64_t ts = (int64_t) (start * AV_TIME_BASE);
      if (avformat_seek_file (fmt_ctx, -1, ts - AV_TIME_BASE, ts, ts,
                              AVSEEK_FLAG_BACKWARD) >= 0)
        avcodec_flush_buffers (dec);
    }

  AVPacket *pkt = av_packet_alloc ();
  AVFrame *frame = av_frame_alloc ();
  std::vector<uint8_t> buf;
  double stop = duration > 0 ? start + duration : -1;
  int64_t total = 0;
  bool done = false;

  while (! done && av_read_frame (fmt_ctx, pkt) >= 0)
    {
      if (pkt->stream_index != aidx)
        {
          av_packet_unref (pkt);
          continue;
        }
      ret = avcodec_send_packet (dec, pkt);
      av_packet_unref (pkt);
      if (ret < 0)
        continue;

      while (avcodec_receive_frame (dec, frame) >= 0)
        {
          int64_t ts = frame->best_effort_timestamp;
          double pts = ts == AV_NOPTS_VALUE
                         ? -1
                         : (double) ts * av_q2d (fmt_ctx->streams[aidx]->time_base);
          if (start > 0 && pts >= 0 && pts < start - 0.02)
            {
              av_frame_unref (frame);
              continue;
            }
          if (stop > 0 && pts >= 0 && pts >= stop - 0.001)
            {
              av_frame_unref (frame);
              done = true;
              break;
            }

          int max_out = swr_get_out_samples (swr, frame->nb_samples);
          if (max_out <= 0)
            max_out = frame->nb_samples + 64;
          size_t need = (size_t) max_out * out_ch * bytes_per_sample;
          if (buf.size () < need)
            buf.resize (need);
          uint8_t *outp[1] = { buf.data () };
          int got = swr_convert (swr, outp, max_out,
                                 (const uint8_t **) frame->extended_data,
                                 frame->nb_samples);
          if (got > 0)
            {
              size_t n = (size_t) got * out_ch * bytes_per_sample;
              if (fwrite (buf.data (), 1, n, fp) != n)
                {
                  av_frame_unref (frame);
                  done = true;
                  ret = AVERROR (EIO);
                  break;
                }
              total += got;
            }
          av_frame_unref (frame);
        }
      av_frame_unref (frame);
    }

  // flush the resampler
  {
    int max_out = swr_get_out_samples (swr, 0);
    if (max_out > 0)
      {
        size_t need = (size_t) max_out * out_ch * bytes_per_sample;
        if (buf.size () < need)
          buf.resize (need);
        uint8_t *outp[1] = { buf.data () };
        int got = swr_convert (swr, outp, max_out, nullptr, 0);
        if (got > 0)
          {
            size_t n = (size_t) got * out_ch * bytes_per_sample;
            fwrite (buf.data (), 1, n, fp);
            total += got;
          }
      }
  }

  fclose (fp);
  av_frame_free (&frame);
  av_packet_free (&pkt);
  swr_free (&swr);
  av_channel_layout_uninit (&src_layout);
  av_channel_layout_uninit (&dst_layout);
  avcodec_free_context (&dec);
  avformat_close_input (&fmt_ctx);

  if (ret < 0)
    error ("ffmpeg_pcm: writing '%s' failed", output.c_str ());

  octave_scalar_map info;
  info.setfield ("output", octave_value (output));
  info.setfield ("format", octave_value (fmt));
  info.setfield ("samples", octave_value ((double) total));
  info.setfield ("channels", octave_value ((double) out_ch));
  info.setfield ("sample_rate", octave_value ((double) out_rate));
  info.setfield ("bytes", octave_value ((double) total * out_ch * bytes_per_sample));
  info.setfield ("duration",
                 octave_value (out_rate > 0 ? (double) total / out_rate : 0.0));

  octave_value_list rv;
  rv(0) = octave_value (info);
  return rv;
}
