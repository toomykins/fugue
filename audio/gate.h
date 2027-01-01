// Output gate: whether a device sink should be producing sound right now. Pure logic (no Qt, no Android), so the
// app-state and audio-focus decisions are unit-tested on the host; androidsink.cpp consults it on every write.
//
// - App state: Qt::ApplicationState as an int (Suspended 0, Hidden 1, Inactive 2, Active 4). Only Active plays; the
//   app glue (app/androidaudio.cpp) forwards QGuiApplication::applicationStateChanged. Default is Active, so a platform
//   that never reports a state (every desktop) is never gated.
// - Focus: FocusMachine below. Focus is held only while the app is Active.
// - Focus hook: a function the platform glue installs so the Qt-free sink can acquire/abandon audio focus.
#pragma once
#include <atomic>
#include <cstdint>
#include <mutex>

namespace fugue::audio {

constexpr int kAppSuspended = 0, kAppHidden = 1, kAppInactive = 2, kAppActive = 4;

enum class OutputStep { Keep, Pause, Resume };
// What a sink that is `running` (stream started) must do when the gate says `shouldPlay`.
constexpr OutputStep nextStep(bool running, bool shouldPlay) {
    return running == shouldPlay ? OutputStep::Keep : (shouldPlay ? OutputStep::Resume : OutputStep::Pause);
}

// AudioManager.AUDIOFOCUS_* codes the Java listener forwards.
constexpr int kFocusGain = 1, kFocusLoss = -1, kFocusLossTransient = -2, kFocusLossCanDuck = -3;

// The audio-focus state machine. The sink performs the side effects it asks for (nextAction) and reports the outcome;
// the Java listener feeds onFocusChange from another thread, hence the mutex.
//
//   None          no focus held (not asked yet, or abandoned). While the app is Active the sink requests it.
//   Granted       held; plays.
//   TransientLost call/alarm took it; output pauses until GAIN (or until the app is backgrounded, which abandons it).
//   PermanentLost another app took it for good; no GAIN will ever come, so keep playing (the system mixes/ducks) and do
//                 not re-ask until the app has been backgrounded.
//   Refused       the request failed (e.g. mid-call): stay paused; retry on the next GAIN, the next return to Active,
//                 and every kRetryMs while Active.
//
// Abandoning ALWAYS resets to None, so a loss that was pending when the app went to the background cannot outlive the
// focus it belonged to (no GAIN arrives for an abandoned request).
class FocusMachine {
public:
    // Requesting: the sink is inside the (blocking) request call. Callbacks and app-state changes can land in that
    // window, so they are recorded and reconciled when the request completes (onRequest).
    enum class State { None, Requesting, Granted, TransientLost, PermanentLost, Refused };
    enum class Action { None, Request, Abandon };
    static constexpr int64_t kRetryMs = 3000;

    // Mirrors the app state. Going inactive drops whatever focus state there was and schedules an abandon if any was
    // held; coming back resets Refused so the next nextAction() asks again.
    void setActive(bool active) {
        std::lock_guard<std::mutex> g(mu_);
        if (active_ == active) return;
        active_ = active;
        if (!active) {
            if (held(state_)) abandonPending_ = true;
            // A request in flight stays Requesting: if it is granted, onRequest sees the app is inactive and abandons.
            if (state_ != State::Requesting) state_ = State::None;
        } else if (state_ == State::Refused) {
            state_ = State::None;
        }
    }
    // The side effect the sink must perform next ("None" = nothing). Abandon is checked first, so a background/foreground
    // bounce shorter than one write still abandons and then re-requests.
    Action nextAction(int64_t nowMs) {
        std::lock_guard<std::mutex> g(mu_);
        if (abandonPending_) return Action::Abandon;
        if (!active_) return Action::None;
        if (state_ == State::None || (state_ == State::Refused && nowMs >= retryAtMs_)) {
            state_ = State::Requesting;  // the caller is about to call the system; onRequest closes the window
            earlyLoss_ = EarlyLoss::None;
            return Action::Request;
        }
        return Action::None;
    }
    // The outcome of the request nextAction() returned. Reconciles what happened while it was in flight:
    //  - backgrounded meanwhile: a grant is focus we now hold while inactive, so it is abandoned next (no leak);
    //  - a loss callback that arrived before the grant was recorded wins over the grant (no playing over a call).
    void onRequest(bool granted, int64_t nowMs) {
        std::lock_guard<std::mutex> g(mu_);
        const EarlyLoss early = earlyLoss_;
        earlyLoss_ = EarlyLoss::None;
        if (!granted) {
            state_ = active_ ? State::Refused : State::None;
            retryAtMs_ = nowMs + kRetryMs;
            return;
        }
        if (!active_) {
            state_ = State::None;
            abandonPending_ = true;
            return;
        }
        state_ = early == EarlyLoss::Transient   ? State::TransientLost
                 : early == EarlyLoss::Permanent ? State::PermanentLost
                                                 : State::Granted;
    }
    void onAbandoned() {
        std::lock_guard<std::mutex> g(mu_);
        abandonPending_ = false;
        state_ = State::None;
    }
    // Sink closing: true when focus was held and must be abandoned by the caller.
    bool release() {
        std::lock_guard<std::mutex> g(mu_);
        const bool had = held(state_) || abandonPending_;
        abandonPending_ = false;
        earlyLoss_ = EarlyLoss::None;
        state_ = State::None;
        return had;
    }
    void onFocusChange(int change) {
        std::lock_guard<std::mutex> g(mu_);
        const bool inFlight = state_ == State::Requesting;
        switch (change) {
            case kFocusGain:
                if (inFlight) earlyLoss_ = EarlyLoss::None;
                else if (state_ == State::TransientLost) state_ = State::Granted;
                else if (state_ == State::Refused) state_ = State::None;  // ask again at the next write
                break;
            case kFocusLossTransient:
                if (inFlight) earlyLoss_ = EarlyLoss::Transient;
                else if (state_ == State::Granted) state_ = State::TransientLost;
                break;
            case kFocusLoss:
                if (inFlight) earlyLoss_ = EarlyLoss::Permanent;
                else if (held(state_)) state_ = State::PermanentLost;
                break;
            default:  // can-duck: the system ducks a game stream by itself
                break;
        }
    }

    bool playing() const {
        std::lock_guard<std::mutex> g(mu_);
        return active_ && state_ != State::TransientLost && state_ != State::Refused && state_ != State::Requesting;
    }
    State state() const {
        std::lock_guard<std::mutex> g(mu_);
        return state_;
    }
    bool active() const {
        std::lock_guard<std::mutex> g(mu_);
        return active_;
    }

private:
    static bool held(State s) { return s == State::Granted || s == State::TransientLost || s == State::PermanentLost; }
    enum class EarlyLoss { None, Transient, Permanent };  // a loss callback that raced a request still in flight
    mutable std::mutex mu_;
    EarlyLoss earlyLoss_ = EarlyLoss::None;
    State state_ = State::None;
    bool active_ = true, abandonPending_ = false;
    int64_t retryAtMs_ = 0;
};

class PlayGate {
public:
    using FocusFn = bool (*)(bool acquire);  // true = request focus (returns granted), false = abandon

    static PlayGate& instance();

    void setAppState(int qtState) { focus_.setActive(qtState == kAppActive); }
    bool appActive() const { return focus_.active(); }
    bool shouldPlay() const { return focus_.playing(); }
    // Why output is gated, for the log ("" when it is not).
    const char* reason() const {
        if (!focus_.active()) return "app not active";
        switch (focus_.state()) {
            case FocusMachine::State::TransientLost: return "audio focus lost";
            case FocusMachine::State::Refused: return "audio focus refused";
            default: return "";
        }
    }
    FocusMachine& focus() { return focus_; }

    void setFocusHook(FocusFn f) { hook_ = f; }
    FocusFn focusHook() const { return hook_; }

private:
    FocusMachine focus_;
    std::atomic<FocusFn> hook_{nullptr};
};

}  // namespace fugue::audio
