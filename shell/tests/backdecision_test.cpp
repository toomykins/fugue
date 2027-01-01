// Back on the game screen (app/backdecision.h): who consumes it.
#include <QtTest>
#include "tests/testmain.h"
#include "app/backdecision.h"

using namespace fugue::app;

class BackDecisionTest : public QObject {
    Q_OBJECT
private slots:
    void gameScreenAsksBeforeQuitting() {
        QCOMPARE(decideBack(false, false, true), BackDecision::ConfirmQuit);  // the bug: this used to finish the activity
    }
    void popupsStillConsumeBackFirst() {
        QCOMPARE(decideBack(true, false, true), BackDecision::ClosePopup);
        QCOMPARE(decideBack(true, false, false), BackDecision::ClosePopup);
    }
    void backCancelsAnOpenConfirmationBeforeAnythingElse() {
        QCOMPARE(decideBack(false, true, true), BackDecision::CancelConfirm);
        QCOMPARE(decideBack(true, true, true), BackDecision::CancelConfirm);
    }
    void theStartDialogKeepsItsBehaviour() {
        // the page's tab list closes before the quit question, but after a popup sheet or the confirmation\n        QCOMPARE(decideBack(false, false, true, true), BackDecision::ClosePageList);\n        QCOMPARE(decideBack(false, false, false, true), BackDecision::ClosePageList);\n        QCOMPARE(decideBack(true, false, true, true), BackDecision::ClosePopup);\n        QCOMPARE(decideBack(false, true, true, true), BackDecision::CancelConfirm);\n        QCOMPARE(decideBack(false, false, true, false), BackDecision::ConfirmQuit);  // list closed: the old answer\n        QCOMPARE(decideBack(false, false, false), BackDecision::Pass);  // not connected: the activity's default, which finishes
    }
    void everyDecisionIsNamedForTheLog() {
        for (BackDecision d : {BackDecision::Pass, BackDecision::ClosePopup, BackDecision::CancelConfirm, BackDecision::ConfirmQuit})
            QVERIFY(std::string(backDecisionName(d)).size() > 3);
    }
    void allEightInputsHaveOneAnswer() {
        int quits = 0;
        for (int bits = 0; bits < 8; bits++)
            if (decideBack(bits & 1, bits & 2, bits & 4) == BackDecision::ConfirmQuit) quits++;
        QCOMPARE(quits, 1);  // only: no popup, no confirmation, game active
    }
};

int FUGUE_TEST_ENTRY(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    BackDecisionTest t;
    return QTest::qExec(&t, argc, argv);
}
#include "backdecision_test.moc"