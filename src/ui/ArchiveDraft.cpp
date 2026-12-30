#include "ArchiveDraft.h"

#include "HelpWindow.h"

#include <QDialog>
#include <QDialogButtonBox>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMimeData>
#include <QPushButton>

namespace bs {
namespace {

class InputList final : public QListWidget {
public:
    explicit InputList(QWidget* parent) : QListWidget(parent) {
        setAcceptDrops(true);
        setSelectionMode(ExtendedSelection);
        setDragDropMode(DropOnly);
    }

    void addPaths(const QStringList& paths) {
        for (const auto& path : paths) {
            const auto absolute = QFileInfo(path).absoluteFilePath();
            if (findItems(absolute, Qt::MatchExactly).isEmpty()) addItem(absolute);
        }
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

} // namespace

std::optional<ArchiveDraft> prepareArchive(QWidget* parent, const QStringList& inputs) {
    QDialog dialog(parent);
    dialog.setWindowTitle(QDialog::tr("New Archive"));
    dialog.resize(590, 355);
    auto* form = new QFormLayout(&dialog);
    form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
    auto* name = new QLineEdit(&dialog);
    name->setPlaceholderText(QDialog::tr("Archive"));
    form->addRow(QDialog::tr("Name"), name);
    form->addRow(new QLabel(QDialog::tr("Drop files and folders here, or add them below."), &dialog));
    auto* list = new InputList(&dialog);
    list->setAccessibleName(QDialog::tr("Files to archive"));
    list->addPaths(inputs);
    form->addRow(list);
    auto* row = new QHBoxLayout;
    auto* addFiles = new QPushButton(QDialog::tr("Add Files…"), &dialog);
    auto* addFolder = new QPushButton(QDialog::tr("Add Folder…"), &dialog);
    auto* remove = new QPushButton(QDialog::tr("Remove"), &dialog);
    row->addWidget(addFiles);
    row->addWidget(addFolder);
    row->addWidget(remove);
    row->addStretch();
    form->addRow(row);
    QObject::connect(addFiles, &QPushButton::clicked, &dialog, [&] {
        list->addPaths(QFileDialog::getOpenFileNames(&dialog, QDialog::tr("Add Files")));
    });
    QObject::connect(addFolder, &QPushButton::clicked, &dialog, [&] {
        const auto folder = QFileDialog::getExistingDirectory(&dialog, QDialog::tr("Add Folder"));
        if (!folder.isEmpty()) list->addPaths({folder});
    });
    QObject::connect(remove, &QPushButton::clicked, &dialog, [list] {
        for (const auto* item : list->selectedItems()) delete list->takeItem(list->row(item));
    });
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    auto* next = buttons->button(QDialogButtonBox::Ok);
    next->setText(QDialog::tr("Continue…"));
    addHelpButton(buttons, HelpTopic::CreateArchive);
    const auto validate = [&] {
        const auto title = name->text().trimmed();
        next->setEnabled(list->count() > 0 && !title.contains('/') && !title.contains('\\') &&
                         title != "." && title != "..");
    };
    QObject::connect(name, &QLineEdit::textChanged, &dialog, validate);
    QObject::connect(list->model(), &QAbstractItemModel::rowsInserted, &dialog, validate);
    QObject::connect(list->model(), &QAbstractItemModel::rowsRemoved, &dialog, validate);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    form->addRow(buttons);
    validate();
    if (dialog.exec() != QDialog::Accepted) return std::nullopt;

    ArchiveDraft result;
    result.name = name->text().trimmed();
    for (int rowIndex = 0; rowIndex < list->count(); ++rowIndex) result.inputs << list->item(rowIndex)->text();
    return result;
}

} // namespace bs
