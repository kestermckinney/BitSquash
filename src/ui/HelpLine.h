#pragma once

#include <QObject>
#include <QPointer>
#include <QString>

#include <functional>

class QDialog;
class QLabel;
class QMenu;
class QStatusBar;
class QWidget;

namespace bs {

// One sentence that explains a command, or an empty string when the key is unknown.
// Menus and the archive view use the same keys. A key can carry a value: "recent:/path/a.zip".
QString helpText(const QString& key);
// The same for a button of a dialog, found by its label and the title of its window.
QString buttonHelp(const QString& windowTitle, const QString& label);

// Adds the line at the bottom of a dialog that shows help. Returns the existing line if there is one.
QLabel* addHelpLabel(QDialog* dialog);

// Explains the menu item or button under the pointer in the status bar of the main window.
// Dialogs cover that status bar, so each one gets its own line.
class HelpLine final : public QObject {
public:
    HelpLine(QStatusBar* bar, std::function<bool()> busy, QObject* parent);
    void show(const QString& text, QWidget* window = nullptr);
    void watch(QMenu* menu, QWidget* window = nullptr);

protected:
    bool eventFilter(QObject* object, QEvent* event) override;

private:
    QPointer<QStatusBar> bar_;
    std::function<bool()> busy_;
    QString shown_;
    QString previous_; // Message that the help covers for now
    bool updating_ = false;
};

} // namespace bs
