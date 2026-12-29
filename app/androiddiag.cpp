// Android-only persistent diagnostics. Everything here is Android app-target only; desktop builds exclude it.
#include "app/androiddiag.h"
#include "app/androidexit.h"
#include "shell/exitinfo.h"
#include "shell/compactdiag.h"
#include "account/store.h"
#include "shell/logredact.h"
#include "fugue_version.h"
#include <QDateTime>
#include <QMutex>
#include <QMutexLocker>
#include <QSettings>
#include <QStringList>
#include "account/keyblock.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSysInfo>
#include <QTextStream>
#include <QtGlobal>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <link.h>
#include <string>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <unwind.h>

namespace fugue::app {
namespace {

int g_logFd = -1;
QtMessageHandler g_prevHandler = nullptr;
std::chrono::steady_clock::time_point g_started{};
bool g_startedValid = false;
bool g_previousRunCrashed = false;

// Loaded-module snapshot for the async-signal-safe crash handler: fixed storage, double-buffered so a normal-context
// refresh can pick up later dlopen'd libraries while the handler reads the previously active table.
constexpr int kMaxModules = 1024;
constexpr int kMaxModuleName = 128;
constexpr int kMaxCrashFrames = 32;
struct ModuleEntry {
    uintptr_t base = 0;  // dlpi_addr (load bias): pc - base is the ELF-relative address for llvm-symbolizer
    uintptr_t start = 0;
    uintptr_t end = 0;
    char name[kMaxModuleName] = {};
};
struct ModuleTable {
    ModuleEntry entries[kMaxModules];
    int count = 0;
};
ModuleTable g_moduleTables[2];
int g_activeTable = 0;  // accessed with __atomic_* (release publish / acquire read)
QString g_stateDir;

struct UnwindState {
    uintptr_t pcs[kMaxCrashFrames];
    int count = 0;
};

long currentTid() {
    return long(::syscall(SYS_gettid));
}

void rawWrite(int fd, const char* data, size_t size) {
    if (fd < 0) return;
    while (size > 0) {
        const ssize_t n = ::write(fd, data, size);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            break;
        }
        data += n;
        size -= size_t(n);
    }
}

void appendDigits(char* buf, size_t& n, unsigned value) {
    char tmp[16];
    size_t k = 0;
    do {
        tmp[k++] = char('0' + value % 10);
        value /= 10;
    } while (value && k < sizeof tmp);
    while (k) buf[n++] = tmp[--k];
}

void appendStr(char* buf, size_t& n, size_t cap, const char* s) {
    while (*s && n + 1 < cap) buf[n++] = *s++;
}

void appendHex(char* buf, size_t& n, size_t cap, uintptr_t value) {
    static const char digits[] = "0123456789abcdef";
    char tmp[2 * sizeof(uintptr_t) + 1];
    int k = 0;
    do {
        tmp[k++] = digits[value & 0xf];
        value >>= 4;
    } while (value && k < int(sizeof tmp));
    while (k > 0 && n + 2 < cap) buf[n++] = tmp[--k];
}

const ModuleEntry* moduleForPc(uintptr_t pc) {
    const int active = __atomic_load_n(&g_activeTable, __ATOMIC_ACQUIRE);
    const ModuleTable& table = g_moduleTables[active];
    for (int i = 0; i < table.count; ++i) {
        const ModuleEntry& m = table.entries[i];
        if (pc >= m.start && pc < m.end) return &m;
    }
    return nullptr;
}

_Unwind_Reason_Code unwindCallback(struct _Unwind_Context* ctx, void* arg) {
    auto* st = static_cast<UnwindState*>(arg);
    if (st->count >= kMaxCrashFrames) return _URC_END_OF_STACK;
    const uintptr_t pc = uintptr_t(_Unwind_GetIP(ctx));
    if (pc) st->pcs[st->count++] = pc;
    return _URC_NO_REASON;
}

void crashSignalHandler(int sig) {
    char buf[160];
    size_t n = 0;
    appendStr(buf, n, sizeof buf, "\n=== CRASH: signal ");
    appendDigits(buf, n, unsigned(sig));
    appendStr(buf, n, sizeof buf, " tid=");
    appendDigits(buf, n, unsigned(currentTid()));
    appendStr(buf, n, sizeof buf, " ===\n");
    rawWrite(g_logFd >= 0 ? g_logFd : STDERR_FILENO, buf, n);

    UnwindState st;
    _Unwind_Backtrace(unwindCallback, &st);  // no allocation; unwinds the crashing thread's stack
    for (int i = 0; i < st.count; ++i) {
        const uintptr_t pc = st.pcs[i];
        const ModuleEntry* mod = moduleForPc(pc);
        char line[320];
        size_t k = 0;
        appendStr(line, k, sizeof line, "  #");
        appendDigits(line, k, unsigned(i));
        appendStr(line, k, sizeof line, " pc=0x");
        appendHex(line, k, sizeof line, pc);
        if (mod) {
            appendStr(line, k, sizeof line, " module=");
            appendStr(line, k, sizeof line, mod->name);
            appendStr(line, k, sizeof line, " +0x");
            appendHex(line, k, sizeof line, pc - mod->base);
        } else {
            appendStr(line, k, sizeof line, " unknown");
        }
        appendStr(line, k, sizeof line, "\n");
        rawWrite(g_logFd >= 0 ? g_logFd : STDERR_FILENO, line, k);
    }
    // Restore the default disposition and re-raise so Android records the native crash.
    struct sigaction sa {};
    sa.sa_handler = SIG_DFL;
    sigemptyset(&sa.sa_mask);
    ::sigaction(sig, &sa, nullptr);
    ::raise(sig);
}

struct SnapshotContext {
    ModuleTable* table = nullptr;
    int count = 0;
    bool truncated = false;
};

int moduleSnapshotCallback(struct dl_phdr_info* info, size_t, void* data) {
    auto* ctx = static_cast<SnapshotContext*>(data);
    if (!info || !ctx || !ctx->table) return 0;
    if (ctx->count >= kMaxModules) {
        ctx->truncated = true;
        return 1;  // stop iteration; table full
    }
    uintptr_t lo = UINTPTR_MAX, hi = 0;
    for (int i = 0; i < info->dlpi_phnum; ++i) {
        const auto& ph = info->dlpi_phdr[i];
        if (ph.p_type != PT_LOAD) continue;
        const uintptr_t v = uintptr_t(ph.p_vaddr);
        if (v < lo) lo = v;
        const uintptr_t e = v + uintptr_t(ph.p_memsz);
        if (e > hi) hi = e;
    }
    if (lo == UINTPTR_MAX) return 0;
    ModuleEntry& m = ctx->table->entries[ctx->count];
    m.base = uintptr_t(info->dlpi_addr);
    m.start = m.base + lo;
    m.end = m.base + hi;
    const char* name = (info->dlpi_name && info->dlpi_name[0]) ? info->dlpi_name : "main";
    const char* base = name;
    for (const char* p = name; *p; ++p)
        if (*p == '/') base = p + 1;
    size_t k = 0;
    while (base[k] && k + 1 < kMaxModuleName) {
        m.name[k] = base[k];
        ++k;
    }
    m.name[k] = '\0';
    ++ctx->count;
    return 0;
}

bool tableHas(const ModuleTable& table, const char* needle) {
    for (int i = 0; i < table.count; ++i)
        if (std::strstr(table.entries[i].name, needle)) return true;
    return false;
}

void snapshotModules(const char* reason) {
    const int previousActive = __atomic_load_n(&g_activeTable, __ATOMIC_ACQUIRE);
    const int inactive = 1 - previousActive;
    ModuleTable& table = g_moduleTables[inactive];
    table.count = 0;
    SnapshotContext ctx{&table, 0, false};
    ::dl_iterate_phdr(moduleSnapshotCallback, &ctx);
    table.count = ctx.count;  // publish count before flipping the active index
    __atomic_store_n(&g_activeTable, inactive, __ATOMIC_RELEASE);
    std::fprintf(stderr,
                 "[android][tid=%ld] modules %s: count=%d prev=%d truncated=%d "
                 "libfugue=%d widgets=%d gui=%d core=%d android=%d libc++=%d platform=%d\n",
                 currentTid(), reason ? reason : "refresh", table.count, g_moduleTables[previousActive].count,
                 ctx.truncated ? 1 : 0, tableHas(table, "libfugue-android") ? 1 : 0,
                 tableHas(table, "libQt6Widgets") ? 1 : 0, tableHas(table, "libQt6Gui") ? 1 : 0,
                 tableHas(table, "libQt6Core") ? 1 : 0, tableHas(table, "libQt6Android") ? 1 : 0,
                 tableHas(table, "libc++_shared") ? 1 : 0, tableHas(table, "libplugins_platforms_qtforandroid") ? 1 : 0);
    std::fflush(stderr);
}

void terminateHandler() {
    static const char marker[] = "\n=== TERMINATE ===\n";
    rawWrite(g_logFd >= 0 ? g_logFd : STDERR_FILENO, marker, sizeof marker - 1);
    std::abort();
}

void qtMessageHandler(QtMsgType type, const QMessageLogContext& ctx, const QString& msg) {
    const char* level = "DEBUG";
    switch (type) {
        case QtDebugMsg: level = "DEBUG"; break;
        case QtInfoMsg: level = "INFO"; break;
        case QtWarningMsg: level = "WARN"; break;
        case QtCriticalMsg: level = "CRITICAL"; break;
        case QtFatalMsg: level = "FATAL"; break;
    }
    const QByteArray body = msg.toUtf8();
    const QByteArray line = QByteArray("=== Qt ") + level + " tid=" + QByteArray::number(currentTid()) + " " + body +
                            "\n";
    rawWrite(g_logFd >= 0 ? g_logFd : STDERR_FILENO, line.constData(), size_t(line.size()));
    if (g_prevHandler) g_prevHandler(type, ctx, msg);
}

void rotateLogIfNeeded(const QString& logPath) {
    constexpr qint64 kLimit = 1024 * 1024;
    constexpr qint64 kKeep = 512 * 1024;
    QFileInfo info(logPath);
    if (!info.exists() || info.size() <= kLimit) return;
    QFile f(logPath);
    if (!f.open(QIODevice::ReadOnly)) return;
    const qint64 size = f.size();
    if (!f.seek(qMax<qint64>(0, size - kKeep))) {
        f.close();
        return;
    }
    QByteArray tail = f.readAll();
    f.close();
    // Start at a line boundary so the kept tail is readable.
    const int nl = tail.indexOf('\n');
    if (nl >= 0 && nl + 1 < tail.size()) tail = tail.mid(nl + 1);
    std::string out = "=== log rotated; kept last " + std::to_string(tail.size()) + " bytes ===\n";
    out.append(tail.constData(), size_t(tail.size()));
    std::string err;
    account::atomicWrite(logPath.toStdString(), out, &err);
}

QString readTailLabeled(const QString& path, const QString& label, int maxLines) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return QStringLiteral("===== %1 (missing or unreadable) =====\n").arg(label);
    const qint64 size = f.size();
    constexpr qint64 kReadCap = 512 * 1024;
    if (size > kReadCap) f.seek(size - kReadCap);
    QString text = QString::fromUtf8(f.readAll());
    QStringList lines = text.split('\n');
    if (size > kReadCap && !lines.isEmpty()) lines.removeFirst();  // partial first line
    while (!lines.isEmpty() && lines.constLast().isEmpty()) lines.removeLast();
    if (lines.size() > maxLines) lines = lines.mid(lines.size() - maxLines);
    return QStringLiteral("===== %1 (last %2 lines) =====\n%3\n").arg(label).arg(lines.size()).arg(lines.join('\n'));
}

QString readFugueLogCrashAware(const QString& path, int maxNormalLines, int maxCrashLines) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return QStringLiteral("===== fugue.log (missing or unreadable) =====\n");
    QStringList lines = QString::fromUtf8(f.readAll()).split('\n');
    while (!lines.isEmpty() && lines.constLast().isEmpty()) lines.removeLast();
    // Only the current run (after the last RUN START) may select a crash trace; otherwise an old crash marker from a
    // previous run would keep the viewer stuck on that stale trace instead of showing this run's lines.
    int runStartIdx = -1;
    for (int i = 0; i < lines.size(); ++i)
        if (lines[i].contains(QStringLiteral("=== RUN START"))) runStartIdx = i;
    const int searchFrom = runStartIdx >= 0 ? runStartIdx + 1 : 0;
    int crashIdx = -1;
    for (int i = searchFrom; i < lines.size(); ++i)
        if (lines[i].contains(QStringLiteral("=== CRASH")) || lines[i].contains(QStringLiteral("=== TERMINATE")))
            crashIdx = i;
    if (crashIdx >= 0) {
        // Include the current run's crash marker + frames through EOF, plus up to 120 preceding lines, capped
        // ~maxCrashLines; never reach back into a previous run.
        const int total = lines.size();
        const int cap = qMax(40, maxCrashLines);
        const int floorIdx = runStartIdx >= 0 ? runStartIdx : 0;
        int start = qMax(floorIdx, crashIdx - 120);
        if (total - start > cap) {
            start = qMax(floorIdx, total - cap);
            if (start > crashIdx) start = crashIdx;  // never drop the crash marker itself
        }
        const int end = qMin(total, start + cap);
        const QStringList shown = lines.mid(start, end - start);
        const QString scope = runStartIdx >= 0 ? QStringLiteral("current run") : QStringLiteral("whole log");
        return QStringLiteral("===== fugue.log (Crash trace - %1; marker at line %2 of %3; lines %4-%5) =====\n%6\n")
            .arg(scope)
            .arg(crashIdx + 1)
            .arg(total)
            .arg(start + 1)
            .arg(end)
            .arg(shown.join('\n'));
    }
    if (runStartIdx >= 0) {
        QStringList current = lines.mid(runStartIdx);
        if (current.size() > maxNormalLines) current = current.mid(current.size() - maxNormalLines);
        return QStringLiteral("===== fugue.log (current run, last %1 lines) =====\n%2\n")
            .arg(current.size())
            .arg(current.join('\n'));
    }
    if (lines.size() > maxNormalLines) lines = lines.mid(lines.size() - maxNormalLines);
    return QStringLiteral("===== fugue.log (last %1 lines) =====\n%2\n").arg(lines.size()).arg(lines.join('\n'));
}

}  // namespace

QString androidDiagLogPath(const QString& stateDir) { return QDir(stateDir).filePath(QStringLiteral("fugue.log")); }

namespace {
shell::exitinfo::PreviousRun g_previousRun;  // the run before this one, read before this run writes anything

shell::exitinfo::PreviousRun readPreviousRun(const QString& logPath) {
    QFile f(logPath);
    if (!f.open(QIODevice::ReadOnly)) return {};
    const qint64 size = f.size();
    if (size > 1024 * 1024) f.seek(size - 1024 * 1024);
    return shell::exitinfo::previousRunOf(QString::fromUtf8(f.readAll()), false);
}

bool scanLastRunCrashed(const QString& logPath) {
    QFile f(logPath);
    if (!f.open(QIODevice::ReadOnly)) return false;
    const qint64 size = f.size();
    constexpr qint64 kScanCap = 1024 * 1024;
    if (size > kScanCap && !f.seek(size - kScanCap)) return false;
    const QByteArray data = f.readAll();
    const int start = data.lastIndexOf("=== RUN START");
    if (start < 0) return false;
    const QByteArray last = data.mid(start);
    return last.contains("=== CRASH:") || last.contains("=== TERMINATE ===");
}
}  // namespace

void androidDiagSetup(const QString& stateDir) {
    QDir().mkpath(stateDir);
    g_stateDir = stateDir;
    shell::compactdiag::setPersistPath(QDir(stateDir).filePath(QStringLiteral("compactdiag.txt")));
    const QString logPath = androidDiagLogPath(stateDir);
    g_previousRunCrashed = scanLastRunCrashed(logPath);  // before rotating/appending this run
    g_previousRun = readPreviousRun(logPath);
    rotateLogIfNeeded(logPath);

    const int fd = ::open(logPath.toUtf8().constData(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
    if (fd >= 0) {
        if (fd != STDERR_FILENO) {
            ::dup2(fd, STDERR_FILENO);
            ::close(fd);
        }
        g_logFd = STDERR_FILENO;
    } else {
        g_logFd = STDERR_FILENO;
    }
    std::setvbuf(stderr, nullptr, _IONBF, 0);
    g_started = std::chrono::steady_clock::now();
    g_startedValid = true;

    const QString when = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
#if defined(__aarch64__)
    const char* abi = "arm64-v8a";
#elif defined(__arm__)
    const char* abi = "armeabi-v7a";
#elif defined(__x86_64__)
    const char* abi = "x86_64";
#else
    const char* abi = "unknown";
#endif
    std::fprintf(stderr, "\n=== RUN START %s pid=%ld ===\n", when.toUtf8().constData(), long(::getpid()));
    std::fprintf(stderr,
                 "[android] version=%s pid=%ld tid=%ld device=%s product=%s/%s android=%s abi=%s kernel=%s %s\n",
                 fugue::kVersion, long(::getpid()), currentTid(),
                 QSysInfo::prettyProductName().toUtf8().constData(), QSysInfo::productType().toUtf8().constData(),
                 QSysInfo::productVersion().toUtf8().constData(), QSysInfo::productVersion().toUtf8().constData(), abi,
                 QSysInfo::kernelType().toUtf8().constData(), QSysInfo::kernelVersion().toUtf8().constData());
    std::fprintf(stderr, "[android] stateDir=%s log=%s\n", stateDir.toUtf8().constData(),
                 logPath.toUtf8().constData());
    snapshotModules("startup");
    androidDiagDumpMaps("startup");

    g_prevHandler = qInstallMessageHandler(qtMessageHandler);
    std::set_terminate(terminateHandler);
    struct sigaction sa {};
    sa.sa_handler = crashSignalHandler;
    sigemptyset(&sa.sa_mask);
    ::sigaction(SIGSEGV, &sa, nullptr);
    ::sigaction(SIGABRT, &sa, nullptr);
    ::sigaction(SIGBUS, &sa, nullptr);
    ::sigaction(SIGILL, &sa, nullptr);
    ::sigaction(SIGFPE, &sa, nullptr);
}

void androidDiagSnapshotModules(const char* reason) { snapshotModules(reason); }

void androidDiagDumpMaps(const char* label) {
    const char* tag = label && *label ? label : "maps";
    const QString mapsPath = QDir(g_stateDir).filePath(QStringLiteral("maps.log"));
    const QString when = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    QByteArray maps;
    QFile in(QStringLiteral("/proc/self/maps"));
    if (in.open(QIODevice::ReadOnly)) maps = in.readAll();
    if (!maps.endsWith('\n')) maps.append('\n');
    QByteArray block;
    block += QStringLiteral("\n===== /proc/self/maps (%1) %2 =====\n")
                 .arg(QString::fromLatin1(tag), when)
                 .toUtf8();
    block += maps;
    block += QStringLiteral("===== end /proc/self/maps (%1) =====\n").arg(QString::fromLatin1(tag)).toUtf8();

    const bool overwrite = std::strcmp(tag, "startup") == 0;
    bool ok = false;
    if (overwrite) {
        QFile out(mapsPath);
        if (out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            ok = out.write(block) == block.size();
            out.flush();
            out.close();
        }
    } else {
        constexpr qint64 kMapsLimit = 1024 * 1024;
        QFileInfo info(mapsPath);
        if (info.exists() && info.size() + block.size() > kMapsLimit) {
            QFile old(mapsPath);
            QByteArray keep;
            if (old.open(QIODevice::ReadOnly)) {
                if (info.size() > 512 * 1024) old.seek(info.size() - 512 * 1024);
                keep = old.readAll();
                old.close();
            }
            const int nl = keep.indexOf('\n');
            if (nl >= 0 && nl + 1 < keep.size()) keep = keep.mid(nl + 1);
            QFile trimmed(mapsPath);
            if (trimmed.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                trimmed.write("=== maps.log trimmed; kept tail ===\n");
                trimmed.write(keep);
                trimmed.close();
            }
        }
        QFile out(mapsPath);
        if (out.open(QIODevice::WriteOnly | QIODevice::Append)) {
            ok = out.write(block) == block.size();
            out.flush();
            out.close();
        }
    }
    if (ok) {
        std::fprintf(stderr, "[android] maps snapshot (%s) -> maps.log (%lld bytes)\n", tag,
                     static_cast<long long>(block.size()));
    } else {
        std::fprintf(stderr, "[android] maps snapshot (%s) -> maps.log FAILED\n", tag);
    }
    std::fflush(stderr);
}

void androidDiagCheckpoint(const QString& text) {
    long ms = 0;
    if (g_startedValid)
        ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - g_started).count();
    std::fprintf(stderr, "[android][tid=%ld][+%ldms] %s\n", currentTid(), ms, text.toUtf8().constData());
    std::fflush(stderr);
}

void androidDiagFinish(int rc) {
    const QString when = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    std::fprintf(stderr, "=== RUN END rc=%d %s ===\n", rc, when.toUtf8().constData());
    std::fflush(stderr);
}

bool androidDiagPreviousRunCrashed(const QString&) {
    return g_previousRunCrashed || !androidDiagPreviousRunReason().isEmpty();
}

QString androidDiagPreviousRunReason() {
    // The exit record is matched to the previous run by pid (logged at RUN START), see shell/exitinfo.h bannerReason.
    return shell::exitinfo::bannerReason(androidExitInfo(), g_previousRun, QDateTime::currentMSecsSinceEpoch());
}

namespace {
// Never destroyed (like audio/note.cpp): a late caller during static destruction must not lock a dead mutex.
QMutex& g_knownMutex = *new QMutex;
QStringList& g_knownAccounts = *new QStringList;
}  // namespace

void androidDiagAddKnownAccount(const QString& account) {
    const QString a = account.trimmed();
    if (a.isEmpty()) return;
    QMutexLocker lock(&g_knownMutex);
    if (!g_knownAccounts.contains(a)) g_knownAccounts << a;
}

QString androidDiagReadTail(const QString& stateDir, int maxLines) {
    if (maxLines < 20) maxLines = 20;
    const int appLines = maxLines * 3 / 4;
    const int sessionLines = maxLines - appLines;
    QString out = shell::compactdiag::section();
    // The previous run first (what a bug report needs when the app died): the platform's exit record, then the tail of the
    // previous run's own log. The current run follows, as before.
    {
        QFile lf(androidDiagLogPath(stateDir));
        QString whole;
        if (lf.open(QIODevice::ReadOnly)) {
            const qint64 sz = lf.size();
            if (sz > 1024 * 1024) lf.seek(sz - 1024 * 1024);  // two runs fit in this; the log rotates at 1 MB anyway
            whole = QString::fromUtf8(lf.readAll());
        }
        const shell::exitinfo::PreviousRun prev = shell::exitinfo::previousRunOf(whole, true);
        out += shell::exitinfo::formatSection(androidExitInfo(), QDateTime::currentMSecsSinceEpoch(), &prev);
        out += shell::exitinfo::previousRunSection(whole, shell::exitinfo::kPreviousRunLines);
    }
    out += readFugueLogCrashAware(androidDiagLogPath(stateDir), appLines, 600);
    out += readTailLabeled(QDir(stateDir).filePath(QStringLiteral("session.log")), QStringLiteral("session.log"),
                           sessionLines);
    // maps.log (memory layout) is deliberately never read here; it stays on disk for local debugging only.
    // The viewer and Copy share this text, so it is redacted once, here (shell/logredact.h).
    // Known accounts: whatever this run recorded, the saved sign-in (settings.ini) and the key.txt names.
    QStringList known;
    {
        QMutexLocker lock(&g_knownMutex);
        known = g_knownAccounts;
    }
    known << QSettings(QDir(stateDir).filePath(QStringLiteral("settings.ini")), QSettings::IniFormat)
                 .value(QStringLiteral("account"))
                 .toString();
    QFile kf(QDir(stateDir).filePath(QStringLiteral("key.txt")));
    if (kf.open(QIODevice::ReadOnly))
        for (const std::string& n : account::keyNames(kf.readAll().toStdString())) known << QString::fromStdString(n);
    return shell::logredact::redactLog(out, known);
}

}  // namespace fugue::app
