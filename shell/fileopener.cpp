#include "shell/fileopener.h"
#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QStringList>
#include <QThread>
#include <algorithm>
#include <utility>
#include "shell/filesaver.h"
#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace fugue::shell {

namespace {
constexpr size_t kMaxCopies = 16;
constexpr qsizetype kMaxCopiesBytes = 256 << 20;

bool isPng(const QByteArray& d) { return d.startsWith("\x89PNG\r\n\x1a\n"); }
bool isJpeg(const QByteArray& d) { return d.startsWith("\xff\xd8\xff"); }
bool isGif(const QByteArray& d) { return d.startsWith("GIF87a") || d.startsWith("GIF89a"); }
bool isBmp(const QByteArray& d) {
    // Two letters are little to go by: the reserved field is zero and the info header has one of its known sizes.
    static const QByteArray sizes("\x0c\x28\x34\x38\x40\x6c\x7c");
    return d.startsWith("BM") && d.size() > 26 && d.mid(6, 4) == QByteArray(4, '\0') && sizes.contains(d[14]) &&
           d.mid(15, 3) == QByteArray(3, '\0');
}
bool isOgg(const QByteArray& d) { return d.startsWith("OggS"); }
bool isWav(const QByteArray& d) { return d.startsWith("RIFF") && d.mid(8, 4) == "WAVE"; }
bool isMp3(const QByteArray& d) {
    if (d.startsWith("ID3")) return true;
    if (d.size() < 4) return false;
    const auto b = [&](int i) { return uint8_t(d[i]); };
    // A frame header: sync, a version, layer III, a bit rate and a sample rate.
    return b(0) == 0xff && (b(1) & 0xe0) == 0xe0 && (b(1) & 0x18) != 0x08 && (b(1) & 0x06) == 0x02 &&
           (b(2) & 0xf0) != 0xf0 && (b(2) & 0xf0) != 0 && (b(2) & 0x0c) != 0x0c;
}
bool isPdf(const QByteArray& d) { return d.startsWith("%PDF-"); }
bool isText(const QByteArray& d) {
    if (d.isEmpty() || d.contains('\0')) return false;
    // Some desktops choose the program by the content, whatever the name.
    const QByteArray start = (d.startsWith("\xef\xbb\xbf") ? d.mid(3, 256) : d.left(256)).trimmed().toLower();
    for (const char* other : {"#!", "mz",
                              "\x7f"
                              "elf",
                              "%pdf", "%!", "<!", "<?", "<html", "<head", "<body", "<title", "<meta", "<script",
                              "<style", "<iframe", "<svg", "{\\rtf", "[desktop entry]", "[internetshortcut]"})
        if (start.startsWith(other)) return false;
    return true;
}

// Everything that may be opened. SECURITY.md lists the same.
struct Kind {
    const char* extension;
    const char* words;
    bool (*is)(const QByteArray&);
};
constexpr Kind kKinds[] = {
    {"txt", "text file", isText},    {"log", "text file", isText},     {"png", "PNG picture", isPng},
    {"jpg", "JPEG picture", isJpeg}, {"jpeg", "JPEG picture", isJpeg}, {"gif", "GIF picture", isGif},
    {"bmp", "BMP picture", isBmp},   {"ogg", "Ogg sound", isOgg},      {"wav", "WAV sound", isWav},
    {"mp3", "MP3 sound", isMp3},     {"pdf", "PDF document", isPdf},
};

const Kind* kindOf(const QString& extension) {
    for (const Kind& k : kKinds)
        if (extension == QLatin1String(k.extension)) return &k;
    return nullptr;
}

// Names of devices on Windows, with any extension.
bool isDeviceName(const QString& name) {
    const QString stem = name.section('.', 0, 0).trimmed().toUpper();
    static const QStringList devices{"CON", "PRN", "AUX", "NUL", "CLOCK$", "CONIN$", "CONOUT$"};
    static const QString digits = QStringLiteral("0123456789\u00b9\u00b2\u00b3");
    return devices.contains(stem) ||
           (stem.size() == 4 && (stem.startsWith("COM") || stem.startsWith("LPT")) && digits.contains(stem[3]));
}
}  // namespace

QString openableKind(const QString& rawName, const QByteArray& data) {
    // Characters that are not shown can make a name look like another one.
    if (!std::all_of(rawName.begin(), rawName.end(), [](QChar c) { return c.isPrint(); })) return {};
    if (rawName.endsWith('.') || rawName.endsWith(' ')) return {};
    const QString name = safeFileName(rawName);
    const QStringList parts = name.split('.');
    if (parts.size() < 2 || isDeviceName(name)) return {};
    const Kind* kind = kindOf(parts.last().toLower());
    if (!kind || !kind->is(data)) return {};
    // A part in the middle may be a number, as in a date, or an extension of the table: any other word may be the real
    // extension of something else (x.exe.txt).
    for (const QString& part : parts.mid(1, parts.size() - 2))
        if (std::any_of(part.begin(), part.end(), [](QChar c) { return c.isLetter(); }) && !kindOf(part.toLower()))
            return {};
    return QString::fromLatin1(kind->words);
}

QString openableName(const QString& rawName) {
    const QString name = safeFileName(rawName);
    const qsizetype dot = name.lastIndexOf('.') + 1;
    return name.left(dot) + name.mid(dot).toLower();
}

bool writePrivateFile(const QString& path, const QByteArray& data) {
    QFile f(path);
    return f.open(QIODevice::WriteOnly | QIODevice::NewOnly, QFile::ReadOwner | QFile::WriteOwner) &&
           f.write(data) == data.size() && f.flush();
}

QByteArray internetMark() { return "[ZoneTransfer]\r\nZoneId=3\r\n"; }

#ifdef _WIN32
bool markFromInternet(const QString& path) {
    const std::wstring stream = (QDir::toNativeSeparators(path) + ":Zone.Identifier").toStdWString();
    const HANDLE h =
        CreateFileW(stream.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    const QByteArray mark = internetMark();
    DWORD n = 0;
    const bool ok = WriteFile(h, mark.constData(), DWORD(mark.size()), &n, nullptr) && n == DWORD(mark.size());
    return CloseHandle(h) && ok;
}

static qintptr tryLock(const QString& path) {
    const std::wstring p = QDir::toNativeSeparators(path).toStdWString();
    const HANDLE h = CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    return h == INVALID_HANDLE_VALUE ? -1 : qintptr(h);
}
FileLock::~FileLock() { CloseHandle(HANDLE(handle_)); }
#else
bool markFromInternet(const QString&) { return true; }

static qintptr tryLock(const QString& path) {
    const int fd = ::open(QFile::encodeName(path).constData(), O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return -1;
    if (::flock(fd, LOCK_EX | LOCK_NB) == 0) return fd;
    ::close(fd);
    return -1;
}
FileLock::~FileLock() { ::close(int(handle_)); }
#endif

std::unique_ptr<FileLock> FileLock::take(const QString& path, int waitMs) {
    const QDeadlineTimer end(waitMs);
    for (;;) {
        if (const qintptr h = tryLock(path); h != -1) return std::unique_ptr<FileLock>(new FileLock(h));
        if (end.hasExpired()) return nullptr;
        QThread::msleep(20);
    }
}

// <root>/.lock is held while a folder is made or removed, so that nobody takes a new one, not locked yet, for a leftover.
OpenedFiles::OpenedFiles(QString root) : root_(std::move(root)) {
    // The cache folder: in a Flatpak it is a real folder with the same path outside, which the desktop portal needs to
    // hand a file on. /tmp and ~/.fugue are not.
    if (root_.isEmpty()) root_ = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + "/opened";
    if (!QFileInfo::exists(root_)) return;
    const auto guard = FileLock::take(root_ + "/.lock", 1000);
    if (!guard) return;
    for (const QString& name : QDir(root_).entryList({"s-*"}, QDir::Dirs | QDir::NoSymLinks)) {
        const QString dir = root_ + '/' + name;
        if (FileLock::take(dir + "/.lock")) QDir(dir).removeRecursively();
    }
}

OpenedFiles::~OpenedFiles() {
    if (!dir_) return;
    const auto guard = FileLock::take(root_ + "/.lock", 1000);
    lock_.reset();  // Windows removes no open file
    dir_.reset();
}

bool OpenedFiles::begin() {
    if (lock_) return true;
    if (!QDir().mkpath(root_)) return false;
    QFile::setPermissions(root_, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    const auto guard = FileLock::take(root_ + "/.lock", 1000);
    if (!guard) return false;
    dir_ = std::make_unique<QTemporaryDir>(root_ + "/s-XXXXXX");
    if (dir_->isValid()) lock_ = FileLock::take(dir_->path() + "/.lock");
    if (!lock_) dir_.reset();
    return bool(lock_);
}

bool OpenedFiles::makeRoom(qsizetype size) {
    qsizetype held = size;
    for (const Copy& c : copies_) held += c.size;
    while (copies_.size() >= kMaxCopies || held > kMaxCopiesBytes) {
        if (copies_.empty() || copies_.front().age.elapsed() < loadingMs_) return false;
        if (!QDir(copies_.front().dir).removeRecursively()) return false;
        held -= copies_.front().size;
        copies_.pop_front();
    }
    return true;
}

QString OpenedFiles::add(const QString& name, const QByteArray& data) {
    if (!makeRoom(data.size()) || !begin()) return {};
    QTemporaryDir dir(dir_->path() + "/XXXXXX");
    const QString path = dir.filePath(name);
    if (!dir.isValid() || !writePrivateFile(path, data) || !markFromInternet(path)) return {};
    dir.setAutoRemove(false);
    copies_.push_back({dir.path(), data.size(), {}});
    copies_.back().age.start();
    return path;
}

}  // namespace fugue::shell
