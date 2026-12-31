#pragma once

class QApplication;

namespace bs {

// Gives native windows and menus the colors of the archive view, in light and dark mode, and keeps
// following the system. macOS and high-contrast themes keep their own colors.
void followColorScheme(QApplication& app);

} // namespace bs
