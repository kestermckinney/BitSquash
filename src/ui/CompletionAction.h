#pragma once

#include <QString>

class QFormLayout;
class QComboBox;
class QLineEdit;
class QWidget;

namespace bs {

struct CompletionAction {
    enum Type { None, Reveal, Share, CopyPath, Script, Shortcut };
    Type type = None;
    QString argument;

    void run(QWidget* parent, const QString& output) const;
};

class CompletionControl {
public:
    explicit CompletionControl(QFormLayout* form);
    CompletionAction action() const;
    void setAction(int type, const QString& argument);

private:
    QComboBox* type_ = nullptr;
    QLineEdit* argument_ = nullptr;
};

} // namespace bs
