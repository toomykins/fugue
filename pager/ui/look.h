// The look the launcher's windows share: colours, the style sheet, and its two kinds of button.
#pragma once
#include <QLabel>
#include <QString>
#include "pager/accounts.h"

class QCheckBox;
class QFontMetrics;
class QPushButton;

namespace fugue::pager::look {

inline constexpr const char* kOk = "#5fd07f";
inline constexpr const char* kBad = "#ff6b5e";
inline constexpr const char* kDim = "#9a9a9a";
inline constexpr const char* kLink = "#6ea8ff";

extern const char* const kStyle;  // the sheet of the launcher's window, which its dialogs take from it

QPushButton* pill(const QString& text, QWidget* parent, const char* name = nullptr);
QPushButton* link(const QString& text, QWidget* parent, const char* name = nullptr);
QCheckBox* checkBox(const QString& text, QWidget* parent, const char* name);
QString anchor(const QString& href, const QString& text);  // rich text for a QLabel
// The object name of a widget each kind of account has: name for BYOND's, with a prefix for another's.
QString called(AccountKind kind, const char* name);
// text with every word shortened in its middle that is wider than width: a label breaks lines at spaces only.
QString shortWords(const QString& text, const QFontMetrics& fm, int width);

// A line of plain text that never asks for more room than there is: the name in it is shortened, and is whole in the tool tip.
class ElidedLabel : public QLabel {
public:
    explicit ElidedLabel(QWidget* parent) : QLabel(parent) { setTextFormat(Qt::PlainText); }
    void say(const QString& before, const QString& name = {}, const QString& after = {});  // text() is all of it
    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;

private:
    QString shown() const;
    QString before_, name_, after_;
};

}  // namespace fugue::pager::look
