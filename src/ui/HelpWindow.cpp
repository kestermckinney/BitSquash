#include "HelpWindow.h"

#include "LocalWebPage.h"

#include <QApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QPushButton>
#include <QShortcut>
#include <QVBoxLayout>
#include <QWebEngineView>

namespace bs {
namespace {

const QUrl helpPage(QStringLiteral("qrc:/bitsquash/help/index.html"));

class HelpPage final : public LocalWebPage {
public:
    using LocalWebPage::LocalWebPage;

private:
    bool acceptNavigationRequest(const QUrl& url, NavigationType, bool) override {
        return url.adjusted(QUrl::RemoveFragment) == helpPage;
    }
};

} // namespace

QString helpTopicId(HelpTopic topic) {
    switch (topic) {
    case HelpTopic::CreateArchive: return QStringLiteral("create-archive");
    case HelpTopic::ExtractFiles: return QStringLiteral("extract-files");
    case HelpTopic::Passwords: return QStringLiteral("passwords");
    case HelpTopic::ChangeArchive: return QStringLiteral("change-archive");
    case HelpTopic::Queue: return QStringLiteral("queue");
    case HelpTopic::Start: break;
    }
    return QStringLiteral("start");
}

void showHelp(QWidget* parent, HelpTopic topic) {
    const auto windowName = QStringLiteral("bitSquashHelp");
    auto address = helpPage;
    address.setFragment(helpTopicId(topic));

    for (auto* widget : QApplication::topLevelWidgets()) {
        if (widget->objectName() != windowName) continue;
        if (widget->parentWidget() != parent) {
            // A modal dialog blocks every window except its own children, so it needs its own help window.
            widget->close();
            continue;
        }
        widget->findChild<QWebEngineView*>()->setUrl(address);
        widget->showNormal();
        widget->raise();
        widget->activateWindow();
        return;
    }

    auto* window = new QDialog(parent);
    window->setObjectName(windowName);
    window->setAttribute(Qt::WA_DeleteOnClose);
    window->setWindowTitle(QObject::tr("BitSquash Help"));
    window->resize(1040, 760);
    auto* layout = new QVBoxLayout(window);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* view = new QWebEngineView(window);
    view->setPage(new HelpPage(view));
    view->setContextMenuPolicy(Qt::NoContextMenu);
    layout->addWidget(view);
    QObject::connect(new QShortcut(QKeySequence::Find, window), &QShortcut::activated, view, [view] {
        view->setFocus();
        view->page()->runJavaScript(QStringLiteral("document.querySelector('#search').select()"));
    });
    QObject::connect(new QShortcut(QKeySequence::Close, window), &QShortcut::activated, window, &QDialog::close);
    view->load(address);
    window->show();
}

void addHelpButton(QDialogButtonBox* buttons, HelpTopic topic) {
    auto* button = buttons->addButton(QDialogButtonBox::Help);
    button->setText(QObject::tr("Help"));
    button->setAutoDefault(false);
    QObject::connect(button, &QPushButton::clicked, buttons, [buttons, topic] { showHelp(buttons->window(), topic); });
}

} // namespace bs
