#include <QtTest>
#include "tests/testmain.h"
#include "pager/redact.h"

using namespace fugue::pager;

class PagerRedact : public QObject {
    Q_OBJECT
private slots:
    void redactsWorldLinks_data() {
        QTest::addColumn<QString>("in");
        QTest::addColumn<QString>("want");
        QTest::newRow("reporter") << "[browser-android] byond://Game.nsv.beestation13.com:1337?token=abc"
                                  << "[browser-android] byond://Game.nsv.beestation13.com:1337?<params>";
        QTest::newRow("browse") << "[browse] byond://game.nsv.beestation13.com:1337?token=abc&x=1"
                                << "[browse] byond://game.nsv.beestation13.com:1337?<params>";
        QTest::newRow("slash") << "[app] world link byond://h:6003/?whatever=1: ok"
                               << "[app] world link byond://h:6003/?<params>: ok";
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
        QTest::newRow("password") << "http://x/y?user=a&password=hunter2&z=1"
                                  << "http://x/y?user=a&password=<redacted>&z=1";
        QTest::newRow("session") << "?session=abcdef" << "?session=<redacted>";
        QTest::newRow("access_token") << "https://h/p?a=1&ACCESS_TOKEN=zz#f"
                                      << "https://h/p?a=1&ACCESS_TOKEN=<redacted>#f";
        QTest::newRow("api_key") << "http://h/?api_key=k" << "http://h/?api_key=<redacted>";
        QTest::newRow("topic keeps others") << "[app] TOPIC ?src=[0x1]&action=do"
                                            << "[app] TOPIC ?src=[0x1]&action=do";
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
            "session=3 token count 4",
            "[net] connect 203.0.113.9:5000 -> ok in 87 ms",
        };
        for (const char* line : keep)
            QCOMPARE(QString::fromStdString(redactSecretParams(line)), QString(line));
    }
};
FUGUE_TEST_APPLESS_MAIN(PagerRedact)
#include "pager_redact_test.moc"
