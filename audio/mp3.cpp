// MP3 through dr_mp3 (audio/third_party/dr_mp3.h), decoded whole like Ogg and WAV. The decoder is picked by the file's
// bytes (decode.cpp sniff), never its name: a world may ship MP3 data in a file called .ogg.
#include <algorithm>
#include "audio/clip.h"

#define DR_MP3_IMPLEMENTATION
#define DR_MP3_NO_STDIO
#include "audio/third_party/dr_mp3.h"

namespace fugue::audio {
namespace {
// A hostile file is refused before anything is parsed, and a decode is bounded by what the clip cache can hold.
constexpr size_t kMp3MaxFileBytes = size_t(16) << 20;
constexpr size_t kMp3MaxDecodedBytes = size_t(64) << 20;

std::shared_ptr<const Clip> refuse(std::string* err, std::string why) {
    if (err) *err = "mp3: " + std::move(why);
    return nullptr;
}
}  // namespace

std::shared_ptr<const Clip> decodeMp3(ByteSpan b, std::string* err) {
    if (b.size() > kMp3MaxFileBytes) return refuse(err, "file too large (" + std::to_string(b.size()) + " bytes)");
    drmp3 mp3;
    if (!drmp3_init_memory(&mp3, b.data(), b.size(), nullptr)) return refuse(err, "not a decodable MP3 stream");
    auto c = std::make_shared<Clip>();
    c->rate = int(mp3.sampleRate);
    c->channels = int(mp3.channels);
    c->format = "mp3";
    const bool usable = c->rate >= 8000 && c->rate <= 48000 && c->channels >= 1 && c->channels <= 2;
    // The length is read from the frame headers first, so a long file is refused before it is decoded.
    const size_t maxFrames = kMp3MaxDecodedBytes / (size_t(std::max(c->channels, 1)) * sizeof(float));
    const bool tooLong = usable && drmp3_get_pcm_frame_count(&mp3) > maxFrames;
    std::vector<float> buf(size_t(4096) * size_t(std::max(c->channels, 1)));
    while (usable && !tooLong) {
        const size_t n = size_t(drmp3_read_pcm_frames_f32(&mp3, 4096, buf.data()));
        if (n == 0) break;
        c->samples.insert(c->samples.end(), buf.begin(), buf.begin() + long(n) * c->channels);
        if (c->frames() > maxFrames) break;  // the headers lied about the length
    }
    drmp3_uninit(&mp3);
    if (!usable) return refuse(err, "unusable format (" + std::to_string(c->rate) + " Hz, " + std::to_string(c->channels) + " ch)");
    if (tooLong || c->frames() > maxFrames) return refuse(err, "too long to decode");
    if (c->samples.empty()) return refuse(err, "no audio frames decoded (corrupt or truncated)");
    return c;
}

}  // namespace fugue::audio
