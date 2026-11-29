// Admission for the session worker's bounded input queue.
#pragma once
#include <algorithm>
#include <cstddef>

namespace fugue::app {
constexpr size_t kInboxSoft = 4096;   // above this, hover-class jobs are shed
constexpr size_t kInboxHard = 16384;  // above this, only releases are still taken
// Room for one more job. At the soft bound, queued hover-class jobs are erased (oldest history carries nothing a later
// observation does not); a release is never refused below the hard bound's own 2x, a click not below the hard bound.
// Returns false when the new job must be dropped.
template <class Queue, class Droppable>
bool admitJob(Queue& q, bool droppable, bool release, Droppable isDroppable) {
    if (q.size() >= kInboxSoft) {
        std::erase_if(q, isDroppable);
        if (droppable && q.size() >= kInboxSoft) return false;
    }
    return q.size() < (release ? 2 * kInboxHard : kInboxHard);
}
}  // namespace fugue::app
