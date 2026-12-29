// Damaged and hostile Ogg and MP3 files, decoded whole and streamed, then played through the mixer. Sound files come from
// the server, so none of them may crash, hang or take memory without bound.
#include <QFile>
#include <QtTest>
#include <algorithm>
#include <cstring>
#include <random>
#include "tests/testmain.h"
#include "audio/clip.h"
#include "audio/mixer.h"

using namespace fugue::audio;
using fugue::Bytes;
using fugue::ByteSpan;

namespace {
constexpr size_t kWhole = 0, kStreamed = 2000;  // the thresholds that pick a path for the small test files

Bytes readData(const char* name) {
    QFile f(QString::fromUtf8(FUGUE_TEST_DATA_DIR) + "/" + name);
    if (!f.open(QIODevice::ReadOnly)) return {};
    const QByteArray b = f.readAll();
    return Bytes(b.begin(), b.end());
}
void put32(Bytes& b, size_t at, uint32_t v) {
    for (int i = 0; i < 4; i++) b[at + size_t(i)] = uint8_t(v >> (8 * i));
}
size_t find(const Bytes& b, const char* what, size_t n) {
    return size_t(std::search(b.begin(), b.end(), what, what + n) - b.begin());
}
// Vorbis identification header: 1 "vorbis", version u32, channels u8, rate u32.
size_t identification(const Bytes& ogg) { return find(ogg, "\1vorbis", 7); }

std::shared_ptr<const Clip> decodeAt(const Bytes& b, size_t threshold) {
    setStreamThresholdForTests(threshold);
    return decode(ByteSpan(b.data(), b.size()));
}
// Plays a clip for at most `blocks` blocks: the blocks it lasted.
int play(const std::shared_ptr<const Clip>& clip, bool loop, double frequency, int blocks) {
    Mixer mixer(48000);
    Cmd cmd;
    cmd.channel = 1;
    cmd.clip = clip;
    cmd.repeat = loop;
    cmd.frequency = frequency;
    mixer.apply(cmd);
    std::vector<float> out(2 * 1024);
    int n = 0;
    while (n < blocks && mixer.active() > 0) mixer.render(out.data(), 1024), n++;
    return n;
}
void tryBothPaths(const Bytes& b) {
    for (size_t threshold : {kWhole, kStreamed})
        if (auto c = decodeAt(b, threshold)) {
            play(c, false, 0, 100);
            play(c, true, 1e9, 4);
        }
}
}  // namespace

class AudioDamagedTest : public QObject {
    Q_OBJECT
private slots:
    void cleanup() { setStreamThresholdForTests(0); }

    void truncatedFiles() {
        for (const char* name : {"ogg/tone_stereo.ogg", "ogg/tone_mono.ogg", "mp3/tone.mp3", "mp3/tone_id3.mp3"}) {
            const Bytes full = readData(name);
            QVERIFY2(!full.empty(), name);
            for (size_t n = 0; n < full.size(); n += 61) tryBothPaths(Bytes(full.begin(), full.begin() + long(n)));
        }
    }
    void randomDamage() {
        std::mt19937 rnd(1);
        for (const char* name : {"ogg/tone_stereo.ogg", "ogg/tone_mono.ogg", "mp3/tone.mp3", "mp3/tone_mono.mp3"}) {
            const Bytes full = readData(name);
            QVERIFY2(!full.empty(), name);
            for (int i = 0; i < 400; i++) {
                Bytes b = full;
                // Half of the files are damaged near the start only, where the headers are.
                const size_t reach = i % 2 ? b.size() : std::min<size_t>(b.size(), 300);
                for (unsigned k = 1 + rnd() % 8; k--;) b[rnd() % reach] = uint8_t(rnd());
                tryBothPaths(b);
            }
        }
    }
    void oggChannelCounts() {
        Bytes b = readData("ogg/tone_stereo.ogg");
        const size_t channels = identification(b) + 11;
        QVERIFY(channels < b.size());
        QCOMPARE(b[channels], uint8_t(2));
        for (int n : {0, 7, 16, 255}) {
            b[channels] = uint8_t(n);
            for (size_t threshold : {kWhole, kStreamed})
                QVERIFY2(!decodeAt(b, threshold), qPrintable(QString::number(n)));
        }
        for (int n : {1, 3, 6}) {
            b[channels] = uint8_t(n);
            tryBothPaths(b);
        }
    }
    void oggSampleRates() {
        Bytes b = readData("ogg/tone_stereo.ogg");
        const size_t rate = identification(b) + 12;
        QVERIFY(rate + 4 < b.size());
        for (uint32_t hz : {0u, 0x80000000u, 0xffffffffu}) {
            put32(b, rate, hz);
            for (size_t threshold : {kWhole, kStreamed})
                QVERIFY2(!decodeAt(b, threshold), qPrintable(QString::number(hz)));
        }
        // A voice reads the file at its rate: past the limit one block would decode millions of frames.
        for (uint32_t hz : {192001u, 5000000u, 0x7fffffffu}) {
            put32(b, rate, hz);
            QVERIFY2(!decodeAt(b, kStreamed), qPrintable(QString::number(hz)));
            if (auto c = decodeAt(b, kWhole)) play(c, true, 0, 50);
        }
        for (uint32_t hz : {1u, 192000u}) {
            put32(b, rate, hz);
            auto c = decodeAt(b, kStreamed);
            QVERIFY2(c && c->streamed(), qPrintable(QString::number(hz)));
            QCOMPARE(play(c, true, 0, 50), 50);
        }
    }
    // The last page claims 2^40 frames: the file is streamed, holds no more than itself, and ends where its data ends.
    void oggClaimingAHugeLength() {
        Bytes b = readData("ogg/tone_stereo.ogg");
        size_t page = 0;
        for (size_t i = 0; i + 27 < b.size(); i++)
            if (!std::memcmp(&b[i], "OggS", 4)) page = i;
        QVERIFY(page > 0);
        put32(b, page + 6, 0), put32(b, page + 10, 0x100);
        put32(b, page + 22, 0);
        uint32_t crc = 0;  // Ogg: polynomial 0x04c11db7, not reflected, over the page with a zero checksum
        for (size_t i = page; i < b.size(); i++) {
            crc ^= uint32_t(b[i]) << 24;
            for (int k = 0; k < 8; k++) crc = crc << 1 ^ (crc & 0x80000000u ? 0x04c11db7u : 0);
        }
        put32(b, page + 22, crc);
        auto c = decodeAt(b, kWhole);
        QVERIFY(c && c->streamed());
        QCOMPARE(c->sourceBytes, b.size());
        const int blocks = play(c, false, 0, 1000);
        QVERIFY2(blocks >= 45 && blocks <= 50, qPrintable(QString::number(blocks)));  // 1 s
        QCOMPARE(play(c, true, 0, 300), 300);
    }
    // Frames of another rate or channel count in the middle of a file.
    void mp3ChangingFormat() {
        const Bytes stereo = readData("mp3/tone.mp3"), mono = readData("mp3/tone_mono.mp3");
        QVERIFY(!stereo.empty() && !mono.empty());
        for (const auto& [a, b] : {std::pair(&stereo, &mono), std::pair(&mono, &stereo)}) {
            Bytes mixed;
            for (int i = 0; i < 4; i++) {
                mixed.insert(mixed.end(), a->begin(), a->end());
                mixed.insert(mixed.end(), b->begin(), b->end());
            }
            tryBothPaths(mixed);
        }
    }
    void mp3ClaimingAHugeTagOrLength() {
        const Bytes tone = readData("mp3/tone.mp3");
        Bytes tagged = readData("mp3/tone_id3.mp3");
        QVERIFY(tone.size() > 1000 && tagged.size() > 10);
        for (size_t i = 6; i < 10; i++) tagged[i] = 0x7f;  // an ID3 tag of 256 MB
        tryBothPaths(tagged);

        // A Xing frame (the info header after 32 bytes of side information) that counts 2^31-1 frames.
        Bytes lying(tone.begin(), tone.begin() + 417);
        std::fill(lying.begin() + 4, lying.end(), uint8_t(0));
        lying[2] = 0x90, lying[3] = 0x00;  // 128 kbit/s, 44.1 kHz, no padding, stereo: 417 bytes
        std::memcpy(&lying[36], "Xing\0\0\0\1\x7f\xff\xff\xff", 12);
        lying.insert(lying.end(), tone.begin(), tone.end());
        auto c = decodeAt(lying, kWhole);
        QVERIFY(c && c->streamed());
        QVERIFY(play(c, false, 0, 1000) < 50);  // half a second
        QCOMPARE(play(c, true, 0, 300), 300);
    }
};

FUGUE_TEST_GUILESS_MAIN(AudioDamagedTest)
#include "audio_damaged_test.moc"
