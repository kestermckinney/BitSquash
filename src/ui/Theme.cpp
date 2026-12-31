#include "Theme.h"

#include <QApplication>
#include <QPalette>
#include <QStyleHints>
#include <QtGlobal>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace bs {
namespace {

// The same values as the variables at the top of runtime.html.
struct Colors {
    const char* window;
    const char* raised;
    const char* control;
    const char* line;
    const char* text;
    const char* muted;
    const char* accent;
    const char* link;
};
constexpr Colors light{"#ffffff", "#f4f4f6", "#ffffff", "#dcdce0", "#1d1d1f", "#5c5c62", "#0a60d8", "#0a55c4"};
constexpr Colors dark{"#262629", "#2e2e32", "#3b3b40", "#434347", "#f1f0ee", "#b0afb4", "#2169cf", "#83b6ff"};

bool highContrast() {
#ifdef Q_OS_WIN
    HIGHCONTRASTW contrast{};
    contrast.cbSize = sizeof(contrast);
    return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) &&
           (contrast.dwFlags & HCF_HIGHCONTRASTON);
#else
    return false;
#endif
}

bool darkAppearance(const QApplication& app) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    return app.styleHints()->colorScheme() == Qt::ColorScheme::Dark;
#else
    // Qt 6.4 has no color-scheme query; a dark platform palette is the best signal.
    return app.palette().color(QPalette::Window).lightness() < 128;
#endif
}

void apply(QApplication& app) {
    if (highContrast()) {
        app.setStyleSheet({});
        app.setPalette(QPalette());
        return;
    }
    const auto& colors = darkAppearance(app) ? dark : light;
    QPalette palette;
    const auto set = [&palette](QPalette::ColorRole role, const char* color) { palette.setColor(role, QColor(color)); };
    set(QPalette::Window, colors.window);
    set(QPalette::WindowText, colors.text);
    set(QPalette::Base, colors.raised);
    set(QPalette::AlternateBase, colors.window);
    set(QPalette::Text, colors.text);
    set(QPalette::Button, colors.control);
    set(QPalette::ButtonText, colors.text);
    set(QPalette::PlaceholderText, colors.muted);
    set(QPalette::ToolTipBase, colors.raised);
    set(QPalette::ToolTipText, colors.text);
    set(QPalette::Highlight, colors.accent);
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
    set(QPalette::Accent, colors.accent);
#endif
    set(QPalette::HighlightedText, "#ffffff");
    set(QPalette::Link, colors.link);
    set(QPalette::Mid, colors.line);
    for (const auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText}) {
        auto faded = QColor(colors.muted);
        faded.setAlpha(150);
        palette.setColor(QPalette::Disabled, role, faded);
    }
    app.setPalette(palette);
    // The Windows style paints menus with fixed colors, so the palette alone does not reach them.
    app.setStyleSheet(QStringLiteral(
        "QMenuBar { background: %1; color: %3; padding: 2px 4px; }"
        "QMenuBar::item { background: transparent; padding: 5px 10px; border-radius: 5px; }"
        "QMenuBar::item:selected, QMenuBar::item:pressed { background: %2; }"
        "QMenu { background: %1; color: %3; border: 1px solid %2; padding: 5px; }"
        "QMenu::item { padding: 5px 26px 5px 28px; border-radius: 5px; }"
        "QMenu::item:selected { background: %5; color: #ffffff; }"
        "QMenu::item:disabled { background: transparent; color: %4; }"
        "QMenu::separator { height: 1px; background: %2; margin: 5px 9px; }")
        .arg(QLatin1String(colors.window), QLatin1String(colors.line), QLatin1String(colors.text),
             palette.color(QPalette::Disabled, QPalette::Text).name(QColor::HexArgb), QLatin1String(colors.accent)));
}

} // namespace

void followColorScheme(QApplication& app) {
#ifdef Q_OS_MACOS
    Q_UNUSED(app);
#else
    apply(app);
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    QObject::connect(app.styleHints(), &QStyleHints::colorSchemeChanged, &app, [&app] { apply(app); });
#endif
#endif
}

} // namespace bs
