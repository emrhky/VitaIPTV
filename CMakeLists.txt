cmake_minimum_required(VERSION 3.5)

if(NOT DEFINED CMAKE_TOOLCHAIN_FILE)
  if(DEFINED ENV{VITASDK})
    set(CMAKE_TOOLCHAIN_FILE "$ENV{VITASDK}/share/vita.toolchain.cmake" CACHE PATH "toolchain file")
  else()
    message(FATAL_ERROR "VITASDK environment variable is not set.")
  endif()
endif()

project(VitaIPTV C)
include("${VITASDK}/share/vita.cmake" REQUIRED)

set(VITA_APP_NAME "Vita IPTV")
set(VITA_TITLEID  "VIPTV0001")
# the version, in one place: the VPK's "00.70" and the app's "v0.7.0" (shown in About and in the log) both come from here
set(APP_VER_MAJOR 1)
set(APP_VER_MINOR 2)
set(APP_VER_PATCH 17)
# The VPK takes "XX.YY" (two digits each side): minor and patch share the two digits, so a patch above 9
# is written as 9 (0.2.10 -> "00.29"; 0.3.0 -> "00.30" is still higher).
if(APP_VER_PATCH GREATER 9)
  set(VITA_VER_PATCH 9)
else()
  set(VITA_VER_PATCH ${APP_VER_PATCH})
endif()
set(VITA_VERSION  "0${APP_VER_MAJOR}.${APP_VER_MINOR}${VITA_VER_PATCH}")

set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -Wl,-q -Wall -O2 -std=gnu99")
# VitaSDK since 08/2026 starts the data segment at the next 64 KiB boundary; when the code ends just below one,
# vita-elf-create has no room for its SCE data ("Cannot allocate ... segment 1 overlaps", 0.4.0). Leave room
# for it (older linkers ignore the symbol).
set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -Wl,--defsym=__sce_headroom=0x4000")

add_executable(${PROJECT_NAME}.elf
  src/main.c
  src/iptv.c
  src/applog.c
  src/tsdemux.c
  src/psdemux.c
  src/mkvdemux.c
  src/flvdemux.c
  src/probe.c
  src/tsplayer.c
  src/ui.c
  src/sharptext.c
  src/screens.c
  src/lang.c
  src/mpadec.c
  src/hls.c
  src/dash.c
  src/addr.c
  src/dlna.c
  src/hlsaes.c
  src/swvdec.c
  src/hevcdec.c
  src/hevcutil.c
  src/repeat.c
  src/avidemux.c
  src/pgs.c
  src/spsfix.c
  src/curlio.c
  src/vod.c
  src/fav.c
  src/epg.c
  src/a52dec.c
  src/audiofx.c
  src/aac51.c
  src/vsurr.c
  src/mylist.c
  src/listcache.c
  src/guide.c
  src/catchup.c
  src/poster.c
  src/avpref.c
  src/dl.c
  src/srt.c
  src/websrc.c
  src/jsweb.c
)
target_compile_definitions(${PROJECT_NAME}.elf PRIVATE "APP_VERSION=\"v${APP_VER_MAJOR}.${APP_VER_MINOR}.${APP_VER_PATCH}\"")
# 0.4.1: when this build was made (the log's second line says it, to tell builds apart while testing). Set when
# CMake runs: build in a fresh folder (rm -rf build) for a new time.
string(TIMESTAMP APP_BUILD_TIME "%Y-%m-%d %H:%M")
target_compile_definitions(${PROJECT_NAME}.elf PRIVATE "APP_BUILD=\"${APP_BUILD_TIME}\"")

# https:// with the app's own TLS: mbedTLS 3.6 (third_party/mbedtls, Apache-2.0) and a small HTTP client
# (src/curlio.c). The Vita's own TLS fails on most sites today; the SDK's libcurl does not link with its
# OpenSSL. -DVITAIPTV_HTTPS=OFF builds without it (https:// then uses the Vita's own TLS only).
option(VITAIPTV_HTTPS "https:// with the built-in mbedTLS" ON)
if(VITAIPTV_HTTPS)
  file(GLOB MBEDTLS_SRC ${CMAKE_CURRENT_SOURCE_DIR}/third_party/mbedtls/library/*.c)
  target_sources(${PROJECT_NAME}.elf PRIVATE ${MBEDTLS_SRC})
  target_include_directories(${PROJECT_NAME}.elf PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/mbedtls/include ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
  target_compile_definitions(${PROJECT_NAME}.elf PRIVATE HAVE_TLS "MBEDTLS_USER_CONFIG_FILE=\"mbedtls_user_config.h\"")
  target_compile_definitions(${PROJECT_NAME}.elf PRIVATE CIO_ZLIB)   # 1.2.5: lists asked for gzipped (zlib is linked below)
  message(STATUS "HTTPS: built-in mbedTLS")
endif()

# 1.2.7: web pages' own JavaScript (Settings, off by default): QuickJS (third_party/quickjs, MIT, unchanged sources;
# qjs_port.h goes before each) and src/jsweb.c. -DVITAIPTV_JS=OFF builds without it.
option(VITAIPTV_JS "JavaScript of web pages with QuickJS" ON)
set(QJS_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/quickjs)
if(VITAIPTV_JS AND EXISTS ${QJS_DIR}/quickjs.c)
  set(QJS_SRC ${QJS_DIR}/quickjs.c ${QJS_DIR}/libregexp.c ${QJS_DIR}/libunicode.c ${QJS_DIR}/dtoa.c)
  target_sources(${PROJECT_NAME}.elf PRIVATE ${QJS_SRC})
  set_source_files_properties(${QJS_SRC} PROPERTIES COMPILE_FLAGS "-std=gnu11 -w -D_GNU_SOURCE -include ${QJS_DIR}/qjs_port.h")
  set_source_files_properties(src/jsweb.c PROPERTIES COMPILE_FLAGS "-I${QJS_DIR}")
  target_compile_definitions(${PROJECT_NAME}.elf PRIVATE HAVE_JS)
  set(QJS_VPK_FILES FILE third_party/quickjs/LICENSE licenses/quickjs-LICENSE.txt)
  message(STATUS "Web pages' JavaScript: QuickJS")
endif()

# 1.2.4i: libjpeg-turbo with its NEON code (VitaSDK's package is built without it): tools/build_libjpeg_vita.sh into
# third_party/libjpeg-vita; it serves the posters and vita2d's JPEGs. Without it: the package's libjpeg, as before.
set(LIBJPEG_VITA ${CMAKE_CURRENT_SOURCE_DIR}/third_party/libjpeg-vita)
set(JPEG_LIB jpeg)
set(JPEG_VPK_FILES "")
if(EXISTS ${LIBJPEG_VITA}/lib/libjpeg.a AND EXISTS ${LIBJPEG_VITA}/include/jpeglib.h)
  target_include_directories(${PROJECT_NAME}.elf BEFORE PRIVATE ${LIBJPEG_VITA}/include)
  target_compile_definitions(${PROJECT_NAME}.elf PRIVATE JPEG_NEON)
  set(JPEG_LIB ${LIBJPEG_VITA}/lib/libjpeg.a)
  if(EXISTS ${LIBJPEG_VITA}/LICENSE.md)
    set(JPEG_VPK_FILES FILE third_party/libjpeg-vita/LICENSE.md licenses/libjpeg-turbo-LICENSE.txt)
  endif()
  message(STATUS "Posters: libjpeg-turbo with NEON from third_party/libjpeg-vita")
else()
  message(STATUS "Posters: VitaSDK's libjpeg (no NEON; tools/build_libjpeg_vita.sh makes them faster)")
endif()

# 0.5.0: AC-3 / E-AC-3 (Dolby Digital / Dolby Digital Plus) with FFmpeg's decoders, LGPL 2.1+. Built once with
# tools/build_ffmpeg_vita.sh into third_party/ffmpeg-vita; without it the app builds as before (no AC-3 sound).
set(FFMPEG_VITA ${CMAKE_CURRENT_SOURCE_DIR}/third_party/ffmpeg-vita)
set(A52_LIBS "")
set(A52_VPK_FILES "")
if(EXISTS ${FFMPEG_VITA}/lib/libavcodec.a AND EXISTS ${FFMPEG_VITA}/lib/libavutil.a)
  target_include_directories(${PROJECT_NAME}.elf BEFORE PRIVATE ${FFMPEG_VITA}/include)
  target_compile_definitions(${PROJECT_NAME}.elf PRIVATE HAVE_A52)
  set(A52_LIBS ${FFMPEG_VITA}/lib/libavcodec.a ${FFMPEG_VITA}/lib/libavutil.a)
  # 1.4.2: Opus / Vorbis (WebM, MKV); FFmpeg's opus decoder needs libswresample
  if(EXISTS ${FFMPEG_VITA}/lib/libswresample.a)
    set(A52_LIBS ${FFMPEG_VITA}/lib/libavcodec.a ${FFMPEG_VITA}/lib/libswresample.a ${FFMPEG_VITA}/lib/libavutil.a)
  endif()
  if(EXISTS ${FFMPEG_VITA}/COPYING.LGPLv2.1)
    set(A52_VPK_FILES FILE third_party/ffmpeg-vita/COPYING.LGPLv2.1 licenses/ffmpeg-COPYING.LGPLv2.1.txt)
  endif()
  message(STATUS "AC-3 / E-AC-3: FFmpeg from third_party/ffmpeg-vita")
  # 1.2.3: whether it was built with NEON code and threads (tools/build_ffmpeg_vita.sh); the app logs it
  set(FF_FLAGS "neon=0 threads=0 (built before 1.2.3)")
  if(EXISTS ${FFMPEG_VITA}/build_flags.txt)
    file(STRINGS ${FFMPEG_VITA}/build_flags.txt FF_FLAGS LIMIT_COUNT 1)
  endif()
  target_compile_definitions(${PROJECT_NAME}.elf PRIVATE "FFMPEG_BUILD_FLAGS=\"${FF_FLAGS}\"")
  message(STATUS "FFmpeg build: ${FF_FLAGS}")
  # 0.6.0: 5.1 / 7.1 AAC needs FFmpeg's aac decoder too (built by tools/build_ffmpeg_vita.sh since 0.6.0)
  file(STRINGS ${FFMPEG_VITA}/lib/libavcodec.a FF_AAC LIMIT_COUNT 1 REGEX "ff_aac_decoder")
  if(FF_AAC)
    message(STATUS "AAC 5.1 / 7.1: FFmpeg's AAC decoder is built in")
  else()
    message(WARNING "AAC 5.1 / 7.1: this FFmpeg has no AAC decoder (built before 0.6.0): run tools/build_ffmpeg_vita.sh again "
                    "(rm -rf third_party/ffmpeg-vita build-ffmpeg first). Without it such films play without sound.")
  endif()
  file(STRINGS ${FFMPEG_VITA}/lib/libavcodec.a FF_OPUS LIMIT_COUNT 1 REGEX "ff_opus_decoder")
  if(FF_OPUS)
    message(STATUS "Opus / Vorbis: FFmpeg's decoders are built in")
  else()
    message(WARNING "Opus / Vorbis: this FFmpeg has none (built before 1.4.2): such films play without sound")
  endif()
  file(STRINGS ${FFMPEG_VITA}/lib/libavcodec.a FF_DCA LIMIT_COUNT 1 REGEX "ff_dca_decoder")
  if(FF_DCA)
    message(STATUS "DTS: FFmpeg's decoder is built in")
  else()
    message(WARNING "DTS: this FFmpeg has none (built before 1.2.2): such films play without sound")
  endif()
  file(STRINGS ${FFMPEG_VITA}/lib/libavcodec.a FF_M2V LIMIT_COUNT 1 REGEX "ff_mpeg2video_decoder")
  if(FF_M2V)
    message(STATUS "MPEG-2 / MPEG-4 video: FFmpeg's decoders are built in")
  else()
    message(WARNING "MPEG-2 / MPEG-4 video: this FFmpeg has none (built before 1.2.2b): such videos do not play")
  endif()
  # 1.2.16: H.265: only with our patch (ff_hevc_tmvp is one of its switches)
  file(STRINGS ${FFMPEG_VITA}/lib/libavcodec.a FF_HEVC LIMIT_COUNT 1 REGEX "ff_hevc_tmvp")
  if(FF_HEVC)
    target_compile_definitions(${PROJECT_NAME}.elf PRIVATE HAVE_HEVC)
    message(STATUS "H.265 video: FFmpeg's decoder with the Vita patch is built in")
  else()
    message(WARNING "H.265 video: this FFmpeg has no patched decoder (built before 1.2.16): such videos do not play")
  endif()
  # 1.2.15: the sound transforms' unused tables (16 MB) are patched away; an FFmpeg with them: the app's heap stays at 96 MB
  file(STRINGS ${FFMPEG_VITA}/lib/libavutil.a FF_BIGTX LIMIT_COUNT 1 REGEX "ff_tx_tab_2097152")
  if(FF_BIGTX)
    target_compile_definitions(${PROJECT_NAME}.elf PRIVATE APP_HEAP_MB=96)
    message(WARNING "FFmpeg's sound tables: 16 MB of them are never used (built before 1.2.15): run tools/build_ffmpeg_vita.sh again "
                    "(rm -rf third_party/ffmpeg-vita build-ffmpeg first)")
  else()
    message(STATUS "FFmpeg's sound tables: small")
  endif()
else()
  message(STATUS "AC-3 / E-AC-3: not built in (run tools/build_ffmpeg_vita.sh)")
endif()

# Extra system stubs that vita2d needs (found automatically if present in the SDK)
file(GLOB EXTRA_STUBS
  "$ENV{VITASDK}/arm-vita-eabi/lib/libSceSharedFb*_stub.a"
  "$ENV{VITASDK}/arm-vita-eabi/lib/libSceAppMgr_stub.a"
  "$ENV{VITASDK}/arm-vita-eabi/lib/libSceIme_stub.a"
  "$ENV{VITASDK}/arm-vita-eabi/lib/libSceKernelModulemgr_stub.a")
message(STATUS "Extra stubs: ${EXTRA_STUBS}")

target_link_libraries(${PROJECT_NAME}.elf
  ${A52_LIBS}
  vita2d
  freetype png ${JPEG_LIB} z m pthread
  SceRtc_stub SceKernelDmacMgr_stub
  SceAudio_stub SceVideodec_stub SceCodecEngine_stub SceAudiodec_stub
  SceNet_stub SceNetCtl_stub SceHttp_stub SceSsl_stub
  SceCtrl_stub SceTouch_stub SceSysmodule_stub SceDisplay_stub SceGxm_stub SceCommonDialog_stub
  ScePgf_stub ScePvf_stub SceAppUtil_stub ScePower_stub SceAVConfig_stub SceRegistryMgr_stub
  ${EXTRA_STUBS}
)

vita_create_self(${PROJECT_NAME}.self ${PROJECT_NAME}.elf)
# 1.2.17: the same program once more, marked as needing extended permissions ("unsafe"): started in the first one's place when the
# user turns on "All folders" (src/app/access.c). Not with a second vita_create_self: it would make the same .velf target twice.
add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/full.bin
  COMMAND ${VITA_MAKE_FSELF} -c ${CMAKE_CURRENT_BINARY_DIR}/${PROJECT_NAME}.elf.velf ${CMAKE_CURRENT_BINARY_DIR}/full.bin
  DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/${PROJECT_NAME}.elf.velf
  COMMENT "Creating full.bin (extended permissions)" VERBATIM)
vita_create_vpk(${PROJECT_NAME}.vpk ${VITA_TITLEID} ${PROJECT_NAME}.self
  VERSION ${VITA_VERSION}
  NAME ${VITA_APP_NAME}
  FILE sce_sys/icon0.png sce_sys/icon0.png
  FILE sce_sys/livearea/contents/bg.png sce_sys/livearea/contents/bg.png
  FILE sce_sys/livearea/contents/startup.png sce_sys/livearea/contents/startup.png
  FILE sce_sys/livearea/contents/template.xml sce_sys/livearea/contents/template.xml
  FILE ${CMAKE_CURRENT_BINARY_DIR}/full.bin full.bin
  FILE resources/splash.png resources/splash.png
  FILE resources/waiting.png resources/waiting.png
  FILE LICENSE LICENSE.txt
  FILE THIRD_PARTY_NOTICES.md THIRD_PARTY_NOTICES.txt
  FILE third_party/mbedtls/LICENSE licenses/mbedtls-LICENSE.txt
  ${A52_VPK_FILES}
  ${JPEG_VPK_FILES}
  ${QJS_VPK_FILES}
)
