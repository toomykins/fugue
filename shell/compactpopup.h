// A thumb-friendly list popup for the compact mobile skin: the stat-tab dropdown and the folded-buttons menu.
// A frameless Qt::Popup holding a scrollable list of tall rows, the current one highlighted. Tapping a row closes the
// popup and reports it; tapping outside closes it with no report.
#pragma once
#include <QFrame>
#include <QStringList>
#include <functional>

class QListWidget;

namespace fugue::shell {

class CompactListPopup : public QFrame {
    Q_OBJECT
public:
    // Shows the popup under `anchor` (clamped into its top-level window) and returns it; it deletes itself on close.
    // current < 0: no row highlighted.
    static CompactListPopup* open(QWidget* anchor, const QStringList& items, int current,
                                  std::function<void(int)> chosen);
    // The row height: tall enough for a finger, and for the font.
    static int rowHeight(const QFont& font);
    QListWidget* list() const { return list_; }

private:
    CompactListPopup(QWidget* anchor, const QStringList& items, int current, std::function<void(int)> chosen);
    QListWidget* list_ = nullptr;
};

}  // namespace fugue::shell
