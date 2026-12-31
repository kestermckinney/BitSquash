#include "ExtractDialog.h"

#include "HelpWindow.h"
#include "MoreOptions.h"
#include "Preferences.h"
#include "ArchiveFilters.h"
#include "core/ArchiveNames.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QTableWidget>
#include <algorithm>

namespace bs {
namespace {

QStringList fileChoices() {
    return {QDialog::tr("Ask"), QDialog::tr("Replace"), QDialog::tr("Skip"),
            QDialog::tr("Keep Newer"), QDialog::tr("Keep Both")};
}

FileConflictRule fileRule(int index) {
    switch (index) {
    case 1: return FileConflictRule::Replace;
    case 3: return FileConflictRule::KeepNewer;
    case 4: return FileConflictRule::KeepBoth;
    default: return FileConflictRule::Skip;
    }
}

bool planFolderConflicts(QWidget* parent, const QString& destination, int mode,
                         const std::vector<ArchiveEntry>& entries, ExtractOptions& extraction) {
    if (!extraction.keepDirectoryStructure || mode == 1) return true;
    const auto rename = extraction.renameEntry;
    const auto filter = extraction.includeEntry;
    const auto selected = extraction.onlyPaths;
    const auto mapped = [&](const ArchiveEntry& entry) {
        return QString::fromStdString(rename ? rename(entry.path) : entry.path);
    };
    auto selectedEntry = [&](const ArchiveEntry& item) {
        return (selected.empty() || std::ranges::any_of(selected, [&](const std::string& scope) {
            return item.path == scope || item.path.starts_with(scope + '/');
        })) && (!filter || filter(item));
    };
    QSet<QString> reserved;
    QSet<QString> incomingDirectories;
    QHash<QString, std::int64_t> newest;
    for (const auto& entry : entries) {
        if (!selectedEntry(entry)) continue;
        auto path = mapped(entry);
        if (entry.isDirectory && !extraction.skipEmptyDirectories) incomingDirectories.insert(path);
        reserved.insert(path);
        if (entry.isDirectory) newest[path] = std::max(newest.value(path), entry.modified);
        for (auto slash = path.lastIndexOf('/'); slash > 0; slash = path.lastIndexOf('/')) {
            path.truncate(slash);
            incomingDirectories.insert(path);
            newest[path] = std::max(newest.value(path), entry.modified);
            reserved.insert(path);
        }
    }
    auto order = incomingDirectories.values();
    std::sort(order.begin(), order.end(), [](const QString& left, const QString& right) {
        return left.size() == right.size() ? left < right : left.size() < right.size();
    });
    QStringList excluded;
    QStringList replaced;
    QList<QPair<QString, QString>> replacements;
    auto insideFolder = [](const QString& path, const QString& base) {
        return path == base || path.startsWith(base + '/');
    };
    const QDir output(destination);
    for (const auto& folder : order) {
        if (std::ranges::any_of(excluded, [&](const auto& base) { return insideFolder(folder, base); }) ||
            std::ranges::any_of(replaced, [&](const auto& base) { return insideFolder(folder, base); }) ||
            std::ranges::any_of(replacements, [&](const auto& pair) { return insideFolder(folder, pair.first); })) continue;
        const QFileInfo current(output.filePath(folder));
        if (!current.isDir() || current.isSymLink()) continue;
        int choice = mode;
        if (mode == 0) {
            QMessageBox prompt(QMessageBox::Question, QDialog::tr("Folder Conflict"),
                QDialog::tr("The destination already contains the folder %1.").arg(folder),
                QMessageBox::Cancel, parent);
            auto* merge = prompt.addButton(QDialog::tr("Merge"), QMessageBox::AcceptRole);
            auto* replace = prompt.addButton(QDialog::tr("Replace"), QMessageBox::DestructiveRole);
            auto* newer = prompt.addButton(QDialog::tr("Keep Newer"), QMessageBox::ActionRole);
            auto* skip = prompt.addButton(QDialog::tr("Skip Folder"), QMessageBox::ActionRole);
            auto* both = prompt.addButton(QDialog::tr("Keep Both"), QMessageBox::ActionRole);
            prompt.setDefaultButton(merge);
            prompt.exec();
            if (prompt.clickedButton() == merge) choice = 1;
            else if (prompt.clickedButton() == replace) choice = 2;
            else if (prompt.clickedButton() == skip) choice = 3;
            else if (prompt.clickedButton() == newer) choice = 4;
            else if (prompt.clickedButton() == both) choice = 5;
            else return false;
        }
        if (choice == 4) {
            const auto incoming = newest.value(folder);
            choice = incoming > 0 && incoming > current.lastModified().toSecsSinceEpoch() ? 2 : 3;
        }
        if (choice == 2) {
            replaced.append(folder);
            extraction.replaceFolders.push_back(folder.toStdString());
        }
        if (choice == 3) excluded.append(folder);
        if (choice != 5) continue;
        int index = 2;
        QString alternate;
        do {
            alternate = folder + QStringLiteral(" (%1)").arg(index++);
        } while (reserved.contains(alternate) || QFileInfo::exists(output.filePath(alternate)) ||
                 QFileInfo(output.filePath(alternate)).isSymLink());
        reserved.insert(alternate);
        replacements.append({folder, alternate});
    }
    if (!excluded.isEmpty()) {
        extraction.includeEntry = [filter, rename, excluded, insideFolder](const ArchiveEntry& entry) {
            if (filter && !filter(entry)) return false;
            const auto path = QString::fromStdString(rename ? rename(entry.path) : entry.path);
            return std::ranges::none_of(excluded, [&](const auto& base) { return insideFolder(path, base); });
        };
    }
    if (!replacements.isEmpty()) {
        extraction.renameEntry = [rename, replacements, insideFolder](const std::string& entry) {
            auto path = QString::fromStdString(rename ? rename(entry) : entry);
            for (const auto& [folder, replacement] : replacements) {
                if (insideFolder(path, folder)) return (replacement + path.mid(folder.size())).toStdString();
            }
            return path.toStdString();
        };
    }
    return true;
}

struct Conflict {
    const ArchiveEntry* entry;
    QFileInfo existing;
};

bool reviewConflicts(QWidget* parent, const QList<Conflict>& conflicts, ExtractOptions& extraction) {
    if (conflicts.isEmpty()) return true;
    QDialog dialog(parent);
    dialog.setWindowTitle(QDialog::tr("File Conflicts"));
    dialog.resize(720, 420);
    auto* layout = new QFormLayout(&dialog);
    auto* global = new QComboBox(&dialog);
    global->addItems(fileChoices().mid(1));
    global->setCurrentIndex(1);
    layout->addRow(QDialog::tr("Apply to all files"), global);
    auto* table = new QTableWidget(conflicts.size(), 4, &dialog);
    table->setHorizontalHeaderLabels({QDialog::tr("File"), QDialog::tr("In Archive"),
                                      QDialog::tr("On Disk"), QDialog::tr("Keep")});
    table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    layout->addRow(table);
    QList<QComboBox*> overrides;
    for (int row = 0; row < conflicts.size(); ++row) {
        const auto& conflict = conflicts[row];
        const auto sourceDate = conflict.entry->modified > 0
            ? QDateTime::fromSecsSinceEpoch(conflict.entry->modified) : QDateTime();
        auto* incoming = new QTableWidgetItem(QLocale().toString(sourceDate, QLocale::ShortFormat));
        auto* existing = new QTableWidgetItem(QLocale().toString(conflict.existing.lastModified(), QLocale::ShortFormat));
        auto* choice = new QComboBox(table);
        choice->addItem(QDialog::tr("Use rule above"));
        choice->addItems(fileChoices().mid(1));
        const auto update = [choice, global, incoming, existing, sourceDate, current = conflict.existing.lastModified()] {
            const auto rule = fileRule(choice->currentIndex() == 0 ? global->currentIndex() + 1 : choice->currentIndex());
            const bool keepIncoming = rule == FileConflictRule::Replace || rule == FileConflictRule::KeepBoth ||
                (rule == FileConflictRule::KeepNewer && sourceDate > current);
            const bool keepExisting = rule != FileConflictRule::Replace &&
                !(rule == FileConflictRule::KeepNewer && sourceDate > current);
            const QBrush highlight(QColor(32, 135, 70, 55));
            incoming->setBackground(keepIncoming ? highlight : QBrush());
            existing->setBackground(keepExisting ? highlight : QBrush());
        };
        QObject::connect(choice, &QComboBox::currentIndexChanged, &dialog, update);
        QObject::connect(global, &QComboBox::currentIndexChanged, &dialog, update);
        table->setItem(row, 0, new QTableWidgetItem(QString::fromStdString(conflict.entry->path)));
        table->setItem(row, 1, incoming);
        table->setItem(row, 2, existing);
        table->setCellWidget(row, 3, choice);
        overrides.append(choice);
        update();
    }
    table->resizeColumnsToContents(); // Dates and choices must be readable. The file name takes the rest.
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(QDialog::tr("Extract"));
    addHelpButton(buttons, HelpTopic::ExtractFiles);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addRow(buttons);
    if (dialog.exec() != QDialog::Accepted) return false;
    extraction.fileConflict = fileRule(global->currentIndex() + 1);
    for (int row = 0; row < conflicts.size(); ++row) {
        if (overrides[row]->currentIndex()) {
            extraction.fileConflictOverrides.emplace(conflicts[row].entry->path, fileRule(overrides[row]->currentIndex()));
        }
    }
    return true;
}

} // namespace

std::optional<ExtractionRequest> chooseExtraction(
    QWidget* parent, const QString& archivePath, const std::vector<ArchiveEntry>& entries,
    const QStringList& selected, const QString& presetId) {
    QDialog dialog(parent);
    dialog.setWindowTitle(QDialog::tr("Extract Archive"));
    dialog.resize(550, 0);
    auto* form = new QFormLayout(&dialog);
    form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
    auto* choosePreset = new QComboBox(&dialog);
    choosePreset->addItem(QDialog::tr("Custom"));
    const auto available = presets("extract");
    for (const auto& item : available) choosePreset->addItem(item.name);
    form->addRow(QDialog::tr("Preset"), choosePreset);
    auto* selection = new QComboBox(&dialog);
    if (!selected.isEmpty()) selection->addItem(QDialog::tr("Selected items"), true);
    selection->addItem(QDialog::tr("Entire archive"), false);
    form->addRow(QDialog::tr("Extract"), selection);
    const auto sourceDirectory = QFileInfo(archivePath).absolutePath();
    auto* destination = new QLineEdit(sourceDirectory, &dialog);
    auto* browse = new QPushButton(QDialog::tr("Choose…"), &dialog);
    auto* destRow = new QHBoxLayout;
    destRow->addWidget(destination);
    destRow->addWidget(browse);
    form->addRow(QDialog::tr("Destination"), destRow);
    QObject::connect(browse, &QPushButton::clicked, &dialog, [&] {
        const auto path = QFileDialog::getExistingDirectory(&dialog, QDialog::tr("Extract To"), destination->text());
        if (!path.isEmpty()) destination->setText(path);
    });
#ifdef Q_OS_WIN
    auto* reveal = new QCheckBox(QDialog::tr("Show files in File Explorer when done"), &dialog);
#elif defined(Q_OS_LINUX)
    auto* reveal = new QCheckBox(QDialog::tr("Show files in Files when done"), &dialog);
#else
    auto* reveal = new QCheckBox(QDialog::tr("Show files in Finder when done"), &dialog);
#endif
    form->addRow(reveal);
    auto* more = addMoreOptions(form, "extract", [&] {
        dialog.layout()->activate();
        dialog.resize(dialog.width(), dialog.sizeHint().height());
    });
    auto* exclude = new QLineEdit(&dialog);
    exclude->setPlaceholderText(QDialog::tr("File or folder pattern, for example *.tmp"));
    const auto filters = archiveFilters();
    auto* filter = new QComboBox(&dialog);
    filter->addItem(QDialog::tr("No saved filter"));
    for (const auto& item : filters) filter->addItem(item.name, item.id);
    more->addRow(QDialog::tr("Filter"), filter);
    more->addRow(QDialog::tr("Leave out"), exclude);
    auto* rename = new QComboBox(&dialog);
    rename->addItems({QDialog::tr("Keep names"), QDialog::tr("Make safe for Windows"),
                      QDialog::tr("Spaces to underscores"), QDialog::tr("Underscores to spaces"),
                      QDialog::tr("Underscores and dots to spaces")});
    more->addRow(QDialog::tr("Rename"), rename);
    auto* encoding = new QComboBox(&dialog);
    encoding->addItems({QDialog::tr("Detect automatically"), QDialog::tr("Western (DOS)"),
        QDialog::tr("Western (Windows)"), QDialog::tr("Western (Mac OS Roman)"),
        QDialog::tr("Japanese"), QDialog::tr("Cyrillic")});
    more->addRow(QDialog::tr("Windows ZIP text"), encoding);
    auto* collision = new QComboBox(&dialog);
    collision->addItems(fileChoices());
    collision->setCurrentIndex(std::clamp(preference("prefs-general", "if-a-file-exists", 0).toInt(), 0, 4));
    more->addRow(QDialog::tr("If a file exists"), collision);
    auto* folderCollision = new QComboBox(&dialog);
    folderCollision->addItems({QDialog::tr("Ask"), QDialog::tr("Merge"), QDialog::tr("Replace"),
        QDialog::tr("Skip Folder"), QDialog::tr("Keep Newer"), QDialog::tr("Keep Both")});
    const auto folderDefault = preference("prefs-general", "if-a-folder-exists", 0).toInt();
    folderCollision->setCurrentIndex(std::clamp(folderDefault, 0, 5));
    more->addRow(QDialog::tr("If a folder exists"), folderCollision);

    auto* wrap = new QComboBox(&dialog);
    wrap->addItems({QDialog::tr("Never"), QDialog::tr("When Needed"), QDialog::tr("Always")});
    more->addRow(QDialog::tr("Create an extra folder"), wrap);
    auto* flat = new QCheckBox(QDialog::tr("Extract without folders"), &dialog);
    auto* skip = new QCheckBox(QDialog::tr("Skip empty folders"), &dialog);
    more->addRow(flat);
    more->addRow(skip);
    auto* openFiles = new QCheckBox(QDialog::tr("Open the results"), &dialog);
    more->addRow(openFiles);
    auto* closeArchive = new QCheckBox(QDialog::tr("Close the archive tab when done"), &dialog);
    more->addRow(closeArchive);
    CompletionControl completion(more);
    auto* sourceAction = new QComboBox(&dialog);
    sourceAction->addItems({QDialog::tr("Keep Archive"), QDialog::tr("Move to Trash"), QDialog::tr("Move to Folder…")});
    more->addRow(QDialog::tr("After Extracting"), sourceAction);
    const bool singleVolume = !QRegularExpression(QStringLiteral(R"(\.[0-9]{3}$)")).match(archivePath).hasMatch();
    sourceAction->setEnabled(singleVolume);
    QString sourceActionFolder;


    QObject::connect(choosePreset, &QComboBox::currentIndexChanged, &dialog, [&](int index) {
        if (index == 0) return;
        const auto& preset = available[index - 1];
        const auto value = [&](const QString& key, const QVariant& fallback = {}) {
            return presetValue("extract", preset, key, fallback);
        };
        const auto location = value("extract-to").toInt();
        const auto path = location == 0 ? sourceDirectory
            : location == 1 ? QStandardPaths::writableLocation(QStandardPaths::DesktopLocation)
            : location == 2 ? QStandardPaths::writableLocation(QStandardPaths::ApplicationsLocation)
            : location == 4 ? value("chosen-folder").toString() : QString();
        destination->setText(path);
        flat->setChecked(value("extract-flat").toBool());
        skip->setChecked(value("skip-empty-folders", false).toBool());
        collision->setCurrentIndex(std::clamp(value("files", 0).toInt(), 0, 4));
        const auto folderRule = value("folders", 0).toInt();
        folderCollision->setCurrentIndex(std::clamp(folderRule, 0, 5));
        if (singleVolume) sourceAction->setCurrentIndex(std::clamp(value("move-archive-to").toInt(), 0, 2));
        reveal->setChecked(value("show-files-in-finder").toBool());
        openFiles->setChecked(value("open-files").toBool());
        sourceActionFolder = value("move-archive-to-folder").toString();
        wrap->setCurrentIndex(std::clamp(value("make-an-extra-folder").toInt(), 0, 2));
        closeArchive->setChecked(value("close-the-archive-window").toBool());
        encoding->setCurrentIndex(std::clamp(value("windows-zip-text", 0).toInt(), 0, 5));
        rename->setCurrentIndex(std::clamp(value("rename-items", 0).toInt(), 0, 4));
        exclude->setText(value("pattern").toString());
        completion.setAction(value("completion-action", 0).toInt(), value("completion-argument").toString());
        filter->setCurrentIndex(std::clamp(presetFilterIndex("extract", preset), 0, filter->count() - 1));
    });

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    addHelpButton(buttons, HelpTopic::ExtractFiles);
    auto* store = buttons->addButton(QDialog::tr("Save Preset…"), QDialogButtonBox::ActionRole);
    buttons->button(QDialogButtonBox::Ok)->setText(QDialog::tr("Extract"));
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        if (QDir::isAbsolutePath(destination->text().trimmed()) && QFileInfo(destination->text().trimmed()).isDir()) {
            dialog.accept();
        } else {
            QMessageBox::warning(&dialog, QDialog::tr("Destination"), QDialog::tr("Choose an existing destination folder."));
        }
    });
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(store, &QPushButton::clicked, &dialog, [&] {
        if (!QFileInfo(destination->text().trimmed()).isDir()) return;
        bool accepted = false;
        const auto name = QInputDialog::getText(&dialog, QDialog::tr("Save Extract Preset"), QDialog::tr("Name"),
                                              QLineEdit::Normal, {}, &accepted).trimmed();
        if (!accepted || name.isEmpty()) return;
        storePreset("extract", name, {{"extract-to", 4}, {"chosen-folder", destination->text().trimmed()},
            {"pattern", exclude->text()}, {"extract-flat", flat->isChecked()},
            {"skip-empty-folders", skip->isChecked()}, {"files", collision->currentIndex()},
            {"folders", folderCollision->currentIndex()},
            {"move-archive-to", sourceAction->currentIndex()}, {"move-archive-to-folder", sourceActionFolder},
            {"open-files", openFiles->isChecked()},
            {"filter-id", filter->currentData().toString()}, {"leave-out", filter->currentIndex()},
            {"completion-action", completion.action().type}, {"completion-argument", completion.action().argument},
            {"show-files-in-finder", reveal->isChecked()}, {"rename-items", rename->currentIndex()},
            {"windows-zip-text", encoding->currentIndex()},
            {"make-an-extra-folder", wrap->currentIndex()}, {"close-the-archive-window", closeArchive->isChecked()}});
    });
    form->addRow(buttons);
    for (int index = 0; index < available.size(); ++index) {
        if (available[index].id == presetId) choosePreset->setCurrentIndex(index + 1);
    }
    if (dialog.exec() != QDialog::Accepted) return std::nullopt;

    ExtractionRequest result;
    result.destination = destination->text().trimmed();
    result.showFiles = reveal->isChecked();
    result.openFiles = openFiles->isChecked();
    result.closeWhenDone = closeArchive->isChecked();
    result.completion = completion.action();
    result.archiveDisposition = sourceAction->currentIndex();
    if (result.archiveDisposition == 2) {
        result.archiveFolder = QFileInfo(sourceActionFolder).isDir() ? sourceActionFolder : QFileDialog::getExistingDirectory(parent, QDialog::tr("Move Archive To"), sourceDirectory);
        if (result.archiveFolder.isEmpty()) return std::nullopt;
    }

    auto& options = result.options;
    options.skipEmptyDirectories = skip->isChecked();
    options.keepDirectoryStructure = !flat->isChecked();
    options.fileConflict = fileRule(collision->currentIndex());
    const auto selectedOnly = selection->currentData().toBool();
    if (selectedOnly) {
        for (const auto& item : selected) options.onlyPaths.push_back(item.toStdString());
    }
    const auto wildcard = exclude->text().trimmed();
    const auto filterIndex = filter->currentIndex();
    applyExtractFilter(filterIndex > 0 ? filters[filterIndex - 1] : SavedFilter{}, wildcard, options);
    options.renameEntry = archivePathMapping(entries, zipTextEncoding(encoding->currentIndex()),
                                             static_cast<ArchiveRename>(rename->currentIndex()));
    const auto extraFolder = extraFolderName(wrap->currentIndex(), archivePath, entries, options);
    if (!extraFolder.isEmpty()) {
        const auto folder = QDir(result.destination).filePath(extraFolder);
        if (QFileInfo(folder).isSymLink()) {
            QMessageBox::warning(parent, QDialog::tr("Extract Archive"),
                                 QDialog::tr("Choose a destination without a symbolic link at %1.").arg(folder));
            return std::nullopt;
        }
        result.destination = folder;
    }
    if (!planFolderConflicts(parent, result.destination, folderCollision->currentIndex(), entries, options)) return std::nullopt;
    QList<Conflict> conflicts;
    bool any = false;
    for (const auto& entry : entries) {
        if (selectedOnly && !std::ranges::any_of(options.onlyPaths, [&entry](const std::string& path) {
            return entry.path == path || entry.path.starts_with(path + '/');
        })) continue;
        if (options.includeEntry && !options.includeEntry(entry)) continue;
        if (entry.isDirectory && (!options.keepDirectoryStructure || options.skipEmptyDirectories)) continue;
        any = true;
        result.passwordRequired |= entry.isEncrypted;
        if (entry.isDirectory || collision->currentIndex() != 0) continue;
        const auto mapped = options.renameEntry ? options.renameEntry(entry.path) : entry.path;
        if (std::ranges::any_of(options.replaceFolders, [&](const auto& folder) {
            return mapped.starts_with(folder + '/');
        })) continue;
        auto relative = QString::fromStdString(mapped);
        if (flat->isChecked()) relative = QFileInfo(relative).fileName();
        const QFileInfo existing(QDir(result.destination).filePath(relative));
        if (existing.isFile() && !existing.isSymLink()) conflicts.append({&entry, existing});
    }
    if (!any) {
        QMessageBox::information(parent, QDialog::tr("Extract Archive"), QDialog::tr("No items match these options."));
        return std::nullopt;
    }
    if (!reviewConflicts(parent, conflicts, options)) return std::nullopt;
    return result;
}

} // namespace bs
