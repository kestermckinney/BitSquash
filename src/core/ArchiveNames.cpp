#include "ArchiveNames.h"

#include <QRegularExpression>
#include <QStringList>
#include <QHash>
#include <iconv.h>

namespace bs {

std::function<std::string(const std::string&)> archivePathMapping(
    const std::vector<ArchiveEntry>& entries, int encoding, ArchiveRename mode) {
    if (encoding == 0 && mode == ArchiveRename::Keep) return {};
    QHash<QString, QString> decoded;
    constexpr const char* codePages[]{nullptr, "CP437", "CP1252", "MACINTOSH", "CP932", "CP866"};
    if (encoding > 0 && encoding < int(std::size(codePages))) {
        auto converter = iconv_open("UTF-8", codePages[encoding]);
        if (converter != reinterpret_cast<iconv_t>(-1)) {
            for (const auto& entry : entries) {
                if (entry.legacyNameBytes.empty()) continue;
                auto input = entry.legacyNameBytes;
                char* from = input.data();
                auto remaining = input.size();
                QByteArray bytes(qsizetype(input.size() * 4), Qt::Uninitialized);
                char* to = bytes.data();
                auto capacity = static_cast<std::size_t>(bytes.size());
                iconv(converter, nullptr, nullptr, nullptr, nullptr);
                if (iconv(converter, &from, &remaining, &to, &capacity) == static_cast<std::size_t>(-1)) continue;
                auto name = QString::fromStdString(entry.path);
                auto replacement = QString::fromUtf8(bytes.constData(), to - bytes.data());
                replacement.replace('\\', '/');
                while (replacement.startsWith("./")) replacement.remove(0, 2);
                while (replacement.startsWith('/')) replacement.remove(0, 1);
                while (replacement.endsWith('/')) replacement.chop(1);
                if (replacement.isEmpty()) continue;
                decoded.insert(name, replacement);
                while (name.contains('/') && replacement.contains('/')) {
                    name.truncate(name.lastIndexOf('/'));
                    replacement.truncate(replacement.lastIndexOf('/'));
                    if (!decoded.contains(name)) decoded.insert(name, replacement);
                }
            }
            iconv_close(converter);
        }
    }
    return [decoded = std::move(decoded), mode](const std::string& path) {
        const auto name = QString::fromStdString(path);
        return renameArchivePath(decoded.value(name, name), mode).toStdString();
    };
}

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
