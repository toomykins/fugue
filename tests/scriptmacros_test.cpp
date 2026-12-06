// client.script (S2C 0x008d) beyond its style sheet: the `macro` blocks (skin/scriptmacros.h), their place below the
// skin's and the player's macros, and the <tag> blocks DM Script sends to the terminal (model/htmltext.h).
#include <QtTest>
#include "tests/testmain.h"

#include "model/htmltext.h"
#include "skin/scriptmacros.h"
#include "skin/usermacros.h"

using namespace fugue;
using namespace fugue::skin;

namespace {
const MacroEntry* fired(const MacroSet* skin, const MacroSet& game, const MacroSet& global, const MacroSet& script,
                        const char* spec) {
    MacroKey k;
    bool rep = false;
    parseMacroName(spec, k, rep);
    return lookupLayered(skin, game, global, k, false, &script);
}
std::string commandOf(const MacroSet& s, const char* spec) {
    MacroKey k;
    bool rep = false;
    parseMacroName(spec, k, rep);
    const MacroEntry* e = s.lookup(k, rep);
    return e ? e->command : "<none>";
}
}  // namespace

class ScriptMacros : public QObject {
    Q_OBJECT
private slots:
    // The DM Reference's own example, and the 0x008d body stock DreamDaemon sent for a .dms file.
    void referenceExample() {
        MacroSet s = parseScriptMacros(
            "macro\n   ALT+I return \"inventory\"\n   ALT+SHIFT+I return \"inventory\\nequipment\" //multiple "
            "commands\n   ALT+s return \"say \\...\"             //command to be edited\n");
        QCOMPARE(int(s.entries.size()), 3);
        QCOMPARE(commandOf(s, "ALT+I"), std::string("inventory"));
        QCOMPARE(commandOf(s, "ALT+SHIFT+I"), std::string("inventory\nequipment"));
        QCOMPARE(commandOf(s, "ALT+S"), std::string("say ") + std::string(kScriptEditSuffix));
        MacroSet dms = parseScriptMacros("<STYLE>\n.notice {color: blue}\n</STYLE>\nmacro\n\tK return \"say hi\"\n\n");
        QCOMPARE(commandOf(dms, "K"), std::string("say hi"));
    }
    void bodiesAndOtherStatements() {
        MacroSet s = parseScriptMacros(
            "alias/say(msg as text)\n\treturn \"say [msg]\"\n"
            "macro\n\tF1\n\t\tset desc = \"help\"\n\t\treturn \"help\"\n\tF2 return look around\n\tF3\n\t\tset desc = "
            "\"x\"\n"
            "config\n\tF4 return \"no\"\n"
            "<b>macro\n\tF5 return \"in a tag\"</b>\n"
            "/* macro\n\tF6 return \"in a comment\" */\n");
        QCOMPARE(commandOf(s, "F1"), std::string("help"));
        QCOMPARE(commandOf(s, "F2"), std::string("look around"));
        QCOMPARE(commandOf(s, "F3"), std::string("<none>"));  // no return
        QCOMPARE(commandOf(s, "F4"), std::string("<none>"));  // not in a macro block
        QCOMPARE(commandOf(s, "F5"), std::string("<none>"));
        QCOMPARE(commandOf(s, "F6"), std::string("<none>"));
        QCOMPARE(commandOf(s, "SAY"), std::string("<none>"));
        QCOMPARE(int(s.entries.size()), 2);
    }
    void repAndUp() {
        MacroSet s = parseScriptMacros("macro\n\tNORTH+REP return \".north\"\n\tWEST+UP return \"stop\"\n");
        QCOMPARE(commandOf(s, "NORTH+REP"), std::string(".north"));
        QCOMPARE(commandOf(s, "WEST+UP"), std::string("stop"));
    }
    // A script never takes a key the skin binds (even disabled) or the player's lists bind.
    void lowestLayer() {
        MacroSet script = parseScriptMacros(
            "macro\n\tF1 return \"script-f1\"\n\tF2 return \"script-f2\"\n"
            "\tF3 return \"script-f3\"\n\tF4 return \"script-f4\"\n");
        MacroSet skin, game, global;
        QVERIFY(editUserMacro(skin, "", "F1", "skin-f1"));
        QVERIFY(editUserMacro(game, "", "F2", "game-f2"));
        QVERIFY(editUserMacro(global, "", "F3", "global-f3"));
        QCOMPARE(fired(&skin, game, global, script, "F1")->command, std::string("skin-f1"));
        QCOMPARE(fired(&skin, game, global, script, "F2")->command, std::string("game-f2"));
        QCOMPARE(fired(&skin, game, global, script, "F3")->command, std::string("global-f3"));
        QCOMPARE(fired(&skin, game, global, script, "F4")->command, std::string("script-f4"));
        skin.entries[0].disabled = true;
        QVERIFY(!fired(&skin, game, global, script, "F1"));
    }
    void terminalBlocks() {
        auto blocks = model::scriptTagBlocks("<STYLE>a{}</STYLE>\nmacro\n\tK return \"x\"\n<b>Welcome</B> <i>open");
        QCOMPARE(int(blocks.size()), 3);
        QCOMPARE(blocks[0].tag, std::string("style"));
        QCOMPARE(blocks[1].whole, std::string("<b>Welcome</B>"));
        QCOMPARE(blocks[2].whole, std::string("<i>open"));
        QCOMPARE(blocks[2].inner, std::string("open"));
        QCOMPARE(model::scriptStyleSheet(std::string("<style>") + std::string(400 * 1024, 'x') + "</style>").size(),
                 model::kMaxScriptStyleSheet);
    }
};

FUGUE_TEST_APPLESS_MAIN(ScriptMacros)
#include "scriptmacros_test.moc"
