#include "ArchiveNames.h"

#include <QRegularExpression>
#include <QStringList>

namespace bs {

QString renameArchivePath(const QString& path, ArchiveRename mode) {
    auto parts = path.split('/');
    for (auto& part : parts) {
        switch (mode) {
        case ArchiveRename::Keep: break;
        case ArchiveRename::WindowsSafe: {
            static const QRegularExpression forbidden(QStringLiteral("[<>:\"|?*\\\\]"));
            part.replace(forbidden, QStringLiteral("_"));
            for (auto& character : part) if (character.unicode() < 32) character = QLatin1Char('_');
            while (part.endsWith('.') || part.endsWith(' ')) part.chop(1);
            if (part.isEmpty()) part = QStringLiteral("_");
            static const QRegularExpression reserved(
                QStringLiteral("^(?:CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(?:\\.|$)"),
                QRegularExpression::CaseInsensitiveOption);
            if (reserved.match(part).hasMatch()) part.prepend('_');
            break;
        }
        case ArchiveRename::SpacesToUnderscores: part.replace(' ', '_'); break;
        case ArchiveRename::UnderscoresToSpaces: part.replace('_', ' '); break;
        case ArchiveRename::UnderscoresAndDotsToSpaces: {
            const auto extension = part.lastIndexOf('.');
            auto stem = extension > 0 ? part.left(extension) : part;
            stem.replace('_', ' ').replace('.', ' ');
            part = stem + (extension > 0 ? part.mid(extension) : QString());
            break;
        }
        }
    }
    return parts.join('/');
}

} // namespace bs
