#include "MainWindow.h"

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QHeaderView>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QTableWidget>
#include <QVBoxLayout>
#include <algorithm>

namespace bs {
namespace {

constexpr auto key = "archiveFileRules";

} // namespace

void MainWindow::manageFileRules() {
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Archive File Rules"));
    dialog.resize(720, 360);
    auto* layout = new QVBoxLayout(&dialog);
    auto* rules = new QTableWidget(0, 3, &dialog);
    rules->setHorizontalHeaderLabels({tr("Filename Pattern"), tr("Double-click"), tr("Extract to Folder")});
    rules->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    rules->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    rules->setSelectionBehavior(QAbstractItemView::SelectRows);
    layout->addWidget(rules);
    auto addRule = [rules](const QVariantMap& rule) {
        const auto index = rules->rowCount();
        rules->insertRow(index);
        auto* pattern = new QTableWidgetItem(rule.value("pattern").toString());
        rules->setItem(index, 0, pattern);
        auto* action = new QComboBox(rules);
        action->addItems({tr("Open in Default App"), tr("Preview"), tr("Extract"), tr("Ignore")});
        action->setCurrentIndex(std::clamp(rule.value("action", 0).toInt(), 0, 3));
        rules->setCellWidget(index, 1, action);
        rules->setItem(index, 2, new QTableWidgetItem(rule.value("destination").toString()));
        return pattern;
    };
    for (const auto& item : QSettings().value(key).toList()) addRule(item.toMap());
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    auto* add = buttons->addButton(tr("Add Rule"), QDialogButtonBox::ActionRole);
    auto* remove = buttons->addButton(tr("Remove Rule"), QDialogButtonBox::ActionRole);
    connect(add, &QPushButton::clicked, &dialog, [rules, addRule] {
        auto* pattern = addRule({});
        rules->setCurrentItem(pattern);
        rules->editItem(pattern);
    });
    connect(remove, &QPushButton::clicked, &dialog, [rules] {
        if (rules->currentRow() >= 0) rules->removeRow(rules->currentRow());
    });
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    if (dialog.exec() != QDialog::Accepted) return;
    QVariantList saved;
    for (int row = 0; row < rules->rowCount(); ++row) {
        const auto name = rules->item(row, 0)->text().trimmed();
        if (name.isEmpty()) continue;
        const auto* action = qobject_cast<QComboBox*>(rules->cellWidget(row, 1));
        saved.append(QVariantMap{{"pattern", name}, {"action", action->currentIndex()},
                                 {"destination", rules->item(row, 2)->text().trimmed()}});
    }
    QSettings().setValue(key, saved);
}

void MainWindow::activateEntry(const QString& path) {
    if (busy_ || path.isEmpty()) return;
    const auto found = std::ranges::find(archiveEntries_, path.toStdString(), &ArchiveEntry::path);
    if (found == archiveEntries_.end() || found->isDirectory) return;
    const auto name = QFileInfo(path).fileName();
    selectPath(path);
    for (const auto& saved : QSettings().value(key).toList()) {
        const auto rule = saved.toMap();
        if (!QRegularExpression::fromWildcard(rule.value("pattern").toString(), Qt::CaseInsensitive).match(name).hasMatch()) {
            continue;
        }
        switch (rule.value("action").toInt()) {
        case 1: previewEntry(); return;
        case 2: {
            auto destination = rule.value("destination").toString();
            if (!QDir::isAbsolutePath(destination) || !QFileInfo(destination).isDir()) {
                destination = QFileDialog::getExistingDirectory(this, tr("Extract To"));
            }
            if (destination.isEmpty()) return;
            ExtractOptions options;
            options.keepDirectoryStructure = false;
            options.overwrite = false;
            options.onlyPaths.push_back(found->path);
            if (found->isEncrypted && !askPassword(options.password)) return;
            extractTo(destination, std::move(options), true);
            return;
        }
        case 3: return;
        default: previewEntry(true); return;
        }
    }
    previewEntry(true);
}

} // namespace bs
