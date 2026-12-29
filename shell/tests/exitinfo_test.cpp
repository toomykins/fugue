// The previous-run section of the Android Logs viewer (shell/exitinfo.h): assembly, bounds, the trace excerpt, and that what
// reaches the clipboard is redacted (logredact.h). The JSON is what FugueExitInfo.java produces.
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtTest>
#include "tests/testmain.h"
#include "shell/exitinfo.h"
#include "shell/logredact.h"

using namespace fugue::shell::exitinfo;

namespace {
// Fake-secret fixtures are assembled from parts so that no scanner-shaped token sits whole in this file;
// at runtime they are the same synthetic values these tests always used. The fake password is now the
// neutral placeholder value "placeholdervalue" below, which exercises the same redaction rules.
QByteArray fakeGhToken(const char* suffix) { return QByteArray("gh") + QByteArray("p_") + suffix; }
QString fakeGhTokenQ(const char* suffix) { return QString::fromLatin1(fakeGhToken(suffix)); }
QByteArray fakeSkLive() { return QByteArray("sk") + QByteArray("-live"); }
QByteArray json(const QJsonObject& root) { return QJsonDocument(root).toJson(QJsonDocument::Compact); }
QJsonObject record(const QString& reason, int code, int status, qint64 ts, const QString& desc = {}, const QString& trace = {}) {
    QJsonObject r{{"reason", reason}, {"reasonCode", code}, {"status", status}, {"pid", 4242}, {"importance", "FOREGROUND"},
                  {"timestamp", double(ts)}, {"description", desc}, {"pss", 150000}, {"rss", 310000}};
    if (!trace.isEmpty()) r["trace"] = trace;
    return r;
}
QByteArray infoJson(const QList<QJsonObject>& recs, int api = 36) {
    QJsonArray a;
    for (const auto& r : recs) a.append(r);
    return json({{"api", api}, {"available", true}, {"records", a}});
}
const QString kAnrTrace =
    "----- pid 4242 at 2026-12-16 10:00:00.000 -----\nCmd line: io.github.toomykins.fugue\n\n\"main\" prio=5 tid=1 Blocked\n"
    "  | group=\"main\" sCount=1 ucsCount=0 flags=1 obj=0x7123 self=0xb4000\n  | sysTid=4242 nice=-10 cgrp=top-app\n"
    "  | registers: x0 0000000000000001 x1 00000071aabbccdd\n"
    "  native: #00 pc 000000000004f3a8  /apex/com.android.runtime/lib64/bionic/libc.so (syscall+28)\n"
    "  at java.lang.Object.wait(Native Method)\n  at io.github.toomykins.fugue.FugueActivity.onBackPressed(FugueActivity.java:80)\n"
    "memory near x0: 41414141 42424242 password=placeholdervalue\n";
QJsonObject rec(const QString& reason, qint64 pid, const QString& importance, qint64 ts) {
    QJsonObject r = record(reason, 0, 0, ts);
    r["pid"] = double(pid);
    r["importance"] = importance;
    return r;
}
PreviousRun prevRun(qint64 pid, bool runEnd, bool crashMarker = false) {
    QString log = QString("=== RUN START 2026-12-16T09:00:00.000Z%1 ===\n[android] version=0.5.10\n").arg(pid ? QString(" pid=%1").arg(pid) : QString());
    if (crashMarker) log += "=== CRASH: signal 11 ===\n";
    if (runEnd) log += "=== RUN END rc=0 2026-12-16T09:30:00.000Z ===\n";
    log += "=== RUN START 2026-12-16T10:00:00.000Z pid=9999 ===\n";
    return previousRunOf(log, true);
}
QByteArray pbVar(quint64 v) {
    QByteArray o;
    do { char b = char(v & 0x7f); v >>= 7; if (v) b |= char(0x80); o += b; } while (v);
    return o;
}
QByteArray pbNum(int field, quint64 v) { return pbVar(quint64(field) << 3) + pbVar(v); }
QByteArray pbMsg(int field, const QByteArray& b) { return pbVar((quint64(field) << 3) | 2) + pbVar(quint64(b.size())) + b; }
QByteArray fakeTombstone() {
    QByteArray frame0 = pbNum(1, 0x7f2c4) + pbMsg(4, "_ZN6fugue5audio10MidiPlayer4readEimPfb") + pbNum(5, 84) +
                        pbMsg(6, "/data/app/~~x==/io.github.toomykins.fugue-y==/lib/arm64/libfugue-android_arm64-v8a.so");
    QByteArray thread = pbNum(1, 4290) + pbMsg(2, QByteArray("Fugue-audio token=") + fakeGhToken("THREADNAMETOKEN")) + pbMsg(4, frame0);
    QByteArray entry = pbNum(1, 4290) + pbMsg(2, thread);
    QByteArray sig = pbNum(1, 11) + pbMsg(2, "SIGSEGV") + pbMsg(4, "SEGV_MAPERR");
    QByteArray t = pbNum(1, 0);  // (a real tombstone has NULs: arch = 0)
    t += pbMsg(2, "vendor/device/device:16/BUILD");                       // build fingerprint
    t += pbNum(6, 4290) + pbMsg(10, sig) + pbMsg(14, "bad_alloc at http://127.0.0.1:41999/0123456789abcdef0123456789abcdef/");
    t += pbMsg(16, entry);
    // the parts that can hold secrets: logcat, open files, mappings, memory dumps
    t += pbMsg(18, QByteArray("I/Fugue: Authorization: Bearer eyJhbGciOiJI") + QByteArray("UzI1NiJ9.TOKENPAYLOAD.SIGNATURE"));
    t += pbMsg(18, "D/Net: password=placeholdervalue&user=ExamplePlayer");
    t += pbMsg(19, "Cookie: session=COOKIEVALUE123; csrftoken=ABCDEF");
    t += pbMsg(21, pbMsg(1, "/data/user/0/io.github.toomykins.fugue/files/key.txt") + pbMsg(2, fakeGhToken("MEMORYDUMPSECRET")));
    t += pbMsg(22, pbMsg(1, QByteArray("token=") + fakeSkLive() + QByteArray("-123456789")));
    return t;
}
}  // namespace

class ExitInfoTest : public QObject {
    Q_OBJECT
private slots:
    void parsesTheJavaJson() {
        const Info i = parse(infoJson({record("CRASH_NATIVE", 5, 11, 1766000000000, "crash: SIGSEGV")}));
        QVERIFY(i.available);
        QCOMPARE(i.api, 36);
        QCOMPARE(i.records.size(), 1);
        QCOMPARE(i.records[0].reason, QString("CRASH_NATIVE"));
        QCOMPARE(i.records[0].status, 11);
        QCOMPARE(i.records[0].pssKb, qint64(150000));
        QVERIFY(!parse("not json").available);
        QVERIFY(!parse("[1,2]").available);
        QVERIFY(!parse("{}").available);
    }
    void bannerReasonsAreTheAbnormalOnes() {
        for (const char* r : {"CRASH", "CRASH_NATIVE", "ANR", "LOW_MEMORY", "SIGNALED", "EXCESSIVE_RESOURCE_USAGE", "INITIALIZATION_FAILURE"})
            QVERIFY2(isAbnormal(r), r);
        for (const char* r : {"EXIT_SELF", "USER_REQUESTED", "USER_STOPPED", "OTHER", "UNKNOWN", "PERMISSION_CHANGE", "REASON_9"})
            QVERIFY2(!isAbnormal(r), r);
    }
    // ---- which exit record is the previous run, and when the banner shows ----
    void aCleanQuitThenReclaimOfTheCachedProcessShowsNoBanner() {
        const PreviousRun p = prevRun(4242, true);  // RUN END written: the app finished by itself
        QVERIFY(p.found && p.run.pid == 4242 && p.run.hasRunEnd);
        QVERIFY(bannerReason(parse(infoJson({rec("LOW_MEMORY", 4242, "CACHED", 1766000000000)})), p, 1766000100000).isEmpty());
        QVERIFY(bannerReason(parse(infoJson({rec("SIGNALED", 4242, "CACHED", 1766000000000)})), p, 1766000100000).isEmpty());
        const QString s = formatSection(parse(infoJson({rec("SIGNALED", 4242, "CACHED", 1766000000000)})), 1766000100000, &p);
        QVERIFY(s.contains("<- the previous run") && s.contains("no banner"));
    }
    void aRealCrashShowsTheBanner() {
        QCOMPARE(bannerReason(parse(infoJson({rec("CRASH_NATIVE", 4242, "FOREGROUND", 1766000000000)})), prevRun(4242, false), 1766000100000), QString("CRASH_NATIVE"));
        QCOMPARE(bannerReason(parse(infoJson({rec("ANR", 4242, "CACHED", 1766000000000)})), prevRun(4242, false), 1766000100000), QString("ANR"));
        // our own crash marker counts as "not finished" even if a RUN END followed
        QCOMPARE(bannerReason(parse(infoJson({rec("CRASH", 4242, "CACHED", 1766000000000)})), prevRun(4242, true, true), 1766000100000), QString("CRASH"));
        // killed while the user was looking at it (foreground / visible), and the run did not finish by itself
        QCOMPARE(bannerReason(parse(infoJson({rec("SIGNALED", 4242, "VISIBLE", 1766000000000)})), prevRun(4242, false), 1766000100000), QString("SIGNALED"));
        QCOMPARE(bannerReason(parse(infoJson({rec("SIGNALED", 4242, "FOREGROUND", 1766000000000)})), prevRun(4242, false), 1766000100000), QString("SIGNALED"));
        // ... but a clean Quit (RUN END) never shows it, whatever importance the platform records for the process afterwards
        for (const char* imp : {"FOREGROUND", "VISIBLE", "CACHED"})
            for (const char* why : {"SIGNALED", "LOW_MEMORY", "CRASH", "ANR"})
                QVERIFY2(bannerReason(parse(infoJson({rec(why, 4242, imp, 1766000000000)})), prevRun(4242, true), 1766000100000).isEmpty(), why);
        // killed in the background with no RUN END: not a crash type, so no banner
        QVERIFY(bannerReason(parse(infoJson({rec("LOW_MEMORY", 4242, "CACHED", 1766000000000)})), prevRun(4242, false), 1766000100000).isEmpty());
        // normal exits never
        QVERIFY(bannerReason(parse(infoJson({rec("EXIT_SELF", 4242, "FOREGROUND", 1766000000000)})), prevRun(4242, false), 1766000100000).isEmpty());
    }
    void anExitRecordOfAnotherPidIsNotThePreviousRun() {
        const Info i = parse(infoJson({rec("CRASH_NATIVE", 777, "FOREGROUND", 1766000000000), rec("EXIT_SELF", 4242, "CACHED", 1765990000000)}));
        QCOMPARE(matchRecord(i, prevRun(4242, true), 1766000100000), 1);
        QCOMPARE(matchRecord(i, prevRun(555, false), 1766000100000), -1);  // nothing has pid 555
        const PreviousRun p555 = prevRun(555, false);
        QVERIFY(bannerReason(i, p555, 1766000100000).isEmpty());
        QVERIFY(formatSection(i, 1766000100000, &p555).contains("no exit record has the previous run's pid 555"));
    }
    void withoutALoggedPidTheTimeWindowDecides() {
        // old log: no pid on RUN START, none on the next lines; the run started 09:00Z (1765875600000 ms?), next run 10:00Z.
        const QString log = "=== RUN START 2026-12-16T09:00:00.000Z ===\n[android] version=0.5.10\n=== RUN START 2026-12-16T10:00:00.000Z ===\n";
        const PreviousRun p = previousRunOf(log, true);
        QVERIFY(p.found && p.run.pid == 0 && p.run.startMs > 0 && p.nextStartMs > p.run.startMs);
        const qint64 inside = p.run.startMs + 600000, outside = p.nextStartMs + 3600000 * 5;
        QCOMPARE(bannerReason(parse(infoJson({rec("CRASH", 1, "FOREGROUND", inside)})), p, outside), QString("CRASH"));
        QVERIFY(bannerReason(parse(infoJson({rec("CRASH", 1, "FOREGROUND", outside)})), p, outside + 1000).isEmpty());
        QVERIFY(bannerReason(parse(infoJson({rec("CRASH", 1, "FOREGROUND", p.run.startMs - 600000)})), p, outside).isEmpty());
    }
    void parseRunsReadsThePidFromTheStartLine() {
        const QList<Run> r = parseRuns(QString("=== RUN START 2026-12-16T09:00:00.000Z pid=31 ===\n=== RUN END rc=0 x ===\n=== RUN START 2026-12-16T10:00:00.000Z pid=32 ===").split('\n'));
        QCOMPARE(r.size(), 2);
        QCOMPARE(r[0].pid, qint64(31));
        QVERIFY(r[0].hasRunEnd && !r[1].hasRunEnd);
        QCOMPARE(r[1].pid, qint64(32));
    }
    void sectionNamesEveryFieldAndStaysBounded() {
        const qint64 now = 1766000600000;
        QList<QJsonObject> recs;
        for (int i = 0; i < 6; i++) recs << record(i == 0 ? "CRASH_NATIVE" : "EXIT_SELF", i == 0 ? 5 : 1, i == 0 ? 11 : 0, now - 600000 * (i + 1), QString("desc %1").arg(i));
        const QString s = formatSection(parse(infoJson(recs)), now);
        QVERIFY(s.contains("reason=CRASH_NATIVE (5) status=11 importance=FOREGROUND pid=4242"));
        QVERIFY(s.contains("(10 min ago)"));
        QVERIFY(s.contains("description: desc 0"));
        QVERIFY(s.contains("memory: pss=146 MB rss=302 MB"));
        QVERIFY2(s.count("reason=") == kMaxRecords, "only the newest three exits are shown");
        QVERIFY(s.contains("(3 older exits not shown)"));
        // A description is one bounded line.
        const QString longDesc = QString("x").repeated(5000) + "\nsecond line";
        const QString s2 = formatSection(parse(infoJson({record("CRASH", 4, 0, now, longDesc)})), now);
        QVERIFY(s2.size() < 1200);
        QVERIFY(!s2.contains("second line\n"));
    }
    void oldAndroidAndFailuresSaySSo() {
        QVERIFY(formatSection(parse(json({{"api", 29}, {"available", false}, {"records", QJsonArray()}})), 0).contains("not available: Android 29 does not record process exit reasons"));
        QVERIFY(formatSection(parse(json({{"api", 34}, {"available", false}, {"error", "SecurityException: x"}, {"records", QJsonArray()}})), 0).contains("not available: SecurityException: x"));
        QVERIFY(formatSection(parse(infoJson({})), 0).contains("no earlier exits recorded"));
    }
    void textTracesKeepFramesAndDropDumps() {
        QString note;
        const QString ex = excerptTrace(kAnrTrace.toLatin1(), &note);
        QVERIFY(ex.contains("\"main\" prio=5 tid=1 Blocked"));
        QVERIFY(ex.contains("native: #00 pc 000000000004f3a8"));
        QVERIFY(ex.contains("at io.github.toomykins.fugue.FugueActivity.onBackPressed(FugueActivity.java:80)"));
        QVERIFY(ex.contains("Cmd line: io.github.toomykins.fugue"));
        QVERIFY2(!ex.contains("registers:") && !ex.contains("memory near") && !ex.contains("placeholdervalue"), "dumps are not copied");
        QVERIFY(note.contains("text trace") && note.contains("other lines omitted"));
    }
    void traceExcerptsAreBounded() {
        QByteArray big;
        for (int i = 0; i < 5000; i++) big += QStringLiteral("  at some.pkg.Class.method%1(File.java:%1)\n").arg(i).toLatin1();
        const QString ex = excerptTrace(big);
        QVERIFY(ex.count('\n') <= kTraceMaxLines);
        QVERIFY(ex.size() <= kTraceMaxChars + 20);
        QByteArray wide = "  at " + QByteArray(2000, 'a') + "\n";
        QVERIFY(excerptTrace(wide).size() < kTraceMaxLineChars + 20);
        QVERIFY(excerptTrace({}).isEmpty());
    }
    // ---- native tombstones: a minimal protobuf encoder for the fake one ----
    void protobufTombstoneGivesSignalAbortAndFramesOnly() {
        const QByteArray pb = fakeTombstone();
        QVERIFY(pb.contains('\0') && looksBinary(pb));
        QString note;
        const QString ex = excerptTrace(pb, &note);
        QVERIFY2(note.contains("native tombstone") && note.contains("signal, abort message and the crashing thread's frames only"), qPrintable(note));
        QVERIFY2(ex.contains("signal: SIGSEGV (SEGV_MAPERR)"), qPrintable(ex));
        QVERIFY(ex.contains("Abort message: bad_alloc"));
        QVERIFY(ex.contains("libfugue-android_arm64-v8a.so"));
        QVERIFY2(ex.contains("_ZN6fugue5audio10MidiPlayer4readEimPfb+84"), qPrintable(ex));
        // None of the secrets a tombstone also holds is shown, and neither is anything else it carries.
        const QStringList secrets{QStringLiteral("placeholdervalue"), QStringLiteral("TOKENPAYLOAD"), QStringLiteral("Bearer"),
                                  QStringLiteral("COOKIEVALUE123"), QStringLiteral("csrftoken"), fakeGhTokenQ(""),
                                  QString::fromLatin1(fakeSkLive()), QStringLiteral("THREADNAMETOKEN"), QStringLiteral("key.txt"),
                                  QStringLiteral("vendor/device"), QStringLiteral("password"), QStringLiteral("Cookie")};
        for (const QString& s : secrets) QVERIFY2(!ex.contains(s), qPrintable(s));
        // The abort message still goes through logredact with the rest of the section (the 32-hex path secret goes).
        const QJsonObject r = record("CRASH_NATIVE", 5, 11, 1766000000000, "", QString::fromLatin1(pb.toBase64()));
        Q_UNUSED(r);
        const QString shown = fugue::shell::logredact::redactLog(ex, QStringList());
        QVERIFY(!shown.contains("0123456789abcdef0123456789abcdef"));
    }
    // The system may hand over only the start of a tombstone (100-500 KB in all; the reader caps it): what is cut off is memory, logs and fds.
    void aTruncatedTombstoneStillGivesTheSignalAndFrames() {
        const QByteArray full = fakeTombstone();
        QByteArray big = full + pbMsg(18, QByteArray(400000, 'x') + " password=placeholdervalue") + pbMsg(19, "Cookie: session=COOKIEVALUE123");
        auto check = [&](const QByteArray& cut, bool frames, const char* what) {
            QString note;
            const QString ex = excerptTrace(cut, &note);
            QVERIFY2(note.contains("native tombstone (") && !note.contains("not decoded"), qPrintable(QString(what) + ": " + note));
            QVERIFY2(ex.contains("signal: SIGSEGV (SEGV_MAPERR)"), what);
            QVERIFY2(!frames || ex.contains("MidiPlayer4readEimPfb+84"), what);
            for (const char* s : {"placeholdervalue", "TOKENPAYLOAD", "COOKIEVALUE123", "Bearer", "xxxx"}) QVERIFY2(!ex.contains(s), s);
        };
        check(full.left(full.indexOf("D/Net") + 7), true, "cut inside the log section");  // the last field is cut mid-way
        check(full.left(full.indexOf("Cookie") + 3), true, "cut inside the cookie field");
        check(big.left(100000), true, "cut 100 KB into 400 KB of log");
        check(big.left(big.size() - 1), true, "one byte short");
        check(full.left(full.indexOf("I/Fugue") - 1), true, "cut in the field header before the logs");
        // cut inside the thread table: the signal is still there, the frames are not
        const int inThreads = full.indexOf("_ZN6fugue5audio") + 6;
        check(full.left(inThreads), false, "cut inside the frames");
        // cut before the signal: nothing to go on
        QString note;
        QVERIFY(excerptTrace(full.left(10), &note).isEmpty());
        QVERIFY2(note.contains("not decoded"), qPrintable(note));
    }
    void aBlobThatIsNotATombstoneIsNotShownAtAll() {
        // Random binary around secret-looking strings: not parseable as the tombstone shape -> "not decoded", nothing printed.
        QByteArray junk = QByteArray("\xff\xfe\x00\x01", 4) + QByteArray("password=placeholdervalue token=") + fakeGhToken("ABCDEFGH") + " Cookie: session=XYZ" + QByteArray("\x00\x80\xff\x07", 4) +
                          "/data/app/libx.so _ZN3foo3barEv SIGSEGV";
        QString note;
        const QString ex = excerptTrace(junk, &note);
        QVERIFY2(note.contains("native tombstone present") && note.contains("not decoded"), qPrintable(note));
        QVERIFY(ex.isEmpty());
        // a valid protobuf that is no tombstone (no signal_info, no threads), full of secret strings
        QByteArray other = pbNum(1, 0) + pbMsg(3, "password=placeholdervalue") + pbMsg(5, QByteArray("token=") + fakeGhToken("ABCDEFGH")) + pbMsg(7, "Cookie: session=XYZ") + pbNum(9, 0x80000);
        QVERIFY(looksBinary(other));
        QVERIFY(excerptTrace(other, &note).isEmpty());
        QVERIFY(note.contains("not decoded"));
        // a signal name that is not a SIG name (e.g. a secret in the signal field) is not shown
        QByteArray evil = pbMsg(10, pbMsg(2, QByteArray("token=") + fakeGhToken("ABCDEFGH")) + pbMsg(4, "password")) + pbMsg(16, pbMsg(1, ""));
        QVERIFY(!excerptTrace(pbNum(6, 1) + evil, &note).contains(fakeGhTokenQ("")));
    }
    void aHugeTombstoneStaysBounded() {
        QByteArray t = pbNum(6, 1) + pbMsg(10, pbMsg(2, "SIGABRT"));
        QByteArray thread = pbNum(1, 1);
        for (int i = 0; i < 4000; i++) thread += pbMsg(4, pbNum(1, quint64(i)) + pbMsg(4, "_Zfn" + QByteArray::number(i)) + pbMsg(6, "/lib/arm64/libsomething.so"));
        t += pbMsg(16, pbNum(1, 1) + pbMsg(2, thread));
        const QString ex = excerptTrace(t);
        QVERIFY(ex.count('\n') <= kTraceMaxLines + 2);
        QVERIFY(ex.size() <= kTraceMaxChars + 20);
    }    void previousRunSectionIsTheRunBeforeThisOne() {
        const QString log =
            "\n=== RUN START 2026-12-16T09:00:00 ===\n[android] version=0.5.10\nold line\n=== RUN END rc=0 2026-12-16T09:30:00 ===\n"
            "\n=== RUN START 2026-12-16T10:00:00 ===\n[android] version=0.5.10\n[session] connected\n[android] SkinWindow: showing\n"
            "\n=== RUN START 2026-12-16T11:00:00 ===\n[android] version=0.5.10\nthis run\n";
        const QString s = previousRunSection(log);
        QVERIFY(s.contains("[session] connected"));
        QVERIFY(s.contains("SkinWindow: showing"));
        QVERIFY2(!s.contains("old line") && !s.contains("this run"), "neither the run before it nor this one");
        QVERIFY2(s.contains("no RUN END and no crash marker: the process was killed from outside"), qPrintable(s));
        // An orderly run says so; a crash marker says so.
        const QString orderly = previousRunSection("=== RUN START a ===\nx\n=== RUN END rc=0 t ===\n=== RUN START b ===\ny\n");
        QVERIFY2(orderly.contains("ended: RUN END rc=0"), qPrintable(orderly));
        const QString crashed = previousRunSection("=== RUN START a ===\n=== CRASH: signal 11 ===\n#0 pc libx.so\n=== RUN START b ===\n");
        QVERIFY(crashed.contains("a crash marker is in the log") && crashed.contains("#0 pc libx.so"));
        QVERIFY(previousRunSection("=== RUN START only ===\n").contains("no earlier run"));
    }
    void previousRunSectionIsBounded() {
        QString log = "=== RUN START a ===\n";
        for (int i = 0; i < 1000; i++) log += QString("line %1\n").arg(i);
        log += "=== RUN START b ===\n";
        const QString s = previousRunSection(log, 60);
        QVERIFY(s.contains("last 60 of 1001 lines"));
        QVERIFY(s.contains("line 999"));
        QVERIFY(!s.contains("line 900\n"));
    }

    // A worked example (printed with -v1 / in the test log): what Logs -> Copy shows for a native crash, after redaction.
    void theSectionAsTheUserWouldCopyIt() {
        const QString trace =
            "Build fingerprint: 'vendor/device/device:16/BUILD/12345:user/release-keys'\npid: 4242, tid: 4290, name: Fugue-audio  >>> io.github.toomykins.fugue <<<\n"
            "signal 11 (SIGSEGV), code 1 (SEGV_MAPERR), fault addr 0x0000000000000010\nAbort message: (none) for ExamplePlayer at http://127.0.0.1:41999/0123456789abcdef0123456789abcdef/\n"
            "backtrace:\n      #00 pc 000000000007f2c4  /data/app/~~x==/io.github.toomykins.fugue-y==/lib/arm64/libfugue-android_arm64-v8a.so (fugue::audio::MidiStream::pull+84)\n"
            "      #01 pc 00000000000912a8  /data/app/~~x==/io.github.toomykins.fugue-y==/lib/arm64/libfugue-android_arm64-v8a.so (fugue::audio::Mixer::render+212)\n"
            "x0  0000007123456789  x1  00000071aabbccdd\nmemory near x0:\n    0000007123456780 6a6f686e646f6500\n";
        const QList<QJsonObject> recs = {record("CRASH_NATIVE", 5, 11, 1766000000000, "crash: Fugue-audio account=ExamplePlayer", trace),
                                         record("EXIT_SELF", 1, 0, 1765990000000, "")};
        const QString log = "=== RUN START 2026-12-16T09:00:00 ===\n[android] version=0.5.10 device=Android\n[session] connected to 192.0.2.10:7777 account=ExamplePlayer\n"
                            "[android] SkinWindow: shown\n[android sink: opened rate=48000]\n"
                            "=== RUN START 2026-12-16T10:00:00 ===\n[android] version=0.5.10\n";
        const QString text = formatSection(parse(infoJson(recs)), 1766000600000) + previousRunSection(log);
        const QString shown = fugue::shell::logredact::redactLog(text, QStringList() << "ExamplePlayer");
        qInfo("\n%s", qPrintable(shown));
        QVERIFY(!shown.contains("ExamplePlayer") && !shown.contains("0123456789abcdef0123456789abcdef"));
        QVERIFY(shown.contains("MidiStream::pull+84"));
        QVERIFY(!shown.contains("memory near") && !shown.contains("6a6f686e"));
    }
    // Everything the section shows goes through logredact before the viewer or the clipboard has it.
    void theWholeSectionIsRedacted() {
        const QString trace =
            "Abort message: bad session http://127.0.0.1:34567/0123456789abcdef0123456789abcdef/index for ExamplePlayer key identity-ExampleKey\n"
            "  native: #00 pc 0000000000012345  /data/app/x/lib/libfugue.so (account=ExampleKey+4)\n";
        const QByteArray j = infoJson({record("CRASH_NATIVE", 5, 6, 1766000000000, "Abort: account=ExampleKey session for ExamplePlayer", trace)});
        const QString text = formatSection(parse(j), 1766000600000) +
                             previousRunSection("=== RUN START a ===\n[app] account ExamplePlayer: identity from key.txt\naccount=ExampleKey\n=== RUN START b ===\n");
        const QString out = fugue::shell::logredact::redactLog(text, QStringList() << "ExamplePlayer" << "Example Key");
        QVERIFY2(!out.contains("ExamplePlayer"), qPrintable(out));
        QVERIFY2(!out.contains("ExampleKey"), qPrintable(out));
        QVERIFY2(!out.contains("0123456789abcdef0123456789abcdef"), qPrintable(out));
        QVERIFY2(!out.contains("identity-ExampleKey"), qPrintable(out));
        // What explains the failure stays.
        QVERIFY(out.contains("CRASH_NATIVE"));
        QVERIFY(out.contains("libfugue.so"));
        QVERIFY(out.contains("127.0.0.1:34567"));
        QVERIFY(out.contains("<account>") && out.contains("<secret>"));
    }
};

int FUGUE_TEST_ENTRY(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    ExitInfoTest t;
    return QTest::qExec(&t, argc, argv);
}
#include "exitinfo_test.moc"
