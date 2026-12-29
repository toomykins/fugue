// Long Ogg Vorbis and MP3 files as Streams (see clip.h): decoded a little at a time while they play instead of whole into a
// float vector. One decoder per playing voice, over the file's shared bytes.
//
// A decoder is a PcmSource: it yields interleaved stereo float at the file's own rate and can restart from the beginning (a
// looping voice). ResampledStream adapts one to Stream::read(rate, frames, out), which asks for `frames` frames "at `rate` Hz":
// the mixer passes its own rate, scaled by the voice's pitch (Mixer::renderStream), so a file at 44.1 kHz in a 48 kHz mixer is
// resampled here (linear interpolation, as the mixer does for a PCM clip).
#pragma once
#include <algorithm>
#include <cstddef>
#include <memory>
#include <vector>
#include "audio/clip.h"

namespace fugue::audio {

class PcmSource {
public:
    virtual ~PcmSource() = default;
    int rate = 0;  // the file's sample rate
    // Up to `frames` interleaved stereo frames; 0 = the end of the file (or a decode error: the voice just ends).
    virtual size_t pull(float* out, size_t frames) = 0;
    // Back to the first frame; false when it cannot (the loop then ends the voice).
    virtual bool restart() = 0;
};

class ResampledStream : public Stream {
public:
    ResampledStream(std::unique_ptr<PcmSource> src, bool loop) : src_(std::move(src)), loop_(loop) {}

    size_t read(int rate, size_t frames, float* out) override {
        if (rate <= 0 || src_->rate <= 0) return 0;
        const double step = double(src_->rate) / double(rate);  // input frames consumed per output frame
        size_t done = 0;
        while (done < frames) {
            // Interpolation needs the frame at floor(pos) and the one after it.
            const size_t i = size_t(pos_);
            if (!fill(i + 2)) break;  // not even two frames left: the file is over
            const float f = float(pos_ - double(i));
            const float* a = &in_[i * 2];
            const float* b = a + 2;
            out[done * 2] = a[0] + (b[0] - a[0]) * f;
            out[done * 2 + 1] = a[1] + (b[1] - a[1]) * f;
            pos_ += step;
            done++;
        }
        // Drop what has been consumed so the buffer never grows past a read's worth.
        const size_t used = std::min(size_t(pos_), in_.size() / 2);
        if (used > 0) {
            in_.erase(in_.begin(), in_.begin() + long(used * 2));
            pos_ -= double(used);
        }
        return done;
    }

private:
    // Makes at least `want` frames available at in_, refilling from the source and restarting a looping one at its end.
    bool fill(size_t want) {
        while (in_.size() / 2 < want) {
            if (ended_) return false;
            const size_t have = in_.size() / 2;
            in_.resize((have + kPull) * 2);
            const size_t n = src_->pull(&in_[have * 2], kPull);
            in_.resize((have + n) * 2);
            if (n == 0) {
                if (loop_ && !restarted_ && src_->restart()) {
                    restarted_ = true;  // one restart that yields nothing is the end: an empty file must not spin
                    continue;
                }
                ended_ = true;
                return false;
            }
            restarted_ = false;
        }
        return true;
    }
    static constexpr size_t kPull = 2048;
    std::unique_ptr<PcmSource> src_;
    std::vector<float> in_;  // interleaved stereo at the file's rate; in_[pos_] is the next frame to produce
    double pos_ = 0;
    bool loop_, ended_ = false, restarted_ = false;
};

}  // namespace fugue::audio
