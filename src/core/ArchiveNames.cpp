#include "ArchiveNames.h"

#include <QRegularExpression>
#include <QStringList>
#include <QHash>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <limits>
#else
#include <iconv.h>
#endif

namespace bs {

std::function<std::string(const std::string&)> archivePathMapping(
    const std::vector<ArchiveEntry>& entries, int encoding, ArchiveRename mode) {
    if (encoding == 0 && mode == ArchiveRename::Keep) return {};
    QHash<QString, QString> decoded;
#ifdef Q_OS_WIN
    constexpr unsigned codePages[]{0, 437, 1252, 10000, 932, 866};
#else
    constexpr const char* codePages[]{nullptr, "CP437", "CP1252", "MACINTOSH", "CP932", "CP866"};
#endif
    if (encoding > 0 && encoding < int(std::size(codePages))) {
#ifndef Q_OS_WIN
        auto converter = iconv_open("UTF-8", codePages[encoding]);
        const bool canDecode = converter != reinterpret_cast<iconv_t>(-1);
#else
        const bool canDecode = IsValidCodePage(codePages[encoding]);
#endif
        if (canDecode) {
            for (const auto& entry : entries) {
                if (entry.legacyNameBytes.empty()) continue;
#ifdef Q_OS_WIN
                const auto& input = entry.legacyNameBytes;
                if (input.size() > static_cast<size_t>((std::numeric_limits<int>::max)())) continue;
                const auto size = static_cast<int>(input.size());
                const int length = MultiByteToWideChar(codePages[encoding], MB_ERR_INVALID_CHARS,
                                                       input.data(), size, nullptr, 0);
                if (!length) continue;
                std::wstring wide(length, L'\0');
                if (!MultiByteToWideChar(codePages[encoding], MB_ERR_INVALID_CHARS,
                                         input.data(), size, wide.data(), length)) continue;
                auto replacement = QString::fromStdWString(wide);
#else
                auto input = entry.legacyNameBytes;
                char* from = input.data();
                auto remaining = input.size();
                QByteArray bytes(qsizetype(input.size() * 4), Qt::Uninitialized);
                char* to = bytes.data();
                auto capacity = static_cast<std::size_t>(bytes.size());
                iconv(converter, nullptr, nullptr, nullptr, nullptr);
                if (iconv(converter, &from, &remaining, &to, &capacity) == static_cast<std::size_t>(-1)) continue;
                auto replacement = QString::fromUtf8(bytes.constData(), to - bytes.data());
#endif
                auto name = QString::fromStdString(entry.path);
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
#ifndef Q_OS_WIN
            iconv_close(converter);
#endif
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
