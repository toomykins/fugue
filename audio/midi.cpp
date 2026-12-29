// Standard MIDI Files are scores. Merge the tracks on the decoder thread and
// give each playing voice its own clock, controllers and synthesizer.
#include "audio/clip.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace fugue::audio {
namespace {

struct Reader {
    ByteSpan data;
    ByteSpan take(size_t n) {
        if (n > data.size()) throw "truncated data";
        auto bytes = data.first(n);
        data = data.subspan(n);
        return bytes;
    }
    uint8_t byte() { return take(1)[0]; }
    uint32_t number(int bytes) {
        uint32_t n = 0;
        for (auto v : take(bytes)) n = (n << 8) | v;
        return n;
    }
    uint32_t delta() {
        uint32_t n = 0;
        for (int i = 0; i < 4; ++i) {
            auto v = byte();
            n = (n << 7) | (v & 127);
            if (!(v & 128)) return n;
        }
        throw "invalid variable length";
    }
    Reader chunk(const char* type) {
        if (std::memcmp(take(4).data(), type, 4)) throw "unexpected chunk";
        return {take(number(4))};
    }
};

struct Event {
    double time;  // absolute ticks during parsing, seconds after merging
    uint32_t tempo = 0;
    uint8_t status = 0, key = 0, value = 0;
};
struct Score {
    std::vector<Event> events;
    double end = 0;
};

void track(Reader r, Score& score) {
    uint8_t running = 0;
    double ticks = 0;
    while (!r.data.empty()) {
        ticks += r.delta();
        if (score.events.size() >= 250000) throw "too many events";
        auto status = r.byte();
        if (status == 0xff) {
            const auto type = r.byte();
            Reader meta{r.take(r.delta())};
            if (type == 0x2f) break;
            if (type == 0x51) {
                if (meta.data.size() != 3) throw "invalid tempo";
                auto tempo = meta.number(3);
                if (!tempo) throw "zero tempo";
                score.events.push_back({ticks, tempo});
            }
        } else if (status == 0xf0 || status == 0xf7) {
            r.take(r.delta());  // never forward SysEx to a device
            running = 0;
        } else {
            if (status >= 0xf0) throw "invalid status";
            uint8_t key = status;
            if (status & 128) {
                running = status;
                key = r.byte();
            } else if (!running) {
                throw "missing running status";
            }
            uint8_t value = (running & 0xe0) == 0xc0 ? 0 : r.byte();
            if ((key | value) & 128) throw "invalid data byte";
            score.events.push_back({ticks, 0, running, key, value});
        }
    }
    score.end = std::max(score.end, ticks);
}

void parse(Reader r, Score& score, bool* unsupported) {
    if (r.data.size() > 16 * 1024 * 1024) throw "score too large";
    Reader header = r.chunk("MThd");
    auto format = header.number(2), tracks = header.number(2), division = header.number(2);
    if (format > 1 || (division & 0x8000)) {
        if (unsupported) *unsupported = true;
        throw "unsupported format or SMPTE timing";
    }
    if (!tracks || tracks > 256 || (!format && tracks != 1) || !division) throw "invalid header";
    for (unsigned i = 0; i < tracks; ++i) track(r.chunk("MTrk"), score);
    auto& events = score.events;
    std::stable_sort(events.begin(), events.end(), [](const Event& a, const Event& b) { return a.time < b.time; });
    double seconds = 0, tick = 0, step = 0.5 / division;
    for (size_t i = 0; i < events.size(); ++i) {
        auto& e = events[i];
        seconds += (e.time - tick) * step;
        tick = e.time;
        e.time = seconds;
        if (e.tempo) step = e.tempo / (1e6 * division);
        // Keep the work for one mixer block bounded, even with zero deltas.
        if (i >= 1024 && seconds - events[i - 1024].time < .01) throw "too many simultaneous events";
    }
    score.end = seconds + (score.end - tick) * step;
    if (score.end < .001 || score.end > 7200) throw "invalid duration";
}

// Relative harmonic strengths, attack time and natural decay per second.
// GM program families share a patch. Sustained instruments decay on note-off.
struct Patch {
    float second, third, fourth, fifth, attack, decay;
};
constexpr Patch patches[] = {
    {.48f, .23f, .10f, .06f, .003f, 2},   // piano
    {.05f, .14f, .44f, .05f, .002f, 3},   // mallets
    {.65f, .45f, .30f, .13f, .009f, 0},   // organ
    {.46f, .31f, .05f, .09f, .003f, 3},   // guitar
    {.28f, .12f, .04f, .02f, .004f, 2},   // bass
    {.72f, .58f, .36f, .29f, .036f, 0},   // bowed strings
    {.54f, .34f, .23f, .16f, .060f, 0},   // ensemble
    {.78f, .47f, .24f, .12f, .022f, 0},   // brass
    {.21f, .58f, .12f, .27f, .016f, 0},   // reeds
    {.13f, .06f, .02f, .01f, .020f, 0},   // pipe
    {0, .33f, 0, .20f, .004f, 0},         // lead
    {.40f, .18f, .08f, .04f, .110f, 0},   // pad
    {.14f, .09f, .33f, .25f, .035f, 1},   // effects
    {.55f, .41f, .17f, .26f, .002f, 4},   // ethnic
    {.33f, .10f, .30f, .18f, .001f, 9},   // percussion
    {.55f, .22f, .40f, .25f, .005f, 5},   // sound effects
};
struct Channel {
    int program = 0;
    float volume = 100.f / 127, expression = 1, pan = .5f, pitch = 1;
    bool sustain = false;
};
struct Note {
    int channel, key;
    float velocity;
    double hz;
    Patch patch;
    double phase = 0, age = 0;
    float level = 1;
    bool held = true, releasing = false;
};

// A short table avoids trigonometry per sample. Interpolate between entries.
struct Sine {
    std::array<float, 2049> table{};
    Sine() {
        for (size_t i = 0; i <= 2048; ++i) table[i] = float(std::sin(i * (6.283185307179586 / 2048)));
    }
    float operator()(double cycles) const {
        double x = (cycles - std::floor(cycles)) * 2048;
        auto i = size_t(x);
        return table[i] + float(x - i) * (table[i + 1] - table[i]);
    }
};
const Sine sine;

class MidiStream final : public Stream {
    std::shared_ptr<const Score> score_;
    bool loop_;
    size_t index_ = 0;
    double now_ = 0;
    std::array<Channel, 16> channels_{};
    std::vector<Note> notes_;
    uint32_t noise_ = 1;

    void dispatch(const Event& e) {
        int ch = e.status & 15;
        auto& c = channels_[ch];
        auto key = e.key;
        float value = e.value / 127.f;
        switch (e.status >> 4) {
        case 9:
            if (e.value) {
                if (notes_.size() == 48) notes_.erase(notes_.begin());
                auto patch = patches[ch == 9 ? 14 : c.program / 8];
                double hz = 440 * std::exp2((key - 69) / 12.);
                if (ch == 9) {
                    hz = key <= 36 ? 65 : 130 + (key - 37) * 12;
                    patch.decay = key == 42 ? 42.f : 14.f;
                }
                notes_.push_back({ch, key, value, hz, patch});
                break;
            }
            [[fallthrough]];  // zero velocity is a note-off
        case 8:
            for (auto& n : notes_)
                if (n.channel == ch && n.key == key && n.held) {
                    n.held = false;
                    n.releasing = !c.sustain;
                    break;
                }
            break;
        case 11:
            switch (key) {
            case 7: c.volume = value; break;
            case 10: c.pan = value; break;
            case 11: c.expression = value; break;
            case 64: c.sustain = e.value >= 64; break;
            case 120: std::erase_if(notes_, [ch](const Note& n) { return n.channel == ch; }); break;
            case 121: c = Channel{c.program}; break;
            case 123:
                for (auto& n : notes_)
                    if (n.channel == ch) n.held = false;
                break;
            }
            if (!c.sustain)
                for (auto& n : notes_)
                    if (n.channel == ch && !n.held) n.releasing = true;
            break;
        case 12: c.program = key; break;
        case 14: c.pitch = float(std::exp2(((e.value * 128 + key) - 8192) / (8192. * 6))); break;
        }
    }

    void mix(int rate, size_t count, float* out) {
        for (auto& n : notes_) {
            const auto& c = channels_[n.channel];
            const auto& p = n.patch;
            const double step = n.hz * c.pitch / rate;
            float gain = .24f * n.velocity * c.volume * c.expression;
            float left = gain * std::sqrt(1 - c.pan), right = gain * std::sqrt(c.pan);
            float decay = std::exp(-(n.releasing ? 42.f : p.decay) / rate);
            for (size_t i = 0; i < count; ++i) {
                double x = n.phase;
                float sample = sine(x);
                if (step < .25) sample += p.second * sine(2 * x);
                if (step < 1. / 6) sample += p.third * sine(3 * x);
                if (step < .125) sample += p.fourth * sine(4 * x);
                if (step < .10) sample += p.fifth * sine(5 * x);
                double speed = step;
                if (n.channel == 9) {
                    noise_ = noise_ * 1664525u + 1013904223u;
                    float hiss = float(noise_ >> 8) / 8388608.f - 1;
                    sample = n.key <= 36 ? sample + .12f * hiss : .23f * sample + 1.25f * hiss;
                    speed *= 1 + .6 * n.level;
                } else if (!p.decay) {
                    speed *= 1 + .003 * sine(n.age * 5.3) * std::min(1., n.age * 5);
                }
                sample *= n.level * float(std::min(1., n.age / p.attack));
                out[2 * i] += sample * left;
                out[2 * i + 1] += sample * right;
                n.phase += speed;
                n.age += 1. / rate;
                n.level *= decay;
            }
        }
        std::erase_if(notes_, [](const Note& n) { return n.level < .0001f; });
    }

public:
    MidiStream(std::shared_ptr<const Score> score, bool loop) : score_(std::move(score)), loop_(loop) {
        notes_.reserve(48);
    }
    size_t read(int rate, size_t frames, float* out) override {
        if (rate <= 0) return 0;
        size_t done = 0;
        while (done < frames) {
            while (index_ < score_->events.size() && score_->events[index_].time <= now_)
                dispatch(score_->events[index_++]);
            bool tail = now_ >= score_->end;
            if (tail && loop_) {
                now_ = 0;
                index_ = 0;
                channels_ = {};
                notes_.clear();
                noise_ = 1;
                continue;
            }
            // Some single-note files pad a fraction of a second of music
            // to 20 seconds. Don't hold a DM channel for the silent padding.
            if (!loop_ && index_ == score_->events.size() && notes_.empty()) break;
            if (tail)
                for (auto& n : notes_) n.releasing = true;
            double until = score_->end;
            if (tail) until += .24;
            else if (index_ < score_->events.size()) until = score_->events[index_].time;
            if (until <= now_) break;
            size_t count = std::min(frames - done, size_t(std::ceil((until - now_) * rate)));
            std::fill_n(out + 2 * done, 2 * count, 0.f);
            mix(rate, count, out + 2 * done);
            // Soft limit dense chords while leaving solo notes unchanged.
            for (size_t i = 2 * done; i < 2 * (done + count); ++i) {
                float excess = std::abs(out[i]) - .75f;
                if (excess > 0) out[i] = std::copysign(.75f + excess / (1 + 4 * excess), out[i]);
            }
            done += count;
            now_ += double(count) / rate;
        }
        return done;
    }
};
}  // namespace

std::shared_ptr<const Clip> decodeMidi(ByteSpan bytes, std::string* err, bool* unsupported) {
    if (unsupported) *unsupported = false;
    auto score = std::make_shared<Score>();
    try {
        parse({bytes}, *score, unsupported);
    } catch (const char* reason) {
        if (err) *err = std::string("midi: ") + reason;
        return nullptr;
    }
    auto clip = std::make_shared<Clip>();
    clip->format = "midi";
    clip->channels = 2;
    clip->sourceBytes = sizeof(Score) + score->events.capacity() * sizeof(Event);
    clip->open = [score](bool loop) { return std::make_unique<MidiStream>(score, loop); };
    return clip;
}
}  // namespace fugue::audio
