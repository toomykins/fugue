// MP3 through dr_mp3 (audio/third_party/dr_mp3.h). The decoder is picked by the file's bytes (decode.cpp sniff), never its
// name: a world may ship MP3 data in a file called .ogg.
//
// A file that decodes to at most streamThresholdBytes() of float is decoded whole and cached like Ogg and WAV. A longer one
// is streamed (audio/pcmstream.h): the clip keeps the file bytes and each voice decodes its own way through them, so a
// 2.5 MB song costs 2.5 MB, not 100 MB of float.
#include <algorithm>
#include "audio/clip.h"
#include "audio/pcmstream.h"

#define DR_MP3_NO_STDIO  // as in dr_mp3_impl.cpp, which compiles the implementation
#include "audio/third_party/dr_mp3.h"

namespace fugue::audio {
namespace {
// A hostile file is refused before anything is parsed.
constexpr size_t kMp3MaxFileBytes = size_t(16) << 20;

std::shared_ptr<const Clip> refuse(std::string* err, std::string why) {
    if (err) *err = "mp3: " + std::move(why);
    return nullptr;
}

bool usableFormat(int rate, int channels) { return rate >= 8000 && rate <= 48000 && channels >= 1 && channels <= 2; }

// One dr_mp3 decoder over the shared file bytes, as a PcmSource: stereo float at the file's rate, restartable for a loop.
class Mp3Source : public PcmSource {
public:
    explicit Mp3Source(std::shared_ptr<const Bytes> data) : data_(std::move(data)), mp3_(new drmp3) {
        inited_ = ok_ = drmp3_init_memory(mp3_.get(), data_->data(), data_->size(), nullptr) == DRMP3_TRUE;
        if (ok_) {
            rate = int(mp3_->sampleRate);
            channels_ = int(mp3_->channels);
            ok_ = usableFormat(rate, channels_);
        }
    }
    ~Mp3Source() override {
        if (inited_) drmp3_uninit(mp3_.get());
    }
    bool ok() const { return ok_; }
    size_t pull(float* out, size_t frames) override {
        if (!ok_) return 0;
        const size_t n = size_t(drmp3_read_pcm_frames_f32(mp3_.get(), frames, out));
        if (channels_ == 2) return n;
        for (size_t i = n; i-- > 0;) out[i * 2] = out[i * 2 + 1] = out[i];  // mono: spread backwards in the same buffer
        return n;
    }
    bool restart() override { return ok_ && drmp3_seek_to_pcm_frame(mp3_.get(), 0) == DRMP3_TRUE; }

private:
    std::shared_ptr<const Bytes> data_;
    std::unique_ptr<drmp3> mp3_;  // large, and it keeps pointers into data_
    int channels_ = 0;
    bool ok_ = false;      // opened, and a format the mixer plays
    bool inited_ = false;  // drmp3_init_memory succeeded, so drmp3_uninit is owed
};
}  // namespace

std::shared_ptr<const Clip> decodeMp3(ByteSpan b, std::string* err) {
    if (b.size() > kMp3MaxFileBytes) return refuse(err, "file too large (" + std::to_string(b.size()) + " bytes)");
    // The length first, from a scan of the frame headers with no decoding. It also validates the stream.
    int rate = 0, channels = 0;
    drmp3_uint64 totalFrames = 0;
    {
        drmp3 mp3;
        if (!drmp3_init_memory(&mp3, b.data(), b.size(), nullptr)) return refuse(err, "not a decodable MP3 stream");
        rate = int(mp3.sampleRate);
        channels = int(mp3.channels);
        if (usableFormat(rate, channels)) totalFrames = drmp3_get_pcm_frame_count(&mp3);
        drmp3_uninit(&mp3);
    }
    if (!usableFormat(rate, channels))
        return refuse(err, "unusable format (" + std::to_string(rate) + " Hz, " + std::to_string(channels) + " ch)");
    if (totalFrames == 0) return refuse(err, "no audio frames decoded (corrupt or truncated)");

    auto c = std::make_shared<Clip>();
    c->format = "mp3";
    if (size_t(totalFrames) * size_t(channels) * sizeof(float) > streamThresholdBytes()) {
        auto data = std::make_shared<const Bytes>(b.begin(), b.end());
        c->streamRate = rate;
        c->channels = 2;
        c->sourceBytes = b.size();
        c->open = [data](bool loop) -> std::unique_ptr<Stream> {
            auto src = std::make_unique<Mp3Source>(data);
            if (!src->ok()) return nullptr;
            return std::make_unique<ResampledStream>(std::move(src), loop);
        };
        return c;
    }

    c->rate = rate;
    c->channels = channels;
    drmp3 mp3;
    if (!drmp3_init_memory(&mp3, b.data(), b.size(), nullptr)) return refuse(err, "not a decodable MP3 stream");
    std::vector<float> buf(size_t(4096) * size_t(channels));
    const size_t maxFrames = streamThresholdBytes() / (size_t(channels) * sizeof(float)) +
                             4096;  // the scan said less: a lying stream stops here
    while (c->frames() < maxFrames) {
        const size_t n = size_t(drmp3_read_pcm_frames_f32(&mp3, 4096, buf.data()));
        if (n == 0) break;
        c->samples.insert(c->samples.end(), buf.begin(), buf.begin() + long(n) * channels);
    }
    drmp3_uninit(&mp3);
    if (c->samples.empty()) return refuse(err, "no audio frames decoded (corrupt or truncated)");
    return c;
}

}  // namespace fugue::audio
