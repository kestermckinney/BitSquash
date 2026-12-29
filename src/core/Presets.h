#pragma once

#include <QSettings>
#include <QVariant>
#include <QStringList>
#include <QUuid>

namespace bs {

inline QVariant preference(const QString& tab, const QString& key, const QVariant& fallback = {}) {
    return QSettings().value("preferences/" + tab + '/' + key, fallback);
}

inline QString presetTab(const QString& kind) {
    return QStringLiteral("prefs-%1-presets").arg(kind);
}

inline QVariant presetPreference(const QString& kind, const QString& key,
                                  const QVariant& fallback = {}, QString id = {}) {
    const auto tab = presetTab(kind);
    if (id.isEmpty()) id = preference("preset-library", tab + "-default", "builtin-0").toString();
    return preference(tab, id + '/' + key, fallback);
}

struct Preset {
    QString id;
    QString name;
    int templateIndex;
    bool starred;
};

inline QList<Preset> presets(const QString& kind) {
    const auto tab = presetTab(kind);
    const bool saving = kind == "save";
    const QStringList names = saving
        ? QStringList{"Zip for anyone", "Encrypted 7z", "Split for upload", "One zip per item", "Small backup"}
        : QStringList{"Unpack and tidy", "Unpack and trash archive", "Install app", "Flat to Desktop"};
    auto records = preference("preset-library", tab).toList();
    if (records.isEmpty()) {
        for (int index = 0; index < names.size(); ++index) {
            records.append(QVariantMap{{"id", QStringLiteral("builtin-%1").arg(index)}, {"template", index}});
        }
    }
    QList<Preset> results;
    for (const auto& record : records) {
        const auto fields = record.toMap();
        const auto id = fields.value("id").toString();
        const auto index = fields.value("template", -1).toInt();
        if (id.isEmpty() || index < 0 || index >= names.size()) continue;
        results.append(Preset{id, presetPreference(kind, "name", names[index], id).toString(), index,
                              presetPreference(kind, "starred", saving ? index < 3 : index < 2, id).toBool()});
    }
    return results;
}

inline void storePreset(const QString& kind, const QString& name, QVariantMap values) {
    const auto tab = presetTab(kind);
    const auto key = "preferences/preset-library/" + tab;
    QSettings settings;
    auto records = settings.value(key).toList();
    if (records.isEmpty()) {
        for (const auto& preset : presets(kind)) {
            records.append(QVariantMap{{"id", preset.id}, {"template", preset.templateIndex}});
        }
    }
    const auto id = "custom-" + QUuid::createUuid().toString(QUuid::WithoutBraces).toLower();
    const auto base = "preferences/" + tab + '/' + id + '/';
    values.insert("name", name);
    values.insert("starred", false);
    for (auto it = values.cbegin(); it != values.cend(); ++it) settings.setValue(base + it.key(), it.value());
    records.append(QVariantMap{{"id", id}, {"template", 0}});
    settings.setValue(key, records);
}

} // namespace bs
