// Latest model-free composition workload. The caps below are warning thresholds; the budget is the admission limit.
#pragma once
#include <QString>
#include <array>
#include <cstdint>

namespace fugue::shell {
struct CompositionMetrics {
    static constexpr uint64_t generatedCap = 4096, passCap = 2048, surfaceCap = 64;
    static constexpr uint64_t pixelCap = 1024ull * 1024 * 1024;
    // Admission budget (CompositionPlan): over it, optional filters are skipped, then the plan is refused. Sized at
    // several times the heaviest legitimate fixture; hostile planes, render targets and groups are what reach it.
    static constexpr uint64_t budgetPasses = 32768, budgetGenerated = 65536;
    // Live RGBA surface storage per frame: 256 bytes per scene pixel (a heavy vg scene measured ~100), at least 1 GiB.
    static constexpr uint64_t budgetSurfaceBytes = 1024ull * 1024 * 1024;
    static constexpr uint64_t budgetBytesPerScenePixel = 256;
    // The scene size is itself server-controlled, so the scaling stops at 16 Mpx (4 GiB): a gigapixel view is refused.
    static constexpr uint64_t budgetMaxScenePixels = 16ull * 1024 * 1024;
    static constexpr uint64_t surfaceBudgetFor(uint64_t scenePixels) {
        const uint64_t scaled =
            (scenePixels < budgetMaxScenePixels ? scenePixels : budgetMaxScenePixels) * budgetBytesPerScenePixel;
        return scaled > budgetSurfaceBytes ? scaled : budgetSurfaceBytes;
    }
    bool available = false;
    uint64_t generated = 0, passes = 0, surfaces = 0, workPixels = 0, storagePixels = 0;
    struct Row {
        const char* label;
        uint64_t value, cap;
    };
    std::array<Row, 5> rows() const {
        return {{{"Generated passes", generated, generatedCap},
                 {"Live passes", passes, passCap},
                 {"Surfaces", surfaces, surfaceCap},
                 {"Work pixels", workPixels, pixelCap},
                 {"Storage pixels", storagePixels, pixelCap}}};
    }
    QString html() const {
        QString result = "COMPOSITION";
        for (const auto& row : rows()) {
            const bool warning = available && row.value > row.cap;
            const auto line = QString("%1 %2 / %3%4")
                                  .arg(row.label, -16)
                                  .arg(available ? QString::number(row.value) : "--")
                                  .arg(row.cap)
                                  .arg(warning ? " !" : "");
            result += "\n<span style=\"color:" + QString(warning ? "#ffbf69" : "#e8edf2") + "\">" +
                      line.toHtmlEscaped() + "</span>";
        }
        return result;
    }
};
}  // namespace fugue::shell
