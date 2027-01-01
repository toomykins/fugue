// What the Android Logs viewer (and its Copy button) says about the PREVIOUS run, as pure helpers (no I/O, no JNI) so the assembly
// and its bounds are tested on the host:
//  - the tail of the previous run in fugue.log (the file is appended to across runs; a run is the stretch after "=== RUN START"),
//    with how it ended: "=== RUN END" (orderly), a crash marker, or neither (the process was killed from outside);
//  - Android's own record of why the previous process died (ActivityManager.getHistoricalProcessExitReasons, API 30+), parsed
//    from the JSON FugueExitInfo.java produces: reason, status/signal, importance, time, description, memory, and for a native
//    crash or an ANR a bounded excerpt of the trace the system kept.
// The caller redacts the assembled text once (logredact.h) like everything else the viewer shows, so nothing here needs to know
// about accounts; the trace excerpt is an allow-list of frame-like lines, not the raw trace (a tombstone also holds register and
// memory dumps).
#pragma once
#include <QByteArray>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QRegularExpression>
#include <QString>
#include <QStringList>
#include <algorithm>

namespace fugue::shell::exitinfo {

constexpr int kMaxRecords = 3;         // exits reported
constexpr int kTraceMaxLines = 40;     // lines of one trace excerpt
constexpr int kTraceMaxChars = 6000;   // and characters
constexpr int kTraceMaxLineChars = 300;
constexpr int kDescriptionMaxChars = 400;
constexpr int kPreviousRunLines = 60;

struct Record {
    QString reason;  // "CRASH_NATIVE", "ANR", "USER_REQUESTED", ... (names from the platform's REASON_* constants)
    int reasonCode = 0;
    int status = 0;  // exit status, or the signal number for SIGNALED/CRASH_NATIVE
    int pid = 0;
    QString importance;  // "FOREGROUND", "CACHED", ...
    qint64 timestampMs = 0;
    QString description;
    qint64 pssKb = 0, rssKb = 0;
    QByteArray trace;       // raw bytes of getTraceInputStream() (bounded by the Java side); empty = none
    QString traceError;     // why there is none, when it was asked for
};

struct Info {
    int api = 0;
    bool available = false;  // API 30+ and the call worked
    QString error;
    QList<Record> records;  // newest first
};

// The reasons that mean the previous run did not end because the user or the app chose to.
inline bool isAbnormal(const QString& reason) {
    static const QStringList abnormal = {"CRASH", "CRASH_NATIVE", "ANR", "LOW_MEMORY", "SIGNALED", "EXCESSIVE_RESOURCE_USAGE",
                                         "INITIALIZATION_FAILURE"};
    return abnormal.contains(reason);
}

inline Info parse(const QByteArray& json) {
    Info info;
    QJsonParseError pe;
    const QJsonDocument doc = QJsonDocument::fromJson(json, &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
        info.error = QStringLiteral("unreadable exit info");
        return info;
    }
    const QJsonObject o = doc.object();
    info.api = o.value("api").toInt();
    info.error = o.value("error").toString();
    info.available = o.value("available").toBool(false);
    for (const QJsonValue& v : o.value("records").toArray()) {
        if (!v.isObject()) continue;
        const QJsonObject r = v.toObject();
        Record rec;
        rec.reason = r.value("reason").toString();
        rec.reasonCode = r.value("reasonCode").toInt();
        rec.status = r.value("status").toInt();
        rec.pid = r.value("pid").toInt();
        rec.importance = r.value("importance").toString();
        rec.timestampMs = qint64(r.value("timestamp").toDouble());
        rec.description = r.value("description").toString();
        rec.pssKb = qint64(r.value("pss").toDouble());
        rec.rssKb = qint64(r.value("rss").toDouble());
        rec.traceError = r.value("traceError").toString();
        // The trace travels as ISO-8859-1 text so no byte is lost (a protobuf tombstone is binary).
        rec.trace = r.value("trace").toString().toLatin1();
        info.records << rec;
        if (info.records.size() >= 12) break;  // whatever the Java side sent, never more than this is held
    }
    return info;
}

// ---- trace excerpts ----------------------------------------------------------------------------------------------------------

// ---- native tombstones (protobuf) -------------------------------------------------------------------------------------------
// A tombstone holds far more than a backtrace: the logcat tail, open file descriptors, memory mappings and memory dumps, any of
// which can carry tokens, cookies or passwords. So nothing is listed just because it looks like text. A minimal decoder of the
// protobuf wire format (AOSP system/core/debuggerd/proto/tombstone.proto) reads ONLY:
//   signal_info (10): name (2), code_name (4);   abort_message (14);   threads (16) -> the crashing thread's current_backtrace
//   (4) frames: rel_pc (1), function_name (4), function_offset (5), file_name (6).
// Each string is also checked against a strict pattern (a path, a C++/C symbol, a SIG name) before it is shown, and the abort
// message is bounded and goes through logredact like everything else. A blob that does not parse as a tombstone (the field numbers
// differ, it is cut off, it is not protobuf) is reported as "present, not decoded" and none of it is shown.
struct PbField {
    int number = 0;
    int wire = 0;  // 0 varint, 1 fixed64, 2 length-delimited, 5 fixed32
    quint64 varint = 0;
    QByteArray bytes;  // wire 2
};

inline bool pbReadVarint(const QByteArray& d, int& pos, quint64& out) {
    out = 0;
    for (int shift = 0; shift < 64; shift += 7) {
        if (pos >= d.size()) return false;
        const unsigned char b = static_cast<unsigned char>(d[pos++]);
        out |= quint64(b & 0x7f) << shift;
        if (!(b & 0x80)) return true;
    }
    return false;
}

// All fields of one message; false when the bytes are not a well-formed message (so a random blob is never half-read; see lenient).
inline bool pbParse(const QByteArray& d, QList<PbField>& out, bool lenient = false, int maxFields = 20000) {
    // lenient (the top level of a tombstone, which the system may have cut off: a real one is 100-500 KB): the first malformed or
    // truncated field ends the parse cleanly, provided the signal (10) or the thread table (16) is already in hand. What follows
    // those in a tombstone (memory, logs, fds) is never read anyway.
    auto stop = [&]() {
        if (!lenient) return false;
        for (const PbField& f : out)
            if ((f.number == 10 || f.number == 16) && f.wire == 2) return true;
        return false;
    };
    int pos = 0;
    while (pos < d.size()) {
        quint64 tag = 0;
        if (!pbReadVarint(d, pos, tag)) return stop();
        PbField f;
        f.number = int(tag >> 3);
        f.wire = int(tag & 7);
        if (f.number <= 0 || out.size() >= maxFields) return stop();
        switch (f.wire) {
            case 0:
                if (!pbReadVarint(d, pos, f.varint)) return stop();
                break;
            case 1:
                if (pos + 8 > d.size()) return stop();
                pos += 8;
                break;
            case 5:
                if (pos + 4 > d.size()) return stop();
                pos += 4;
                break;
            case 2: {
                quint64 len = 0;
                if (!pbReadVarint(d, pos, len) || len > quint64(d.size() - pos)) return stop();
                f.bytes = d.mid(pos, int(len));
                pos += int(len);
                break;
            }
            default: return stop();
        }
        out << f;
    }
    return true;
}

inline bool isSignalName(const QString& s) {
    static const QRegularExpression re(QStringLiteral("^SIG[A-Z0-9]{2,12}$"));
    return re.match(s).hasMatch();
}
inline bool isCodeName(const QString& s) {
    static const QRegularExpression re(QStringLiteral("^[A-Z][A-Z0-9_]{2,24}$"));
    return re.match(s).hasMatch();
}
inline bool isSymbolName(const QString& s) {
    static const QRegularExpression re(QStringLiteral("^[A-Za-z_][A-Za-z0-9_:~<>$.@+*&]{0,199}$"));
    return re.match(s).hasMatch();
}
inline bool isLibraryPath(const QString& s) {
    static const QRegularExpression re(QStringLiteral("^/[A-Za-z0-9_./~=+@,!-]{1,250}$"));
    return re.match(s).hasMatch();
}
inline bool isPrintableText(const QByteArray& b) {
    for (char ch : b) {
        const unsigned char c = static_cast<unsigned char>(ch);
        if (c < 0x20 || c >= 0x7f) return false;
    }
    return !b.isEmpty();
}

// Decodes the parts above. Returns false (and shows nothing) unless the blob has the shape of a tombstone: it parses cleanly and
// carries a signal_info whose name is a SIG name, or a thread table.
inline bool decodeTombstone(const QByteArray& raw, QStringList& lines, int maxFrames = kTraceMaxLines) {
    QList<PbField> top;
    if (!pbParse(raw, top, true)) return false;
    quint64 crashTid = 0;
    bool sawSignal = false, sawThreads = false;
    QStringList head, frames;
    for (const PbField& f : top) {
        if (f.number == 6 && f.wire == 0) crashTid = f.varint;  // tid
    }
    for (const PbField& f : top) {
        if (f.number == 10 && f.wire == 2) {  // signal_info
            QList<PbField> sig;
            if (!pbParse(f.bytes, sig)) return false;
            QString name, code;
            for (const PbField& s : sig) {
                if (s.wire != 2) continue;
                const QString v = QString::fromLatin1(s.bytes);
                if (s.number == 2 && isSignalName(v)) name = v;
                else if (s.number == 4 && isCodeName(v)) code = v;
            }
            if (!name.isEmpty()) {
                sawSignal = true;
                head << QStringLiteral("signal: %1%2").arg(name, code.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(code));
            }
        } else if (f.number == 14 && f.wire == 2 && isPrintableText(f.bytes)) {  // abort_message
            head << QStringLiteral("Abort message: ") + QString::fromLatin1(f.bytes.left(kTraceMaxLineChars));
        } else if (f.number == 16 && f.wire == 2) {  // threads: a map entry {key=1 tid, value=2 Thread}
            sawThreads = true;
            QList<PbField> entry;
            if (!pbParse(f.bytes, entry)) return false;
            quint64 key = 0;
            QByteArray value;
            for (const PbField& e : entry) {
                if (e.number == 1 && e.wire == 0) key = e.varint;
                else if (e.number == 2 && e.wire == 2) value = e.bytes;
            }
            if (!frames.isEmpty() || (crashTid != 0 && key != crashTid)) continue;  // only the crashing thread
            QList<PbField> thread;
            if (!pbParse(value, thread)) return false;
            int n = 0;
            for (const PbField& t : thread) {
                if (t.number != 4 || t.wire != 2) continue;  // current_backtrace frames
                QList<PbField> fr;
                if (!pbParse(t.bytes, fr)) return false;
                quint64 relPc = 0, off = 0;
                QString fn, file;
                for (const PbField& x : fr) {
                    if (x.number == 1 && x.wire == 0) relPc = x.varint;
                    else if (x.number == 5 && x.wire == 0) off = x.varint;
                    else if (x.number == 4 && x.wire == 2) {
                        const QString v = QString::fromLatin1(x.bytes);
                        if (isSymbolName(v)) fn = v;
                    } else if (x.number == 6 && x.wire == 2) {
                        const QString v = QString::fromLatin1(x.bytes);
                        if (isLibraryPath(v)) file = v;
                    }
                }
                if (n++ >= maxFrames) break;
                frames << QStringLiteral("#%1 pc %2  %3%4")
                              .arg(n - 1, 2, 10, QLatin1Char('0'))
                              .arg(relPc, 16, 16, QLatin1Char('0'))
                              .arg(file.isEmpty() ? QStringLiteral("?") : file)
                              .arg(fn.isEmpty() ? QString() : QStringLiteral(" (%1+%2)").arg(fn).arg(off));
            }
        }
    }
    if (!sawSignal && !sawThreads) return false;
    lines = head + frames;
    return true;
}

inline bool looksBinary(const QByteArray& raw) {
    const int n = std::min<int>(raw.size(), 4096);
    if (n == 0) return false;
    int odd = 0;
    for (int i = 0; i < n; i++) {
        const unsigned char c = static_cast<unsigned char>(raw[i]);
        if (c == 0) return true;  // a text trace never holds a NUL; a protobuf one almost always does
        if ((c < 0x20 && c != '\n' && c != '\r' && c != '\t') || c >= 0x7f) odd++;
    }
    return odd * 100 / n > 12;
}

// Lines of a text trace (an ANR trace, or a pre-protobuf tombstone) that describe where the process was: frames, thread headers,
// signal/abort lines. Everything else (registers, "memory near ..." dumps, heap and lock tables, log excerpts) is dropped and counted.
inline bool isFrameLikeLine(const QString& line) {
    static const QRegularExpression keep(QStringLiteral(
        "^(\\s*#\\d+\\s+pc\\s|\\s*at\\s|\"[^\"]*\"\\s|----- pid \\d+ at |Cmd line:|Cmdline:|Build fingerprint:|ABI:|pid:|signal \\d+|"
        "Abort message:|backtrace:|Cause:|Process:|Subject:|Reason:|Timestamp:|\\s*native:\\s)"));
    return keep.match(line).hasMatch();
}

// A bounded, human-readable excerpt of `raw`. `note` says what was done to it.
inline QString excerptTrace(const QByteArray& raw, QString* note = nullptr, int maxLines = kTraceMaxLines, int maxChars = kTraceMaxChars) {
    QStringList out;
    int dropped = 0;
    if (raw.isEmpty()) return {};
    if (looksBinary(raw)) {
        if (!decodeTombstone(raw, out, maxLines)) {
            if (note) *note = QStringLiteral("native tombstone present (%1 bytes), not decoded").arg(raw.size());
            return {};
        }
        if (note) *note = QStringLiteral("native tombstone (%1 bytes): signal, abort message and the crashing thread's frames only").arg(raw.size());
    } else {
        const QStringList lines = QString::fromUtf8(raw).split('\n');
        for (QString l : lines) {
            while (l.endsWith('\r')) l.chop(1);
            if (l.trimmed().isEmpty()) continue;
            if (!isFrameLikeLine(l)) {
                dropped++;
                continue;
            }
            if (out.size() < maxLines) out << l.left(kTraceMaxLineChars);
            else dropped++;
        }
        if (note) *note = QStringLiteral("text trace (%1 bytes): frame, thread and signal lines only (%2 other lines omitted)").arg(raw.size()).arg(dropped);
    }
    while (out.size() > maxLines) out.removeLast();
    QString text = out.join('\n');
    if (text.size() > maxChars) text = text.left(maxChars) + QStringLiteral("\n... (cut)");
    return text;
}
// ---- which run, and whether it ended badly ----------------------------------------------------------------------------------------

// One run as fugue.log tells it: the stretch after a "=== RUN START <iso time> pid=N ===" line.
struct Run {
    qint64 startMs = 0;
    qint64 pid = 0;  // 0 = not logged (older logs)
    bool hasRunEnd = false;
    bool hasCrashMarker = false;
    int firstLine = 0, endLine = 0;  // [firstLine, endLine) in the log's lines
};

inline QList<Run> parseRuns(const QStringList& lines) {
    static const QRegularExpression startRe(QStringLiteral("=== RUN START (\\S+)(?: pid=(\\d+))? ==="));
    static const QRegularExpression pidRe(QStringLiteral("\\bpid=(\\d+)"));
    QList<Run> runs;
    for (int i = 0; i < lines.size(); i++) {
        const QRegularExpressionMatch m = startRe.match(lines[i]);
        if (!m.hasMatch()) continue;
        if (!runs.isEmpty()) runs.last().endLine = i;
        Run r;
        r.firstLine = i;
        r.startMs = QDateTime::fromString(m.captured(1), Qt::ISODateWithMs).toMSecsSinceEpoch();
        if (!m.captured(2).isEmpty()) r.pid = m.captured(2).toLongLong();
        runs << r;
    }
    if (!runs.isEmpty()) runs.last().endLine = lines.size();
    for (Run& r : runs) {
        for (int i = r.firstLine; i < r.endLine; i++) {
            const QString& l = lines[i];
            if (l.contains(QStringLiteral("=== RUN END"))) r.hasRunEnd = true;
            if (l.contains(QStringLiteral("=== CRASH")) || l.contains(QStringLiteral("=== TERMINATE"))) r.hasCrashMarker = true;
            if (r.pid == 0 && i < r.firstLine + 4) {  // older logs: "[android] version=... pid=N" on the line after
                const QRegularExpressionMatch p = pidRe.match(l);
                if (p.hasMatch()) r.pid = p.captured(1).toLongLong();
            }
        }
    }
    return runs;
}

// The run before the current one, and when the current one started (the end of the window an exit record for it must fall in).
struct PreviousRun {
    bool found = false;
    Run run;
    qint64 nextStartMs = 0;  // 0 = unknown (the caller then uses "now")
};

// `logIncludesThisRun`: fugue.log as the Logs viewer reads it (this run's RUN START is its last), false = as androidDiagSetup reads
// it, before this run is written (the previous run is the last one).
inline PreviousRun previousRunOf(const QString& logText, bool logIncludesThisRun) {
    const QStringList lines = logText.split('\n');
    const QList<Run> runs = parseRuns(lines);
    PreviousRun p;
    const int idx = int(runs.size()) - (logIncludesThisRun ? 2 : 1);
    if (idx < 0) return p;
    p.found = true;
    p.run = runs[idx];
    if (logIncludesThisRun && !runs.isEmpty()) p.nextStartMs = runs.last().startMs;
    return p;
}

// The exit record that is the previous run: the one with its pid (the pid is logged at RUN START, and Android never reuses one
// that fast), else - for a log with no pid - the one whose time falls between the previous run's start and this run's start.
inline int matchRecord(const Info& info, const PreviousRun& prev, qint64 nowMs) {
    if (!info.available || !prev.found) return -1;
    if (prev.run.pid > 0) {
        for (int i = 0; i < info.records.size(); i++)
            if (info.records[i].pid == prev.run.pid) return i;
        return -1;
    }
    const qint64 hi = (prev.nextStartMs > 0 ? prev.nextStartMs : nowMs) + 60000;
    for (int i = 0; i < info.records.size(); i++)
        if (prev.run.startMs > 0 && info.records[i].timestampMs >= prev.run.startMs && info.records[i].timestampMs <= hi) return i;
    return -1;
}

// "Previous run ended unexpectedly": the exit record that IS the previous run is of an abnormal kind, AND the run did not look
// finished from the inside (no "=== RUN END", or our crash marker) and the record is crash-type, or the process was in the foreground / visible when it died.
// A clean Quit (RUN END written) followed by Android reclaiming the cached process (LOW_MEMORY or SIGNALED, importance CACHED)
// matches neither, so it shows no banner. Returns the reason, or an empty string.
// The reasons that mean the app itself failed (as opposed to the system reclaiming a process: LOW_MEMORY, SIGNALED).
inline bool isCrashType(const QString& reason) {
    return reason == QLatin1String("CRASH") || reason == QLatin1String("CRASH_NATIVE") || reason == QLatin1String("ANR") ||
           reason == QLatin1String("INITIALIZATION_FAILURE") || reason == QLatin1String("EXCESSIVE_RESOURCE_USAGE");
}

inline QString bannerReason(const Info& info, const PreviousRun& prev, qint64 nowMs) {
    const int i = matchRecord(info, prev, nowMs);
    if (i < 0) return {};
    const Record& r = info.records[i];
    if (!isAbnormal(r.reason)) return {};
    const bool finishedFromInside = prev.run.hasRunEnd && !prev.run.hasCrashMarker;
    const bool wasInFront = r.importance == QLatin1String("FOREGROUND") || r.importance == QLatin1String("VISIBLE");
    // Nothing is shown for a run that finished by itself (RUN END, no crash marker), whatever the platform says happened to its process after.
    return (!finishedFromInside && (isCrashType(r.reason) || wasInFront)) ? r.reason : QString();
}

// ---- the sections ---------------------------------------------------------------------------------------------------------------

inline QString importanceHint(const QString& imp) { return imp.isEmpty() ? QStringLiteral("?") : imp; }

inline QString agoText(qint64 timestampMs, qint64 nowMs) {
    if (timestampMs <= 0 || nowMs < timestampMs) return {};
    const qint64 s = (nowMs - timestampMs) / 1000;
    if (s < 120) return QStringLiteral(" (%1 s ago)").arg(s);
    if (s < 7200) return QStringLiteral(" (%1 min ago)").arg(s / 60);
    if (s < 172800) return QStringLiteral(" (%1 h ago)").arg(s / 3600);
    return QStringLiteral(" (%1 days ago)").arg(s / 86400);
}

// "===== Android exit info =====" with the newest `maxRecords` exits. `prev` (optional) marks which exit is the previous run.
inline QString formatSection(const Info& info, qint64 nowMs, const PreviousRun* prev = nullptr, int maxRecords = kMaxRecords) {
    QString out = QStringLiteral("===== Android exit info (why previous processes ended; the server address may appear) =====\n");
    if (!info.available) {
        out += info.api > 0 && info.api < 30
                   ? QStringLiteral("not available: Android %1 does not record process exit reasons (needs Android 11 / API 30)\n").arg(info.api)
                   : QStringLiteral("not available%1\n").arg(info.error.isEmpty() ? QString() : QStringLiteral(": ") + info.error);
        return out;
    }
    if (info.records.isEmpty()) return out + QStringLiteral("no earlier exits recorded\n");
    const int matched = prev ? matchRecord(info, *prev, nowMs) : -1;
    const QString banner = prev ? bannerReason(info, *prev, nowMs) : QString();
    const int n = std::min<int>(maxRecords, info.records.size());
    for (int i = 0; i < n; i++) {
        const Record& r = info.records[i];
        const QString when = r.timestampMs > 0 ? QDateTime::fromMSecsSinceEpoch(r.timestampMs, Qt::UTC).toString(Qt::ISODate) : QStringLiteral("?");  // an ISO UTC time ends in Z
        out += QStringLiteral("#%1 %2%3 reason=%4 (%5) status=%6 importance=%7 pid=%8%9\n")
                   .arg(i + 1)
                   .arg(when)
                   .arg(agoText(r.timestampMs, nowMs))
                   .arg(r.reason.isEmpty() ? QStringLiteral("?") : r.reason)
                   .arg(r.reasonCode)
                   .arg(r.status)
                   .arg(importanceHint(r.importance))
                   .arg(r.pid)
                   .arg(i == matched ? QStringLiteral("  <- the previous run") : QString());
        if (!r.description.isEmpty()) out += QStringLiteral("    description: %1\n").arg(r.description.simplified().left(kDescriptionMaxChars));
        if (r.pssKb > 0 || r.rssKb > 0) out += QStringLiteral("    memory: pss=%1 MB rss=%2 MB\n").arg(r.pssKb / 1024).arg(r.rssKb / 1024);
        if (i == matched && !banner.isEmpty()) out += QStringLiteral("    -> the previous run did not end by itself\n");
        else if (i == matched && isAbnormal(r.reason)) out += QStringLiteral("    -> the process was reclaimed after the app had finished (no banner)\n");
        if (!r.trace.isEmpty()) {
            QString note;
            const QString ex = excerptTrace(r.trace, &note);
            out += QStringLiteral("    trace: %1\n").arg(note);
            if (!ex.isEmpty()) {
                QStringList lines = ex.split('\n');
                for (QString& l : lines) l = QStringLiteral("      ") + l;
                out += lines.join('\n') + QLatin1Char('\n');
            }
        } else if (!r.traceError.isEmpty()) {
            out += QStringLiteral("    trace: %1\n").arg(r.traceError);
        }
    }
    if (info.records.size() > n) out += QStringLiteral("(%1 older exits not shown)\n").arg(info.records.size() - n);
    if (prev && prev->found && matched < 0)
        out += prev->run.pid > 0 ? QStringLiteral("(no exit record has the previous run's pid %1: its record is missing or older)\n").arg(prev->run.pid)
                                 : QStringLiteral("(the previous run logged no pid and no exit record falls in its time window)\n");
    return out;
}

// The previous run's stretch of fugue.log: the lines between the second-to-last and the last "=== RUN START" (the last is this
// run, written by androidDiagSetup before the viewer can open). Empty string when there is no earlier run.
inline QString previousRunSection(const QString& logText, int maxLines = kPreviousRunLines) {
    QStringList lines = logText.split('\n');
    QList<int> starts;
    for (int i = 0; i < lines.size(); i++)
        if (lines[i].contains(QStringLiteral("=== RUN START"))) starts << i;
    if (starts.size() < 2) return QStringLiteral("===== previous run (fugue.log) =====\nno earlier run in the log\n");
    const int from = starts[starts.size() - 2], to = starts.last();
    QStringList run = lines.mid(from, to - from);
    while (!run.isEmpty() && run.constLast().trimmed().isEmpty()) run.removeLast();
    QString how = QStringLiteral("no RUN END and no crash marker: the process was killed from outside (swiped away, reclaimed for memory, or a crash with no handler)");
    for (const QString& l : run) {
        if (l.contains(QStringLiteral("=== RUN END"))) {
            how = l.trimmed();
            how.remove(QStringLiteral("==="));
            how = QStringLiteral("ended: ") + how.trimmed();
        }
    }
    for (const QString& l : run)
        if (l.contains(QStringLiteral("=== CRASH")) || l.contains(QStringLiteral("=== TERMINATE"))) {
            how = QStringLiteral("a crash marker is in the log (see the lines below)");
            break;
        }
    const int total = run.size();
    if (run.size() > maxLines) run = run.mid(run.size() - maxLines);
    return QStringLiteral("===== previous run (fugue.log, last %1 of %2 lines; %3) =====\n%4\n")
        .arg(run.size())
        .arg(total)
        .arg(how)
        .arg(run.join('\n'));
}

}  // namespace fugue::shell::exitinfo