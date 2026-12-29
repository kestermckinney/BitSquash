#pragma once

#include "Preferences.h"

#include <QFile>
#include <QRandomGenerator>
#include <QSet>
#include <algorithm>

namespace bs {

inline QStringList loadPasswordWords(const QString& path) {
    QFile dictionary(path);
    QSet<QString> unique;
    if (dictionary.open(QIODevice::ReadOnly) && !dictionary.isSequential() &&
        dictionary.size() <= 8 * 1024 * 1024) {
        while (!dictionary.atEnd()) {
            const auto word = QString::fromUtf8(dictionary.readLine()).trimmed().toLower();
            if (word.size() >= 3 && word.size() <= 32 &&
                std::ranges::all_of(word, [](QChar letter) { return letter.isLetter(); })) unique.insert(word);
        }
    }
    return unique.values();
}

inline QString suggestArchivePassword() {
    auto* random = QRandomGenerator::system();
    if (preference("prefs-passwords", "style", 0).toInt() == 0) {
        const auto path = preference("prefs-passwords", "word-list-file").toString();
        const auto words = loadPasswordWords(path.isEmpty() ? QStringLiteral("/usr/share/dict/words") : path);
        if (words.size() >= 2048) {
            const auto count = std::clamp(preference("prefs-passwords", "words-in-each", 4).toInt(), 2, 10);
            QStringList chosen;
            for (int index = 0; index < count; ++index) chosen << words.at(random->bounded(int(words.size())));
            // Preserve the chosen word count while adding random characters for short phrases.
            if (count < 5) {
                QString suffix;
                for (int index = 0; index < 10; ++index) suffix += QString::number(random->bounded(16), 16);
                chosen.last() += "-" + suffix;
            }
            return chosen.join('-');
        }
    }
    const QString symbols = QStringLiteral("ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz23456789!@#$%+-");
    QString password;
    for (int index = 0; index < 24; ++index) password += symbols.at(random->bounded(int(symbols.size())));
    return password;
}

} // namespace bs
