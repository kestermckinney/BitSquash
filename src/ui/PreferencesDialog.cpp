#include "PreferencesDialog.h"

#include <QFileDialog>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>

namespace bs {
namespace {

constexpr auto groupName = "preferences";

bool validKey(const QString& key) {
    static const QRegularExpression pattern(QStringLiteral(
        R"(^(prefs-[a-z-]+|filter-editor|preset-library)/[a-zA-Z0-9/_.:-]{1,220}$)"));
    return pattern.match(key).hasMatch();
}

QWidget* dialogParent(QObject* bridge) {
    return qobject_cast<QWidget*>(bridge->parent());
}

} // namespace

QVariantMap PreferencesBridge::values() const {
    QSettings settings;
    settings.beginGroup(groupName);
    QVariantMap result;
    for (const auto& key : settings.allKeys()) result.insert(key, settings.value(key));
    return result;
}

void PreferencesBridge::setValue(const QString& key, const QVariant& value) {
    if (!validKey(key)) return;
    QSettings settings;
    settings.beginGroup(groupName);
    if (value.isValid() && !value.isNull() && value.metaType().id() != QMetaType::Nullptr) {
        settings.setValue(key, value);
    } else {
        settings.remove(key);
    }
    emit changed(key, value);
}

void PreferencesBridge::chooseFolder(const QString& key, const QString& current) {
    if (!validKey(key)) return;
    const auto folder = QFileDialog::getExistingDirectory(dialogParent(this), tr("Choose Folder"), current);
    if (!folder.isEmpty()) setValue(key, folder);
}

void PreferencesBridge::addFolder(const QString& key) {
    if (!validKey(key)) return;
    const auto folder = QFileDialog::getExistingDirectory(dialogParent(this), tr("Choose Folder"));
    if (folder.isEmpty()) return;
    auto folders = QSettings().value(QLatin1String(groupName) + '/' + key).toStringList();
    if (!folders.contains(folder)) setValue(key, folders << folder);
}

void PreferencesBridge::runAction(const QString& action) {
    if (action == "archive-types" || action == "vault" || action == "lock-vault" ||
        action == "change-vault-password" || action == "reset-vault" ||
        action == "filters" || action == "extensions" || action == "favorites" || action == "file-rules" ||
        action == "places-reset") emit requested(action);
}

void PreferencesBridge::transferPresets(const QString& group, bool exporting) {
    if (group != "prefs-save-presets" && group != "prefs-extract-presets") return;
    auto* dialog = dialogParent(this);
    const auto path = exporting
        ? QFileDialog::getSaveFileName(dialog, tr("Export Presets"), group + ".json", tr("JSON (*.json)"))
        : QFileDialog::getOpenFileName(dialog, tr("Import Presets"), {}, tr("JSON (*.json)"));
    if (path.isEmpty()) return;

    const auto prefix = group + '/';
    const auto libraryKey = QStringLiteral("preset-library/") + group;
    if (exporting) {
        QJsonObject controls;
        const auto stored = values();
        for (auto it = stored.begin(); it != stored.end(); ++it) {
            if (it.key().startsWith(prefix) || it.key() == libraryKey) {
                controls.insert(it.key(), QJsonValue::fromVariant(it.value()));
            }
        }
        QSaveFile output(path);
        const auto content = QJsonDocument(QJsonObject{{"version", 1}, {"group", group},
                                                       {"controls", controls}}).toJson();
        if (output.open(QIODevice::WriteOnly) && output.write(content) == content.size() &&
            output.commit()) return;
        QMessageBox::warning(dialog, tr("Export Presets"), output.errorString());
        return;
    }

    QFile input(path);
    if (!input.open(QIODevice::ReadOnly) || input.size() > 1024 * 1024) {
        QMessageBox::warning(dialog, tr("Import Presets"), tr("Cannot read the preset file."));
        return;
    }
    const auto document = QJsonDocument::fromJson(input.readAll()).object();
    if (document.value("version").toInt() != 1 || document.value("group").toString() != group ||
        !document.value("controls").isObject()) {
        QMessageBox::warning(dialog, tr("Import Presets"), tr("Choose a BitSquash preset file for this tab."));
        return;
    }
    const auto controls = document.value("controls").toObject();
    if (QMessageBox::question(dialog, tr("Import Presets"),
                             tr("Replace the presets in this tab with the imported presets?")) != QMessageBox::Yes) return;
    QSettings settings;
    settings.beginGroup(groupName);
    settings.remove(group);
    settings.remove(libraryKey);
    for (auto it = controls.begin(); it != controls.end(); ++it) {
        if (validKey(it.key()) && (it.key().startsWith(prefix) || it.key() == libraryKey)) {
            settings.setValue(it.key(), it.value().toVariant());
        }
    }
    emit changed({}, {});
}

} // namespace bs
