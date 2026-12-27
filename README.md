# ffmpeg-h264
This filter decodes H.264 (MPEG-4 AVC) with a reduced FFmpeg build carrying this decoder only: 4:2:0, 4:2:2 and 4:4:4, 8 and 10 bits, progressive or interlaced.

## When to use it

The common profiles have smaller decoders: `edge264`, five times lighter, and `openh264`.
This one is for what they refuse: the 10 bits and 4:2:2 of cameras and of editing
(High 10, High 4:2:2 and their intra versions), 4:4:4, and interlaced pictures. In a page
that names no filter, it comes after them.

```html
<video is="universal-video_1" src="clip.mp4" using="mm_solver_1.0.18"
       with="isobmff_1;ffmpeg-h264_1;mp4mx_1;libx264_1" controls></video>
```

## What it gives

The pictures leave on 8 bits in 4:2:0, the only format that the video encoders take:
deeper samples are rounded, colours averaged, within a field when the picture is
interlaced. Red, green and blue become Y'CbCr of BT.709. A filter that wants the pictures
as they are coded sends its stream with the property `NATV`: `liblcevc` does.

Depths of 9, 12 and 14 bits, which the standard allows and nearly no encoder makes, are
left out: a stream that has them is refused.

## Checks

- Files in 4:2:0, 4:2:2 and 4:4:4 of 10 bits and in 4:4:4 of 8, 752 pictures each: before the
  reduction, the same pictures as the ffmpeg program, byte for byte.
- After it and an encoding by libx264, 58 to 64 dB with the same reduction made by ffmpeg.

## The library

`lib/` holds libavcodec and libavutil of FFmpeg, configured with
`--disable-everything --enable-decoder=h264`. `build_thirdparties.sh`, in the third-party
libraries of the player, gives the whole command, and `ffmpeg-h264.patch` the one change,
the depths left out.

## Licence and patents

LGPL-2.1-or-later, see `LICENCE`. This licence grants no patent rights, and using H.264 may
take one from the holders of its patents.

## Requirements

[CMake](https://cmake.org/) is used as a build system. To install it, follow
[Debian build instructions](developing_in_debian.md).

[Emscripten SDK](https://emscripten.org/) is required for building
WebAssembly artifacts. To install it, follow the
[Download and Install](https://emscripten.org/docs/getting_started/downloads.html)
guide:

```bash
cd $OPT

# Get the emsdk repo.
git clone https://github.com/emscripten-core/emsdk.git

# Enter that directory.
cd emsdk

# Download and install the latest SDK tools.
./emsdk install latest

# Make the "latest" SDK "active" for the current user. (writes ~/.emscripten file)
./emsdk activate latest
```

## Building the accessor

```bash
# Setup EMSDK and other environment variables. In practice EMSDK is set to be
# $OPT/emsdk.
source $OPT/emsdk/emsdk_env.sh

# Assuming you are in the root level of the cloned repo :
emcmake cmake .
emmake make
```

Once built, you can use and distribute ffmpeg-h264_1.wasm with your universal tags.

## Documentation

For more details, please visit our documentation at https://bevara.com/documentation/develop/.
