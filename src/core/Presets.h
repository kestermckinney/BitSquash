#pragma once

#include <QSettings>
#include <QVariant>
#include <QStringList>
#include <QUuid>

#include <initializer_list>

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
    if (key == "remove-system-clutter-files" || key == "remove-mac-only-files") {
        const auto first = key == "remove-system-clutter-files" ? key : QStringLiteral("remove-mac-only-files");
        const auto second = key == "remove-system-clutter-files" ? QStringLiteral("remove-mac-only-files")
                                                                 : QStringLiteral("remove-system-clutter-files");
        const auto value = preference(tab, id + '/' + first, QVariant());
        if (value.isValid()) return value;
        return preference(tab, id + '/' + second, fallback);
    }
    return preference(tab, id + '/' + key, fallback);
}

// Starting values of the built-in presets. The settings page shows the same ones.
inline QVariant presetDefault(const QString& kind, int templateIndex, const QString& key) {
    const auto pick = [&](std::initializer_list<int> values) {
        return QVariant(templateIndex >= 0 && templateIndex < int(values.size()) ? values.begin()[templateIndex] : 0);
    };
    if (kind == "save") {
        if (key == "format") return pick({0, 1, 0, 0, 6});
        if (key == "encryption") return pick({0, 3, 0, 0, 0});
        if (key == "compression") return 2;
        if (key == "split-into-parts-of") return pick({0, 0, 500, 0, 0});
        if (key == "unit") return 1;
        if (key == "filter") return 1;
        if (key == "remove-system-clutter-files" || key == "remove-mac-only-files") return true;
        if (key == "make-one-archive-per-item-in-the-queue") return templateIndex == 3;
        return {};
    }
    if (key == "extract-to") return pick({0, 0, 2, 1});
    if (key == "extract-flat") return templateIndex == 3;
    if (key == "make-an-extra-folder") return pick({1, 1, 0, 0});
    if (key == "move-archive-to") return pick({0, 1, 0, 0});
    if (key == "leave-out") return 1;
    if (key == "open-files") return templateIndex == 2;
    if (key == "show-files-in-finder" || key == "close-the-archive-window") return true;
    return {};
}

// Gives the Finder and Quick Look extensions the current names of all presets.
void publishPresets();

// Replaces the older checkboxes for the Finder and File Explorer menus with one choice: none, basic or advanced.
void convertMenuSettings();

struct Preset {
    QString id;
    QString name;
    int templateIndex;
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
        results.append(Preset{id, presetPreference(kind, "name", names[index], id).toString(), index});
    }
    return results;
}

inline QVariant presetValue(const QString& kind, const Preset& preset, const QString& key, const QVariant& fallback = {}) {
    const auto initial = presetDefault(kind, preset.templateIndex, key);
    return presetPreference(kind, key, initial.isValid() ? initial : fallback, preset.id);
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
    for (auto it = values.cbegin(); it != values.cend(); ++it) settings.setValue(base + it.key(), it.value());
    records.append(QVariantMap{{"id", id}, {"template", 0}});
    settings.setValue(key, records);
    publishPresets();
}

} // namespace bs
