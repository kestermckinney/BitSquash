#include "platform/LinuxIntegration.h"
#include "core/PresetRules.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>

class LinuxTests : public QObject {
    Q_OBJECT

    QTemporaryDir temp_;

    QString write(const QString& name) const {
        const auto path = temp_.filePath(name);
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile file(path);
        if (file.open(QIODevice::WriteOnly)) file.write("x");
        return path;
    }

private slots:
    void initTestCase() {
        QCoreApplication::setOrganizationName("BitSquashLinuxTest");
        QCoreApplication::setApplicationName("BitSquashLinuxTest");
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp_.path());
        QVERIFY(temp_.isValid());
    }

    void parsesDesktopAndExtensionArguments() {
        const auto archive = write("a.zip");
        const auto folder = write("folder");
        auto link = bs::parseLinuxArguments({"bitsquash-gui", archive});
        QVERIFY(link.has_value());
        QCOMPARE(link->action, QStringLiteral("open"));
        QCOMPARE(link->files, QStringList{QDir::cleanPath(archive)});
        QVERIFY(link->trusted);

        link = bs::parseLinuxArguments({"bitsquash-gui", "--bitsquash-action", "extract-here", "--", archive});
        QVERIFY(link.has_value());
        QCOMPARE(link->action, QStringLiteral("extract"));
        QCOMPARE(link->place, QStringLiteral("here"));
        QCOMPARE(link->files, QStringList{QDir::cleanPath(archive)});

        link = bs::parseLinuxArguments({"bitsquash-gui", "--bitsquash-action", "extract-desktop", "--", archive});
        QVERIFY(link.has_value());
        QCOMPARE(link->place, QStringLiteral("desktop"));

        link = bs::parseLinuxArguments({"bitsquash-gui", "--bitsquash-action", "compress",
                                        "--preset", "builtin-1", "--", folder});
        QVERIFY(link.has_value());
        QCOMPARE(link->action, QStringLiteral("compress"));
        QCOMPARE(link->preset, QStringLiteral("builtin-1"));
        QCOMPARE(link->files, QStringList{QDir::cleanPath(folder)});

        link = bs::parseLinuxArguments({"bitsquash-gui", QUrl::fromLocalFile(archive).toString()});
        QVERIFY(link.has_value());
        QCOMPARE(link->files, QStringList{archive});

        const auto uri = QStringLiteral("bitsquash://open?file=file://") + QUrl::toPercentEncoding(archive);
        link = bs::parseLinuxArguments({"bitsquash-gui", uri});
        QVERIFY(link.has_value());
        QCOMPARE(link->files, QStringList{QDir::cleanPath(archive)});
        QVERIFY(!link->trusted);

        QVERIFY(!bs::parseLinuxArguments({"bitsquash-gui"}).has_value());
        QVERIFY(!bs::parseLinuxArguments({"bitsquash-gui", "--unknown"}).has_value());
        QVERIFY(!bs::parseLinuxArguments({"bitsquash-gui", "--bitsquash-action", "frobnicate", "--", archive}).has_value());
    }

    void publishesNautilusState() {
        QSettings settings;
        settings.setValue("preferences/prefs-finder/right-click-menu", 2);
        settings.setValue("preferences/prefs-archive-types/never-treat-these-as-archives", "docx, epub");
        bs::publishPresets();
        const auto path = QDir(QFileInfo(settings.fileName()).absolutePath()).filePath("nautilus.json");
        QFile file(path);
        QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(path));
        const auto state = QJsonDocument::fromJson(file.readAll()).object();
        QCOMPARE(state.value("version").toInt(), 1);
        QCOMPARE(state.value("menuLevel").toInt(), 2);
        QVERIFY(!state.value("gui").toString().isEmpty());
        const auto save = state.value("savePresets").toArray();
        QCOMPARE(save.size(), 5);
        QVERIFY(save.at(0).toObject().contains("id"));
        QVERIFY(save.at(0).toObject().contains("name"));
        QVERIFY(state.value("neverTreatAsArchives").toArray().contains("docx"));
        QVERIFY(state.value("archiveExtensions").toArray().contains("7z"));
        QVERIFY(state.value("archiveMimeTypes").toArray().contains("application/zip"));

        file.close();
        settings.setValue("preferences/prefs-finder/right-click-menu", 0);
        bs::publishPresets();
        QFile updated(path);
        QVERIFY(updated.open(QIODevice::ReadOnly));
        QCOMPARE(QJsonDocument::fromJson(updated.readAll()).object().value("menuLevel").toInt(), 0);
        settings.remove("preferences");
    }

    void dispatchesLocalActions() {
        bs::LinuxIntegration integration;
        QList<bs::AppLink> received;
        int activations = 0;
        integration.setHandlers([&received](const bs::AppLink& link) { received.append(link); },
                                [&activations] { ++activations; });
        integration.Action("open", {"/tmp/a.zip"}, {}, {}, {}, true);
        QCOMPARE(received.size(), 1);
        QCOMPARE(received.constFirst().action, QStringLiteral("open"));
        QCOMPARE(received.constFirst().files, QStringList{"/tmp/a.zip"});
        QVERIFY(received.constFirst().trusted);
        integration.Action("extract-here", {"/tmp/a.zip"}, {}, {}, {}, true);
        QCOMPARE(received.size(), 2);
        QCOMPARE(received.constLast().action, QStringLiteral("extract"));
        QCOMPARE(received.constLast().place, QStringLiteral("here"));
        integration.Action("not-an-action", {"/tmp/a.zip"}, {}, {}, {}, true);
        integration.Action("open", {}, {}, {}, {}, true);
        QCOMPARE(received.size(), 2);
        integration.Activate();
        QCOMPARE(activations, 1);
    }
};

QTEST_MAIN(LinuxTests)
#include "linux_tests.moc"
