// The one translation unit that compiles the vendored Ogg Vorbis decoder (audio/third_party/stb_vorbis.c, stb_vorbis
// v1.22 by Sean Barrett, public domain / MIT). It is vendored rather than linked: the client must build on a bare Linux
// box and cross-build for Windows. The .c file sits outside the module GLOB, so this TU is its only build.
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#pragma GCC diagnostic ignored "-Wunused-value"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wmisleading-indentation"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
// A frame puts up to 64 KB per channel on the stack, and a macOS thread has 512 KB.
#define STB_VORBIS_MAX_CHANNELS 6
#define STB_VORBIS_NO_STDIO
#ifndef __ANDROID__
#define STB_VORBIS_NO_PUSHDATA_API
#endif
// Android: the statically linked libopenmpt (packaging/android/vcpkg overlay) decodes Vorbis-compressed module samples with the
// push-data API of stb_vorbis and leaves those symbols undefined, so this one build of stb_vorbis provides both APIs.
#include "audio/third_party/stb_vorbis.c"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
