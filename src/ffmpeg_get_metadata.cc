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
}

#include <octave/oct.h>
#include <octave/ov-base.h>
#include "print_ffmpeg_error.h"


DEFUN_DLD (ffmpeg_get_metadata, args, , "\
-*- texinfo -*-\n\
@deftypefn {Loadable Function} @var{metadata} = ffmpeg_get_metadata(@var{input_filename})\n\
Input mp3 filename @var{input_filename}, return @var{metadata}.\n\
@end deftypefn\n\
")
{
  octave_value retval;
  if (args.length () != 1)
    print_usage ();
  if (! args(0).is_string ())
    error ("ffmpeg_get_metadata: input_filename should be a string");
  if (args(0).isempty ())
    error ("ffmpeg_get_metadata: input_filename should not be empty");
  std::string filename = args(0).string_value ();
  const char* input_filename = filename.c_str ();

  AVFormatContext* ifmt_ctx = nullptr;
  AVDictionaryEntry* tag = nullptr;
  octave_map metadata;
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
  while ((tag = av_dict_get(ifmt_ctx->metadata, "", tag, AV_DICT_IGNORE_SUFFIX))) {
    std::string entry = std::string(tag->key) + ": " + std::string(tag->value);
    metadata.setfield(std::string(tag->key), Cell(octave_value(std::string(tag->value))));
  }

end:
  // ---------------------- 资源释放（必须按顺序，避免内存泄漏） ----------------------
  if (ifmt_ctx) avformat_close_input(&ifmt_ctx);
  retval = octave_value (metadata);

  return retval;
}
