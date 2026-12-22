#include <QFile>
#include <QtTest>
#include <cmath>
#include "tests/testmain.h"
#include "audio/clip.h"

using namespace fugue::audio;
using fugue::ByteSpan;
using fugue::Bytes;

namespace {
Bytes readData(const char* name) {
    QFile f(QString::fromUtf8(FUGUE_TEST_DATA_DIR) + "/mp3/" + name);
    if (!f.open(QIODevice::ReadOnly)) return {};
    const QByteArray b = f.readAll();
    return Bytes(b.begin(), b.end());
}
ByteSpan span(const Bytes& b) { return ByteSpan(b.data(), b.size()); }

float peak(const Clip& c, size_t from, size_t to) {
    float p = 0;
    for (size_t i = from; i < to && i < c.frames(); i++) p = std::max(p, std::abs(c.samples[i * size_t(c.channels)]));
    return p;
}
// Rising zero crossings of the first channel in `count` frames from `from`.
int crossings(const Clip& c, size_t from, size_t count) {
    int n = 0;
    for (size_t i = from; i < from + count; i++)
        if (c.samples[(i - 1) * size_t(c.channels)] < 0.f && c.samples[i * size_t(c.channels)] >= 0.f) n++;
    return n;
}
}  // namespace

class AudioMp3Test : public QObject {
    Q_OBJECT
private slots:
    void stereoToneDecodes() {
        const Bytes b = readData("tone.mp3");
        QVERIFY(!b.empty());
        QCOMPARE(sniff(span(b)), std::string("mp3"));
        std::string err;
        bool unsupported = true;
        auto c = decode(span(b), &err, &unsupported);
        QVERIFY2(c, err.c_str());
        QVERIFY(!unsupported);
        QCOMPARE(c->format, std::string("mp3"));
        QCOMPARE(c->rate, 44100);
        QCOMPARE(c->channels, 2);
        QVERIFY(!c->streamed());
        // 0.5 s of tone plus the codec delay and the padding of the last 1152-sample frame.
        QVERIFY2(c->frames() >= 22050 && c->frames() <= 26500, qPrintable(QString::number(c->frames())));
        const float p = peak(*c, 4000, 20000);
        QVERIFY2(p > 0.35f && p < 0.7f, qPrintable(QString::number(p)));
        // 440 Hz: about 44 rising crossings in 0.1 s.
        const int n = crossings(*c, 5000, 4410);
        QVERIFY2(n >= 42 && n <= 46, qPrintable(QString::number(n)));
    }
    void monoLowRateToneDecodes() {
        const Bytes b = readData("tone_mono.mp3");
        std::string err;
        auto c = decode(span(b), &err);
        QVERIFY2(c, err.c_str());
        QCOMPARE(c->rate, 22050);
        QCOMPARE(c->channels, 1);
        QVERIFY2(c->frames() >= 11025 && c->frames() <= 13500, qPrintable(QString::number(c->frames())));
        QVERIFY(peak(*c, 3000, 9000) > 0.3f);
    }
    void anId3TagIsSkipped() {
        const Bytes plain = readData("tone.mp3"), tagged = readData("tone_id3.mp3");
        QVERIFY(tagged.size() > plain.size());
        std::string err;
        auto a = decode(span(plain), &err), b = decode(span(tagged), &err);
        QVERIFY2(a && b, err.c_str());
        QVERIFY2(a->samples == b->samples, "the tag must not change a sample");
    }
    // The sniffer takes a file by its frame header, not by any 0xff 0xe_ pair: AAC ADTS streams and reserved fields are not MP3.
    void sniffRefusesWhatIsNotMpegAudio() {
        const std::vector<Bytes> notMp3 = {
            {0xff, 0xf1, 0x50, 0x80, 0x02, 0x1f, 0xfc},  // AAC ADTS: layer 00
            {0xff, 0xfb, 0xf0, 0x00, 0x00, 0x00},        // bitrate index 1111 is reserved
            {0xff, 0xfb, 0x9c, 0x00, 0x00, 0x00},        // sample-rate index 11 is reserved
            {0xff, 0xe8, 0x90, 0x00, 0x00, 0x00},        // version 01
            {0xff, 0xfa},                                // too short for a frame header
        };
        for (const Bytes& b : notMp3) QVERIFY2(sniff(span(b)).empty(), qPrintable(QString::number(b[1], 16)));
        const Bytes ok = {0xff, 0xfb, 0x90, 0x00, 0, 0, 0, 0};  // MPEG-1 layer III, 128 kbit/s, 44.1 kHz
        QCOMPARE(sniff(span(ok)), std::string("mp3"));
        Bytes adts = notMp3[0];
        adts.resize(2000, 0x55);
        bool unsupported = false;
        QVERIFY(!decode(span(adts), nullptr, &unsupported));
        QVERIFY(unsupported);
    }
    void truncatedAndCorruptFilesAreRefusedOrCut() {
        const Bytes full = readData("tone.mp3");
        std::string err;
        auto whole = decode(span(full), &err);
        QVERIFY2(whole, err.c_str());
        Bytes half(full.begin(), full.begin() + long(full.size() / 2));
        auto part = decode(span(half), &err);
        QVERIFY2(part, err.c_str());
        QVERIFY(part->frames() > 2000 && part->frames() < whole->frames());
        // A corrupt file of a supported type is a failure, not "unsupported".
        bool unsupported = true;
        Bytes junk(20000);
        for (size_t i = 0; i < junk.size(); i++) junk[i] = uint8_t(i * 2654435761u >> 13);
        junk[0] = 0xff, junk[1] = 0xfb, junk[2] = 0x90, junk[3] = 0x64;
        QVERIFY(!decode(span(junk), &err, &unsupported));
        QVERIFY(!unsupported);
        // Any prefix, and a flipped byte every 64: never a crash.
        for (size_t n = 0; n < full.size(); n += 97) (void)decode(ByteSpan(full.data(), n), &err);
        Bytes flipped = full;
        for (size_t i = 200; i < flipped.size(); i += 64) flipped[i] ^= 0x5a;
        (void)decode(span(flipped), &err);
    }
    void anOversizedFileIsRefusedUnparsed() {
        Bytes huge(size_t(16 << 20) + 1, 0);
        huge[0] = 0xff, huge[1] = 0xfb, huge[2] = 0x90, huge[3] = 0x64;
        std::string err;
        bool unsupported = true;
        QVERIFY(!decode(span(huge), &err, &unsupported));
        QVERIFY2(err.find("too large") != std::string::npos, err.c_str());
        QVERIFY(!unsupported);
    }
};

FUGUE_TEST_GUILESS_MAIN(AudioMp3Test)
#include "audio_mp3_test.moc"
