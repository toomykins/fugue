// Worker-only image/DMI and bounded DDMI resource dependency cache.
#pragma once
#include "shell/dmiicon.h"
#include <chrono>
#include <functional>
#include <memory>
#include "render/ddmi.h"
#include <vector>

namespace fugue::shell {
class IconCache {
public:
    using Read = std::function<bool(uint32_t, QByteArray&)>;
    using Resources = std::vector<std::pair<uint32_t, uint8_t>>;
    enum class Status {
        Unmapped,
        Missing,
        Ready,
        MalformedSource,
        UnsupportedRecipe,
        DependencyUnavailable,
        DependencyEmpty,
        Cycle,
        WorkLimit,
        PixelLimit,
        InvalidRecipeResult,
        Deferred,
        SafetyLimit
    };
    static const char* statusName(Status status);
    struct Failure {
        int offset = -1, operation = -1;
    };
    struct Result {
        uint32_t id = 0;
        uint64_t revision = 0;
        bool mapped = false, ready = false;
        Status status = Status::Unmapped;
        // Diagnostics must not alter dependency readiness/retry signatures.
        bool operator==(const Result& b) const {
            return id == b.id && revision == b.revision && mapped == b.mapped && ready == b.ready;
        }
    };
    // One epoch per preparation; even completed recipes recheck their dependency signatures.
    void begin(const Resources& resources, const Read& read, uint64_t decodePixels = 64 * 1024 * 1024);
    Result lookup(uint32_t ordinal);
    // Off by default. On, a PNG sheet that is not decoded kDecodeWait after the first one asked for in a preparation is
    // Deferred, and a later preparation takes it: the largest take 80 ms, in which nothing else would move.
    static constexpr std::chrono::milliseconds kDecodeWait{6};
    void setBackground(bool on) { background_ = on; }
    // Since begin(): a lookup was put off to a later preparation (work, pixel or read limit, a recipe still running).
    bool unfinished() const { return limited_ || pending_.evaluation; }
    // A bounded consumer may decline available bytes for work/size policy reasons.
    // Call only inside its Read callback. This changes evidence, never readiness.
    void readLimited() { readStatus_ = Status::WorkLimit; }
    const DmiIcon& icon(uint32_t id) const { return entries_.at(id).icon; }
    uint64_t reads() const { return reads_; }
    struct Metrics {
        uint64_t starts = 0, completed = 0, yields = 0, cacheHits = 0, safetyRejections = 0, warnings = 0;
        uint64_t workPixels = 0, lastRecipePixels = 0, peakBytes = 0, maxSliceNs = 0;
    };
    const Metrics& metrics() const { return metrics_; }
    struct Observation {
        uint32_t ordinal = 0;
        Result result;
        Failure failure;
        unsigned depth = 0;
    };
    // Read cached evidence only: never resolves, loads or charges work. At most 16 nodes.
    std::vector<Observation> observations(uint32_t ordinal, const Result* observed = nullptr) const;
    // Optional retention limit for small consumers (INFO thumbnails). Call only
    // after resolving/using a whole dependency tree; not while holding icon refs.
    void trim(size_t maxEntries, uint64_t maxBytes);

private:
    struct Decoding;
    struct Entry {
        uint64_t checked = 0, revision = 0, bytes = 0;
        bool loaded = false, recipe = false, ready = false, active = false, evaluated = false;
        Status status = Status::Missing;
        Failure failure;
        DmiIcon icon;
        assets::DdmiRecipe program;
        std::vector<Result> dependencies;
        std::shared_ptr<Decoding> decoding;  // under way on another thread
    };
    using Clock = assets::DdmiEvaluation::Clock;
    struct Pending {
        uint32_t id = 0;
        uint64_t revision = 0, copyPixels = 0, slices = 0;
        Clock::time_point started;
        std::unique_ptr<assets::DdmiEvaluation> evaluation;
    };
    void advance();
    // Decodes, or false when that has to wait for a later preparation.
    bool decode(Entry& e, const QByteArray& bytes, bool& limited);
    void account(Entry& entry);
    Result resolve(uint32_t ordinal, unsigned depth);
    Result resolveOnce(uint32_t ordinal, unsigned depth);
    bool limited_ = false, background_ = false;
    std::map<uint32_t, Entry> entries_;
    const Resources* resources_ = nullptr;
    Read read_;
    Status readStatus_ = Status::Missing;
    // At most one in-flight recipe per cache: <=64 MiB live pixel storage,
    // independent of retained assets. Resume once per preparation, not per lookup.
    Pending pending_;
    Metrics metrics_;
    Clock::time_point deadline_{}, decodeDeadline_{}, lastWarning_{};
    uint64_t generatedBytes_ = 0;  // new completed outputs share the 64 MiB job allowance
    uint64_t epoch_ = 0, revision_ = 0, reads_ = 0, work_ = 0, pixels_ = 0, decodeRemaining_ = 0, retainedBytes_ = 0,
             readRemaining_ = 0;
};
}  // namespace fugue::shell
