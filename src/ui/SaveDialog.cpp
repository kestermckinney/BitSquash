#include "SaveDialog.h"

#include "HelpWindow.h"
#include "MoreOptions.h"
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
#include <QDragEnterEvent>
#include <QListWidget>
#include <QMimeData>
#include <QScrollArea>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTimer>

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

class InputList final : public QListWidget {
public:
    explicit InputList(QWidget* parent) : QListWidget(parent) {
        setAcceptDrops(true);
        setSelectionMode(ExtendedSelection);
        setDragDropMode(DropOnly);
    }

    void addPaths(const QStringList& paths) {
        for (const auto& path : paths) {
            // Folders dropped from Finder end with a slash.
            const auto absolute = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
            if (findItems(absolute, Qt::MatchExactly).isEmpty()) addItem(absolute);
        }
    }

    QStringList paths() const {
        QStringList result;
        for (int row = 0; row < count(); ++row) result << item(row)->text();
        return result;
    }

protected:
    void dragEnterEvent(QDragEnterEvent* event) override {
        if (event->mimeData()->hasUrls()) event->acceptProposedAction();
    }

    void dragMoveEvent(QDragMoveEvent* event) override {
        if (event->mimeData()->hasUrls()) event->acceptProposedAction();
    }

    void dropEvent(QDropEvent* event) override {
        QStringList paths;
        for (const auto& url : event->mimeData()->urls()) {
            if (url.isLocalFile()) paths << url.toLocalFile();
        }
        addPaths(paths);
        if (!paths.isEmpty()) event->acceptProposedAction();
    }
};

QString withoutSuffix(QString path) {
    for (const auto& entry : formats) {
        const QString suffix = QStringLiteral(".") + QLatin1String(entry.suffix);
        if (path.endsWith(suffix, Qt::CaseInsensitive)) {
            path.chop(suffix.size());
            break;
        }
    }
    return path;
}

} // namespace

std::optional<SaveRequest> chooseSave(QWidget* parent, const QStringList& inputs, bool zipPreset,
                                      bool encrypted, const QString& presetId) {
    QDialog dialog(parent);
    dialog.setWindowTitle(QDialog::tr("New Archive"));
    dialog.resize(585, 430);
    auto* layout = new QVBoxLayout(&dialog);
    auto* scroll = new QScrollArea(&dialog);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* content = new QWidget;
    scroll->setWidget(content);
    layout->addWidget(scroll);
    auto* form = new QFormLayout(content);
    form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow); // macOS keeps text fields short
    form->addRow(new QLabel(QDialog::tr("Drop files and folders here, or add them below."), &dialog));
    auto* list = new InputList(&dialog);
    list->setAccessibleName(QDialog::tr("Files to archive"));
    list->setFixedHeight(96);
    list->addPaths(inputs);
    form->addRow(list);
    auto* inputRow = new QHBoxLayout;
    auto* addInputs = new QPushButton(QDialog::tr("Add Files…"), &dialog);
    auto* addFolder = new QPushButton(QDialog::tr("Add Folder…"), &dialog);
    auto* removeInputs = new QPushButton(QDialog::tr("Remove"), &dialog);
    inputRow->addWidget(addInputs);
    inputRow->addWidget(addFolder);
    inputRow->addWidget(removeInputs);
    inputRow->addStretch();
    form->addRow(inputRow);
    QObject::connect(addInputs, &QPushButton::clicked, &dialog, [&] {
        list->addPaths(QFileDialog::getOpenFileNames(&dialog, QDialog::tr("Add Files")));
    });
    QObject::connect(addFolder, &QPushButton::clicked, &dialog, [&] {
        const auto folder = QFileDialog::getExistingDirectory(&dialog, QDialog::tr("Add Folder"));
        if (!folder.isEmpty()) list->addPaths({folder});
    });
    QObject::connect(removeInputs, &QPushButton::clicked, &dialog, [list] {
        for (const auto* item : list->selectedItems()) delete list->takeItem(list->row(item));
    });

    // The suggested name follows the first file until the user types another one.
    QString sourceFolder;
    QString sourceName;
    bool nameChosen = false;
    const auto readInputs = [&] {
        const auto paths = list->paths();
        sourceFolder = paths.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)
                                       : QFileInfo(paths.constFirst()).absolutePath();
        if (!nameChosen) sourceName = paths.size() == 1 ? suggestedArchiveName(paths.constFirst()) : QDialog::tr("Archive");
    };
    readInputs();
    const auto available = presets("save");
    auto* choosePreset = new QComboBox(&dialog);
    choosePreset->addItem(QDialog::tr("Custom"));
    for (const auto& preset : available) choosePreset->addItem(preset.name);
    form->addRow(QDialog::tr("Preset"), choosePreset);
    auto* destination = new QLineEdit(&dialog);
    destination->setText(QDir(sourceFolder).filePath(sourceName + ".zip"));
    auto* browse = new QPushButton(QDialog::tr("Choose…"), &dialog);
    auto* destRow = new QHBoxLayout;
    destRow->addWidget(destination);
    destRow->addWidget(browse);
    form->addRow(QDialog::tr("Save as"), destRow);
    auto* destinationLabel = qobject_cast<QLabel*>(form->labelForField(destRow));
    auto* format = new QComboBox(&dialog);
    for (const auto& entry : formats) format->addItem(QDialog::tr(entry.label));
    form->addRow(QDialog::tr("Format"), format);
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
    const auto fit = [&] {
        content->layout()->activate();
        const int rest = dialog.height() - scroll->height(); // The buttons and the help line
        dialog.resize(dialog.width(), std::min(content->sizeHint().height() + rest, 760));
    };
    auto* more = addMoreOptions(form, "create", fit);
    auto* compression = new QComboBox(&dialog);
    compression->addItems({QDialog::tr("Store"), QDialog::tr("Fast"), QDialog::tr("Normal"),
                           QDialog::tr("High"), QDialog::tr("Maximum")});
    compression->setCurrentIndex(2);
    more->addRow(QDialog::tr("Compression"), compression);
    auto* extraParameters = new QLineEdit(&dialog);
    extraParameters->setPlaceholderText(QDialog::tr("7-Zip options, e.g. -m0=LZMA2 -mmt=4"));
    more->addRow(QDialog::tr("Extra parameters"), extraParameters);
    auto* comment = new QPlainTextEdit(&dialog);
    comment->setFixedHeight(65);
    more->addRow(QDialog::tr("ZIP comment"), comment);
    auto* split = new QSpinBox(&dialog);
    split->setRange(0, 1000000);
    split->setSpecialValueText(QDialog::tr("Single file"));
    split->setMinimumWidth(split->fontMetrics().horizontalAdvance(split->specialValueText()) + 48);
    auto* unit = new QComboBox(&dialog);
    unit->addItems({"KiB", "MiB", "GiB"});
    unit->setCurrentIndex(1);
    auto* partRow = new QHBoxLayout;
    partRow->addWidget(split);
    partRow->addWidget(unit);
    more->addRow(QDialog::tr("Split into parts"), partRow);
    const auto filters = archiveFilters();
    auto* filter = new QComboBox(&dialog);
    filter->addItem(QDialog::tr("No filter"));
    for (const auto& item : filters) filter->addItem(item.name, item.id);
    more->addRow(QDialog::tr("Filter"), filter);
    auto* rename = new QComboBox(&dialog);
    rename->addItems({QDialog::tr("Keep names"), QDialog::tr("Make safe for Windows"),
                      QDialog::tr("Spaces to underscores"), QDialog::tr("Underscores to spaces"),
                      QDialog::tr("Underscores and dots to spaces")});
    more->addRow(QDialog::tr("Rename items"), rename);
    auto* omitRoot = new QCheckBox(QDialog::tr("Leave out the root folder if there is only one"), &dialog);
    more->addRow(omitRoot);
    auto* gitIgnore = new QCheckBox(QDialog::tr("Follow .gitignore files"), &dialog);
    more->addRow(gitIgnore);
    auto* hidden = new QCheckBox(QDialog::tr("Include hidden files"), &dialog);
    auto* clutterFiles = new QCheckBox(QDialog::tr("Remove system clutter files"), &dialog);
    auto* newestDate = new QCheckBox(QDialog::tr("Use the newest input’s modification date"), &dialog);
    more->addRow(hidden);
    more->addRow(clutterFiles);
    more->addRow(newestDate);
    auto* perItem = new QCheckBox(QDialog::tr("Create one archive per input"), &dialog);
    more->addRow(perItem);
    auto* moveOriginals = new QComboBox(&dialog);
    moveOriginals->addItems({QDialog::tr("Leave in Place"), QDialog::tr("Move to Trash"), QDialog::tr("Move to Folder…")});
    more->addRow(QDialog::tr("Originals after saving"), moveOriginals);
    QString originalsFolder;
    auto* closeWhenDone = new QCheckBox(QDialog::tr("Close the window when done"), &dialog);
    more->addRow(closeWhenDone);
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
        for (auto* field : std::initializer_list<QWidget*>{password, confirmation, show, suggest, remember}) {
            form->setRowVisible(field, enabled);
        }
        QTimer::singleShot(0, &dialog, fit);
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
        const auto path = withoutSuffix(destination->text().trimmed());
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
    const auto chooseName = [&] {
        if (perItem->isChecked()) return;
        sourceName = withoutSuffix(QFileInfo(destination->text().trimmed()).fileName());
        nameChosen = true;
    };
    QObject::connect(destination, &QLineEdit::textEdited, &dialog, chooseName);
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
        if (picker.exec() != QDialog::Accepted) return;
        destination->setText(picker.selectedFiles().constFirst());
        chooseName();
    });

    CompletionControl completion(more);
    const auto presetFolder = [&](const Preset& preset) {
        const int location = presetValue("save", preset, "save-to", 0).toInt();
        return location == 2 ? QStandardPaths::writableLocation(QStandardPaths::DesktopLocation)
            : location == 3 ? presetValue("save", preset, "chosen-folder", sourceFolder).toString() : sourceFolder;
    };
    const auto presetName = [&](int index) {
        auto name = sourceName;
        if (index && !nameChosen) {
            const auto now = QDateTime::currentDateTime();
            name = presetValue("save", available[index - 1], "file-name", sourceName).toString().trimmed();
            name.replace("[name]", sourceName).replace("[date]", now.date().toString(Qt::ISODate))
                .replace("[time]", now.time().toString("HH-mm-ss")).replace("[user]", qEnvironmentVariable("USER", qEnvironmentVariable("USERNAME")));
            if (name.isEmpty() || name == "." || name == ".." || name.contains('/') || name.contains('\\')) name = sourceName;
        }
        return name + '.' + QLatin1String(formats[format->currentIndex()].suffix);
    };
    int unavailableEncryption = 0;
    auto applyPreset = [&](int index) {
        if (!index) {
            unavailableEncryption = 0;
            return;
        }
        const auto& preset = available[index - 1];
        const auto value = [&](const QString& key, const QVariant& fallback = {}) {
            return presetValue("save", preset, key, fallback);
        };
        format->setCurrentIndex(std::clamp(value("format").toInt(),
                                           0, format->count() - 1));
        const int method = value("encryption").toInt();
        unavailableEncryption = method == 0 || (method == 2 && format->currentIndex() == 0) ||
            (method == 3 && format->currentIndex() == 1 && sevenZipAvailable) ? 0 : method;
        encrypt->setChecked(method == 2 || method == 3 || encrypted);
        extraParameters->setText(value("extra-parameters").toString());
        compression->setCurrentIndex(std::clamp(value("compression", 2).toInt(), 0, 4));
        hidden->setChecked(value("include-hidden-files", false).toBool());
        rename->setCurrentIndex(std::clamp(value("rename-items", 0).toInt(), 0, rename->count() - 1));
        omitRoot->setChecked(value("leave-out-the-root-folder-if-there-is-only-one", false).toBool());
        gitIgnore->setChecked(value("follow-gitignore-files", false).toBool());
        clutterFiles->setChecked(value("remove-system-clutter-files", true).toBool());
        newestDate->setChecked(value("date-the-archive-like-its-newest-file", false).toBool());
        closeWhenDone->setChecked(value("close-the-window-when-done", false).toBool());
        comment->setPlainText(value("archive-comment").toString());
        moveOriginals->setCurrentIndex(std::clamp(value("move-originals-to", 0).toInt(), 0, 2));
        originalsFolder = value("move-originals-to-folder").toString();
        split->setValue(value("split-into-parts-of").toInt());
        unit->setCurrentIndex(std::clamp(value("unit", 1).toInt(), 0, 2));
        completion.setAction(value("completion-action", 0).toInt(), value("completion-argument").toString());
        filter->setCurrentIndex(std::clamp(presetFilterIndex("save", preset), 0, filter->count() - 1));
        perItem->setChecked(value("make-one-archive-per-item-in-the-queue").toBool());
        const auto folder = presetFolder(preset);
        destination->setText(perItem->isChecked() ? folder : QDir(folder).filePath(presetName(index)));
    };
    QObject::connect(choosePreset, &QComboBox::currentIndexChanged, &dialog, applyPreset);
    const auto inputsChanged = [&] {
        readInputs();
        if (nameChosen) return;
        // Moving the archive must not reset the other options, so only its path changes.
        const auto folder = choosePreset->currentIndex() ? presetFolder(available[choosePreset->currentIndex() - 1]) : sourceFolder;
        destination->setText(perItem->isChecked() ? folder : QDir(folder).filePath(presetName(choosePreset->currentIndex())));
    };
    QObject::connect(list->model(), &QAbstractItemModel::rowsInserted, &dialog, inputsChanged);
    QObject::connect(list->model(), &QAbstractItemModel::rowsRemoved, &dialog, inputsChanged);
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
    addHelpButton(buttons, HelpTopic::CreateArchive);
    auto* create = buttons->button(QDialogButtonBox::Save);
    create->setText(QDialog::tr("Create"));
    const auto allowCreate = [list, create] { create->setEnabled(list->count() > 0); };
    QObject::connect(list->model(), &QAbstractItemModel::rowsInserted, &dialog, allowCreate);
    QObject::connect(list->model(), &QAbstractItemModel::rowsRemoved, &dialog, allowCreate);
    allowCreate();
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
            {"filter-id", filter->currentData().toString()}, {"filter", filter->currentIndex()}, {"rename-items", rename->currentIndex()},
            {"extra-parameters", extraParameters->isEnabled() ? extraParameters->text().trimmed() : QString()},
            {"leave-out-the-root-folder-if-there-is-only-one", omitRoot->isChecked()},
            {"follow-gitignore-files", gitIgnore->isChecked()},
            {"completion-action", completion.action().type}, {"completion-argument", completion.action().argument},
            {"move-originals-to", moveOriginals->currentIndex()}, {"move-originals-to-folder", originalsFolder},
            {"remove-system-clutter-files", clutterFiles->isChecked()}, {"archive-comment", comment->toPlainText()},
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
        } else if (!perItem->isChecked() && QFileInfo(path).fileName().chopped(suffix.size()).trimmed().isEmpty()) {
            problem = QDialog::tr("Type a name before %1.").arg(suffix);
        } else if (encrypt->isEnabled() && encrypt->isChecked() &&
                   (password->text().isEmpty() || password->text() != confirmation->text())) {
            problem = QDialog::tr("Type the same nonempty password twice.");
        }
        if (!problem.isEmpty()) {
            QMessageBox::warning(&dialog, QDialog::tr("New Archive"), problem);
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
    result.inputs = list->paths();
    result.path = destination->text().trimmed();
    result.format = formats[format->currentIndex()].format;
    result.suffix = QLatin1String(formats[format->currentIndex()].suffix);
    result.onePerItem = perItem->isChecked();
    result.trashOriginals = moveOriginals->currentIndex() == 1;
    if (moveOriginals->currentIndex() == 2) {
        const auto folder = QFileInfo(originalsFolder).isDir() ? originalsFolder : QFileDialog::getExistingDirectory(parent, QDialog::tr("Move Originals To"));
        if (folder.isEmpty()) return std::nullopt;
        result.moveOriginalsTo = folder;
    }
    result.layout.dateFromNewestFile = newestDate->isChecked();
    result.closeWhenDone = closeWhenDone->isChecked();
    result.rememberPassword = remember->isEnabled() && remember->isChecked();
    result.completion = completion.action();
    result.options.includeHidden = hidden->isChecked();
    result.options.removeSystemClutter = clutterFiles->isChecked();
    result.layout.rename = static_cast<ArchiveRename>(rename->currentIndex());
    result.layout.omitRoot = omitRoot->isChecked();
    result.layout.respectGitIgnore = gitIgnore->isChecked();
    if (filter->currentIndex() > 0) {
        applySaveFilter(filters[filter->currentIndex() - 1], result.options, result.layout);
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
