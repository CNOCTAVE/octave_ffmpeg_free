# octave_ffmpeg_free

The octave_ffmpeg_free package provides a comprehensive multimedia processing
toolkit for GNU Octave, based on FFmpeg-free libraries.

## Features

### Audio Processing
- **ffmpeg_audio_open**: Open, decode, and read audio files as numeric matrices
- **ffmpeg_audio_encode**: Encode audio data and write to file (MP3, AAC, WAV, etc.)
- **ffmpeg_audio_filter**: Apply FFmpeg audio filtergraph (high-pass, low-pass, echo, volume, etc.)
- **ffmpeg_audio_spectrum**: FFT-based spectrum analysis
- **ffmpeg_audio_waveform**: Waveform envelope (RMS) extraction
- **ffmpeg_audio_features**: Acoustic feature extraction (ZCR, spectral centroid, rolloff, MFCC)
- **ffmpeg_lrc_parse**: Parse LRC synchronized lyrics files

### Video Processing
- **ffmpeg_video_open**: Open, decode, and read video frames as 4D arrays (H×W×3×N)
- **ffmpeg_video_filter**: Apply FFmpeg video filtergraph (flip, rotate, scale, etc.)
- **ffmpeg_video_to_images**: Extract video frames to PPM images or return as arrays
- **ffmpeg_video_motion**: Frame-difference motion detection
- **ffmpeg_video_scene**: Histogram-based scene change detection
- **ffmpeg_video_quality**: PSNR and SSIM quality metrics

### Media Analysis
- Spectrum analysis (FFT)
- Waveform visualization
- Motion detection (frame difference, background subtraction)
- Scene detection (histogram comparison)
- Quality metrics: PSNR, SSIM
- Acoustic features: spectral centroid, spectral rolloff, zero-crossing rate, MFCC

### Metadata Management
- Read metadata from audio/video files (artist, album, title, etc.)
- Write/modify metadata and save to new file
- Side data (AVPacketSideData) extraction
- Complete ID3 tag read/write support
- 40+ metadata wrapper functions

## Documentation

Check out document: [octave_ffmpeg_free Document](https://cnoctave.github.io/octave_ffmpeg_free/index.html)

## Installation

### Prerequisites
- GNU Octave (>= 8.0.0)
- FFmpeg-free development libraries (libavformat, libavcodec, libavutil, libswresample, libswscale, libavfilter)

### Build from source
```bash
# Clone the repository
git clone https://github.com/CNOCTAVE/octave_ffmpeg_free.git
cd octave_ffmpeg_free

# Build the package
cd src
./configure
make

# Install in Octave
octave --eval "pkg install .."
```

### Install directly in Octave
```octave
pkg install https://github.com/CNOCTAVE/octave_ffmpeg_free/archive/main.tar.gz
```

## Quick Start

### Audio: Read and analyze audio file
```octave
% Open audio file and read decoded samples
[info, audio_data, fs] = ffmpeg_audio_open('song.mp3');
disp(info);

% Compute spectrum
[magnitude, freq] = ffmpeg_audio_spectrum(audio_data, fs, 2048);

% Apply a high-pass filter
filtered = ffmpeg_audio_filter(audio_data, fs, 'ahighpass=frequency=500');

% Extract acoustic features
features = ffmpeg_audio_features(audio_data, fs);

% Encode to new file
ffmpeg_audio_encode(filtered, fs, 'output.mp3');
```

### Video: Read and process frames
```octave
% Open video file
[info, frames, fps] = ffmpeg_video_open('video.mp4');

% Apply horizontal flip
flipped = ffmpeg_video_filter(frames, 'hflip');

% Detect scene changes
[scenes, scores] = ffmpeg_video_scene(frames, 0.4);
```

### Metadata: Read and write tags
```octave
% Read all metadata
metadata = ffmpeg_get_metadata('song.mp3');

% Get specific tag
title = ffmpeg_get_title('song.mp3');

% Set new metadata
new_meta = ffmpeg_get_default_id3_metadata();
new_meta = ffmpeg_set_id3_struct_title(new_meta, 'New Title');
ffmpeg_set_metadata('input.mp3', 'output.mp3', new_meta);
```

## Package Structure
```
octave_ffmpeg_free/
├── src/          # C++ source files (.cc) — Octave loadable functions
├── inst/         # Octave function files (.m)
├── docs/         # Documentation (zh-CN, multi-language support)
├── .github/      # GitHub Actions CI workflow
├── DESCRIPTION   # Package metadata
├── INDEX         # Function categories
└── NEWS          # Version history
```

## Version History
- **2.0.0** (2026-08-18): Update for FFmpeg 9 API
- **0.2.0** (2025-01-06): Audio/video processing, media analysis, enhanced metadata
- **0.1.0** (2024): Initial release with metadata support

## License
GNU General Public License v3.0 or later (GPLv3+)

## Citation
If you use octave_ffmpeg_free in academic research, please cite:

```
@misc{CNOCTAVE2024,
  author = {Yu Hongbo},
  title = {octave_ffmpeg_free},
  year = {2024},
  howpublished = {\url{https://github.com/CNOCTAVE/octave_ffmpeg_free}}
}
```

## How to translate octave_ffmpeg_free Document into another language
In ./docs directory, index.html is zh-CN simplified Chinese document.
For example, if you want to translate document into English.
1. Copy index.html as another document with different language code as filename,
   for example, en-US.html.
2. Translate en-US.html into English.
3. Add dropdown like the picture below to every *.html.
   For example, add dropdown "en-US English".
   ![the dropdown looking](./docs/translate_dropdown.png)
   The code for adding dropdown is like the picture below.
   ![the dropdown code](./docs/translate_dropdown_code.png)
4. PR to octave_ffmpeg_free.
