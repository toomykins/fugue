#include "shell/compactpopup.h"
#include <QApplication>
#include <QFontMetrics>
#include <QListWidget>
#include <QScreen>
#include <QScroller>
#include <QVBoxLayout>
#include <algorithm>

namespace fugue::shell {

int CompactListPopup::rowHeight(const QFont& font) {
    return std::max(48, QFontMetrics(font).height() * 2 + 4);  // 48 px is about a 9 mm touch target at 160 dpi
}

CompactListPopup::CompactListPopup(QWidget* anchor, const QStringList& items, int current,
                                   std::function<void(int)> chosen)
    : QFrame(anchor ? anchor->window() : nullptr, Qt::Popup | Qt::FramelessWindowHint) {
    setObjectName("compactPopup");
    setAttribute(Qt::WA_DeleteOnClose);
    setFrameShape(QFrame::StyledPanel);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(1, 1, 1, 1);
    list_ = new QListWidget(this);
    list_->setObjectName("compactPopupList");
    list_->setFrameShape(QFrame::NoFrame);
    list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    list_->setUniformItemSizes(true);
    list_->setFocusPolicy(Qt::NoFocus);
    const int row = rowHeight(font());
    int widest = 0;
    const QFontMetrics fm(font());
    for (int i = 0; i < items.size(); ++i) {
        auto* it = new QListWidgetItem(items[i], list_);
        it->setSizeHint(QSize(0, row));
        it->setTextAlignment(Qt::AlignVCenter | Qt::AlignLeft);
        if (i == current) {
            QFont f = it->font();
            f.setBold(true);
            it->setFont(f);
            it->setBackground(palette().color(QPalette::Highlight));
            it->setForeground(palette().color(QPalette::HighlightedText));
        }
        widest = std::max(widest, fm.horizontalAdvance(items[i]));
    }
    if (current >= 0 && current < list_->count()) list_->scrollToItem(list_->item(current), QAbstractItemView::PositionAtCenter);
    QScroller::grabGesture(list_->viewport(), QScroller::LeftMouseButtonGesture);  // drag to scroll; a tap still selects
    layout->addWidget(list_);
    connect(list_, &QListWidget::itemClicked, this, [this, chosen](QListWidgetItem* it) {
        const int index = list_->row(it);
        close();
        if (chosen) chosen(index);
    });

    // Size: wide enough for the longest label, tall for every row up to 80% of the window, then it scrolls.
    QWidget* top = anchor ? anchor->window() : nullptr;
    const QRect bounds = top ? QRect(top->mapToGlobal(QPoint(0, 0)), top->size())
                             : (QGuiApplication::primaryScreen() ? QGuiApplication::primaryScreen()->availableGeometry()
                                                                 : QRect(0, 0, 640, 480));
    const int width = std::min(bounds.width(), std::max({anchor ? anchor->width() : 0, 220, widest + 48}));
    const int height = std::min(int(bounds.height() * 0.8), row * int(items.size()) + 2);
    resize(width, height);
    QPoint at = anchor ? anchor->mapToGlobal(QPoint(0, anchor->height())) : bounds.center();
    if (at.y() + height > bounds.bottom()) at.setY(std::max(bounds.top(), anchor ? anchor->mapToGlobal(QPoint(0, 0)).y() - height : bounds.top()));
    at.setX(std::clamp(at.x(), bounds.left(), std::max(bounds.left(), bounds.right() - width)));
    at.setY(std::clamp(at.y(), bounds.top(), std::max(bounds.top(), bounds.bottom() - height)));
    move(at);
}

CompactListPopup* CompactListPopup::open(QWidget* anchor, const QStringList& items, int current,
                                         std::function<void(int)> chosen) {
    auto* popup = new CompactListPopup(anchor, items, current, std::move(chosen));
    popup->show();
    return popup;
}

}  // namespace fugue::shell
