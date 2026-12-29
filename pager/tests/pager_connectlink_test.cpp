// pager_connectlink: a world link split into address and connect params, secret redaction in logged URLs, and the rule
// that a page's `.quit` right after a followed world link does not end the app.
#include <QtTest>
#include "tests/testmain.h"
#include "pager/connectlink.h"

using namespace fugue::pager;

class PagerConnectLink : public QObject {
    Q_OBJECT
private slots:
    void parses_data() {
        QTest::addColumn<QString>("in");
        QTest::addColumn<QString>("hostPort");
        QTest::addColumn<QString>("params");
        QTest::newRow("token") << "byond://game.nsv.beestation13.com:1337?token=0a1b2c" << "game.nsv.beestation13.com:1337"
                               << "token=0a1b2c";
        QTest::newRow("upper host") << "byond://Game.nsv.beestation13.com:1337?token=ab" << "Game.nsv.beestation13.com:1337"
                                    << "token=ab";
        QTest::newRow("two params") << "byond://h:6003/?token=x&y=1" << "h:6003" << "token=x&y=1";
        QTest::newRow("none") << "byond://h:6003" << "h:6003" << "";
        QTest::newRow("empty query") << "byond://h:6003?" << "h:6003" << "";
        QTest::newRow("fragment") << "byond://h:6003?a=b#frag" << "h:6003" << "a=b";
        QTest::newRow("encoded kept") << "byond://h:6003?q=a%20b" << "h:6003" << "q=a%20b";
        QTest::newRow("ipv6") << "byond://[::1]:6003?t=1" << "[::1]:6003" << "t=1";
    }
    void parses() {
        QFETCH(QString, in);
        QFETCH(QString, hostPort);
        QFETCH(QString, params);
        std::string err;
        auto r = parseConnectLink(in.toStdString(), &err);
        QVERIFY2(r, err.c_str());
        QCOMPARE(QString::fromStdString(r->hostPort), hostPort);
        QCOMPARE(QString::fromStdString(r->params), params);
    }
    void refuses() {
        std::string err;
        QVERIFY(!parseConnectLink("byond://Key.World?token=1", &err));  // a hub world name, not an address
        QVERIFY(!parseConnectLink("byond://h:6003?t=\x01x", &err));
        QVERIFY(err.find("control") != std::string::npos);
        QVERIFY(!parseConnectLink("byond://h:6003?t=" + std::string(kMaxConnectParams + 1, 'a'), &err));
        QVERIFY(parseConnectLink("byond://h:6003?t=" + std::string(kMaxConnectParams - 2, 'a'), &err));
    }

    void redactsWorldLinks_data() {
        QTest::addColumn<QString>("in");
        QTest::addColumn<QString>("want");
        QTest::newRow("reporter") << "[browser-android] pane=3 byond intercept byond://Game.nsv.beestation13.com:1337?token=0f1e2d3c4b5a"
                                  << "[browser-android] pane=3 byond intercept byond://Game.nsv.beestation13.com:1337?<params>";
        QTest::newRow("browse") << "[browse] page link to another world: byond://game.nsv.beestation13.com:1337?token=abc&x=1"
                                << "[browse] page link to another world: byond://game.nsv.beestation13.com:1337?<params>";
        QTest::newRow("slash") << "[app] world link byond://h:6003/?whatever=1: ok" << "[app] world link byond://h:6003/?<params>: ok";
        QTest::newRow("upper scheme") << "BYOND://h:6003?k=v" << "BYOND://h:6003?<params>";
        QTest::newRow("quoted") << "href=\"byond://h:6003?token=ab\" x" << "href=\"byond://h:6003?<params>\" x";
        QTest::newRow("cut mid token") << "link byond://h:6003?token=0123abcd" << "link byond://h:6003?<params>";
    }
    void redactsWorldLinks() {
        QFETCH(QString, in);
        QFETCH(QString, want);
        QCOMPARE(QString::fromStdString(redactSecretParams(in.toStdString())), want);
    }
    void redactsNamedSecretsInAnyUrl_data() {
        QTest::addColumn<QString>("in");
        QTest::addColumn<QString>("want");
        QTest::newRow("token") << "byond://?src=1&token=abc" << "byond://?src=1&token=<redacted>";
        QTest::newRow("password") << "http://x/y?user=a&password=hunter2&z=1" << "http://x/y?user=a&password=<redacted>&z=1";
        QTest::newRow("session") << "?session=abcdef" << "?session=<redacted>";
        QTest::newRow("access_token") << "https://h/p?a=1&ACCESS_TOKEN=zz#f" << "https://h/p?a=1&ACCESS_TOKEN=<redacted>#f";
        QTest::newRow("api_key") << "http://h/?api_key=k" << "http://h/?api_key=<redacted>";
        QTest::newRow("topic keeps others") << "[app] TOPIC ?src=[0x1]&action=do" << "[app] TOPIC ?src=[0x1]&action=do";
    }
    void redactsNamedSecretsInAnyUrl() {
        QFETCH(QString, in);
        QFETCH(QString, want);
        QCOMPARE(QString::fromStdString(redactSecretParams(in.toStdString())), want);
    }
    void keepsDiagnostics() {
        const char* keep[] = {
            "[app] world link byond://h:6003: joining",
            "byond://winset?command=.quit",
            "[browse] winset command=.quit",
            "session=3 token count 4",  // not in a query
            "[net] connect 203.0.113.9:5000 -> ok in 87 ms",
        };
        for (const char* k : keep) QCOMPARE(QString::fromStdString(redactSecretParams(k)), QString(k));
    }

    void quitCommand() {
        QVERIFY(isQuitCommand(".quit"));
        QVERIFY(isQuitCommand("  .QUIT \n"));
        QVERIFY(!isQuitCommand("quit"));
        QVERIFY(!isQuitCommand(".quit now"));
        QVERIFY(!isQuitCommand(".quitx"));
        QVERIFY(!isQuitCommand(".reconnect"));
        QVERIFY(!isQuitCommand(""));
    }
    void quitGuard_pageQuitAfterLinkIsConsumedOnce() {
        RedirectQuitGuard g;
        g.worldLinkFollowed(10000);
        QVERIFY(g.consumeQuit(10040, true, ".quit"));   // the reporter's page: quit 40 ms after the link
        QVERIFY(!g.consumeQuit(10050, true, ".quit"));  // once only
    }
    void quitGuard_plainQuitExits() {
        RedirectQuitGuard g;
        QVERIFY(!g.consumeQuit(500, true, ".quit"));    // a page quit with no link: exits
        QVERIFY(!g.consumeQuit(500, false, ".quit"));   // typed, macro or server: exits
    }
    void quitGuard_onlyAPageIsCovered() {
        RedirectQuitGuard g;
        g.worldLinkFollowed(1000);
        QVERIFY(!g.consumeQuit(1100, false, ".quit"));  // the player typed it: exits
        QVERIFY(g.consumeQuit(1200, true, ".quit"));    // the page's own is still covered
    }
    void quitGuard_onlyTheSamePageAndGeneration() {
        RedirectQuitGuard g;
        g.worldLinkFollowed(1000, "redir", 4);
        QVERIFY(!g.consumeQuit(1100, true, ".quit", "other", 4));  // another page: exits
        QVERIFY(!g.consumeQuit(1150, true, ".quit", "redir", 5));  // the new world's page of the same name: exits
        g.worldLinkFollowed(2000, "redir", 4);
        QVERIFY(g.consumeQuit(2100, true, ".quit", "redir", 4));   // the page that linked
        QVERIFY(!g.consumeQuit(2200, true, ".quit", "redir", 4));  // once
    }
    void quitGuard_otherPageDoesNotSpendTheCover() {
        RedirectQuitGuard g;
        g.worldLinkFollowed(1000, "redir", 4);
        QVERIFY(!g.consumeQuit(1100, true, ".quit", "other", 4));
        QVERIFY(g.consumeQuit(1200, true, ".quit", "redir", 4));
    }
    void limiter_fiveLinksPerMinute() {
        RedirectLimiter l;
        for (int i = 0; i < 5; i++) QVERIFY(l.allow(1000 + i * 100));
        QVERIFY(!l.allow(2000));                                     // the sixth within 60 s is refused
        QVERIFY(!l.allow(1000 + RedirectLimiter::kWindowMs - 1));    // still inside the window of the first
        QVERIFY(l.allow(1000 + RedirectLimiter::kWindowMs));         // the first has aged out
    }    void quitGuard_windowAndOtherCommands() {
        RedirectQuitGuard g;
        g.worldLinkFollowed(1000);
        QVERIFY(!g.consumeQuit(1000 + RedirectQuitGuard::kWindowMs + 1, true, ".quit"));  // too late: exits
        g.worldLinkFollowed(2000);
        QVERIFY(!g.consumeQuit(2100, true, ".reconnect"));  // not a quit: untouched, and the cover stays
        QVERIFY(g.consumeQuit(2200, true, ".quit"));
        g.worldLinkFollowed(9000);
        QVERIFY(g.consumeQuit(9000 + RedirectQuitGuard::kWindowMs, true, ".quit"));  // the edge is inside
        QVERIFY(!g.consumeQuit(100, true, ".quit"));                                  // clock before the link: exits
    }
};
FUGUE_TEST_APPLESS_MAIN(PagerConnectLink)
#include "pager_connectlink_test.moc"
