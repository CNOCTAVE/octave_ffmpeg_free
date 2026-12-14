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

#include <octave/oct.h>
#include "ffmpeg_common.h"

/**
 * ffmpeg_cover_extract: extract an embedded cover image as numeric pixels.
 * Implements 21.html (direct extract, resized extract, image stream).
 *
 * cover = ffmpeg_cover_extract(filename)
 * cover = ffmpeg_cover_extract(filename, width, height)
 * Returns an HxWx3 uint8 RGB image.
 */
DEFUN_DLD (ffmpeg_cover_extract, args, , "\
-*- texinfo -*-\n\
@deftypefn {Loadable Function} {@var{cover} =} ffmpeg_cover_extract (@var{filename}, @var{width}, @var{height})\n\
Extract the embedded cover art (attached picture) as an HxWx3 uint8 RGB\n\
image. Optional width/height resize the returned image.\n\
@end deftypefn\n")
{
  octave_value_list retval;
  if (args.length () < 1 || args.length () > 3 || ! args(0).is_string ())
    {
      print_usage ();
      return retval;
    }

  AVFormatContext *fmt = nullptr;
  int ret = ff_open_input (args(0).string_value (), &fmt);
  if (ret < 0)
    {
      error ("ffmpeg_cover_extract: cannot open input (error %d)", ret);
      return retval;
    }

  int idx = -1;
  for (unsigned i = 0; i < fmt->nb_streams; i++)
    if (fmt->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO
        && (fmt->streams[i]->disposition & AV_DISPOSITION_ATTACHED_PIC))
      {
        idx = (int)i;
        break;
      }
  if (idx < 0)
    for (unsigned i = 0; i < fmt->nb_streams; i++)
      if (fmt->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO)
        {
          idx = (int)i;
          break;
        }
  if (idx < 0)
    {
      avformat_close_input (&fmt);
      error ("ffmpeg_cover_extract: no image stream found");
      return retval;
    }

  AVCodecContext *dec = nullptr;
  ret = ff_open_decoder (fmt, idx, &dec);
  if (ret < 0)
    {
      avformat_close_input (&fmt);
      error ("ffmpeg_cover_extract: cannot open decoder (error %d)", ret);
      return retval;
    }

  int ow = dec->width, oh = dec->height;
  if (args.length () >= 3 && args(1).isnumeric () && args(2).isnumeric ())
    {
      ow = args(1).int_value ();
      oh = args(2).int_value ();
    }

  struct SwsContext *sws = sws_getContext (dec->width, dec->height, dec->pix_fmt,
                                           ow, oh, AV_PIX_FMT_RGB24,
                                           SWS_BILINEAR, nullptr, nullptr,
                                           nullptr);
  if (! sws)
    {
      avcodec_free_context (&dec);
      avformat_close_input (&fmt);
      error ("ffmpeg_cover_extract: cannot create scaler");
      return retval;
    }

  int size = av_image_get_buffer_size (AV_PIX_FMT_RGB24, ow, oh, 1);
  std::vector<uint8_t> rgb ((size_t)size);

  AVPacket *pkt = av_packet_alloc ();
  AVFrame *frame = av_frame_alloc ();
  bool got = false;

  if (fmt->streams[idx]->attached_pic.size > 0)
    {
      AVPacket pic;
      av_init_packet (&pic);
      pic.data = fmt->streams[idx]->attached_pic.data;
      pic.size = fmt->streams[idx]->attached_pic.size;
      avcodec_send_packet (dec, &pic);
      if (avcodec_receive_frame (dec, frame) >= 0)
        got = true;
      pic.data = nullptr;
      pic.size = 0;
    }

  if (! got)
    {
      while (av_read_frame (fmt, pkt) >= 0)
        {
          if (pkt->stream_index != idx)
            {
              av_packet_unref (pkt);
              continue;
            }
          avcodec_send_packet (dec, pkt);
          av_packet_unref (pkt);
          if (avcodec_receive_frame (dec, frame) >= 0)
            {
              got = true;
              break;
            }
        }
    }

  if (got)
    {
      uint8_t *dst[1] = { rgb.data () };
      int stride[1] = { 3 * ow };
      sws_scale (sws, (const uint8_t *const *)frame->data, frame->linesize,
                 0, dec->height, dst, stride);
    }

  dim_vector dims (oh, ow, 3);
  uint8NDArray img (dims);
  if (got)
    for (int c = 0; c < 3; c++)
      for (int y = 0; y < oh; y++)
        for (int x = 0; x < ow; x++)
          img ((octave_idx_type)(c * ow * oh + y * ow + x)) =
            rgb[(size_t)(y * 3 * ow + 3 * x + c)];

  av_frame_free (&frame);
  av_packet_free (&pkt);
  sws_freeContext (sws);
  avcodec_free_context (&dec);
  avformat_close_input (&fmt);

  if (! got)
    error ("ffmpeg_cover_extract: failed to decode cover image");
  retval(0) = octave_value (img);
  return retval;
}
