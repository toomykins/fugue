#include <QFile>
#include <QtTest>
#include <algorithm>
#include <cmath>
#include "tests/testmain.h"
#include "audio/clip.h"
#include "audio/mixer.h"

using namespace fugue::audio;
using fugue::Bytes;
using fugue::ByteSpan;

namespace {
Bytes readData(const char* name) {
    QFile f(QString::fromUtf8(FUGUE_TEST_DATA_DIR) + "/" + name);
    if (!f.open(QIODevice::ReadOnly)) return {};
    const QByteArray b = f.readAll();
    return Bytes(b.begin(), b.end());
}
ByteSpan span(const Bytes& b) { return ByteSpan(b.data(), b.size()); }

std::vector<float> readAll(Stream& s, int rate) {
    std::vector<float> all, buf(2 * 1000);
    for (;;) {
        const size_t n = s.read(rate, 1000, buf.data());
        all.insert(all.end(), buf.begin(), buf.begin() + long(n) * 2);
        if (n < 1000) return all;
    }
}
// Rising zero crossings of the left channel of interleaved stereo.
int crossings(const std::vector<float>& v, size_t from, size_t to) {
    int n = 0;
    for (size_t i = std::max<size_t>(from, 1); i < to && i * 2 < v.size(); i++)
        if (v[(i - 1) * 2] < 0.f && v[i * 2] >= 0.f) n++;
    return n;
}
float peak(const std::vector<float>& v, int channel) {
    float p = 0;
    for (size_t i = 1000; i * 2 + 1 < v.size() - 2000; i++) p = std::max(p, std::abs(v[i * 2 + channel]));
    return p;
}
// Reads a stream to its end, one 1000-frame block at a time: the frames it gave, or -1 if it had not ended after maxBlocks.
long framesUntilItEnds(const Clip& clip, int maxBlocks) {
    auto s = clip.open(false);
    if (!s) return -1;
    std::vector<float> buf(2 * 1000);
    long frames = 0;
    for (int i = 0; i < maxBlocks; i++) {
        const size_t n = s->read(44100, 1000, buf.data());
        frames += long(n);
        if (n < 1000) return frames;
    }
    return -1;
}
}  // namespace

class AudioStreamTest : public QObject {
    Q_OBJECT
private slots:
    void cleanup() { setStreamThresholdForTests(0); }

    // A file longer than the threshold is not decoded: the clip keeps the file's bytes and a voice decodes through them.
    void aLongMp3IsStreamedWithoutLoadingItWhole() {
        const Bytes tone = readData("mp3/tone.mp3");
        QVERIFY(!tone.empty());
        Bytes song;  // 150 concatenated streams: about 80 s, 29 MB of float, past the default threshold
        for (int i = 0; i < 150; i++) song.insert(song.end(), tone.begin(), tone.end());
        std::string err;
        auto c = decode(span(song), &err);
        QVERIFY2(c, err.c_str());
        QVERIFY(c->streamed());
        QVERIFY(c->samples.empty());
        QCOMPARE(c->sourceBytes, song.size());
        QCOMPARE(c->format, std::string("mp3"));
        QCOMPARE(c->streamRate, 44100);
        auto s = c->open(false);
        QVERIFY(s);
        const std::vector<float> pcm = readAll(*s, 48000);  // the file is 44.1 kHz
        const double secs = double(pcm.size() / 2) / 48000;
        QVERIFY2(secs > 75 && secs < 90, qPrintable(QString::number(secs)));
        // 440 Hz after resampling: about 44 rising crossings in 0.1 s, early on and in the last copy.
        for (size_t from : {size_t(5000), pcm.size() / 2 - 60000}) {
            const int n = crossings(pcm, from, from + 4800);
            QVERIFY2(n >= 42 && n <= 46, qPrintable(QString::number(n)));
        }
        auto loop = c->open(true);
        std::vector<float> buf(2 * 1000);
        for (int i = 0; i < 4 * 90 * 48; i++)
            QVERIFY2(loop->read(48000, 1000, buf.data()) == 1000, "a looping stream never ends");
    }
    void aShortFileIsStillDecodedWhole() {
        QVERIFY(!decode(span(readData("mp3/tone.mp3")))->streamed());
        QVERIFY(!decode(span(readData("ogg/tone_stereo.ogg")))->streamed());
    }
    void aLongOggIsStreamedInStereoAndMono() {
        setStreamThresholdForTests(20000);
        std::string err;
        auto st = decode(span(readData("ogg/tone_stereo.ogg")), &err);
        QVERIFY2(st, err.c_str());
        QVERIFY(st->streamed() && st->samples.empty());
        QCOMPARE(st->format, std::string("ogg"));
        QCOMPARE(st->streamRate, 44100);
        const std::vector<float> a = readAll(*st->open(false), 44100);
        QVERIFY2(a.size() / 2 > 43000 && a.size() / 2 < 46000, qPrintable(QString::number(a.size() / 2)));
        QVERIFY2(std::abs(peak(a, 1) / peak(a, 0) - 0.5f) < 0.05f, "the right channel is half as loud");
        auto mono = decode(span(readData("ogg/tone_mono.ogg")), &err);
        QVERIFY2(mono && mono->streamed(), err.c_str());
        QCOMPARE(mono->streamRate, 22050);
        const std::vector<float> m = readAll(*mono->open(false), 22050);
        QVERIFY(m.size() / 2 > 21000 && m.size() / 2 < 23500);
        for (size_t i = 0; i < m.size(); i += 2) QCOMPARE(m[i], m[i + 1]);  // a mono file reaches both ears
        const int n = crossings(m, 2000, 2000 + 2205);
        QVERIFY2(n >= 31 && n <= 35, qPrintable(QString::number(n)));  // 330 Hz in 0.1 s
        auto loop = st->open(true);
        std::vector<float> buf(2 * 1000);
        for (int i = 0; i < 200; i++)
            QVERIFY2(loop->read(44100, 1000, buf.data()) == 1000, "a looping stream never ends");
    }
    // sound.frequency means the same for a stream as for the PCM clip of the same file: pitch and length.
    void frequencyIsTheSameAsForAPcmClip() {
        const Bytes ogg = readData("ogg/tone_stereo.ogg");
        auto pcm = decode(span(ogg));
        setStreamThresholdForTests(20000);
        auto stream = decode(span(ogg));
        QVERIFY(pcm && stream && !pcm->streamed() && stream->streamed());
        for (double freq : {0.0, 2.0, 0.5, 22050.0}) {
            std::vector<float> out[2];
            int i = 0;
            for (auto clip : {pcm, stream}) {
                Mixer mixer(48000);
                Cmd cmd;
                cmd.channel = 1;
                cmd.clip = clip;
                cmd.frequency = freq;
                mixer.apply(cmd);
                size_t frames = 0;
                std::vector<float> block(2 * 480);
                while (mixer.active() > 0 && frames < 48000 * 4) {
                    mixer.render(block.data(), 480);
                    out[i].insert(out[i].end(), block.begin(), block.end());
                    frames += 480;
                }
                i++;
            }
            const int a = crossings(out[0], 1000, 4000), b = crossings(out[1], 1000, 4000);
            QVERIFY2(std::abs(a - b) <= 1 && a > 5,
                     qPrintable(QString("freq %1: pcm %2, stream %3").arg(freq).arg(a).arg(b)));
            QVERIFY2(std::abs(double(out[0].size() / 2) - double(out[1].size() / 2)) <= 960,
                     qPrintable(QString("freq %1: pcm %2 frames, stream %3")
                                    .arg(freq)
                                    .arg(out[0].size() / 2)
                                    .arg(out[1].size() / 2)));
        }
    }
    // A voice over damaged data ends, with no more frames than the intact file gives, instead of looping or running on.
    void aDamagedLongMp3EndsWithinTheLengthOfTheIntactOne() {
        setStreamThresholdForTests(20000);
        const Bytes tone = readData("mp3/tone.mp3");
        Bytes intact;
        for (int i = 0; i < 10; i++) intact.insert(intact.end(), tone.begin(), tone.end());
        auto good = decode(span(intact));
        QVERIFY(good && good->streamed());
        const long whole = framesUntilItEnds(*good, 2000);
        QVERIFY2(whole > 200000, qPrintable(QString::number(whole)));

        Bytes flipped = intact;
        for (size_t i = 3000; i < flipped.size(); i += 2500) flipped[i] ^= 0xff;
        Bytes blanked = intact;
        std::fill(blanked.begin() + long(blanked.size() / 2), blanked.end(), uint8_t(0));
        for (const Bytes* damaged : {&flipped, &blanked}) {
            auto c = decode(span(*damaged));
            QVERIFY2(c && c->streamed(), "the first frames are intact, so the clip opens");
            const long frames = framesUntilItEnds(*c, 2000);
            QVERIFY2(frames >= 0, "the stream never ended");
            QVERIFY2(frames > 0 && frames <= whole, qPrintable(QString("%1 frames, intact %2").arg(frames).arg(whole)));
        }
    }
};

FUGUE_TEST_GUILESS_MAIN(AudioStreamTest)
#include "audio_stream_test.moc"
