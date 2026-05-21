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
#include <sstream>
#include <fstream>
#include <regex>
#include <algorithm>
extern "C" {
#include <libavformat/avformat.h>
}

#include <octave/oct.h>
#include <octave/ov-base.h>

/**
 * ffmpeg_lrc_parse: 解析LRC歌词文件
 * 用法: lyrics = ffmpeg_lrc_parse(lrc_filename)
 *
 * 返回: 结构体数组，每个元素包含 .time (秒) 和 .text (歌词文本)
 *       .meta 结构体包含元数据 (ti, ar, al, by 等)
 *
 * LRC格式:
 *   [mm:ss.xx]歌词文本
 *   [mm:ss:xx]歌词文本
 *   [ti:标题]
 *   [ar:艺术家]
 */
DEFUN_DLD (ffmpeg_lrc_parse, args, , "\
-*- texinfo -*-\n\
@deftypefn {Loadable Function} @var{lyrics} = ffmpeg_lrc_parse (@var{lrc_filename})\n\
Parse an LRC (LyRiCs) file and return synchronized lyrics.\n\
\n\
Input:\n\
@var{lrc_filename} - path to .lrc file (string)\n\
\n\
Output struct with fields:\n\
@var{time} - timestamp in seconds (vector)\n\
@var{text} - corresponding lyric text (cell array of strings)\n\
@var{meta} - struct with metadata (title, artist, album, etc.)\n\
@end deftypefn\n\
")
{
  octave_value retval;

  if (args.length () != 1)
    print_usage ();
  if (!args(0).is_string ())
    error ("ffmpeg_lrc_parse: LRC_FILENAME must be a string");

  std::string lrc_filename = args(0).string_value ();

  // Open file
  std::ifstream file (lrc_filename);
  if (!file.is_open ())
    {
      error ("ffmpeg_lrc_parse: could not open file '%s'",
             lrc_filename.c_str ());
      return retval;
    }

  // Parse LRC lines
  std::vector<double> times;
  std::vector<std::string> texts;
  octave_map meta;

  std::string line;
  // Regex for timestamp: [mm:ss.xx] or [mm:ss:xx] or [mm:ss]
  std::regex time_regex (R"(\[(\d+):(\d+)(?:[\.:](\d+))?\](.*))");
  // Regex for metadata: [tag:value]
  std::regex meta_regex (R"(\[(\w+):(.*)\])");

  while (std::getline (file, line))
    {
      // Remove trailing whitespace
      line.erase (line.find_last_not_of (" \t\n\r") + 1);

      if (line.empty ())
        continue;

      std::smatch match;

      // Try timestamp pattern first
      if (std::regex_match (line, match, time_regex))
        {
          int minutes = std::stoi (match[1].str ());
          int seconds = std::stoi (match[2].str ());
          int centiseconds = 0;
          if (match[3].matched && !match[3].str ().empty ())
            centiseconds = std::stoi (match[3].str ());

          double time_sec = minutes * 60.0 + seconds + centiseconds / 100.0;
          std::string text = match[4].str ();

          // Handle multiple timestamps on same line: [00:01.00][00:30.00]lyrics
          // We've already captured the last timestamp group
          times.push_back (time_sec);
          texts.push_back (text);
        }
      // Try metadata pattern
      else if (std::regex_match (line, match, meta_regex))
        {
          std::string key = match[1].str ();
          std::string value = match[2].str ();

          // Trim whitespace from value
          value.erase (0, value.find_first_not_of (" \t"));
          value.erase (value.find_last_not_of (" \t") + 1);

          // Map common tags to Octave-compatible field names
          if (key == "ti") key = "title";
          else if (key == "ar") key = "artist";
          else if (key == "al") key = "album";
          else if (key == "by") key = "creator";
          else if (key == "offset") key = "offset";

          meta.setfield (key, Cell (octave_value (value)));
        }
    }

  file.close ();

  // Build output struct
  int n_lyrics = (int)times.size ();
  dim_vector time_dims (1, n_lyrics);
  NDArray time_array (time_dims);
  Cell text_cell (dim_vector (n_lyrics, 1));

  for (int i = 0; i < n_lyrics; i++)
    {
      time_array (i) = times[i];
      text_cell (i) = octave_value (texts[i]);
    }

  octave_map lyrics;
  lyrics.setfield ("time", Cell (octave_value (time_array)));
  lyrics.setfield ("text", Cell (text_cell));
  lyrics.setfield ("meta", Cell (octave_value (meta)));

  retval = octave_value (lyrics);
  return retval;
}
