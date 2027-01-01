#include "audio/note.h"
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <chrono>
#include <map>
#include <mutex>

namespace fugue::audio {

namespace {
// Never destroyed. On Android the Java UI thread calls into native code (an audio-focus change, an app-state change)
// while the activity closes, after the main thread returned and static destruction began; a lock on a destroyed
// std::mutex aborts the process ("FORTIFY: pthread_mutex_lock called on a destroyed mutex").
struct NoteState {
    std::mutex mu;
    std::FILE* file = nullptr;
    std::string path;
    std::mutex limitMu;  // noteLimited's slots
    struct Slot {
        int64_t lastMs = -1;
        int suppressed = 0;
    };
    std::map<std::string, Slot> slots;
};
NoteState& state() {
    static NoteState* s = new NoteState;  // intentionally leaked
    return *s;
}
}  // namespace

bool setNoteFile(const std::string& p, std::string* err) {
    NoteState& st = state();
    std::lock_guard<std::mutex> g(st.mu);
    if (st.file) {
        std::fclose(st.file);
        st.file = nullptr;
    }
    st.path.clear();
    if (p.empty()) return true;
    st.file = std::fopen(p.c_str(), "w");
    if (!st.file) {
        if (err) *err = "open " + p + ": " + std::strerror(errno);
        return false;
    }
    st.path = p;
    return true;
}

std::string noteFile() {
    NoteState& st = state();
    std::lock_guard<std::mutex> g(st.mu);
    return st.path;
}

void note(const std::string& line) {
    NoteState& st = state();
    std::lock_guard<std::mutex> g(st.mu);
    std::fprintf(stderr, "[audio] %s\n", line.c_str());
    if (!st.file) return;
    std::time_t t = std::time(nullptr);
    char ts[32] = "";
    std::tm tm{};
#if defined(_WIN32)
    bool ok = localtime_s(&tm, &t) == 0;
#else
    bool ok = localtime_r(&t, &tm) != nullptr;
#endif
    if (ok) std::strftime(ts, sizeof ts, "%Y-%m-%d %H:%M:%S", &tm);
    std::fprintf(st.file, "%s %s\n", ts, line.c_str());
    std::fflush(st.file);
}

void noteLimited(const std::string& key, const std::string& line, int64_t minIntervalMs) {
    NoteState& st = state();
    const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    int more = 0;
    {
        std::lock_guard<std::mutex> g(st.limitMu);
        NoteState::Slot& s = st.slots[key];
        if (s.lastMs >= 0 && now - s.lastMs < minIntervalMs) {
            s.suppressed++;
            return;
        }
        more = s.suppressed;
        s.suppressed = 0;
        s.lastMs = now;
    }
    note(more ? line + " (+" + std::to_string(more) + " more)" : line);
}

}  // namespace fugue::audio
