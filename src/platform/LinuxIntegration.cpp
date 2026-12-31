#include "LinuxIntegration.h"

#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusReply>
#include <QDir>
#include <QFileInfo>
#include <QUrl>

#include <utility>

namespace bs {
namespace {

constexpr auto serviceName = "org.bitsquash.BitSquash";
constexpr auto objectPath = "/org/bitsquash/BitSquash";
constexpr auto interfaceName = "org.bitsquash.BitSquash";

bool knownAction(const QString& action) {
    return action == "open" || action == "compress" || action == "extract" || action == "test" ||
        action == "checksums" || action == "collect" || action == "document" || action == "add-to-new";
}

QDBusMessage makeCall(const QString& method) {
    return QDBusMessage::createMethodCall(QString::fromLatin1(serviceName), QString::fromLatin1(objectPath),
                                          QString::fromLatin1(interfaceName), method);
}

QString localFile(const QString& value) {
    const QUrl url(value);
    if (url.isLocalFile()) return url.toLocalFile();
    if (url.scheme() == "file") return {};
    return QFileInfo(value).absoluteFilePath();
}

std::optional<AppLink> parseActionArguments(const QStringList& arguments, qsizetype start) {
    if (start >= arguments.size()) return std::nullopt;
    AppLink link;
    link.action = arguments.at(start);
    link.trusted = true;
    qsizetype index = start + 1;
    while (index < arguments.size()) {
        const auto& argument = arguments.at(index);
        if (argument == "--") {
            ++index;
            break;
        }
        if (argument == "--preset" || argument == "--to" || argument == "--place") {
            if (index + 1 >= arguments.size()) return std::nullopt;
            if (argument == "--preset") link.preset = arguments.at(index + 1);
            else link.place = arguments.at(index + 1);
            index += 2;
            continue;
        }
        if (argument.startsWith("--")) return std::nullopt;
        break;
    }
    for (; index < arguments.size(); ++index) {
        const auto path = localFile(arguments.at(index));
        if (path.isEmpty()) continue;
        link.files << QDir::cleanPath(path);
    }
    if (link.action == "extract-here" || link.action == "extract-desktop") {
        link.place = link.action == "extract-here" ? QStringLiteral("here") : QStringLiteral("desktop");
        link.action = QStringLiteral("extract");
    }
    if (link.action == "document") link.action = QStringLiteral("open");
    if (link.action == "add-to-new") link.action = QStringLiteral("compress");
    if (link.files.isEmpty() || !knownAction(link.action)) return std::nullopt;
    return link;
}

} // namespace

std::optional<AppLink> parseLinuxArguments(const QStringList& arguments) {
    if (arguments.size() < 2) return std::nullopt;
    const auto first = arguments.at(1);
    if (first == "--bitsquash-action") {
        return parseActionArguments(arguments, 2);
    }
    if (first == "--bitsquash-link" && arguments.size() >= 3) {
        return parseAppLink(QUrl(arguments.at(2)));
    }
    if (first.startsWith("bitsquash:")) {
        return parseAppLink(QUrl(first));
    }
    if (first.startsWith("--")) return std::nullopt;
    AppLink link;
    link.action = QStringLiteral("open");
    link.trusted = true;
    for (qsizetype index = 1; index < arguments.size(); ++index) {
        const auto path = localFile(arguments.at(index));
        if (!path.isEmpty()) link.files << QDir::cleanPath(path);
    }
    if (link.files.isEmpty()) return std::nullopt;
    return link;
}

LinuxIntegration::LinuxIntegration(QObject* parent) : QObject(parent) {}

bool LinuxIntegration::busAvailable() {
    const auto bus = QDBusConnection::sessionBus();
    return bus.isConnected() && bus.interface();
}

bool LinuxIntegration::serviceRunning() {
    const auto bus = QDBusConnection::sessionBus();
    if (!bus.isConnected() || !bus.interface()) return false;
    const QDBusReply<bool> reply = bus.interface()->isServiceRegistered(QString::fromLatin1(serviceName));
    return reply.isValid() && reply.value();
}

bool LinuxIntegration::registerService() {
    auto bus = QDBusConnection::sessionBus();
    if (!bus.isConnected() || !bus.interface()) return false;
    if (serviceRunning()) return false;
    if (!bus.registerObject(QString::fromLatin1(objectPath), this, QDBusConnection::ExportScriptableSlots)) return false;
    const QDBusReply<QDBusConnectionInterface::RegisterServiceReply> reply = bus.interface()->registerService(
        QString::fromLatin1(serviceName), QDBusConnectionInterface::DontQueueService,
        QDBusConnectionInterface::DontAllowReplacement);
    if (!reply.isValid() || reply.value() != QDBusConnectionInterface::ServiceRegistered) {
        bus.unregisterObject(QString::fromLatin1(objectPath));
        return false;
    }
    return true;
}

void LinuxIntegration::setHandlers(std::function<void(const AppLink&)> open, std::function<void()> activate) {
    open_ = std::move(open);
    activate_ = std::move(activate);
    const auto pending = std::exchange(pending_, {});
    for (const auto& link : pending) deliver(link);
    if (pendingActivate_) {
        pendingActivate_ = false;
        if (activate_) activate_();
    }
}

void LinuxIntegration::deliver(const AppLink& link) {
    if (open_) open_(link);
    else pending_.append(link);
}

void LinuxIntegration::Action(const QString& action, const QStringList& files, const QStringList& items,
                              const QString& preset, const QString& place, bool trusted) {
    QString normalizedAction = action;
    QString normalizedPlace = place;
    if (normalizedAction == "extract-here" || normalizedAction == "extract-desktop") {
        normalizedPlace = normalizedAction == "extract-here" ? QStringLiteral("here") : QStringLiteral("desktop");
        normalizedAction = QStringLiteral("extract");
    }
    if (!knownAction(normalizedAction) || files.isEmpty() || files.size() > 4096) return;
    AppLink link;
    link.action = normalizedAction;
    link.files = files;
    link.items = items;
    link.preset = preset;
    link.place = normalizedPlace;
    link.trusted = trusted;
    deliver(link);
}

void LinuxIntegration::Activate() {
    if (activate_) activate_();
    else pendingActivate_ = true;
}

bool LinuxIntegration::sendLink(const AppLink& link) {
    auto bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) return false;
    auto message = makeCall(QStringLiteral("Action"));
    message << link.action << link.files << link.items << link.preset << link.place << link.trusted;
    const auto reply = bus.call(message, QDBus::Block, 3000);
    return reply.type() == QDBusMessage::ReplyMessage;
}

bool LinuxIntegration::sendActivate() {
    auto bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) return false;
    const auto reply = bus.call(makeCall(QStringLiteral("Activate")), QDBus::Block, 3000);
    return reply.type() == QDBusMessage::ReplyMessage;
}

} // namespace bs
