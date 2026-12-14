## Copyright (C) 2024-2026 Yu Hongbo <yuhongbo@member.fsf.org>,
##                    CNOCTAVE <cnoctave@qq.com>
##
## Copying and distribution of this file, with or without modification,
## are permitted in any medium without royalty provided the copyright
## notice and this notice are preserved.  This file is offered as-is,
## without any warranty.

AC_PREREQ([2.67])
AC_INIT([octave_ffmpeg_free], [3.0.0])

AC_CONFIG_HEADERS([config.h])

AC_PROG_SED

AC_PATH_PROG([OCTAVE], [octave])
if test -z "$OCTAVE"; then
  AC_MSG_ERROR([*** 'octave' not found.])
fi

AC_PATH_PROG([MKOCTFILE], [mkoctfile])
if test -z "$MKOCTFILE"; then
  AC_MSG_ERROR([*** 'mkoctfile' not found.])
fi

dnl CXX is the compiler reported by mkoctfile. Octave 10+ headers require
dnl C++17 (std::pmr), so pass -std=c++17 instead of AC_PROG_CXX's C++11 switch.
CXX=`${MKOCTFILE} -p CXX`
AC_PROG_CXX

CXX11_SWITCH="-std=c++17"
MKOCTFILE="$MKOCTFILE $CXX11_SWITCH"

dnl Pick up any warnings as soon as possible.
XTRA_CXXFLAGS="-Wall -Wextra"

AC_LANG(C++)

dnl Check for FFmpeg libraries
PKG_CHECK_MODULES([FFMPEG], [libavformat libavcodec libavutil libswresample libswscale libavfilter],
  [ffmpeg_found=yes],
  [ffmpeg_found=no])

if test "$ffmpeg_found" = no; then
  dnl Fallback: manually check for ffmpeg headers
  AC_MSG_WARN([pkg-config check failed; trying manual header check])

  AC_CHECK_HEADER([libavformat/avformat.h], [],
    [AC_MSG_ERROR([*** libavformat/avformat.h not found. Install FFmpeg-free development headers.])])
  AC_CHECK_HEADER([libavcodec/avcodec.h], [],
    [AC_MSG_ERROR([*** libavcodec/avcodec.h not found.])])
  AC_CHECK_HEADER([libavutil/avutil.h], [],
    [AC_MSG_ERROR([*** libavutil/avutil.h not found.])])
  AC_CHECK_HEADER([libswresample/swresample.h], [],
    [AC_MSG_ERROR([*** libswresample/swresample.h not found.])])
  AC_CHECK_HEADER([libswscale/swscale.h], [],
    [AC_MSG_ERROR([*** libswscale/swscale.h not found.])])
  AC_CHECK_HEADER([libavfilter/avfilter.h], [],
    [AC_MSG_ERROR([*** libavfilter/avfilter.h not found.])])

  FFMPEG_CFLAGS="-I/usr/include/ffmpeg"
  FFMPEG_LIBS="-lavformat -lavcodec -lavutil -lswresample -lswscale -lavfilter"
  AC_SUBST([FFMPEG_CFLAGS])
  AC_SUBST([FFMPEG_LIBS])
fi

AC_SUBST([XTRA_CXXFLAGS])

AC_CONFIG_FILES([Makefile])

AC_OUTPUT
