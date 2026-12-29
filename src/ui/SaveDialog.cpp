#include "SaveDialog.h"

#include "Preferences.h"
#include "PasswordSuggestion.h"
#include "core/ArchiveAccess.h"
#include "ArchiveFilters.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRandomGenerator>
#include <QScrollArea>
#include <QSpinBox>
#include <QStandardPaths>

#include <algorithm>

namespace bs {
namespace {

struct FormatChoice {
    const char* label;
    const char* suffix;
    ArchiveFormat format;
};

constexpr FormatChoice formats[]{
    {"ZIP", "zip", ArchiveFormat::Zip},
    {"7-Zip", "7z", ArchiveFormat::SevenZip},
    {"TAR", "tar", ArchiveFormat::Tar},
    {"TAR with gzip", "tar.gz", ArchiveFormat::TarGzip},
    {"TAR with bzip2", "tar.bz2", ArchiveFormat::TarBzip2},
    {"TAR with xz", "tar.xz", ArchiveFormat::TarXz},
    {"TAR with Zstandard", "tar.zst", ArchiveFormat::TarZstd},
    {"TAR with Brotli", "tar.br", ArchiveFormat::TarBrotli},
    {"Disk image (DMG)", "dmg", ArchiveFormat::Dmg},
    {"ISO", "iso", ArchiveFormat::Iso},
    {"XAR", "xar", ArchiveFormat::Xar},
    {"TAR with compress", "tar.Z", ArchiveFormat::TarCompress},
};

} // namespace

std::optional<SaveRequest> chooseSave(QWidget* parent, const QStringList& inputs, bool zipPreset,
                                      bool encrypted, const QString& presetId, const QString& archiveName) {
    QDialog dialog(parent);
    dialog.setWindowTitle(QDialog::tr("Save Archive"));
    dialog.resize(585, 690);
    auto* layout = new QVBoxLayout(&dialog);
    auto* scroll = new QScrollArea(&dialog);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* content = new QWidget;
    scroll->setWidget(content);
    layout->addWidget(scroll);
    auto* form = new QFormLayout(content);
    const auto sourceFolder = QFileInfo(inputs.constFirst()).absolutePath();
    const auto sourceName = !archiveName.isEmpty() ? archiveName : inputs.size() == 1
        ? QFileInfo(inputs.constFirst()).completeBaseName() : QDialog::tr("Archive");
    const auto available = presets("save");
    auto* choosePreset = new QComboBox(&dialog);
    choosePreset->addItem(QDialog::tr("Custom"));
    for (const auto& preset : available) choosePreset->addItem(preset.name);
    form->addRow(QDialog::tr("Preset"), choosePreset);
    auto* format = new QComboBox(&dialog);
    for (const auto& entry : formats) format->addItem(QDialog::tr(entry.label));
    form->addRow(QDialog::tr("Format"), format);
    auto* compression = new QComboBox(&dialog);
    compression->addItems({QDialog::tr("Store"), QDialog::tr("Fast"), QDialog::tr("Normal"),
                           QDialog::tr("High"), QDialog::tr("Maximum")});
    compression->setCurrentIndex(2);
    form->addRow(QDialog::tr("Compression"), compression);
    auto* extraParameters = new QLineEdit(&dialog);
    extraParameters->setPlaceholderText(QDialog::tr("7-Zip options, e.g. -m0=LZMA2 -mmt=4"));
    form->addRow(QDialog::tr("Extra parameters"), extraParameters);
    auto* encrypt = new QCheckBox(QDialog::tr("Encrypt with AES-256"), &dialog);
    auto* password = new QLineEdit(&dialog);
    auto* confirmation = new QLineEdit(&dialog);
    auto* show = new QCheckBox(QDialog::tr("Show passwords"), &dialog);
    password->setEchoMode(QLineEdit::Password);
    confirmation->setEchoMode(QLineEdit::Password);
    form->addRow(encrypt);
    form->addRow(QDialog::tr("Password"), password);
    form->addRow(QDialog::tr("Confirm"), confirmation);
    form->addRow(show);
    auto* suggest = new QPushButton(QDialog::tr("Suggest Password"), &dialog);
    auto* remember = new QCheckBox(QDialog::tr("Remember in Password Vault"), &dialog);
    form->addRow(suggest);
    form->addRow(remember);
    remember->setChecked(preference("prefs-passwords", "save-every-password-i-type", false).toBool());
    auto* comment = new QPlainTextEdit(&dialog);
    comment->setFixedHeight(65);
    form->addRow(QDialog::tr("ZIP comment"), comment);
    auto* split = new QSpinBox(&dialog);
    split->setRange(0, 1000000);
    split->setSpecialValueText(QDialog::tr("Single file"));
    auto* unit = new QComboBox(&dialog);
    unit->addItems({"KiB", "MiB", "GiB"});
    unit->setCurrentIndex(1);
    auto* partRow = new QHBoxLayout;
    partRow->addWidget(split);
    partRow->addWidget(unit);
    form->addRow(QDialog::tr("Split into parts"), partRow);
    const auto filters = archiveFilters();
    auto* filter = new QComboBox(&dialog);
    filter->addItem(QDialog::tr("No filter"));
    for (const auto& item : filters) filter->addItem(item.name, item.id);
    form->addRow(QDialog::tr("Filter"), filter);
    auto* rename = new QComboBox(&dialog);
    rename->addItems({QDialog::tr("Keep names"), QDialog::tr("Make safe for Windows"),
                      QDialog::tr("Spaces to underscores"), QDialog::tr("Underscores to spaces"),
                      QDialog::tr("Underscores and dots to spaces")});
    form->addRow(QDialog::tr("Rename items"), rename);
    auto* omitRoot = new QCheckBox(QDialog::tr("Leave out the root folder if there is only one"), &dialog);
    form->addRow(omitRoot);
    auto* gitIgnore = new QCheckBox(QDialog::tr("Follow .gitignore files"), &dialog);
    form->addRow(gitIgnore);
    auto* hidden = new QCheckBox(QDialog::tr("Include hidden files"), &dialog);
    auto* macFiles = new QCheckBox(QDialog::tr("Remove Mac-only files"), &dialog);
    auto* newestDate = new QCheckBox(QDialog::tr("Use the newest input’s modification date"), &dialog);
    form->addRow(hidden);
    form->addRow(macFiles);
    form->addRow(newestDate);
    auto* perItem = new QCheckBox(QDialog::tr("Create one archive per input"), &dialog);
    form->addRow(perItem);
    auto* moveOriginals = new QCheckBox(QDialog::tr("Move originals to a folder after saving"), &dialog);
    form->addRow(moveOriginals);
    auto* closeWhenDone = new QCheckBox(QDialog::tr("Close the window when done"), &dialog);
    form->addRow(closeWhenDone);
    auto* destination = new QLineEdit(&dialog);
    destination->setText(QDir(sourceFolder).filePath(sourceName + ".zip"));
    auto* browse = new QPushButton(QDialog::tr("Choose…"), &dialog);
    auto* destRow = new QHBoxLayout;
    destRow->addWidget(destination);
    destRow->addWidget(browse);
    form->addRow(QDialog::tr("Save as"), destRow);
    auto* destinationLabel = qobject_cast<QLabel*>(form->labelForField(destRow));
    QObject::connect(perItem, &QCheckBox::toggled, &dialog, [&, destinationLabel](bool enabled) {
        if (destinationLabel) destinationLabel->setText(enabled ? QDialog::tr("Output folder") : QDialog::tr("Save as"));
        if (enabled) destination->setText(QFileInfo(destination->text()).absolutePath());
        else destination->setText(QDir(destination->text()).filePath(sourceName + '.' + QLatin1String(formats[format->currentIndex()].suffix)));
    });

    encrypt->setChecked(encrypted);
    auto updatePassword = [&] {
        const bool enabled = encrypt->isEnabled() && encrypt->isChecked();
        password->setEnabled(enabled);
        confirmation->setEnabled(enabled);
        show->setEnabled(enabled);
        suggest->setEnabled(enabled);
        remember->setEnabled(enabled && preference("prefs-passwords", "use", 0).toInt() != 2);
    };
    const bool sevenZipAvailable = !sevenZipExecutable().isEmpty();
    auto updateFormat = [&](int index) {
        const bool zip = formats[index].format == ArchiveFormat::Zip;
        const bool sevenZip = sevenZipAvailable && formats[index].format == ArchiveFormat::SevenZip;
        compression->setEnabled(zip || sevenZip);
        extraParameters->setEnabled(sevenZip);
        comment->setEnabled(zip);
        encrypt->setEnabled(zip || sevenZip);
        encrypt->setText(sevenZip ? QDialog::tr("Encrypt file contents and names") : QDialog::tr("Encrypt with AES-256"));
        updatePassword();
        if (perItem->isChecked()) return;
        auto path = destination->text().trimmed();
        for (const auto& entry : formats) {
            const QString suffix = QStringLiteral(".") + QLatin1String(entry.suffix);
            if (path.endsWith(suffix, Qt::CaseInsensitive)) {
                path.chop(suffix.size());
                break;
            }
        }
        if (!path.isEmpty()) destination->setText(path + '.' + QLatin1String(formats[index].suffix));
    };
    // Match compound suffixes before their component suffixes.
    QObject::connect(format, &QComboBox::currentIndexChanged, &dialog, updateFormat);
    QObject::connect(encrypt, &QCheckBox::toggled, &dialog, updatePassword);
    QObject::connect(show, &QCheckBox::toggled, &dialog, [&](bool checked) {
        const auto mode = checked ? QLineEdit::Normal : QLineEdit::Password;
        password->setEchoMode(mode);
        confirmation->setEchoMode(mode);
    });
    QObject::connect(suggest, &QPushButton::clicked, &dialog, [&] {
        const auto suggestion = suggestArchivePassword();
        password->setText(suggestion);
        confirmation->setText(suggestion);
        show->setChecked(true);
    });
    QObject::connect(browse, &QPushButton::clicked, &dialog, [&] {
        if (perItem->isChecked()) {
            const auto output = QFileDialog::getExistingDirectory(&dialog, QDialog::tr("Choose Output Folder"), destination->text());
            if (!output.isEmpty()) destination->setText(output);
            return;
        }
        const auto suffix = QLatin1String(formats[format->currentIndex()].suffix);
        QFileDialog picker(&dialog, QDialog::tr("Save Archive"), destination->text(),
                          QDialog::tr("Archive (*.%1)").arg(suffix));
        picker.setAcceptMode(QFileDialog::AcceptSave);
        picker.setDefaultSuffix(suffix);
        picker.setOption(QFileDialog::DontConfirmOverwrite);
        if (picker.exec() == QDialog::Accepted) destination->setText(picker.selectedFiles().constFirst());
    });

    CompletionControl completion(form);
    int unavailableEncryption = 0;
    auto applyPreset = [&](int index) {
        if (!index) {
            unavailableEncryption = 0;
            return;
        }
        const auto& preset = available[index - 1];
        const auto value = [&](const QString& key, const QVariant& fallback = {}) {
            return presetPreference("save", key, fallback, preset.id);
        };
        constexpr int defaultFormats[]{0, 1, 0, 0, 6};
        constexpr int defaultEncryption[]{0, 3, 0, 0, 0};
        format->setCurrentIndex(std::clamp(value("format", defaultFormats[preset.templateIndex]).toInt(),
                                           0, format->count() - 1));
        const int method = value("encryption", defaultEncryption[preset.templateIndex]).toInt();
        unavailableEncryption = method == 0 || (method == 2 && format->currentIndex() == 0) ||
            (method == 3 && format->currentIndex() == 1 && sevenZipAvailable) ? 0 : method;
        encrypt->setChecked(method == 2 || method == 3 || encrypted);
        extraParameters->setText(value("extra-parameters").toString());
        compression->setCurrentIndex(std::clamp(value("compression", 2).toInt(), 0, 4));
        hidden->setChecked(value("include-hidden-files", false).toBool());
        rename->setCurrentIndex(std::clamp(value("rename-items", 0).toInt(), 0, rename->count() - 1));
        omitRoot->setChecked(value("leave-out-the-root-folder-if-there-is-only-one", false).toBool());
        gitIgnore->setChecked(value("follow-gitignore-files", false).toBool());
        macFiles->setChecked(value("remove-mac-only-files", true).toBool());
        newestDate->setChecked(value("date-the-archive-like-its-newest-file", false).toBool());
        closeWhenDone->setChecked(value("close-the-window-when-done", false).toBool());
        comment->setPlainText(value("archive-comment").toString());
        split->setValue(value("split-into-parts-of", preset.templateIndex == 2 ? 500 : 0).toInt());
        unit->setCurrentIndex(std::clamp(value("unit", 1).toInt(), 0, 2));
        completion.setAction(value("completion-action", 0).toInt(), value("completion-argument").toString());
        const auto id = value("filter-id").toString();
        const auto filterIndex = id.isEmpty() ? value("filter", 0).toInt() : filter->findData(id);
        filter->setCurrentIndex(std::clamp(filterIndex, 0, filter->count() - 1));
        const int location = value("save-to", 0).toInt();
        const auto folder = location == 2 ? QStandardPaths::writableLocation(QStandardPaths::DesktopLocation)
            : location == 3 ? value("chosen-folder", sourceFolder).toString() : sourceFolder;
        perItem->setChecked(value("make-one-archive-per-item-in-the-queue", preset.templateIndex == 3).toBool());
        auto filename = value("file-name", sourceName).toString().trimmed();
        const auto now = QDateTime::currentDateTime();
        filename.replace("[name]", sourceName).replace("[date]", now.date().toString(Qt::ISODate))
            .replace("[time]", now.time().toString("HH-mm-ss")).replace("[user]", qEnvironmentVariable("USER"));
        if (filename.isEmpty() || filename == "." || filename == ".." || filename.contains('/') || filename.contains('\\')) {
            filename = sourceName;
        }
        const auto filenameWithExtension = filename + '.' + QLatin1String(formats[format->currentIndex()].suffix);
        destination->setText(perItem->isChecked() ? folder : QDir(folder).filePath(filenameWithExtension));
    };
    QObject::connect(choosePreset, &QComboBox::currentIndexChanged, &dialog, applyPreset);
    auto activePreset = presetId;
    if (activePreset.isEmpty() && !encrypted &&
        (zipPreset || preference("prefs-advanced", "start-the-save-dialog-with-the-default-preset", true).toBool())) {
        activePreset = preference("preset-library", presetTab("save") + "-default", "builtin-0").toString();
    }
    for (int index = 0; index < available.size(); ++index) {
        if (available[index].id == activePreset) choosePreset->setCurrentIndex(index + 1);
    }
    updateFormat(format->currentIndex());

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    auto* store = buttons->addButton(QDialog::tr("Save Preset…"), QDialogButtonBox::ActionRole);
    QObject::connect(store, &QPushButton::clicked, &dialog, [&] {
        bool accepted = false;
        const auto name = QInputDialog::getText(&dialog, QDialog::tr("Save Preset"), QDialog::tr("Name"),
                                              QLineEdit::Normal, {}, &accepted).trimmed();
        if (!accepted || name.isEmpty()) return;
        storePreset("save", name, {{"format", format->currentIndex()}, {"compression", compression->currentIndex()},
            {"encryption", encrypt->isEnabled() && encrypt->isChecked() ? (format->currentIndex() == 1 ? 3 : 2) : 0}, {"save-to", 3},
            {"chosen-folder", perItem->isChecked() ? destination->text() : QFileInfo(destination->text()).absolutePath()},
            {"make-one-archive-per-item-in-the-queue", perItem->isChecked()}, {"split-into-parts-of", split->value()},
            {"unit", unit->currentIndex()}, {"include-hidden-files", hidden->isChecked()},
            {"filter-id", filter->currentData().toString()}, {"rename-items", rename->currentIndex()},
            {"extra-parameters", extraParameters->isEnabled() ? extraParameters->text().trimmed() : QString()},
            {"leave-out-the-root-folder-if-there-is-only-one", omitRoot->isChecked()},
            {"follow-gitignore-files", gitIgnore->isChecked()},
            {"completion-action", completion.action().type}, {"completion-argument", completion.action().argument},
            {"remove-mac-only-files", macFiles->isChecked()}, {"archive-comment", comment->toPlainText()},
            {"date-the-archive-like-its-newest-file", newestDate->isChecked()},
            {"close-the-window-when-done", closeWhenDone->isChecked()}});
    });
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        const auto path = destination->text().trimmed();
        const auto suffix = QStringLiteral(".") + QLatin1String(formats[format->currentIndex()].suffix);
        QString problem;
        if (unavailableEncryption) {
            problem = QDialog::tr("This preset uses an unavailable encryption method. Choose Custom to continue.");
        } else if (perItem->isChecked() && (!QDir::isAbsolutePath(path) || !QFileInfo(path).isDir())) {
            problem = QDialog::tr("Choose an existing output folder.");
        } else if (!perItem->isChecked() && (!QDir::isAbsolutePath(path) || !QFileInfo(path).dir().exists() ||
                   QFileInfo(path).isDir() || !path.endsWith(suffix, Qt::CaseInsensitive))) {
            problem = QDialog::tr("Choose an archive path ending in %1.").arg(suffix);
        } else if (encrypt->isEnabled() && encrypt->isChecked() &&
                   (password->text().isEmpty() || password->text() != confirmation->text())) {
            problem = QDialog::tr("Type the same nonempty password twice.");
        }
        if (!problem.isEmpty()) {
            QMessageBox::warning(&dialog, QDialog::tr("Save Archive"), problem);
            return;
        }
        if (!perItem->isChecked() && split->value() == 0 && QFileInfo::exists(path) &&
            QMessageBox::question(&dialog, QDialog::tr("Replace Archive"),
                                  QDialog::tr("Replace %1?").arg(QFileInfo(path).fileName())) != QMessageBox::Yes) return;
        dialog.accept();
    });
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    if (dialog.exec() != QDialog::Accepted) return std::nullopt;

    SaveRequest result;
    result.path = destination->text().trimmed();
    result.format = formats[format->currentIndex()].format;
    result.suffix = QLatin1String(formats[format->currentIndex()].suffix);
    result.onePerItem = perItem->isChecked();
    if (moveOriginals->isChecked()) {
        const auto folder = QFileDialog::getExistingDirectory(parent, QDialog::tr("Move Originals To"));
        if (folder.isEmpty()) return std::nullopt;
        result.moveOriginalsTo = folder;
    }
    result.layout.dateFromNewestFile = newestDate->isChecked();
    result.closeWhenDone = closeWhenDone->isChecked();
    result.rememberPassword = remember->isEnabled() && remember->isChecked();
    result.completion = completion.action();
    result.options.includeHidden = hidden->isChecked();
    result.options.removeMacFiles = macFiles->isChecked();
    result.layout.rename = static_cast<ArchiveRename>(rename->currentIndex());
    result.layout.omitRoot = omitRoot->isChecked();
    result.layout.respectGitIgnore = gitIgnore->isChecked();
    if (filter->currentIndex() > 0) {
        const auto& saved = filters[filter->currentIndex() - 1];
        result.layout.pruneEmptyFolders = saved.removeEmpty;
        result.layout.respectGitIgnore |= saved.followIgnore;
        if (saved.keepOnly) {
            result.layout.keepEntry = [expression = saved.expression](const ArchiveEntry& item) {
                return filterMatchesPath(expression, item);
            };
        } else {
            result.options.includeEntry = [expression = saved.expression](const ArchiveEntry& item) {
                return !filterMatches(expression, item);
            };
        }
    }
    if (extraParameters->isEnabled()) result.options.extraParameters = extraParameters->text().trimmed().toStdString();
    const auto multiplier = std::uint64_t{1024} << (10 * unit->currentIndex());
    result.options.splitBytes = multiplier * split->value();
    if (result.format == ArchiveFormat::Zip || (result.format == ArchiveFormat::SevenZip && sevenZipAvailable)) {
        constexpr int levels[]{0, 1, -1, 6, 9};
        result.options.compressionLevel = levels[compression->currentIndex()];
        if (result.format == ArchiveFormat::Zip) result.options.archiveComment = comment->toPlainText().toStdString();
        if (encrypt->isChecked()) result.options.password = password->text().toStdString();
    }
    return result;
}

} // namespace bs
