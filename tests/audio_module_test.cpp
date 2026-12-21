#include <QFile>
#include <QtTest>
#include <cmath>
#include <cstring>
#include "tests/testmain.h"
#include "audio/clip.h"

using namespace fugue::audio;
using fugue::ByteSpan;
using fugue::Bytes;

namespace {
Bytes readModule() {
    QFile f(QString::fromUtf8(FUGUE_TEST_DATA_DIR) + "/module/tone.mod");
    if (!f.open(QIODevice::ReadOnly)) return {};
    const QByteArray b = f.readAll();
    return Bytes(b.begin(), b.end());
}
ByteSpan span(const Bytes& b) { return ByteSpan(b.data(), b.size()); }
}  // namespace

class AudioModuleTest : public QObject {
    Q_OBJECT
private slots:
    void modulesAreFoundByTheirBytes() {
        const Bytes b = readModule();
        QVERIFY(!b.empty());
        QCOMPARE(sniff(span(b)), std::string("mod"));
    }
    void aModulePlaysAndEnds() {
        if (!moduleDecoder()) QSKIP("built without libopenmpt");
        const Bytes b = readModule();
        std::string err;
        bool unsupported = true;
        auto c = decode(span(b), &err, &unsupported);
        QVERIFY2(c, err.c_str());
        QVERIFY(!unsupported);
        QVERIFY(c->streamed());
        QCOMPARE(c->format, std::string("mod"));
        auto s = c->open(false);
        QVERIFY(s);
        const int rate = 48000;
        std::vector<float> all, buf(2 * 1000);
        for (;;) {
            const size_t n = s->read(rate, 1000, buf.data());
            all.insert(all.end(), buf.begin(), buf.begin() + long(n) * 2);
            if (n < 1000 || all.size() / 2 > size_t(rate) * 20) break;
        }
        const double secs = double(all.size() / 2) / rate;
        QVERIFY2(secs > 1.5 && secs < 3.0, qPrintable(QString::number(secs)));  // 16 rows of 0.12 s
        float peak = 0;
        for (size_t i = 2000; i < 20000; i++) peak = std::max(peak, std::abs(all[i * 2]));
        QVERIFY2(peak > 0.05f, "the module must sound");
    }
    void aLoopingModuleNeverEnds() {
        if (!moduleDecoder()) QSKIP("built without libopenmpt");
        const Bytes b = readModule();
        auto c = decode(span(b));
        QVERIFY(c && c->streamed());
        auto s = c->open(true);
        QVERIFY(s);
        std::vector<float> buf(2 * 1000);
        for (size_t got = 0; got < size_t(48000) * 8;) {  // four passes of the 1.9 s song
            const size_t n = s->read(48000, 1000, buf.data());
            QVERIFY2(n == 1000, "a looping module never returns short");
            got += n;
        }
    }
    void corruptModulesAreRefusedNotCrashed() {
        if (!moduleDecoder()) QSKIP("built without libopenmpt");
        const Bytes b = readModule();
        std::string err;
        // The tag at 0x438 identifies a module; garbage behind it must be refused by libopenmpt.
        Bytes junk(5000);
        for (size_t i = 0; i < junk.size(); i++) junk[i] = uint8_t(i * 2654435761u >> 11);
        std::memcpy(junk.data() + 0x438, "M.K.", 4);
        (void)decode(span(junk), &err);
        for (size_t n = 0; n < b.size(); n += 131) (void)decode(ByteSpan(b.data(), n), &err);
    }
};

FUGUE_TEST_GUILESS_MAIN(AudioModuleTest)
#include "audio_module_test.moc"
