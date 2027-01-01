// ownmemory: closeOwnMemory() keeps others of the same user out, and what such a process starts still ends with it.
#include "app/ownmemory.h"
#include "tests/testmain.h"
#include <QtTest>
#ifdef __linux__
#include <csignal>
#include <fcntl.h>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#endif

class OwnMemory : public QObject {
    Q_OBJECT
private slots:
    void childEndsWithIt() {
#ifndef __linux__
        QSKIP("Linux only");
#else
        int ready[2], alive[2];  // alive: held open by the grandchild alone, so it ends when that does
        QVERIFY(!pipe(ready) && !pipe(alive));
        const pid_t pid = fork();
        if (!pid) {
            fugue::closeOwnMemory();
            if (!fork()) {
                prctl(PR_SET_PDEATHSIG, SIGINT);
                close(ready[0]), close(alive[0]);
                dup2(ready[1], STDOUT_FILENO);
                execlp("sh", "sh", "-c", "echo; exec sleep 60", nullptr);
                _exit(1);
            }
            close(alive[1]), close(ready[1]);
            for (;;) pause();
        }
        close(ready[1]), close(alive[1]);
        char c = 0;
        QCOMPARE(read(ready[0], &c, 1), ssize_t(1));
        if (geteuid()) {
            const int fd = open(("/proc/" + std::to_string(pid) + "/environ").c_str(), O_RDONLY);
            QVERIFY(fd < 0 || read(fd, &c, 1) < 0);
            if (fd >= 0) close(fd);
        }
        kill(pid, SIGKILL);
        waitpid(pid, nullptr, 0);
        fcntl(alive[0], F_SETFL, O_NONBLOCK);
        QTRY_COMPARE_WITH_TIMEOUT(read(alive[0], &c, 1), ssize_t(0), 5000);
        close(ready[0]), close(alive[0]);
#endif
    }
};

FUGUE_TEST_GUILESS_MAIN(OwnMemory)
#include "ownmemory_test.moc"
