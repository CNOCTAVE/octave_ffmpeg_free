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
#include "get_file_extension.h"

DEFUN_DLD (ffmpeg_set_metadata, args, , "\
-*- texinfo -*-\n\
@deftypefn {Loadable Function} @var{metadata} = ffmpeg_set_metadata\n\
(@var{input_filename}, @var{output_filename}, @var{metadata_dict})\n\
Input mp3 filename @var{input_filename}, output filename @var{output_filename}\n\
and metadata dictionary (ID3 dict) @var{metadata_dict},\n\
set metadata for the file.\n\
@end deftypefn\n\
")
{
  octave_value retval;
  if (args.length () != 3)
    print_usage ();
  if (! args(0).is_string ())
    error ("ffmpeg_set_metadata: input_filename should be a string");
  if (args(0).isempty ())
    error ("ffmpeg_set_metadata: input_filename should not be empty");
  if (! args(1).is_string ())
    error ("ffmpeg_set_metadata: output_filename should be a string");
  if (args(1).isempty ())
    error ("ffmpeg_set_metadata: output_filename should not be empty");
  if (! args(2).isstruct ())
    error ("ffmpeg_set_metadata: metadata_dict should be a map");
  // Keep the strings alive: taking c_str() off a temporary std::string leaves
  // a dangling pointer once the full expression ends, and avformat_open_input
  // then sees garbage instead of the path.
  std::string input_str = args(0).string_value ();
  std::string output_str = args(1).string_value ();
  const char* input_filename = input_str.c_str ();
  const char* output_filename = output_str.c_str ();
  octave_map metadata_dict = args(2).map_value ();
  AVFormatContext *ifmt_ctx = nullptr, *ofmt_ctx = nullptr;
  AVDictionary *metadata = nullptr;
  AVPacket pkt;
  av_init_packet(&pkt);
  pkt.data = nullptr;
  pkt.size = 0;

  string_vector keys = metadata_dict.keys();
  int ret = 0;
  // ---------------------- 1. 打开源文件并读取格式信息 ----------------------
  ret = avformat_open_input(&ifmt_ctx, input_filename, nullptr, nullptr);
  if (ret < 0) {
      print_ffmpeg_error(ret, "avformat_open_input");
      goto end;
  }

  // 获取流信息（必须调用，否则无法获取音视频流、元数据等）
  ret = avformat_find_stream_info(ifmt_ctx, nullptr);
  if (ret < 0) {
      print_ffmpeg_error(ret, "avformat_find_stream_info");
      goto end;
  }

  // 遍历 AVFormatContext 的元数据
  ret = av_dict_copy(&metadata, ifmt_ctx->metadata, 0);
  if (ret < 0) {
    print_ffmpeg_error(ret, "av_dict_copy");
  }
  for (int i = 0; i < keys.numel (); ++i)
  {
    std::string key = keys(i);
    octave_idx_type r = 0, c = 0;
    Cell C = metadata_dict.getfield(key);
    const octave_value &v = C.elem(r, c);
    std::string val = v.string_value();
    ret = av_dict_set(&metadata, key.c_str(), val.c_str(), 0);
    if (ret < 0) {
      print_ffmpeg_error(ret, "av_dict_set");
      goto end;
    }
  }

  // ---------------------- 3. 创建输出文件上下文 ----------------------
  // 分配输出格式上下文，自动根据文件后缀识别格式（MP3）
  ret = avformat_alloc_output_context2(&ofmt_ctx, nullptr, nullptr, output_filename);
  if (ret < 0) {
      print_ffmpeg_error(ret, "avformat_alloc_output_context2");
      goto end;
  }

  // ---------------------- 4. 匹配源/目标流（MP3仅音频流） ----------------------
  for (unsigned int i = 0; i < ifmt_ctx->nb_streams; i++) {
      AVStream *in_stream = ifmt_ctx->streams[i];
      AVStream *out_stream = avformat_new_stream(ofmt_ctx, nullptr);
      if (!out_stream) {
          print_ffmpeg_error(AVERROR(ENOMEM), "avformat_new_stream");
          ret = AVERROR(ENOMEM);
          goto end;
      }
      // 复制流参数（关键：无需重新编码，直接复用）
      ret = avcodec_parameters_copy(out_stream->codecpar, in_stream->codecpar);
      if (ret < 0) {
          print_ffmpeg_error(ret, "avcodec_parameters_copy");
          goto end;
      }
      // 流的时基必须设置，否则可能出现播放异常
      out_stream->time_base = in_stream->time_base;
      out_stream->codecpar->codec_tag = 0; // 让FFmpeg自动生成tag
  }

  // ---------------------- 5. 打开输出文件并写入头部 ----------------------
  // 若不是网络协议（如本地文件），直接打开
  if (!(ofmt_ctx->oformat->flags & AVFMT_NOFILE)) {
      ret = avio_open(&ofmt_ctx->pb, output_filename, AVIO_FLAG_WRITE);
      if (ret < 0) {
          print_ffmpeg_error(ret, "avio_open");
          goto end;
      }
  }

  // 写入文件头部，并将修改后的元数据传入
  ret = avformat_write_header(ofmt_ctx, &metadata);
  if (ret < 0) {
      print_ffmpeg_error(ret, "avformat_write_header");
      goto end;
  }

  // ---------------------- 6. 复用流数据（逐包写入） ----------------------

  while (true) {
      AVStream *in_stream, *out_stream;
      // 从源文件读取一帧压缩包
      ret = av_read_frame(ifmt_ctx, &pkt);
      if (ret < 0) {
          break; // 读取完毕，退出循环
      }

      in_stream = ifmt_ctx->streams[pkt.stream_index];
      out_stream = ofmt_ctx->streams[pkt.stream_index];

      // 修正包的时基和位置（关键：避免播放时间轴错误）
      pkt.pts = av_rescale_q_rnd(pkt.pts, in_stream->time_base, out_stream->time_base,
                                  (AVRounding)(AV_ROUND_NEAR_INF | AV_ROUND_PASS_MINMAX));
      pkt.dts = av_rescale_q_rnd(pkt.dts, in_stream->time_base, out_stream->time_base,
                                  (AVRounding)(AV_ROUND_NEAR_INF | AV_ROUND_PASS_MINMAX));
      pkt.duration = av_rescale_q(pkt.duration, in_stream->time_base, out_stream->time_base);
      pkt.pos = -1; // 让FFmpeg自动计算位置

      // 写入压缩包到目标文件
      ret = av_interleaved_write_frame(ofmt_ctx, &pkt);
      if (ret < 0) {
          print_ffmpeg_error(ret, "av_interleaved_write_frame");
          av_packet_unref(&pkt);
          goto end;
      }
      av_packet_unref(&pkt); // 释放包资源
  }

  // ---------------------- 7. 写入文件尾部 ----------------------
  ret = av_write_trailer(ofmt_ctx);
  if (ret < 0) {
      print_ffmpeg_error(ret, "av_write_trailer");
      goto end;
  }

end:
  // ---------------------- 资源释放（必须按顺序，避免内存泄漏） ----------------------
  if (ifmt_ctx) avformat_close_input(&ifmt_ctx);
  if (ofmt_ctx) {
      if (!(ofmt_ctx->oformat->flags & AVFMT_NOFILE)) {
          avio_closep(&ofmt_ctx->pb);
      }
      avformat_free_context(ofmt_ctx);
  }
  if (metadata) av_dict_free(&metadata); // 释放元数据字典
  av_packet_unref(&pkt);
  retval = octave_value (metadata_dict);

  return retval;
}
