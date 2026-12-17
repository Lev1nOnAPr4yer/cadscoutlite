#pragma once

class QToolButton;

namespace Updates {
// The button stays hidden unless a newer Windows package is known.
void attach(QToolButton* button);
}
