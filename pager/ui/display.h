// Whether a window can be opened. Qt ends the whole process when it finds no display, so a caller that has something better to
// do asks here before it makes a QApplication.
#pragma once
#include <QString>

namespace fugue::pager {

// Whether a display is named at all: no variable for one is set in a terminal over ssh, for instance.
bool displayNamed();
// Whether the display Qt would take also answers. True for what this cannot tell. *name: the one that does not.
bool displayAnswers(QString* name = nullptr);

}  // namespace fugue::pager
