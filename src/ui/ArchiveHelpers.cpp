#include "MainWindow.h"

#include "core/ArchiveAccess.h"

#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QJsonDocument>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QVBoxLayout>

namespace bs {

void MainWindow::manageArchiveHelpers() {
    constexpr auto key = "archiveHelperDefinitions";
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Archive Helpers"));
    dialog.resize(670, 385);
    auto* layout = new QVBoxLayout(&dialog);
    auto* engines = new QLabel(tr("Built-in handlers\n"
        "ZIP uses libzip. TAR, RAR and other archive formats use libarchive.\n"
        "7z uses %1.").arg(sevenZipExecutable().isEmpty() ? tr("libarchive") : tr("the 7-Zip console tool")), &dialog);
    engines->setWordWrap(true);
    layout->addWidget(engines);
    auto* instructions = new QLabel(tr("Import a JSON definition with name, extension, executable, listArguments, "
        "readArguments and testArguments. Each argument array uses {archive} for the archive path. "
        "The read command also uses {entry}. List returns an entries array with path, size and directory fields. "
        "Read returns the file bytes on standard output."), &dialog);
    instructions->setWordWrap(true);
    layout->addWidget(instructions);

    auto stored = QSettings().value(key).toList();
    auto* entries = new QListWidget(&dialog);
    layout->addWidget(entries, 1);
    auto refresh = [&] {
        entries->clear();
        for (const auto& value : stored) {
            const auto json = QJsonDocument::fromJson(value.toByteArray()).object();
            const auto name = json.value("name").toString();
            const auto suffix = json.value("extension").toString();
            auto* item = new QListWidgetItem(tr("%1 (.%2)").arg(name, suffix), entries);
            item->setToolTip(json.value("executable").toString());
        }
    };
    refresh();
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    auto* add = buttons->addButton(tr("Import JSON…"), QDialogButtonBox::ActionRole);
    auto* remove = buttons->addButton(tr("Remove"), QDialogButtonBox::ActionRole);
    auto* restore = buttons->addButton(tr("Restore Built-in Handlers"), QDialogButtonBox::ActionRole);
    connect(add, &QPushButton::clicked, &dialog, [&] {
        const auto path = QFileDialog::getOpenFileName(&dialog, tr("Import Archive Helper"), {}, tr("JSON (*.json)"));
        if (path.isEmpty()) return;
        QFile input(path);
        if (!input.open(QIODevice::ReadOnly) || input.size() > 256 * 1024) {
            QMessageBox::warning(&dialog, tr("Import Archive Helper"), tr("Choose a readable JSON file under 256 KB."));
            return;
        }
        auto bytes = input.readAll();
        auto helper = parseArchiveHelper(QJsonDocument::fromJson(bytes).object());
        if (!helper) {
            QMessageBox::warning(&dialog, tr("Import Archive Helper"), QString::fromStdString(helper.error().message));
            return;
        }
        const auto& definition = helper.value();
        QMessageBox consent(QMessageBox::Question, tr("Enable Archive Helper"),
            tr("Allow BitSquash to run %1 when opening .%2 archives?").arg(definition.executable, definition.extension),
            QMessageBox::Yes | QMessageBox::No, &dialog);
        consent.setTextFormat(Qt::PlainText);
        consent.setDefaultButton(QMessageBox::No);
        if (consent.exec() != QMessageBox::Yes) return;
        stored.removeIf([&](const auto& existing) {
            const auto current = QJsonDocument::fromJson(existing.toByteArray()).object();
            return current.value("extension").toString().compare(definition.extension, Qt::CaseInsensitive) == 0;
        });
        stored.append(bytes);
        refresh();
    });
    connect(remove, &QPushButton::clicked, &dialog, [&] {
        if (entries->currentRow() >= 0) {
            stored.removeAt(entries->currentRow());
            refresh();
        }
    });
    connect(restore, &QPushButton::clicked, &dialog, [&] { stored.clear(); refresh(); });
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    if (dialog.exec() == QDialog::Accepted) QSettings().setValue(key, stored);
}

} // namespace bs
