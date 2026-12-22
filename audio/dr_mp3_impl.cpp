// The one translation unit that compiles the vendored MP3 decoder (audio/third_party/dr_mp3.h, dr_mp3 v0.7.5 by David Reid,
// public domain / MIT-0, built on minimp3). It is vendored rather than linked for the same reason as stb_vorbis.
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
#define DR_MP3_IMPLEMENTATION
#define DR_MP3_NO_STDIO
#include "audio/third_party/dr_mp3.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
