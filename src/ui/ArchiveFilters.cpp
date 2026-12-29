#include "ArchiveFilters.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QSignalBlocker>
#include <QTreeWidget>
#include <QUuid>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace bs {
namespace {

const auto settingsKey = QStringLiteral("archiveFilters");

enum Field { Name, Path, Kind, Size, Modified };
enum Compare { Equal, Differs, Contains, Starts, Ends, Wildcard, Regex, Less, More, AtMost, AtLeast, Within };
enum Group { All, Any, None };

QVariantMap rule(Field field, Compare type, const QString& value) {
    return {{"field", field}, {"op", type}, {"value", value}};
}

QVariantMap group(Group type, QVariantList items) {
    return {{"group", type}, {"items", std::move(items)}};
}

std::optional<double> parseSize(const QString& value) {
    static const QRegularExpression size(
        QStringLiteral(R"(^\s*(\d+(?:\.\d+)?)\s*(B|bytes?|KiB|MiB|GiB|KB|MB|GB)?\s*$)"),
        QRegularExpression::CaseInsensitiveOption);
    const auto match = size.match(value);
    if (!match.hasMatch()) {
        bool ok = false;
        const auto bytes = value.toDouble(&ok);
        return ok && std::isfinite(bytes) && bytes >= 0.0 ? std::optional(bytes) : std::nullopt;
    }
    const auto unit = match.captured(2).toLower();
    double multiplier = 1;
    if (unit == "kb") multiplier = 1000;
    else if (unit == "mb") multiplier = 1000000;
    else if (unit == "gb") multiplier = 1000000000;
    else if (unit == "kib") multiplier = 1024;
    else if (unit == "mib") multiplier = 1024 * 1024;
    else if (unit == "gib") multiplier = 1024 * 1024 * 1024;
    bool ok = false;
    const auto bytes = match.captured(1).toDouble(&ok) * multiplier;
    return ok && std::isfinite(bytes) ? std::optional(bytes) : std::nullopt;
}

QDateTime parseDate(const QString& value, int comparison, const QDateTime& now = QDateTime::currentDateTime()) {
    if (comparison != Within) {
        const auto exact = QDateTime::fromString(value.trimmed(), Qt::ISODate);
        return exact.isValid() ? exact : QDate::fromString(value.trimmed(), Qt::ISODate).startOfDay();
    }
    static const QRegularExpression duration(
        QStringLiteral(R"(^\s*(\d{1,5})\s*(days?|weeks?|months?|years?)\s*$)"),
        QRegularExpression::CaseInsensitiveOption);
    const auto match = duration.match(value);
    if (!match.hasMatch()) return {};
    const auto count = match.captured(1).toInt();
    const auto unit = match.captured(2).front().toLower();
    if (unit == 'y') return now.addYears(-count);
    if (unit == 'm') return now.addMonths(-count);
    return now.addDays(unit == 'w' ? -7 * count : -count);
}

bool ruleMatches(const QVariantMap& expression, const ArchiveEntry& entry) {
    const int field = expression.value("field").toInt();
    const int compare = expression.value("op").toInt();
    const auto expected = expression.value("value").toString();
    if (expected.isEmpty()) return false;
    if (field == Size || field == Modified) {
        double limit;
        if (field == Size) {
            const auto bytes = parseSize(expected);
            if (!bytes || entry.isDirectory) return false;
            limit = *bytes;
        } else {
            const auto now = QDateTime::currentDateTime();
            const auto date = parseDate(expected, compare, now);
            if (!date.isValid() || !entry.modified) return false;
            limit = static_cast<double>(date.toSecsSinceEpoch());
            if (compare == Within) return entry.modified >= limit && entry.modified <= now.toSecsSinceEpoch();
        }
        const auto actual = field == Size ? static_cast<double>(entry.size) : static_cast<double>(entry.modified);
        if (compare == Less) return actual < limit;
        if (compare == More) return actual > limit;
        if (compare == AtMost) return actual <= limit;
        if (compare == AtLeast) return actual >= limit;
        if (compare == Differs) return actual != limit;
        return compare == Equal && actual == limit;
    }
    auto text = field == Name ? QString::fromStdString(entry.name()) : QString::fromStdString(entry.path);
    if (field == Kind) text = entry.isDirectory ? QStringLiteral("Folder") : QStringLiteral("File");
    constexpr auto casing = Qt::CaseInsensitive;
    switch (compare) {
    case Equal: return text.compare(expected, casing) == 0;
    case Differs: return text.compare(expected, casing) != 0;
    case Contains: return text.contains(expected, casing);
    case Starts: return text.startsWith(expected, casing);
    case Ends: return text.endsWith(expected, casing);
    case Wildcard: return QRegularExpression::fromWildcard(expected, casing,
        QRegularExpression::NonPathWildcardConversion).match(text).hasMatch();
    case Regex: return QRegularExpression(expected, QRegularExpression::CaseInsensitiveOption).match(text).hasMatch();
    default: return false;
    }
}

bool validExpression(const QVariantMap& expression) {
    if (expression.contains("group")) {
        const auto rules = expression.value("items").toList();
        return !rules.isEmpty() && std::ranges::all_of(rules, [](const auto& item) {
            return validExpression(item.toMap());
        });
    }
    const auto value = expression.value("value").toString();
    if (value.trimmed().isEmpty()) return false;
    const auto field = expression.value("field").toInt();
    const auto comparison = expression.value("op").toInt();
    if (field == Modified || field == Size) {
        const bool relational = comparison == Equal || comparison == Differs || comparison == Less ||
                                comparison == More || comparison == AtMost || comparison == AtLeast;
        if (field == Modified) return (relational || comparison == Within) && parseDate(value, comparison).isValid();
        return relational && parseSize(value).has_value();
    }
    if (comparison == Regex) return QRegularExpression(value).isValid();
    return comparison >= Equal && comparison <= Wildcard;
}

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

QList<SavedFilter> archiveFilters() {
    QList<SavedFilter> result{
        {"builtin-mac", QObject::tr("Mac clutter"), group(Any, {rule(Name, Equal, ".DS_Store"),
            rule(Path, Wildcard, "*__MACOSX/*"), rule(Name, Equal, "__MACOSX"), rule(Name, Starts, "._")})},
        {"builtin-vcs", QObject::tr("Version control"), group(Any, {rule(Name, Equal, ".git"), rule(Name, Equal, ".svn"),
            rule(Path, Wildcard, "*/.git/*"), rule(Path, Wildcard, ".git/*"),
            rule(Path, Wildcard, "*/.svn/*"), rule(Path, Wildcard, ".svn/*")})},
        {"builtin-build", QObject::tr("Build output"), group(Any, {rule(Name, Equal, "build"),
            rule(Path, Wildcard, "build/*"), rule(Path, Wildcard, "*/build/*"), rule(Name, Wildcard, "*.o")})},
        {"builtin-large", QObject::tr("Files over 1 GiB"), rule(Size, More, "1073741824")},
        {"builtin-pictures", QObject::tr("Only pictures"), group(Any, {rule(Name, Wildcard, "*.jpg"),
            rule(Name, Wildcard, "*.jpeg"), rule(Name, Wildcard, "*.png"), rule(Name, Wildcard, "*.heic"),
            rule(Name, Wildcard, "*.tif"), rule(Name, Wildcard, "*.tiff")}), true, true},
    };
    for (const auto& value : QSettings().value(settingsKey).toList()) {
        const auto item = value.toMap();
        const auto expression = item.value("expression").toMap();
        if (expression.isEmpty()) continue;
        result.append(SavedFilter{item.value("id").toString(), item.value("name").toString(),
                                  expression, item.value("removeEmpty").toBool(), item.value("keepOnly").toBool(),
                                  item.value("followIgnore").toBool()});
    }
    return result;
}

bool filterMatches(const QVariantMap& expression, const ArchiveEntry& item) {
    if (!expression.contains("group")) return ruleMatches(expression, item);
    const auto rules = expression.value("items").toList();
    if (rules.isEmpty()) return false;
    const auto matches = [&](const auto& ruleValue) { return filterMatches(ruleValue.toMap(), item); };
    switch (expression.value("group").toInt()) {
    case Any: return std::ranges::any_of(rules, matches);
    case None: return std::ranges::none_of(rules, matches);
    default: return std::ranges::all_of(rules, matches);
    }
}

bool filterMatchesPath(const QVariantMap& expression, const ArchiveEntry& item) {
    if (filterMatches(expression, item)) return true;
    for (auto directory = item.parentPath(); !directory.empty();) {
        ArchiveEntry parent;
        parent.path = directory;
        parent.isDirectory = true;
        if (filterMatches(expression, parent)) return true;
        directory = parent.parentPath();
    }
    return false;
}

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
