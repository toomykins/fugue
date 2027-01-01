#include "pager/ui/look.h"
#include <QCheckBox>
#include <QFontMetrics>
#include <QPainter>
#include <QPalette>
#include <QPushButton>
#include <QRegularExpression>
#include <QStyle>
#include <algorithm>

namespace fugue::pager::look {

// The look follows the stock 516 pager: black panes, dark-grey bars, white bold text, blue pill buttons with a
// top-light gradient, thin grey row separators.
const char* const kStyle = R"(
#pager { background:#2b2b2b; }
#pager QWidget { color:white; }
#pager QLabel { background:transparent; }
QWidget#bar { background:#2b2b2b; }
QWidget#homepane, QWidget#gamepane { background:#000000; }
QFrame#sep { background:#3a3a3a; min-height:1px; max-height:1px; border:none; }
QPushButton[pill="true"], QToolButton[iconbtn="true"] {
  color:white; font-weight:bold; border:1px solid #1d3f8a; border-radius:7px; padding:2px 9px;
  background:qlineargradient(x1:0,y1:0,x2:0,y2:1, stop:0 #6f9cf0, stop:0.5 #3d6fd8, stop:1 #2c58b8);
}
QPushButton[pill="true"]:hover, QToolButton[iconbtn="true"]:hover {
  background:qlineargradient(x1:0,y1:0,x2:0,y2:1, stop:0 #86b0ff, stop:0.5 #4f80ea, stop:1 #3466cc);
}
QPushButton[pill="true"]:pressed, QToolButton[iconbtn="true"]:pressed, QToolButton[iconbtn="true"]:checked { background:#244a9c; }
QPushButton[pill="true"]:disabled { color:#8c8c8c; border-color:#444; background:#464646; }
QPushButton[pill="true"]::menu-indicator, QToolButton[iconbtn="true"]::menu-indicator { image:none; width:0; }
QToolButton[iconbtn="true"] { border-radius:3px; padding:1px; }
#pager QPushButton[link="true"], QDialog QPushButton[link="true"] { color:#6ea8ff; background:transparent; border:none; padding:0; font-weight:normal; }
QPushButton[link="true"]:hover { text-decoration:underline; }
#pager QPushButton[link="true"]:disabled { color:#777; }
QLineEdit { background:#3a3a3a; color:white; border:1px solid #777; padding:2px 4px; selection-background-color:#3d6fd8; }
QLineEdit:disabled { color:#888; }
QComboBox { background:#3a3a3a; color:white; border:1px solid #777; padding:1px 4px; selection-background-color:#3d6fd8; }
QComboBox:disabled { color:#888; }
QComboBox QLineEdit { border:none; padding:0; background:transparent; }
QComboBox QAbstractItemView { background:#2b2b2b; color:white; border:1px solid #777; selection-background-color:#3d6fd8; }
QListWidget { background:#000000; border:none; outline:none; }
QTabWidget::pane { border:1px solid #4a4a4a; background:#000000; top:-1px; }
QTabBar::tab { background:#3a3a3a; color:white; font-weight:bold; border:1px solid #5a5a5a; border-bottom:none;
  border-top-left-radius:4px; border-top-right-radius:4px; padding:3px 9px; margin-right:2px; }
QTabBar::tab:selected { background:#000000; }
QTabBar::tab:hover:!selected { background:#4a4a4a; }
QTabBar::tab:disabled { color:#7a7a7a; }
QTabBar QToolButton { background:#3a3a3a; border:1px solid #5a5a5a; }
QPlainTextEdit, QTableWidget { background:#101010; color:#dddddd; border:1px solid #444; }
QTableWidget { alternate-background-color:#1c1c1c; gridline-color:#333; }
QHeaderView::section { background:#2b2b2b; color:white; border:none; border-right:1px solid #444; padding:3px; font-weight:bold; }
QScrollBar:vertical { background:#1a1a1a; width:12px; margin:0; }
QScrollBar::handle:vertical { background:#5a5a5a; border-radius:5px; min-height:24px; margin:1px; }
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height:0; }
QScrollBar:horizontal { background:#1a1a1a; height:12px; margin:0; }
QScrollBar::handle:horizontal { background:#5a5a5a; border-radius:5px; min-width:24px; margin:1px; }
QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width:0; }
QCheckBox { color:white; }
QPushButton[choice="true"] { color:#cccccc; font-weight:bold; border:1px solid #5a5a5a; padding:4px 9px; background:#3a3a3a; }
QPushButton[choice="true"]:hover { background:#4a4a4a; }
QPushButton[choice="true"]:checked { color:white; border-color:#1d3f8a;
  background:qlineargradient(x1:0,y1:0,x2:0,y2:1, stop:0 #6f9cf0, stop:0.5 #3d6fd8, stop:1 #2c58b8); }
QPushButton[choice="true"]:focus { border-color:#bcd4ff; }
QPushButton[choice="true"]:disabled { color:#8c8c8c; }
QPushButton[choice="true"]:checked:disabled { background:#464646; border-color:#444; }
QDialog { background:#2b2b2b; }
QMenu { background:#f2f2f2; color:black; border:1px solid #9a9a9a; padding:3px 0; }
QMenu::item { padding:4px 30px 4px 26px; color:black; }
QMenu::item:selected { background:#cde6f7; }
QMenu::item:disabled { color:#a0a0a0; }
QMenu::separator { height:1px; background:#d0d0d0; margin:4px 8px; }
QMessageBox { background:#2b2b2b; }
QMessageBox QLabel { color:white; }
QMessageBox QPushButton { color:white; font-weight:bold; border:1px solid #1d3f8a; border-radius:7px; padding:3px 14px; min-width:60px;
  background:qlineargradient(x1:0,y1:0,x2:0,y2:1, stop:0 #6f9cf0, stop:0.5 #3d6fd8, stop:1 #2c58b8); }
QMessageBox QPushButton:focus { border-color:#bcd4ff; }
)";
QCheckBox* checkBox(const QString& text, QWidget* parent, const char* name) {
    auto* b = new QCheckBox(text, parent);
    b->setObjectName(name);
    // The style itself draws the box, and the tick in the colour of the text: light, so the box is dark.
    QPalette p = b->palette();
    p.setColor(QPalette::Base, QColor("#3a3a3a"));
    b->setPalette(p);
    return b;
}
QPushButton* pill(const QString& text, QWidget* parent, const char* name) {
    auto* b = new QPushButton(text, parent);
    b->setProperty("pill", true);
    b->setCursor(Qt::PointingHandCursor);
    if (name) b->setObjectName(name);
    return b;
}
QPushButton* link(const QString& text, QWidget* parent, const char* name) {
    auto* b = new QPushButton(text, parent);
    b->setProperty("link", true);
    b->setFlat(true);
    b->setCursor(Qt::PointingHandCursor);
    if (name) b->setObjectName(name);
    return b;
}
QString anchor(const QString& href, const QString& text) {
    return QString("<a href=\"%1\" style=\"color:%2; text-decoration:none;\">%3</a>")
        .arg(href.toHtmlEscaped(), kLink, text.toHtmlEscaped());
}

QString called(AccountKind kind, const char* name) {
    return (kind == AccountKind::Byond ? "" : "ss14") + QString(name);
}

QString shortWords(const QString& text, const QFontMetrics& fm, int width) {
    static const QRegularExpression word("\\S+");
    QString out;
    qsizetype done = 0;
    for (auto it = word.globalMatch(text); it.hasNext();) {
        const auto m = it.next();
        out += text.mid(done, m.capturedStart() - done) + fm.elidedText(m.captured(), Qt::ElideMiddle, width);
        done = m.capturedEnd();
    }
    return out + text.mid(done);
}

void ElidedLabel::say(const QString& before, const QString& name, const QString& after) {
    before_ = before, name_ = name, after_ = after;
    setText(before + name + after);
    setToolTip(shown() == text() ? QString() : text());
}

QString ElidedLabel::shown() const {
    const QFontMetrics fm = fontMetrics();
    const int room = contentsRect().width();
    if (fm.horizontalAdvance(text()) <= room) return text();
    if (name_.isEmpty()) return fm.elidedText(text(), Qt::ElideRight, room);
    const int left = room - fm.horizontalAdvance(before_) - fm.horizontalAdvance(after_);
    return fm.elidedText(before_ + fm.elidedText(name_, Qt::ElideRight, std::max(0, left)) + after_, Qt::ElideRight,
                         room);
}

QSize ElidedLabel::minimumSizeHint() const {
    const QSize s = QLabel::minimumSizeHint();
    const QString least = name_.isEmpty() ? QString() : before_ + name_.left(2) + QChar(0x2026) + after_;
    return {std::min(s.width(), fontMetrics().horizontalAdvance(least)), s.height()};
}

void ElidedLabel::resizeEvent(QResizeEvent* e) {
    QLabel::resizeEvent(e);
    setToolTip(shown() == text() ? QString() : text());
}

void ElidedLabel::paintEvent(QPaintEvent*) {
    QPainter p(this);
    style()->drawItemText(&p, contentsRect(), int(alignment()) | Qt::TextSingleLine, palette(), isEnabled(), shown(),
                          foregroundRole());
}

}  // namespace fugue::pager::look
