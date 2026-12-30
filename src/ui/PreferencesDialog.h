#pragma once

#include <QObject>
#include <QVariant>

class QWidget;

namespace bs {

class PreferencesBridge final : public QObject {
    Q_OBJECT

public:
    using QObject::QObject;
    Q_INVOKABLE QVariantMap values() const;
    Q_INVOKABLE void setValue(const QString& key, const QVariant& value);
    Q_INVOKABLE void chooseFolder(const QString& key, const QString& current);
    Q_INVOKABLE void addFolder(const QString& key);
    Q_INVOKABLE void runAction(const QString& action);
    Q_INVOKABLE void transferPresets(const QString& group, bool exporting);

signals:
    void changed(const QString& key, const QVariant& value);
    void requested(const QString& action);
};

} // namespace bs
