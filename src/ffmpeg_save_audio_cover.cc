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
extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/dict.h>
}

#include <octave/oct.h>
#include <octave/ov-base.h>
#include "print_ffmpeg_error.h"

DEFUN_DLD (ffmpeg_save_audio_cover, args, , "\
-*- texinfo -*-\n\
@deftypefn {Loadable Function} @var{metadata} = ffmpeg_save_audio_cover\n\
(@var{input_filename}, @var{output_filename})\n\
Input mp3 filename @var{input_filename} and output filename @var{output_filename},\n\
save audio cover of the file.\n\
@end deftypefn\n\
")
{
  octave_value retval;
  if (args.length () != 2)
    print_usage ();
  if (! args(0).is_string ())
    error ("ffmpeg_save_audio_cover: input_filename should be a string");
  if (args(0).isempty ())
    error ("ffmpeg_save_audio_cover: input_filename should not be empty");
  if (! args(1).is_string ())
    error ("ffmpeg_save_audio_cover: output_filename should be a string");
  if (args(1).isempty ())
    error ("ffmpeg_save_audio_cover: output_filename should not be empty");
  std::string input_str = args(0).string_value ();
  std::string output_str = args(1).string_value ();
  const char* input_filename = input_str.c_str ();
  const char* output_filename = output_str.c_str ();
  AVFormatContext *ifmt_ctx = nullptr;
  AVPacket pkt;
  av_init_packet(&pkt);
  pkt.data = nullptr;
  pkt.size = 0;
  std::ofstream cover_file(output_filename, std::ios::out | std::ios::binary);
  int ret = 0;
  int video_stream_idx = -1;
  AVStream *cover_stream = nullptr;
  const AVCodec *codec = nullptr;
  // ---------------------- 1. 打开源文件并读取格式信息 ----------------------
  ret = avformat_open_input(&ifmt_ctx, input_filename, nullptr, nullptr);
  if (ret < 0) {
      print_ffmpeg_error(ret, "avformat_open_input");
      goto end;
  }
  video_stream_idx = av_find_best_stream(ifmt_ctx, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
  cover_stream = ifmt_ctx->streams[video_stream_idx];
  // 打印封面编码格式（PNG/JPG），方便确认保存的文件后缀
  codec = avcodec_find_decoder(cover_stream->codecpar->codec_id);

  // 获取流信息（必须调用，否则无法获取音视频流、元数据等）
  ret = avformat_find_stream_info(ifmt_ctx, nullptr);
  if (ret < 0) {
      print_ffmpeg_error(ret, "avformat_find_stream_info");
      goto end;
  }

  // ---------------------- 2. 定位封面流（AVMEDIA_TYPE_VIDEO类型） ----------------------
  // 查找最佳视频流（MP3中仅封面为视频流，无封面时返回AVERROR_STREAM_NOT_FOUND）
  if (video_stream_idx < 0) {
      warning("no cover image found in the mp3 file.");
      goto end;
  }

  // ---------------------- 3. 读取封面数据包并写入文件 ----------------------
  // 打开封面输出文件，二进制写入模式（ios::binary避免图片数据损坏）
  if (!cover_file.is_open()) {
      warning("failed to open cover file: %s", output_filename);
      goto end;
  }

  // 循环读取数据包（封面通常为单帧，一次读取即可）
  while (av_read_frame(ifmt_ctx, &pkt) >= 0) {
    if (pkt.stream_index == video_stream_idx) {
      // 将封面二进制数据写入文件
      cover_file.write(reinterpret_cast<const char*>(pkt.data), pkt.size);
      av_packet_unref(&pkt);
      break; // 封面为单帧，读取后直接退出
    }
    av_packet_unref(&pkt); // 非封面流，释放数据包
  }

end:
  // ---------------------- 资源释放（必须按顺序，避免内存泄漏） ----------------------
  if (ifmt_ctx) avformat_close_input(&ifmt_ctx);
  av_packet_unref(&pkt);
  if(cover_file.is_open()) {
    cover_file.close();
  }
  retval = octave_value (0);

  return retval;
}
