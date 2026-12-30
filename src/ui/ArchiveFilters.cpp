#include "ArchiveFilters.h"
#include "HelpWindow.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QTreeWidget>
#include <QUuid>
#include <QVBoxLayout>

#include <algorithm>

namespace bs {
namespace {

using namespace filter_rules;

QString store(SavedFilter saved) {
    if (saved.id.isEmpty() || saved.id.startsWith("builtin-")) saved.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QSettings settings;
    auto records = settings.value(settingsKey).toList();
    records.removeIf([&saved](const QVariant& value) {
        return value.toMap().value("id").toString() == saved.id;
    });
    records.append(QVariantMap{{"id", saved.id}, {"name", saved.name}, {"expression", saved.expression},
                              {"removeEmpty", saved.removeEmpty}, {"keepOnly", saved.keepOnly},
                              {"followIgnore", saved.followIgnore}});
    settings.setValue(settingsKey, records);
    return saved.id;
}

class FilterDialog final : public QDialog {
public:
    FilterDialog(QWidget* parent, QString title, const std::vector<ArchiveEntry>& entries)
        : QDialog(parent), entries_(entries), available_(archiveFilters()) {
        setWindowTitle(title);
        resize(740, 420);
        auto* layout = new QVBoxLayout(this);
        auto* presetRow = new QHBoxLayout;
        layout->addLayout(presetRow);
        presets_ = new QComboBox(this);
        presets_->addItem(tr("New Filter"));
        for (const auto& preset : available_) presets_->addItem(preset.name);
        presetRow->addWidget(presets_);
        name_ = new QLineEdit(this);
        name_->setPlaceholderText(tr("Filter name"));
        name_->setAccessibleName(tr("Filter name"));
        presetRow->addWidget(name_, 1);
        tree_ = new QTreeWidget(this);
        tree_->setHeaderLabels({tr("Field or Group"), tr("Comparison"), tr("Value")});
        tree_->header()->setStretchLastSection(true);
        tree_->header()->resizeSection(0, 245);
        tree_->header()->resizeSection(1, 170);
        layout->addWidget(tree_, 1);
        auto* controls = new QHBoxLayout;
        layout->addLayout(controls);
        auto control = [this, controls](const QString& title, auto run) {
            auto* button = new QPushButton(title, this);
            controls->addWidget(button);
            connect(button, &QPushButton::clicked, this, run);
        };
        control(tr("Add Rule"), [this] { addNode(container(), rule(Name, Wildcard, {})); updateSummary(); });
        control(tr("Add Group"), [this] { addNode(container(), group(Any, {rule(Name, Contains, {})})); updateSummary(); });
        control(tr("Remove Rule"), [this] {
            auto* item = tree_->currentItem();
            if (item && item->parent()) delete item;
            updateSummary();
        });
        controls->addStretch();
        keepOnly_ = new QCheckBox(tr("Keep only matching entries when saving or extracting"), this);
        followIgnore_ = new QCheckBox(tr("Follow .gitignore files when saving"), this);
        if (entries_.empty()) {
            layout->addWidget(keepOnly_);
            layout->addWidget(followIgnore_);
        } else {
            keepOnly_->hide();
            followIgnore_->hide();
        }
        removeEmpty_ = new QCheckBox(tr("Remove folders left empty"), this);
        layout->addWidget(removeEmpty_);
        summary_ = new QLabel(this);
        summary_->setWordWrap(true);
        connect(keepOnly_, &QCheckBox::toggled, this, [this] { updateSummary(); });
        connect(followIgnore_, &QCheckBox::toggled, this, [this] { updateSummary(); });
        connect(removeEmpty_, &QCheckBox::toggled, this, [this] { updateSummary(); });
        layout->addWidget(summary_);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
        addHelpButton(buttons, HelpTopic::ChangeArchive);
        auto* save = buttons->addButton(tr("Save Filter"), QDialogButtonBox::ActionRole);
        if (entries_.empty()) {
            auto* duplicate = buttons->addButton(tr("Duplicate"), QDialogButtonBox::ActionRole);
            auto* remove = buttons->addButton(tr("Delete Saved Filter…"), QDialogButtonBox::ActionRole);
            connect(duplicate, &QPushButton::clicked, this, [this] {
                auto copy = result();
                if (copy.name.isEmpty() || !validExpression(copy.expression)) return;
                copy.id.clear();
                copy.name = tr("%1 Copy").arg(copy.name);
                reload(store(std::move(copy)));
            });
            connect(remove, &QPushButton::clicked, this, [this] {
                const auto filter = result();
                if (filter.id.isEmpty() || filter.id.startsWith("builtin-")) return;
                if (QMessageBox::question(this, tr("Delete Saved Filter"),
                    tr("Delete %1?").arg(filter.name)) != QMessageBox::Yes) return;
                QSettings settings;
                auto records = settings.value(settingsKey).toList();
                records.removeIf([&](const QVariant& value) {
                    return value.toMap().value("id").toString() == filter.id;
                });
                settings.setValue(settingsKey, records);
                reload({});
            });
        }
        auto* done = buttons->addButton(entries_.empty() ? tr("Done") : tr("Review Matches"), QDialogButtonBox::AcceptRole);
        layout->addWidget(buttons);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        connect(done, &QPushButton::clicked, this, [this] {
            if (entries_.empty() || validExpression(result().expression)) accept();
            else QMessageBox::warning(this, tr("Filter Rules"), tr("Complete each rule before reviewing matches."));
        });
        connect(save, &QPushButton::clicked, this, [this] {
            auto item = result();
            if (item.name.isEmpty()) {
                QMessageBox::information(this, tr("Save Filter"), tr("Enter a name for this filter."));
                return;
            }
            if (!validExpression(item.expression)) {
                QMessageBox::warning(this, tr("Save Filter"), tr("Complete each rule before saving the filter."));
                return;
            }
            reload(store(std::move(item)));
        });
        connect(presets_, &QComboBox::currentIndexChanged, this, [this](int index) { load(index); });
        load(0);
    }

    SavedFilter result() const {
        const auto index = presets_->currentIndex();
        return {index > 0 ? available_[index - 1].id : QString(), name_->text().trimmed(),
                expression(tree_->topLevelItem(0)), removeEmpty_->isChecked(),
                keepOnly_->isChecked(), followIgnore_->isChecked()};
    }

private:
    void reload(const QString& selected) {
        const QSignalBlocker silence(presets_);
        available_ = archiveFilters();
        presets_->clear();
        presets_->addItem(tr("New Filter"));
        for (const auto& filter : available_) presets_->addItem(filter.name, filter.id);
        const int index = std::max(presets_->findData(selected), 0);
        presets_->setCurrentIndex(index);
        load(index);
    }

    void load(int index) {
        tree_->clear();
        const auto item = index > 0 ? available_[index - 1] : SavedFilter{{}, {}, group(All, {rule(Name, Wildcard, {})})};
        name_->setText(item.name);
        addNode(nullptr, item.expression);
        const QSignalBlocker blockEmpty(removeEmpty_), blockKeep(keepOnly_), blockIgnore(followIgnore_);
        removeEmpty_->setChecked(item.removeEmpty);
        keepOnly_->setChecked(item.keepOnly);
        followIgnore_->setChecked(item.followIgnore);
        tree_->expandAll();
        updateSummary();
    }

    QTreeWidgetItem* container() const {
        auto* item = tree_->currentItem();
        if (item && !item->data(0, Qt::UserRole).toBool()) item = item->parent();
        return item ? item : tree_->topLevelItem(0);
    }

    void addNode(QTreeWidgetItem* parent, const QVariantMap& data) {
        auto* item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(tree_);
        const bool isGroup = data.contains("group");
        item->setData(0, Qt::UserRole, isGroup);
        auto* primary = new QComboBox(tree_);
        tree_->setItemWidget(item, 0, primary);
        if (isGroup) {
            primary->addItems({tr("Match All"), tr("Match Any"), tr("Match None")});
            primary->setCurrentIndex(data.value("group").toInt());
            for (const auto& child : data.value("items").toList()) addNode(item, child.toMap());
            item->setExpanded(true);
        } else {
            primary->addItems({tr("Name"), tr("Path"), tr("Kind"), tr("Size"), tr("Date modified")});
            primary->setCurrentIndex(data.value("field").toInt());
            auto* comparison = new QComboBox(tree_);
            comparison->addItems({tr("Is"), tr("Is not"), tr("Contains"), tr("Starts with"), tr("Ends with"),
                                  tr("Matches wildcard"), tr("Matches regex"), tr("Less than"), tr("Greater than"),
                                  tr("At most"), tr("At least"), tr("Within the last")});
            comparison->setCurrentIndex(data.value("op").toInt());
            auto* value = new QLineEdit(data.value("value").toString(), tree_);
            tree_->setItemWidget(item, 1, comparison);
            tree_->setItemWidget(item, 2, value);
            auto hint = [primary, comparison, value] {
                const auto field = primary->currentIndex();
                value->setPlaceholderText(field == Size ? tr("e.g. 500 MB") : field != Modified ? QString()
                    : comparison->currentIndex() == Within ? tr("e.g. 2 weeks") : tr("YYYY-MM-DD"));
            };
            connect(primary, &QComboBox::currentIndexChanged, this, hint);
            connect(comparison, &QComboBox::currentIndexChanged, this, hint);
            hint();
            connect(comparison, &QComboBox::currentIndexChanged, this, [this] { updateSummary(); });
            connect(value, &QLineEdit::textChanged, this, [this] { updateSummary(); });
        }
        connect(primary, &QComboBox::currentIndexChanged, this, [this] { updateSummary(); });
    }

    QVariantMap expression(const QTreeWidgetItem* item) const {
        const auto index = qobject_cast<QComboBox*>(tree_->itemWidget(const_cast<QTreeWidgetItem*>(item), 0))->currentIndex();
        if (item->data(0, Qt::UserRole).toBool()) {
            QVariantList rules;
            for (int child = 0; child < item->childCount(); ++child) rules.append(expression(item->child(child)));
            return group(static_cast<Group>(index), rules);
        }
        auto* row = const_cast<QTreeWidgetItem*>(item);
        const auto compare = qobject_cast<QComboBox*>(tree_->itemWidget(row, 1))->currentIndex();
        const auto value = qobject_cast<QLineEdit*>(tree_->itemWidget(row, 2))->text();
        return rule(static_cast<Field>(index), static_cast<Compare>(compare), value);
    }

    void updateSummary() {
        const auto current = result();
        const auto& filter = current.expression;
        if (!validExpression(filter)) {
            summary_->setText(tr("Complete each rule to use this filter."));
            return;
        }
        if (entries_.empty()) {
            auto text = current.keepOnly ? tr("Keeps only items that match the rules.")
                                         : tr("Leaves out items that match the rules.");
            if (current.removeEmpty) text += ' ' + tr("Removes folders left empty.");
            if (current.followIgnore) text += ' ' + tr("Applies .gitignore rules when saving.");
            summary_->setText(text);
            return;
        }
        const auto matches = std::ranges::count_if(entries_, [&](const auto& item) { return filterMatches(filter, item); });
        summary_->setText(tr("%n matching item(s)", nullptr, matches));
    }

    const std::vector<ArchiveEntry>& entries_;
    QList<SavedFilter> available_;
    QComboBox* presets_ = nullptr;
    QLineEdit* name_ = nullptr;
    QTreeWidget* tree_ = nullptr;
    QCheckBox* removeEmpty_ = nullptr;
    QCheckBox* keepOnly_ = nullptr;
    QCheckBox* followIgnore_ = nullptr;
    QLabel* summary_ = nullptr;
};

} // namespace

void manageArchiveFilters(QWidget* parent) {
    const std::vector<ArchiveEntry> entries;
    FilterDialog dialog(parent, QObject::tr("Archive Filters"), entries);
    dialog.exec();
}

std::optional<SavedFilter> chooseDeleteFilter(QWidget* parent, const std::vector<ArchiveEntry>& entries) {
    FilterDialog dialog(parent, QObject::tr("Delete with Filter"), entries);
    if (dialog.exec() != QDialog::Accepted) return std::nullopt;
    return dialog.result();
}

} // namespace bs
