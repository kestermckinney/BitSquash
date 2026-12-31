#include "MoreOptions.h"

#include <QDialog>
#include <QFormLayout>
#include <QSettings>
#include <QTimer>
#include <QToolButton>

namespace bs {

QFormLayout* addMoreOptions(QFormLayout* form, const QString& dialogName, std::function<void()> changed) {
    auto* parent = form->parentWidget();
    auto* toggle = new QToolButton(parent);
    toggle->setText(QDialog::tr("More options"));
    toggle->setObjectName("moreOptions");
    toggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    toggle->setAutoRaise(true);
    auto* content = new QWidget(parent);
    auto* options = new QFormLayout(content);
    options->setContentsMargins(0, 0, 0, 0);
    options->setFieldGrowthPolicy(form->fieldGrowthPolicy());
    form->addRow(toggle);
    form->addRow(content);
    const auto show = [toggle, content](bool open) {
        toggle->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
        content->setVisible(open);
    };
    const auto key = QStringLiteral("more-options/") + dialogName;
    show(QSettings().value(key, false).toBool());
    QObject::connect(toggle, &QToolButton::clicked, content, [show, key, content, changed = std::move(changed)] {
        const bool open = content->isHidden();
        QSettings().setValue(key, open);
        show(open);
        QTimer::singleShot(0, content, changed); // The layout needs a moment to notice the change.
    });
    return options;
}

} // namespace bs
