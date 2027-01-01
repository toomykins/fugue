// The files of run(): which of them may be opened, and the private copies that are. The server chooses a file's name and
// bytes, so what is not known to be harmless can only be saved.
#pragma once
#include <QByteArray>
#include <QElapsedTimer>
#include <QString>
#include <QTemporaryDir>
#include <deque>
#include <memory>

namespace fugue::shell {

// What an openable file is, in words ("PNG picture"), or empty when it can only be saved. The last extension must be one
// of the table's, and the bytes must be of that kind. `rawName` is the name as the server gave it.
QString openableKind(const QString& rawName, const QByteArray& data);
// What the copy of an openable file is called: the safe name, with its extension in lower case.
QString openableName(const QString& rawName);

// Creates the file, readable and writable by its owner only. False if anything is there already, a link included.
bool writePrivateFile(const QString& path, const QByteArray& data);

// Windows' mark of a file from the internet, the text of its Zone.Identifier stream.
QByteArray internetMark();
// Marks the file so. True where there is no such mark (not Windows).
bool markFromInternet(const QString& path);

// A lock on a file that ends with the process. Unlike QLockFile it asks no process id: Flatpak instances have the same
// ones.
class FileLock {
public:
    ~FileLock();
    static std::unique_ptr<FileLock> take(const QString& path, int waitMs = 0);

private:
    explicit FileLock(qintptr handle) : handle_(handle) {}
    FileLock(const FileLock&) = delete;
    FileLock& operator=(const FileLock&) = delete;
    qintptr handle_;
};

// The copies this process has opened: <root>/s-<random>/<random>/<name>. They go when it ends, since a program may load
// one at any time, and those of a process that crashed go when the next one starts.
class OpenedFiles {
public:
    explicit OpenedFiles(QString root = {});
    ~OpenedFiles();
    // The path of a new copy, or empty. `name` is openableName()'s. When too much is held the oldest copies go, unless
    // they were opened a moment ago.
    QString add(const QString& name, const QByteArray& data);
    void setLoadingTimeForTest(int ms) { loadingMs_ = ms; }

private:
    struct Copy {
        QString dir;
        qsizetype size;
        QElapsedTimer age;
    };
    bool makeRoom(qsizetype size);
    bool begin();
    QString root_;
    std::unique_ptr<QTemporaryDir> dir_;
    std::unique_ptr<FileLock> lock_;  // held: dir_ is in use
    std::deque<Copy> copies_;
    int loadingMs_ = 60000;
};

}  // namespace fugue::shell
