void print_ffmpeg_error(int errnum, const char* msg){
  char err_buf[AV_ERROR_MAX_STRING_SIZE] = {0};
  av_strerror(errnum, err_buf, AV_ERROR_MAX_STRING_SIZE);
  warning ("FFmpeg error: %s (error code: %d): %s", msg, errnum, err_buf);
}