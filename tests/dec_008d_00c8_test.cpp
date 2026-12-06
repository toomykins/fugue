// s2c 0x008d (client.script) and 0x00c8 (world.icon_size). Bodies are stock DreamDaemon 516's, captured from contrast
// worlds: no script; an inline <STYLE>; a .dms file with a macro; icon_size 16, "32x48".
#include "tests/testmain.h"
#include <QtTest>
#include <bit>

#include "model/htmltext.h"
#include "model/world.h"
#include "net/bytes.h"
#include "proto/messages.h"

using namespace fugue;

namespace {
const char* kInline =
    "3c5354594c453e424f4459207b6261636b67726f756e643a20233130323033303b20636f6c6f723a20236666656564647d3c2f5354594c453e"
    "000a00";
const char* kDmsFile =
    "3c5354594c453e0a2e6e6f74696365207b636f6c6f723a20626c75657d0a3c2f5354594c453e0a6d6163726f0a094b2072657475726e202273"
    "6179206869220a0a00";
}  // namespace

class Dec008d00c8 : public QObject {
    Q_OBJECT
private slots:
    void scriptIsTheJoinedStrings() {
        QCOMPARE(proto::decodeClientScript(hexBytes("")).text, std::string());
        QCOMPARE(proto::decodeClientScript(hexBytes(kInline)).text,
                 std::string("<STYLE>BODY {background: #102030; color: #ffeedd}</STYLE>\n"));
        QCOMPARE(proto::decodeClientScript(hexBytes(kDmsFile)).text,
                 std::string("<STYLE>\n.notice {color: blue}\n</STYLE>\nmacro\n\tK return \"say hi\"\n\n"));
    }
    void styleSheetIsTheStyleBlocksOnly() {
        QCOMPARE(model::scriptStyleSheet(proto::decodeClientScript(hexBytes(kDmsFile)).text),
                 std::string("\n.notice {color: blue}\n"));
        QCOMPARE(model::scriptStyleSheet("<style>a{}</style>x<Style type=text/css>b{}</STYLE>"),
                 std::string("a{}\nb{}"));
        QCOMPARE(model::scriptStyleSheet("macro\n\tK return \"say\"\n"), std::string());
        QCOMPARE(model::scriptStyleSheet("<style>open{}"), std::string("open{}"));
        // Element names in any case, as in the DM reference's `BODY {...}`; the rest keeps its case.
        QCOMPARE(
            model::scriptStyleSheet("<STYLE>BODY {background: Black; FONT: Arial}\nSPAN.Big, P#Top A:Hover, "
                                    "TD[Class=X] {}/* KEEP */</STYLE>"),
            std::string("body {background: Black; FONT: Arial}\nspan.Big, p#Top a:Hover, td[Class=X] {}/* KEEP */"));
    }
    void iconSize() {
        auto sq = proto::decodeIconSize(hexBytes("100010000000"));
        QCOMPARE(int(sq.width), 16);
        QCOMPARE(int(sq.height), 16);
        auto tall = proto::decodeIconSize(hexBytes("200030000000"));
        QCOMPARE(int(tall.width), 32);
        QCOMPARE(int(tall.height), 48);
        QVERIFY_THROWS_EXCEPTION(std::exception, proto::decodeIconSize(hexBytes("2000")));
    }
    // DD's eye step_size is the mob's own (8 on a world with `mob/step_size = 8`), not world.icon_size.
    void iconSizeWinsOverStepSize() {
        model::Session s;
        s.ingest(S2C::ClientScript, hexBytes(kInline));
        QCOMPARE(model::iconSizeOf(s.world()), model::kDefaultIconSize);
        s.ingest(S2C::IconSize, hexBytes("200020000000"));
        model::World w = s.world();
        w.stepSizeBits = std::bit_cast<uint32_t>(8.0f);
        QCOMPARE(model::iconSizeOf(w), 32);
        w.iconWidth = 0;
        QCOMPARE(model::iconSizeOf(w), 8);
        QCOMPARE(s.world().clientScript, std::string("<STYLE>BODY {background: #102030; color: #ffeedd}</STYLE>\n"));
    }
};

FUGUE_TEST_APPLESS_MAIN(Dec008d00c8)
#include "dec_008d_00c8_test.moc"
