// pager_accounts: the state of each account, which one a server uses, and signing in and out from the command line.
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>
#include "pager/accountcli.h"
#include "pager/accounts.h"
#include "pager/cache.h"
#include "pager/launch.h"
#include "pager/model.h"
#include "pager/opendream.h"
#include "platform/file.h"
#include "tests/privatefile.h"
#include "tests/testmain.h"

using namespace fugue;
using namespace fugue::pager;

namespace {
#ifdef WIN32
const char* const kHelper = "bin/helper.exe";  // the ending makes it a program there
#else
const char* const kHelper = "bin/helper";
#endif
const char* const kSecretVars[] = {"FUGUE_BYOND_PASSWORD", "FUGUE_SS14_PASSWORD", "FUGUE_SS14_CODE",
                                   "ROBUST_AUTH_TOKEN"};
std::string day(int fromNow) {
    account::Timestamp t = account::Timestamp::now();
    t.sec += fromNow * 86400;
    return account::formatRfc3339(t);
}
std::string ss14File(const std::string& end) {
    return "http://127.0.0.1:1/\nSomeone\n8f2c1f8e\n" + end + "\ntok-5c1e\n";
}
Prompt answers(QStringList lines) {
    return [lines](const std::string&) mutable {
        return lines.isEmpty() ? std::string() : lines.takeFirst().toStdString();
    };
}
}  // namespace

class PagerAccounts : public QObject {
    Q_OBJECT
    std::unique_ptr<QTemporaryDir> home_;
    std::string helper_;
    const AccountType& byond_ = accountType(AccountKind::Byond);
    const AccountType& ss14_ = accountType(AccountKind::Ss14);

    QString at(const QString& rel) const { return home_->path() + "/" + rel; }
    void put(const QString& rel, const QByteArray& text) {
        QDir().mkpath(QFileInfo(at(rel)).path());
        QFile f(at(rel));
        QVERIFY(f.open(QIODevice::WriteOnly));
        QCOMPARE(f.write(text), text.size());
    }
    QByteArray get(const QString& rel) const {
        QFile f(at(rel));
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
    }
    void program(const QString& rel, const QByteArray& script) {
        put(rel, "#!/bin/sh\n" + script);
        QCOMPARE(platform::chmod(at(rel).toUtf8().constData(), 0755), 0);
    }

    // The OpenDream program: named to the pager, and started with or without the word `opendream` in front.
    void helperProgram(const QByteArray& script) {
        program(kHelper, "[ \"$1\" = opendream ] && shift\n" + script);
        qputenv("FUGUE_OPENDREAM", at(kHelper).toUtf8());
    }

private slots:
    void init() {
        home_ = std::make_unique<QTemporaryDir>();
        QVERIFY(home_->isValid());
        qputenv("HOME", home_->path().toUtf8());
        for (auto v : {"FUGUE_PAGER_CONFIG", "FUGUE_CLIENT", "FUGUE_OPENDREAM", "FUGUE_IDENTITY", "FUGUE_KEYTXT",
                       "FUGUE_BYOND_SID", "XDG_STATE_HOME"})
            qunsetenv(v);
        for (auto v : kSecretVars) qunsetenv(v);
        qputenv("FUGUE_SS14_AUTH", "http://127.0.0.1:1/");
        program("bin/game", "exit 0\n");
        qputenv("FUGUE_CLIENT", at("bin/game").toUtf8());
        helper_ = at(kHelper).toStdString();
    }

    void theServerDecides() {
        QCOMPARE(accountFor("127.0.0.1:7777"), AccountKind::Byond);
        QCOMPARE(accountFor("byond://ss14.example:1"), AccountKind::Byond);
        QCOMPARE(accountFor("ss14://h:1212"), AccountKind::Ss14);
        QCOMPARE(accountFor("SS14S://h/x"), AccountKind::Ss14);
        for (const AccountType* t : accountTypes()) QCOMPARE(&accountType(t->kind), t);
    }

    // Every state of one account beside every state of the other.
    void statesAreIndependent() {
        using S = AccountState;
        const std::string half = ss14File(day(9)).substr(0, 40);
        struct {
            std::optional<std::string> file;
            S alone, withMarker;
        } const ss14[] = {
            {std::nullopt, S::None, S::Guest},
            {ss14File(day(9)), S::SignedIn, S::SignedIn},
            {ss14File(day(-1)), S::Ended, S::Guest},
            {half, S::None, S::Guest},
            {ss14File("soon"), S::SignedIn, S::SignedIn},
        };
        struct {
            std::string account;
            bool identity;
            S alone, withMarker;
        } const byond[] = {
            {"", false, S::None, S::Guest},
            {"", true, S::None, S::Guest},
            {"Some Key", true, S::SignedIn, S::SignedIn},
            {"Some Key", false, S::Ended, S::Ended},
        };
        for (const auto& s : ss14)
            for (const auto& b : byond)
                for (int markers = 0; markers < 4; markers++) {
                    init();
                    if (s.file) put(".fugue/opendream/ss14-account", QByteArray::fromStdString(*s.file));
                    if (b.identity) QVERIFY(account::saveAccount("Some Key", {Bytes(21, 1), 1, 2}));
                    if (markers & 1) QVERIFY(rememberGuest(true, nullptr, AccountKind::Ss14));
                    if (markers & 2) QVERIFY(rememberGuest(true, nullptr, AccountKind::Byond));
                    account::Config cfg;
                    cfg.account = b.account;
                    const AccountStatus is = ss14_.status(cfg), other = byond_.status(cfg);
                    QCOMPARE(is.state, markers & 1 ? s.withMarker : s.alone);
                    QCOMPARE(other.state, markers & 2 ? b.withMarker : b.alone);
                    const bool named = is.state == S::SignedIn || is.state == S::Ended;
                    QCOMPARE(is.name, std::string(named ? "Someone" : ""));
                    QCOMPARE(other.name, b.account);
                }
    }

    void anEndedAccountStopsTheJoin() {
        helperProgram("exit 0\n");
        account::Config cfg;
        account::Server od;
        od.addr = "ss14://h:1212";
        QVERIFY(!blocker(check(cfg), od));  // nobody signed in: a guest
        put(".fugue/opendream/ss14-account", QByteArray::fromStdString(ss14File(day(-1))));
        const auto why = blocker(check(cfg), od), plain = plainBlocker(check(cfg), od);
        QVERIFY(why && why->find("sign in again") != std::string::npos);
        QVERIFY(windowWording(*why).find("fugue-qt pager") == std::string::npos);
        QVERIFY(plain && plain->find("Sign in again") != std::string::npos);
        qputenv("ROBUST_AUTH_TOKEN", "x");  // another launcher's sign-in is used instead
        QVERIFY(!blocker(check(cfg), od));
        qunsetenv("ROBUST_AUTH_TOKEN");
        put(".fugue/opendream/ss14-account", QByteArray::fromStdString(ss14File(day(3))));
        QVERIFY(!blocker(check(cfg), od));
    }

    void theListNamesTheAccountOnlyWithTheProgram() {
        account::Config cfg;
        put(".fugue/opendream/ss14-account", QByteArray::fromStdString(ss14File("2999-01-31T00:00:00+00:00")));
        QCOMPARE(check(cfg).of(AccountKind::Ss14), nullptr);
        const std::string without = renderList(cfg, check(cfg));
        QVERIFY(without.find("ss14") == std::string::npos && without.find("Someone") == std::string::npos);
        helperProgram("exit 0\n");
        std::string with = renderList(cfg, check(cfg));
        const std::string line = "ss14:     Someone, signed in until 2999-01-31\n";
        const size_t from = with.find(line + "servers:\n");
        QVERIFY2(from != std::string::npos, with.c_str());
        QCOMPARE(with.erase(from, line.size()), without);
        put(".fugue/opendream/ss14-account", QByteArray::fromStdString(ss14File("2020-01-31T00:00:00+00:00")));
        QVERIFY(renderList(cfg, check(cfg)).find("ss14:     Someone, the sign-in has ended on 2020-01-31\n") !=
                std::string::npos);
    }

    void playingAsAGuest() {
        account::Config cfg;
        cfg.account = "Some Key";
        std::string err;
        put(".fugue/opendream/ss14-account", QByteArray::fromStdString(ss14File(day(9))));
        QVERIFY(!ss14_.playAsGuest(cfg, &err));  // the join would use the account all the same
        QVERIFY(!err.empty());
        QVERIFY(QFile::exists(at(".fugue/opendream/ss14-account")));
        put(".fugue/opendream/ss14-account", QByteArray::fromStdString(ss14File(day(-9))));
        QVERIFY(ss14_.playAsGuest(cfg, &err));
        QVERIFY(!QFile::exists(at(".fugue/opendream/ss14-account")));
        QVERIFY(isPrivateFile(guestChoicePath(AccountKind::Ss14)));
        QCOMPARE(ss14_.status(cfg).state, AccountState::Guest);
        QCOMPARE(cfg.account, std::string("Some Key"));
        QVERIFY(!guestRemembered());
        QVERIFY(byond_.playAsGuest(cfg, &err));
        QVERIFY(cfg.account.empty() && guestRemembered());
        // Clear cache forgets both.
        const std::string text = describeClearCache(planClearCache());
        QVERIFY(text.find("choice for Space Station 14") != std::string::npos);
        clearCache();
        QVERIFY(!guestRemembered() && !guestRemembered(AccountKind::Ss14));
    }

    // BYOND: only the choice of account goes. The identity, SS14's sign-in and every setting stay.
    void logoutOfByond() {
        QVERIFY(account::saveAccount("Some Key", {Bytes(21, 1), 1, 2}));
        QVERIFY(rememberGuest(true));
        QVERIFY(rememberGuest(true, nullptr, AccountKind::Ss14));
        const QByteArray token = QByteArray::fromStdString(ss14File(day(9)));
        put(".fugue/opendream/ss14-account", token);
        put(".fugue/pager.json",
            R"({"account":"Some Key","colour":"red","servers":[{"addr":"h:1","name":"n","x":7}]})");
        const QByteArray identity = get(".fugue/identity-somekey");
        QCOMPARE(runAccountCommand({AccountKind::Byond, true, "Another", {}}, *account::loadConfig(), answers({})), 1);
        QCOMPARE(account::loadConfig()->account, std::string("Some Key"));
        QCOMPARE(runAccountCommand({AccountKind::Byond, true, "SOMEKEY", {}}, *account::loadConfig(), answers({})), 0);
        const account::Config after = *account::loadConfig();
        QVERIFY(after.account.empty());
        QCOMPARE(after.extra.value("colour").toString(), QString("red"));
        QCOMPARE(after.servers.at(0).extra.value("x").toInt(), 7);
        QVERIFY(!guestRemembered() && guestRemembered(AccountKind::Ss14));
        QVERIFY(!identity.isEmpty());
        QCOMPARE(get(".fugue/identity-somekey"), identity);
        QCOMPARE(get(".fugue/opendream/ss14-account"), token);
    }

    void loginNeedsANameAndTheProgram() {
        const account::Config cfg;
        QCOMPARE(runAccountCommand({AccountKind::Byond, false, "", {}}, cfg, answers({"pw"})), 1);
        QCOMPARE(runAccountCommand({AccountKind::Ss14, false, "Someone", {}}, cfg, answers({"pw"})), 1);
        QVERIFY(!QFile::exists(at(".fugue/pager.json")));
    }

    void theProgramAndItsWord() {
        using Words = std::vector<std::string>;
        QCOMPARE(openDreamProgram({"/x/helper", "--join", "ss14://h:1", "--", "game"}), Words({"/x/helper"}));
        QCOMPARE(openDreamProgram({"/x/fugue-qt", "opendream", "--join", "ss14://h:1", "--", "game", "--join"}),
                 Words({"/x/fugue-qt", "opendream"}));
    }

    // A sign-in left behind by a Fugue that had the program can still be removed.
    void logoutWithoutTheProgram() {
        put(".fugue/opendream/ss14-account", QByteArray::fromStdString(ss14File(day(9))));
        QCOMPARE(runAccountCommand({AccountKind::Ss14, true, "", {}}, {}, answers({})), 1);
        QVERIFY(!QFile::exists(at(".fugue/opendream/ss14-account")));
        QCOMPARE(runAccountCommand({AccountKind::Ss14, true, "", {}}, {}, answers({})), 0);
        // One that has ended needs nobody to be told, also when a guest choice hides it.
        for (bool guest : {false, true}) {
            QVERIFY(rememberGuest(guest, nullptr, AccountKind::Ss14));
            put(".fugue/opendream/ss14-account", QByteArray::fromStdString(ss14File(day(-9))));
            QCOMPARE(runAccountCommand({AccountKind::Ss14, true, "", {}}, {}, answers({})), 0);
            QVERIFY(!QFile::exists(at(".fugue/opendream/ss14-account")));
        }
    }

#ifndef WIN32
    // The exit code alone says that a code is asked for, and why.
    void theExitCodeAsksForTheCode_data() {
        QTest::addColumn<int>("exit");
        QTest::addColumn<QString>("code");
        QTest::addColumn<bool>("asks");
        QTest::addColumn<QString>("error");
        const QString none = "This account needs a two-factor code.",
                      wrong = "That two-factor code is wrong or too old.", other = "2-factor TfaRequired.";
        QTest::newRow("needed") << 11 << "" << true << none;
        QTest::newRow("needed, though one was sent") << 11 << "1" << true << none;
        QTest::newRow("wrong") << 12 << "1" << true << wrong;
        QTest::newRow("another failure") << 1 << "" << false << other;
        QTest::newRow("another failure with a code") << 1 << "1" << false << other;
        QTest::newRow("no answer to a sign-in") << 10 << "" << false << other;
        QTest::newRow("nor this") << 13 << "" << false << other;
    }
    void theExitCodeAsksForTheCode() {
        QFETCH(int, exit);
        QFETCH(QString, code);
        helperProgram("echo 'fugue_opendream: 2-factor TfaRequired'; exit " + QByteArray::number(exit) + "\n");
        const AccountResult r = ss14_.signIn({{}, {}, helper_}, "Someone", "pw", code.toStdString());
        QVERIFY(!r.ok);
        QTEST(r.needsCode, "asks");
        QTEST(QString::fromStdString(r.error), "error");
    }

    void loginAsksForTheCodeOnlyWhenNeeded() {
        // Password "pw"; the account "careful" needs the code 123456.
        helperProgram(
            "read pw; read code\necho \"$*\" >> \"$HOME/args\"\nenv >> \"$HOME/env\"\n"
            "case \"$*\" in *careful*) case \"$*:$code\" in *'--code -'*:123456) ;; *--code*) exit 12;; *) exit 11;; "
            "esac;; esac\n"
            "[ \"$pw\" = pw ] || { echo 'fugue_opendream: Invalid login credentials'; exit 1; }\n"
            "mkdir -p \"$3\"\nprintf 's\\n%s\\nid\\n2999-01-01T00:00:00Z\\ntoken\\n' \"$5\" > \"$3/ss14-account\"\n");
        QVERIFY(rememberGuest(true, nullptr, AccountKind::Ss14));
        AccountCommand c{AccountKind::Ss14, false, "Someone", {.keytxt = {}, .hubAddr = {}, .helper = helper_ }};
        int asked = 0;
        const Prompt wrong = [&](const std::string&) { return asked++, "no"; };
        QCOMPARE(runAccountCommand(c, {}, wrong), 1);
        QCOMPARE(asked, 1);
        QCOMPARE(runAccountCommand(c, {}, answers({""})), 1);
        QCOMPARE(get("args").count('\n'), 1);  // no password: the service is not asked
        QVERIFY(guestRemembered(AccountKind::Ss14));
        const Prompt right = [&](const std::string&) { return asked++, "pw"; };
        QCOMPARE(runAccountCommand(c, {}, right), 0);
        QCOMPARE(asked, 2);
        QCOMPARE(ss14AccountName(), std::string("Someone"));
        QVERIFY(!guestRemembered(AccountKind::Ss14));

        c.account = "careful";
        QCOMPARE(runAccountCommand(c, {}, answers({"pw", "000000"})), 1);
        QCOMPARE(runAccountCommand(c, {}, answers({"pw", ""})), 1);
        QCOMPARE(ss14AccountName(), std::string("Someone"));
        QCOMPARE(runAccountCommand(c, {}, answers({"pw", "123 456"})), 0);
        QCOMPARE(ss14AccountName(), std::string("careful"));
        qputenv("FUGUE_SS14_PASSWORD", "pw");
        qputenv("FUGUE_SS14_CODE", "123456");
        asked = 0;
        QCOMPARE(runAccountCommand(c, {}, right), 0);
        QCOMPARE(asked, 0);
        const QByteArray args =
            get("args").replace(home_->path().toUtf8(), "");  // its name can have any of these in it
        QVERIFY(!args.contains("pw") && !args.contains("123") && !args.contains("000"));
        QVERIFY(get("env").contains("HOME=") && !get("env").contains("FUGUE_SS14_PASSWORD") &&
                !get("env").contains("FUGUE_SS14_CODE"));
        QVERIFY(!QFile::exists(at(".fugue/pager.json")));  // that file is BYOND's
    }

    // What a game and the OpenDream program get to see, in their arguments and their environment.
    void eachServerSeesItsOwnAccountOnly() {
        for (auto v : kSecretVars) qputenv(v, "MARKER");
        qputenv("ROBUST_AUTH_USERID", "MARKER");
        program("bin/game", "echo \"$*\" > \"$HOME/game\"\nenv >> \"$HOME/game\"\n");
        helperProgram("echo \"$*\" > \"$HOME/helper\"\nenv >> \"$HOME/helper\"\n");
        QVERIFY(account::saveAccount("Some Key", {Bytes(21, 1), 1, 2}));
        const std::string identity = account::identityPath("Some Key");
        qputenv("FUGUE_IDENTITY", QByteArray::fromStdString(identity));
        put(".fugue/opendream/ss14-account", QByteArray::fromStdString(ss14File(day(9))));
        account::Config cfg;
        cfg.account = "Some Key";
        FILE* log = std::fopen(at("log").toUtf8().constData(), "w");
        for (const char* addr : {"127.0.0.1:7777", "ss14://127.0.0.1:1212"}) {
            account::Server srv;
            srv.addr = addr;
            std::vector<std::string> argv;
            std::string err;
            QVERIFY(buildCommand(cfg, srv, at("bin/fugue-qt").toStdString(), {}, &argv, &err));
            QCOMPARE(runHeadless(argv, log, accountFor(addr)), 0);
        }
        std::fclose(log);
        const QByteArray game = get("game"), helper = get("helper");
        QVERIFY(game.contains("--account Some Key") && game.contains("FUGUE_IDENTITY="));
        QVERIFY(!game.contains("MARKER") && !game.contains("Someone") && !game.contains("tok-5c1e"));
        QVERIFY(helper.contains("--join ss14://127.0.0.1:1212") && helper.contains("ROBUST_AUTH_TOKEN=MARKER"));
        QVERIFY(!helper.contains("FUGUE_SS14_PASSWORD") && !helper.contains("FUGUE_BYOND_PASSWORD") &&
                !helper.contains("FUGUE_SS14_CODE") && !helper.contains("tok-5c1e"));
        QVERIFY(!helper.contains("Some Key") && !helper.contains("--account") && !helper.contains("identity-"));
        QVERIFY(!get("log").contains("MARKER"));
        qunsetenv("ROBUST_AUTH_USERID");
    }
#endif
};
FUGUE_TEST_GUILESS_MAIN(PagerAccounts)
#include "pager_accounts_test.moc"
