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
 * ffmpeg_metadata_edit: modify or remove a metadata tag in memory and return
 * the resulting metadata struct (no output file is written).
 * Implements 4.html (title/artist/copyright/...), 5.html (rotate tag) and
 * 6.html (remove all metadata).
 *
 * m = ffmpeg_metadata_edit(filename, key, value)
 * m = ffmpeg_metadata_edit(filename, key)        % remove key
 * m = ffmpeg_metadata_edit(filename, [], [])     % remove all metadata
 */
DEFUN_DLD (ffmpeg_metadata_edit, args, , "\
-*- texinfo -*-\n\
@deftypefn {Loadable Function} {@var{m} =} ffmpeg_metadata_edit (@var{filename}, @var{key}, @var{value})\n\
Modify a metadata tag in memory. Keys: title, artist, album, copyright,\n\
comment, date, creation_time, description, rotate, ... An empty value removes\n\
the key; calling with empty key and value removes all metadata. Returns the\n\
resulting metadata as a struct (never writes an output file).\n\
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
      error ("ffmpeg_metadata_edit: cannot open input (error %d)", ret);
      return retval;
    }

  if (args.length () >= 2 && ! args(1).isempty ())
    {
      std::string key = args(1).is_string () ? args(1).string_value () : "";
      std::string value;
      if (args.length () >= 3 && ! args(2).isempty ())
        value = args(2).is_string () ? args(2).string_value ()
                                     : std::to_string (args(2).double_value ());
      if (key == "rotate" && args.length () >= 3 && args(2).isnumeric ())
        value = std::to_string (args(2).double_value ());
      if (value.empty ())
        av_dict_set (&fmt->metadata, key.c_str (), nullptr, 0);
      else
        av_dict_set (&fmt->metadata, key.c_str (), value.c_str (), 0);
    }
  else if (args.length () >= 2)
    {
      av_dict_free (&fmt->metadata);
      fmt->metadata = nullptr;
    }

  octave_scalar_map m;
  AVDictionaryEntry *tag = nullptr;
  while ((tag = av_dict_get (fmt->metadata, "", tag, AV_DICT_IGNORE_SUFFIX)))
    m.setfield (tag->key, tag->value ? tag->value : "");

  avformat_close_input (&fmt);
  retval(0) = octave_value (m);
  return retval;
}
