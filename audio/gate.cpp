#include "audio/gate.h"

namespace fugue::audio {

PlayGate& PlayGate::instance() {
    // Never destroyed: Android's Java UI thread calls nativeFocusChanged while the activity closes, after static
    // destruction began; a lock on the destroyed gate's mutex aborts ("pthread_mutex_lock called on a destroyed mutex").
    static PlayGate* g = new PlayGate;
    return *g;
}

}  // namespace fugue::audio
