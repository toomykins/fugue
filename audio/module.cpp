// Tracker modules (MOD/S3M/XM/IT) through libopenmpt, as a Stream per voice rather than decoded PCM.
//
// Repeat: a looping module keeps its own order list (repeat count -1), so a song whose end jumps back to a later order
// loops there, not from the top. An un-looped one stops where libopenmpt detects the end. Frequency: a module has no
// native rate, so it renders at the mixer's rate divided by the step. That changes pitch and tempo together, as
// resampling a sample does.
#include "audio/clip.h"
#if FUGUE_HAVE_OPENMPT
#include <libopenmpt/libopenmpt.hpp>
#include <sstream>
#ifdef __ANDROID__
#include <cstdio>
#include "audio/note.h"
#endif
#endif

namespace fugue::audio {

#if FUGUE_HAVE_OPENMPT
namespace {
#ifdef __ANDROID__
constexpr size_t kModuleMaxBytes = size_t(8) << 20;  // vg's largest module is 636 KB
#endif
class ModuleStream : public Stream {
public:
    ModuleStream(const Bytes& b, bool loop, std::ostream& log) : m_(b.data(), b.data() + b.size(), log) {
        m_.set_repeat_count(loop ? -1 : 0);
    }
    size_t read(int rate, size_t frames, float* out) override { return m_.read_interleaved_stereo(rate, frames, out); }
#ifdef __ANDROID__
    openmpt::module& module() { return m_; }
#endif

private:
    openmpt::module m_;
};
}  // namespace

bool moduleDecoder() { return true; }

std::shared_ptr<const Clip> decodeModule(ByteSpan b, const std::string& kind, std::string* err, bool* unsupported) {
    if (unsupported) *unsupported = false;
#ifdef __ANDROID__
    if (b.size() > kModuleMaxBytes) {
        const std::string why = kind + ": file too large (" + std::to_string(b.size()) + " bytes)";
        noteLimited("module-error", "module: " + why, 5000);
        if (err) *err = why;
        return nullptr;
    }
#endif
    auto src = std::make_shared<const Bytes>(b.begin(), b.end());
    std::ostringstream log;  // libopenmpt's load warnings would otherwise go to std::clog on every play
    try {
        ModuleStream probe(*src, false, log);  // a file libopenmpt cannot load is refused here, not on every play
#ifdef __ANDROID__
        char line[256];
        std::snprintf(line, sizeof line, "module: %s loaded (%zu bytes, %d channels, %.0f s, \"%.40s\")", kind.c_str(), b.size(),
                      int(probe.module().get_num_channels()), probe.module().get_duration_seconds(),
                      probe.module().get_metadata("title").c_str());
        noteLimited("module-open", line, 2000);
#endif
    } catch (const std::exception& e) {
#ifdef __ANDROID__
        noteLimited("module-error", "module: " + kind + ": libopenmpt: " + e.what(), 5000);
#endif
        if (err) *err = kind + ": libopenmpt: " + e.what();
        return nullptr;
    }
    auto c = std::make_shared<Clip>();
    c->channels = 2;
    c->format = kind;
    c->sourceBytes = src->size();
    c->open = [src](bool loop) -> std::unique_ptr<Stream> {
        std::ostringstream quiet;
        try {
            return std::make_unique<ModuleStream>(*src, loop, quiet);
        } catch (const std::exception& e) {
#ifdef __ANDROID__
            noteLimited("module-error", std::string("module: could not start a voice: ") + e.what(), 5000);
#else
            (void)e;
#endif
            return nullptr;
        }
    };
    return c;
}
#else
bool moduleDecoder() { return false; }

std::shared_ptr<const Clip> decodeModule(ByteSpan, const std::string& kind, std::string* err, bool* unsupported) {
    if (err) *err = kind + " (built without libopenmpt)";
    if (unsupported) *unsupported = true;
    return nullptr;
}
#endif

}  // namespace fugue::audio
