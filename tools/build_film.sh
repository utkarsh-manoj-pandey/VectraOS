#!/bin/bash
# Builds the program "film" (user/film) with FFmpeg, x264 and nasm from third_party, static with musl. The libraries are built
# once and kept in build/ff; "film" itself is built again when its source changes.
#     tools/build_film.sh OUT-FILE
set -e
cd "$(dirname "$0")/.."
ROOT=$PWD O=$PWD/build/ff/out S=$PWD/build/ff/src OUT=$PWD/${1:-build/extra/bin/film} J=${J:-$(nproc)}
mkdir -p "$O/bin" "$S"
cp -f tools/film-cc build/ff/cc && chmod +x build/ff/cc
CC=$ROOT/build/ff/cc
export PATH=$O/bin:$PATH VECTRA_ROOT=$ROOT
step() { echo "  FILM    $1"; }
copy() { [ -d "$S/$1" ] || { mkdir -p "$S/$1.new" && cp -r "third_party/$1/." "$S/$1.new" && mv "$S/$1.new" "$S/$1"; }; }
if [ ! -x "$O/bin/nasm" ]; then
    step nasm; copy nasm
    (cd "$S/nasm" && ./configure --prefix="$O" && make -j"$J" nasm && cp -f nasm "$O/bin/") > build/ff/nasm.log 2>&1 || { tail -n 20 build/ff/nasm.log; exit 1; }
fi
if [ ! -f "$O/lib/libx264.a" ]; then
    step x264; copy x264
    (cd "$S/x264" && CC=$CC ./configure --prefix="$O" --enable-static --disable-cli --disable-opencl --disable-avs --disable-swscale --disable-lavf \
        --disable-ffms --disable-gpac --disable-lsmash --bit-depth=8 --chroma-format=420 --disable-interlaced \
        --extra-cflags="-ffunction-sections -fdata-sections" && make -j"$J" && make install-lib-static) > build/ff/x264.log 2>&1 || { tail -n 20 build/ff/x264.log; exit 1; }
fi
if [ ! -f "$O/lib/libavformat.a" ]; then
    step ffmpeg; copy ffmpeg
    (cd "$S/ffmpeg" && PKG_CONFIG_PATH=$O/lib/pkgconfig ./configure --prefix="$O" --cc="$CC" --pkg-config-flags=--static --enable-static --disable-shared \
        --disable-everything --disable-autodetect --disable-doc --disable-programs --disable-network --disable-avdevice --disable-debug \
        --enable-gpl --enable-libx264 --extra-cflags="-ffunction-sections -fdata-sections" --enable-pthreads --disable-swscale --disable-avfilter \
        --enable-swresample \
        --enable-decoder=h264,hevc,vp8,vp9,mpeg4,msmpeg4v1,msmpeg4v2,msmpeg4v3,mpeg1video,mpeg2video,h263,mjpeg,png,gif,theora,flv,wmv1,wmv2,wmv3,vc1,prores,rawvideo,webp,aac,aac_latm,mp1float,mp2float,mp3float,opus,vorbis,flac,ac3,eac3,alac,wmav1,wmav2,wmapro,amrnb,amrwb,pcm_s16le,pcm_s16be,pcm_u8,pcm_s8,pcm_s24le,pcm_s24be,pcm_s32le,pcm_f32le,pcm_mulaw,pcm_alaw,adpcm_ms,adpcm_ima_wav,adpcm_ima_qt,dca,dvvideo,dvaudio,ffv1,huffyuv,ffvhuff,qtrle,cinepak,msvideo1,svq1,svq3,h261,vp6,vp6f,truehd,mlp,nellymoser \
        --enable-demuxer=dts,dv,caf,mov,matroska,avi,mpegts,mpegps,mpegvideo,flv,asf,ogg,mp3,wav,flac,aac,gif,m4v,h264,hevc,amr,aiff,ac3 \
        --enable-muxer=mp4,mov,matroska,webm,avi,gif,wav,mp3,adts,ipod,flac,ogg --enable-encoder=libx264,aac,mjpeg,gif,pcm_s16le,mpeg4,flac \
        --enable-parser=dca,mlp,h264,hevc,vp8,vp9,mpeg4video,mpegvideo,mpegaudio,aac,aac_latm,ac3,opus,vorbis,flac,mjpeg,h263,vc1,png,gif \
        --enable-bsf=h264_mp4toannexb,hevc_mp4toannexb,aac_adtstoasc,vp9_superframe,extract_extradata,mpeg4_unpack_bframes \
        --enable-protocol=file,pipe && make -j"$J" && make install) > build/ff/ffmpeg.log 2>&1 || { tail -n 20 build/ff/ffmpeg.log; exit 1; }
fi
step film
mkdir -p "$(dirname "$OUT")"
"$CC" -O3 -march=x86-64-v2 -Wall -Werror -Wno-deprecated-declarations -ffunction-sections -fdata-sections -I "$O/include" -Iuser/film user/film/film.c -o build/ff/film.dbg \
    "$O/lib/libavformat.a" "$O/lib/libavcodec.a" "$O/lib/libswresample.a" "$O/lib/libx264.a" "$O/lib/libavutil.a" -Wl,--gc-sections
strip -o "$OUT.new" build/ff/film.dbg && mv -f "$OUT.new" "$OUT"
