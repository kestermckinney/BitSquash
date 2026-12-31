#include "CompletionAction.h"

#include "platform/DesktopServices.h"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QLineEdit>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>

namespace bs {

CompletionControl::CompletionControl(QFormLayout* form) {
    auto* parent = form->parentWidget();
    type_ = new QComboBox(parent);
#ifdef Q_OS_LINUX
    type_->addItems({QObject::tr("None"), QObject::tr("Reveal in Files"), QObject::tr("Share"),
                     QObject::tr("Copy path"), QObject::tr("Run a script")});
#else
    type_->addItems({QObject::tr("None"), QObject::tr("Reveal in Finder"), QObject::tr("Share"),
                     QObject::tr("Copy path"), QObject::tr("Run a script"), QObject::tr("Run a Shortcut")});
#endif
    form->addRow(QObject::tr("When done"), type_);
    argument_ = new QLineEdit(parent);
    auto* browse = new QPushButton(QObject::tr("Choose…"), parent);
    auto* row = new QHBoxLayout;
    row->addWidget(argument_);
    row->addWidget(browse);
    form->addRow(row);
    const auto update = [this, browse, form, row](int index) {
        argument_->setPlaceholderText(index == CompletionAction::Shortcut
                                       ? QObject::tr("Shortcut name") : QObject::tr("Script path"));
        browse->setVisible(index == CompletionAction::Script);
        form->setRowVisible(row, index == CompletionAction::Script || index == CompletionAction::Shortcut);
    };
    QObject::connect(type_, &QComboBox::currentIndexChanged, parent, update);
    QObject::connect(browse, &QPushButton::clicked, parent, [this, parent] {
#ifdef Q_OS_MACOS
        const auto filter = QObject::tr("Scripts (*.sh *.scpt *.applescript)");
#else
        const auto filter = QObject::tr("Scripts (*.sh)");
#endif
        const auto script = QFileDialog::getOpenFileName(parent, QObject::tr("Choose a Script"), {}, filter);
        if (!script.isEmpty()) argument_->setText(script);
    });
    update(0);
}

CompletionAction CompletionControl::action() const {
    return {static_cast<CompletionAction::Type>(type_->currentIndex()), argument_->text().trimmed()};
}

void CompletionControl::setAction(int type, const QString& argument) {
    type_->setCurrentIndex(type >= 0 && type < type_->count() ? type : 0);
    argument_->setText(argument);
}

void CompletionAction::run(QWidget* parent, const QString& output) const {
    switch (type) {
    case None: return;
    case Reveal: revealInFileManager(output); return;
    case Share: shareFile(parent, output); return;
    case CopyPath: QApplication::clipboard()->setText(output); return;
    case Script:
    case Shortcut: break;
    }
    if (argument.isEmpty() || (type == Script && (!QFileInfo(argument).isAbsolute() || !QFileInfo(argument).isFile()))) {
        QMessageBox::warning(parent, QObject::tr("After the Operation"), QObject::tr("Choose a valid script or Shortcut."));
        return;
    }
    auto* process = new QProcess(parent);
    if (type == Shortcut) {
        process->setProgram("/usr/bin/shortcuts");
        process->setArguments({"run", argument, "--input-path", output});
    } else {
        const auto suffix = QFileInfo(argument).suffix().toLower();
#ifdef Q_OS_MACOS
        process->setProgram(suffix == "sh" ? "/bin/sh" : "/usr/bin/osascript");
#else
        process->setProgram(QStringLiteral("/bin/sh"));
#endif
        process->setArguments({argument, output});
    }
    QObject::connect(process, &QProcess::errorOccurred, parent, [parent, process](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart) return;
        QMessageBox::warning(parent, QObject::tr("After the Operation"), process->errorString());
        process->deleteLater();
    });
    QObject::connect(process, &QProcess::finished, parent, [parent, process](int code, QProcess::ExitStatus status) {
        if (code != 0 || status != QProcess::NormalExit) {
            auto message = QString::fromUtf8(process->readAllStandardError()).trimmed().left(2000);
            if (message.isEmpty()) message = QObject::tr("The script or Shortcut failed.");
            QMessageBox::warning(parent, QObject::tr("After the Operation"), message);
        }
        process->deleteLater();
    });
    process->start();
}

} // namespace bs
