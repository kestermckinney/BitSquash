#pragma once

#include <QString>

#include <functional>

class QFormLayout;

namespace bs {

// Adds a "More options" button and returns the form below it, which stays closed until it is needed.
// Each dialog remembers its own choice. The callback lets the dialog fit its new contents.
QFormLayout* addMoreOptions(QFormLayout* form, const QString& dialogName, std::function<void()> changed);

} // namespace bs
