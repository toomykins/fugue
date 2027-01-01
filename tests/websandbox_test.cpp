// The AppArmor profile for the AppImage is written as root, so its path must not be able to add rules.
#include "app/websandbox.h"
#include "tests/testmain.h"
#include <QtTest>

class WebSandbox : public QObject {
    Q_OBJECT
private slots:
    void namesTheFile() {
        const std::string p = fugue::webSandboxProfile("/home/a b/Fugue-x86_64.AppImage");
        QVERIFY(p.find("profile io.github.toomykins.Fugue.AppImage \"/home/a b/Fugue-x86_64.AppImage\" "
                       "flags=(unconfined) {") != std::string::npos);
    }
    void refusesPathsWithMeaning() {
        for (const char* path :
             {"", "Fugue.AppImage", "/a\"b", "/a\nb", "/a*", "/a?", "/a[b]", "/{a,b}", "/@{HOME}/a", "/a\\b"})
            QVERIFY2(fugue::webSandboxProfile(path).empty(), path);
    }
};

FUGUE_TEST_GUILESS_MAIN(WebSandbox)
#include "websandbox_test.moc"
