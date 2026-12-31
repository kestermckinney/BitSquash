// Makes the pictures for BitSquash Help from the real windows, with sample files.
// Usage: bitsquash-help-pictures <folder>
// Windows leaves out the pictures of Quick Look and the Welcome window, which show macOS features.

#include <QtGlobal>
#ifdef Q_OS_MACOS
#include "help_quick_look.h"
#endif

#include "core/ArchiveAccess.h"
#include "core/ArchiveLayout.h"
#include "platform/PasswordVault.h"
#include "ui/ArchiveScreen.h"
#include "ui/ExtractDialog.h"
#include "ui/MainWindow.h"
#include "ui/OperationsQueue.h"
#include "ui/SaveDialog.h"
#include "ui/Theme.h"

#include <QApplication>
#include <QBuffer>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QPainter>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QStyleHints>
#include <QTemporaryDir>
#include <QTextStream>
#include <QTableWidget>
#include <QTimer>
#include <QTreeWidget>
#include <QWebEnginePage>
#include <QWebEngineScript>
#include <QWebEngineScriptCollection>

#include <cstdlib>
#include <filesystem>
#include <functional>

namespace {

QString output;
QString suffix;

[[noreturn]] void fail(const QString& reason) {
    QTextStream(stderr) << reason << '\n';
    std::exit(1); // The dialogs run nested event loops, so there is nothing to return to.
}

void wait(int milliseconds) {
    QEventLoop loop;
    QTimer::singleShot(milliseconds, &loop, &QEventLoop::quit);
    loop.exec();
}

void waitFor(const QString& what, const std::function<bool()>& ready) {
    QElapsedTimer timer;
    timer.start();
    while (!ready()) {
        if (timer.elapsed() > 15000) fail("Timed out: " + what);
        wait(50);
    }
}

void save(const QPixmap& picture, const QString& name) {
    if (picture.devicePixelRatio() != 2) fail("Run this on a Retina display. The help page shows the pictures at half size.");
    if (!picture.save(QDir(output).filePath(name + suffix + ".png"))) fail("Could not save " + name);
}

QVariant script(QWebEngineView* screen, const QString& code) {
    QEventLoop loop;
    QVariant result;
    QTimer::singleShot(3000, &loop, &QEventLoop::quit);
    screen->page()->runJavaScript(code, [&](const QVariant& value) { result = value; loop.quit(); });
    loop.exec();
    return result;
}

void capture(QWidget* widget, const QString& name) {
    // The line for button descriptions is empty here and would only leave a gap.
    if (auto* line = widget->findChild<QLabel*>("helpLine", Qt::FindDirectChildrenOnly)) line->hide();
    auto* view = qobject_cast<QWebEngineView*>(widget);
    if (!view) view = widget->findChild<QWebEngineView*>();
    // The pictures are published, so they must not show who made them.
    QStringList texts;
    if (view) texts << script(view, "document.body.innerText").toString();
    for (const auto* field : widget->findChildren<QLineEdit*>()) texts << field->text();
    for (const auto* list : widget->findChildren<QListWidget*>()) {
        for (int row = 0; row < list->count(); ++row) texts << list->item(row)->text();
    }
    if (texts.join('\n').remove('\n').contains(QDir::home().dirName(), Qt::CaseInsensitive)) fail("The picture shows your home folder: " + name);
    wait(400);
    const auto grab = [&] {
        auto* window = widget->window();
        return window->grab(QRect(widget->mapTo(window, QPoint()), widget->size()));
    };
    if (view) {
        // A grabbed page can be several frames old. Mark its last corner and wait until the picture
        // shows the mark, then until it is gone. The picture then has the present state and size.
        int nudge = 2;
        for (const bool marked : {true, false}) {
            script(view, marked ? "document.body.insertAdjacentHTML('beforeend', '<i id=mark style=\"position:fixed;"
                                  "left:0;bottom:0;width:8px;height:8px;z-index:99;background:#f0f\"></i>'); 0"
                                : "document.querySelector('#mark').remove(); 0");
            waitFor(name, [&] {
                widget->window()->resize(widget->window()->width(), widget->window()->height() + nudge);
                nudge = -nudge;
                wait(120);
                const auto image = grab().toImage();
                return (image.pixelColor(3, image.height() - 3) == QColor("#f0f")) == marked && nudge > 0;
            });
        }
    }
    save(grab(), name);
}

// Runs a step for each modal window with one of the given titles, in order, while open() blocks.
struct Step {
    QString title;
    std::function<void(QDialog*)> run;
};

void drive(const std::function<void()>& open, QList<Step> steps) {
    QTimer poll;
    QElapsedTimer timer;
    timer.start();
    bool working = false;
    QObject::connect(&poll, &QTimer::timeout, [&] {
        if (working || steps.isEmpty()) return;
        if (timer.elapsed() > 20000) fail("Timed out: " + steps.constFirst().title);
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dialog || dialog->windowTitle() != steps.constFirst().title) return;
        working = true;
        steps.takeFirst().run(dialog);
        timer.restart();
        working = false;
    });
    poll.start(50);
    open();
    if (!steps.isEmpty()) fail("Never opened: " + steps.constFirst().title);
}

template <typename Widget>
Widget* labelled(QDialog* dialog, const QString& text) {
    for (auto* widget : dialog->findChildren<Widget*>()) if (widget->text() == text) return widget;
    fail("No control named " + text);
}

QComboBox* choice(QDialog* dialog, const QString& first, const QString& last) {
    for (auto* box : dialog->findChildren<QComboBox*>()) {
        if (box->itemText(0) == first && box->itemText(box->count() - 1) == last) return box;
    }
    fail("No list from " + first + " to " + last);
}

// Shows a tidy path instead of the temporary folder.
QLineEdit* pathField(QDialog* dialog, const QString& shown) {
    for (auto* field : dialog->findChildren<QLineEdit*>()) {
        if (!QDir::isAbsolutePath(field->text())) continue;
        field->setText(shown);
        field->setCursorPosition(0);
        return field;
    }
    fail("No path field in " + dialog->windowTitle());
}

void writeSample(const QString& path, const QByteArray& contents, const QDateTime& date) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(contents) != contents.size() || !file.flush() ||
        !file.setFileTime(date, QFileDevice::FileModificationTime)) fail("Could not write " + path);
}

QByteArray squash(const QColor& color, const QColor& sky) {
    QImage image(1600, 1100, QImage::Format_RGB32);
    image.fill(sky);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.fillRect(0, 800, 1600, 300, QColor("#a77849"));
    for (const int x : {500, 1050}) {
        painter.setBrush(QColor("#5d7a35"));
        painter.drawRoundedRect(QRectF(x - 25, 190, 50, 120), 20, 20);
        painter.setBrush(color);
        painter.drawRoundedRect(QRectF(x - 105, 260, 210, 450), 105, 105);
        painter.drawEllipse(QRectF(x - 200, 480, 400, 420));
    }
    painter.end();
    QByteArray data;
    QBuffer buffer(&data);
    buffer.open(QIODevice::WriteOnly);
    if (!image.save(&buffer, "JPG", 92)) fail("Could not draw a sample photo");
    return data;
}

void makeSamples(const QString& folder) {
    const QDateTime date(QDate(2026, 9, 12), QTime(10, 12));
    const auto file = [&](const QString& name, const QByteArray& contents, int minutes) {
        writeSample(folder + "/Garden Project/" + name, contents, date.addSecs(60 * minutes));
    };
    file("Photos/butternut.jpg", squash("#e8b36b", "#dfe9d0"), 0);
    file("Photos/harvest.jpg", squash("#e58a24", "#cfe3ee"), 9);
    file("Photos/greenhouse.jpg", squash("#7f9d4a", "#eadfca"), 3);
    file("Plans/planting calendar.txt", QByteArray("Sow squash indoors in April.\n").repeated(90), 40);
    file("Plans/seed list.csv", QByteArray("Butternut,12,April\n").repeated(140), 52);
    file("notes.txt", QByteArray("Water the raised beds every morning.\n").repeated(30), 75);
    const auto newest = std::filesystem::last_write_time((folder + "/Garden Project/notes.txt").toStdString());
    for (const auto* name : {"/Photos", "/Plans", ""}) {
        std::filesystem::last_write_time((folder + "/Garden Project" + name).toStdString(), newest);
    }
}

// Keeps the menu bar icon and the update check of the app away while the tool runs.
void useQuietSettings(bool quiet) {
    for (const auto* key : {"preferences/prefs-general/show-icon-in-the-menu-bar", "preferences/prefs-general/check-automatically"}) {
        if (quiet) QSettings().setValue(key, false);
        else QSettings().remove(key);
    }
}

void takePictures(const QString& folder) {
    const auto project = folder + "/Garden Project";
    const auto archive = folder + "/Garden Project.zip";
    const auto locked = folder + "/Taxes.zip";
#ifdef Q_OS_WIN
    const QString home = "C:/Users/sam/";
#else
    const QString home = "/Users/sam/";
#endif

    // Create an archive
    drive([&] { bs::chooseSave(nullptr, {project + "/Photos", project + "/Plans", project + "/notes.txt"}, true, false, {}); },
          {{"New Archive", [&](QDialog* dialog) {
        auto* list = dialog->findChild<QListWidget*>();
        for (int row = 0; row < list->count(); ++row) {
            list->item(row)->setText(home + "Documents/Garden Project/" + QFileInfo(list->item(row)->text()).fileName());
        }
        pathField(dialog, home + "Documents/Garden Project.zip");
        capture(dialog, "save-archive");
        dialog->reject();
    }}});
    drive([&] { bs::chooseSave(nullptr, {project}, true, true, {}); }, {{"New Archive", [&](QDialog* dialog) {
        dialog->findChild<QListWidget*>()->item(0)->setText(home + "Documents/Garden Project");
        pathField(dialog, home + "Documents/Garden Project.zip");
        for (auto* field : dialog->findChildren<QLineEdit*>()) {
            if (field->echoMode() == QLineEdit::Password) field->setText("amber-lantern-orchard-river-4f9c21a07b");
        }
        labelled<QCheckBox>(dialog, "Show passwords")->setChecked(true);
        labelled<QCheckBox>(dialog, "Remember in Password Vault")->setChecked(true);
        capture(dialog, "encrypt-archive");
        dialog->reject();
    }}});

    // Extract files
    auto opened = bs::ArchiveAccess::open(archive.toStdString());
    if (!opened) fail("Could not open the sample archive");
    const auto entries = opened.value().entries();
    if (!entries) fail("Could not list the sample archive");
    drive([&] { bs::chooseExtraction(nullptr, archive, entries.value(), {"Garden Project/Photos"}); },
          {{"Extract Archive", [&](QDialog* dialog) {
        auto* path = pathField(dialog, home + "Desktop");
        choice(dialog, "Never", "Always")->setCurrentIndex(1);
        capture(dialog, "extract-archive");
        // The sample folder itself holds the same files, so they conflict.
        path->setText(folder);
        choice(dialog, "Never", "Always")->setCurrentIndex(0);
        for (auto* box : dialog->findChildren<QComboBox*>()) {
            if (box->findText("Merge") == 1) box->setCurrentIndex(1);
        }
        QTimer::singleShot(0, labelled<QPushButton>(dialog, "Extract"), &QPushButton::click);
    }}, {"File Conflicts", [](QDialog* dialog) {
        choice(dialog, "Replace", "Keep Both")->setCurrentText("Keep Newer");
        dialog->resize(720, 280);
        capture(dialog, "file-conflicts");
        dialog->reject();
    }}});

    bs::MainWindow window;
    window.show();
    auto* screen = window.findChild<bs::ArchiveScreen*>();
    window.openArchive(archive);
    const auto click = [&](const QString& selector) {
        waitFor(selector, [&] {
            return script(screen, QStringLiteral("(() => { const e = document.querySelector('%1'); e?.click(); return Boolean(e); })()").arg(selector)).toBool();
        });
    };
    click("[data-act=\"tog:Garden Project\"]");
    click("[data-act=\"tog:Garden Project/Photos\"]");
    click("[data-act=\"tog:Garden Project/Plans\"]");
    click("[data-k=\"Garden Project/Photos/butternut.jpg\"]");
    waitFor("photo preview", [&] { return script(screen, "Boolean(document.querySelector('.insp img')?.naturalWidth)").toBool(); });
    capture(screen, "open-archive");

    const auto trigger = [&](const QString& title) {
        for (auto* menu : window.menuBar()->findChildren<QMenu*>()) {
            for (auto* action : menu->actions()) {
                if (action->text().remove('&') == title && !action->menu()) { action->trigger(); return; }
            }
        }
        fail("No menu item " + title);
    };

    // Change an archive
    click("[data-k=\"Garden Project/Photos\"]");
    wait(200);
    drive([&] { trigger("Add Files…"); }, {{"Add to Archive", [&](QDialog* dialog) {
        dialog->findChild<QListWidget*>()->addItems({home + "Pictures/cucumbers.jpg", home + "Pictures/tomatoes.jpg"});
        dialog->resize(dialog->width(), 330);
        capture(dialog, "add-to-archive");
        dialog->reject();
    }}});
    drive([&] { trigger("Delete with Filter…"); }, {{"Delete with Filter", [](QDialog* dialog) {
        dialog->findChild<QTreeWidget*>()->findChild<QLineEdit*>()->setText("*.jpg");
        dialog->resize(dialog->width(), 350);
        capture(dialog, "delete-with-filter");
        dialog->reject();
    }}});

    // Work on several archives
    {
        const auto results = folder + "/Results" + suffix;
        QDir().mkpath(results);
        for (const auto* name : {"Holiday.zip", "Recipes.zip"}) QFile::copy(archive, folder + '/' + name);
        bs::OperationsQueue queue(nullptr, [](const QString&, const QString&) {});
        queue.show();
        queue.add(bs::BatchOperation::Extract, {folder + "/Holiday.zip", folder + "/Recipes.zip", locked}, results);
        queue.add(bs::BatchOperation::Test, {archive}, {});
        auto* table = queue.findChild<QTableWidget*>();
        waitFor("queue", [&] {
            int settled = 0;
            for (int row = 0; row < table->rowCount(); ++row) {
                const auto state = table->item(row, 2)->text();
                settled += state == "Complete" || state == "Waiting for password";
            }
            return settled == 4;
        });
        table->selectRow(2);
        queue.resize(queue.width(), 320);
        capture(&queue, "queue");
    }

    // Settings, Finder and Quick Look
    QWidget settings;
    const auto page = [&](const QString& id, const QString& name, int height) {
        bs::showPreferences(&settings, id);
        auto* dialog = settings.findChild<QDialog*>();
        auto* view = dialog->findChild<QWebEngineView*>();
        waitFor(id, [&] {
            return script(view, QStringLiteral("location.hash === '#%1' && Boolean(document.querySelector('[data-preference-key]'))").arg(id)).toBool();
        });
        dialog->resize(dialog->width(), height);
        capture(dialog, name);
    };
    useQuietSettings(false); // These windows show the defaults.
    page("prefs-general", "settings-general", 520);
    page("prefs-save-presets", "settings-presets", 650);
#ifdef Q_OS_WIN
    // The page has the same settings as on a Mac once it no longer knows about Windows.
    QWebEngineScript mac;
    mac.setInjectionPoint(QWebEngineScript::DocumentCreation);
    mac.setWorldId(QWebEngineScript::MainWorld);
    mac.setName("Finder page");
    mac.setSourceCode("window.bitSquashWindows = false;");
    auto* view = settings.findChild<QWebEngineView*>();
    view->page()->scripts().insert(mac);
    view->reload();
    wait(1500);
#endif
    page("prefs-finder", "settings-finder", 440);
#ifdef Q_OS_MACOS
    drive([&] { trigger("Welcome…"); }, {{"Welcome to BitSquash", [](QDialog* dialog) {
        capture(dialog, "welcome");
        dialog->reject();
    }}});
    const auto listing = quickLookPicture(archive.toStdString(), entries.value());
    QPixmap preview(listing.size());
    preview.fill(QApplication::palette().color(QPalette::Window));
    QPainter(&preview).drawImage(0, 0, listing);
    preview.setDevicePixelRatio(2);
    save(preview, "quick-look");
#endif
    useQuietSettings(true);

    // Use passwords
    const QString master = "sample";
    bs::PasswordVault vault;
    if (!vault.reset().isEmpty() || !vault.unlock(master, 0).isEmpty()) fail("Could not make a sample vault");
    for (const auto* name : {"Documents/Garden Project.zip", "Documents/Taxes.zip", "Desktop/Family Photos.7z"}) {
        if (!vault.save(home + name, "sample").isEmpty()) fail("Could not fill the sample vault");
    }
    vault.lock();
    const auto unlock = [&](QDialog* dialog) {
        dialog->findChild<QLineEdit*>()->setText(master);
        dialog->accept();
    };
    drive([&] { trigger("Password Vault…"); }, {{"Unlock Password Vault", unlock}, {"Password Vault", [](QDialog* dialog) {
        dialog->resize(dialog->width(), 215);
        capture(dialog, "password-vault");
        dialog->reject();
    }}});
    if (!vault.reset().isEmpty()) fail("Could not delete the sample vault");

    window.openArchive(locked);
    waitFor("locked archive", [&] { return window.windowTitle().startsWith("Taxes.zip"); });
    drive([&] { trigger("Test Archive…"); }, {{"Archive Password", [](QDialog* dialog) {
        dialog->findChild<QLineEdit*>()->setText("sample password");
        dialog->findChild<QLabel*>("helpLine")->hide();
        dialog->adjustSize();
        capture(dialog, "archive-password");
        dialog->reject();
    }}});
}

} // namespace

int main(int argc, char** argv) {
#ifdef Q_OS_WIN
    // Always draws at twice the size, whatever the scale of the display is.
    qputenv("QT_ENABLE_HIGHDPI_SCALING", "0");
    qputenv("QT_SCALE_FACTOR", "2");
    qputenv("QT_FONT_DPI", "96");
    // Chromium stops drawing windows that others cover.
    qputenv("QTWEBENGINE_CHROMIUM_FLAGS", "--disable-features=CalculateNativeWinOcclusion");
#ifdef QT_DEBUG
    qputenv("QTWEBENGINE_DISABLE_SANDBOX", "1"); // As in ui_tests.cpp
#endif
#endif
    QApplication app(argc, argv);
    if (app.arguments().size() != 2 || !QDir(app.arguments().at(1)).exists()) fail("Usage: bitsquash-help-pictures <folder>");
    output = app.arguments().at(1);

    // The pictures show the default settings. The settings and vault of the real app stay untouched.
    QTemporaryDir temp;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.filePath("settings"));
    app.setOrganizationName("BitSquashHelpPictures");
    app.setApplicationName("BitSquashHelpPictures");
    QSettings().setValue("welcomeShown", true);
    QSettings().setValue("favoriteFolders", QStringList());
    useQuietSettings(true);
    QSettings().setValue("preferences/prefs-advanced/index-archives-in-spotlight", false);

    makeSamples(temp.path());
    const std::vector<std::filesystem::path> project{temp.filePath("Garden Project").toStdString()};
    bs::AddOptions encrypted;
    encrypted.password = "sample";
    if (!bs::createArchive(temp.filePath("Garden Project.zip").toStdString(), project, bs::ArchiveFormat::Zip) ||
        !bs::createArchive(temp.filePath("Taxes.zip").toStdString(), project, bs::ArchiveFormat::Zip, encrypted)) {
        fail("Could not make the sample archives");
    }
    // The disk has a newer copy of one photo and an older copy of the others.
    const auto photos = temp.filePath("Garden Project/Photos/");
    writeSample(photos + "butternut.jpg", "edited", QDateTime(QDate(2026, 10, 3), QTime(16, 40)));
    writeSample(photos + "greenhouse.jpg", "old", QDateTime(QDate(2026, 8, 30), QTime(9, 5)));
    writeSample(photos + "harvest.jpg", "old", QDateTime(QDate(2026, 8, 30), QTime(9, 8)));

    bs::followColorScheme(app);
    for (const auto scheme : {Qt::ColorScheme::Light, Qt::ColorScheme::Dark}) {
        suffix = scheme == Qt::ColorScheme::Light ? "-light" : "-dark";
        app.styleHints()->setColorScheme(scheme);
        wait(300);
        QSettings().remove("recentArchives");
        takePictures(temp.path());
    }
    QDir(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/BitSquashHelpPictures").removeRecursively();
#if defined(Q_OS_WIN) && defined(QT_DEBUG)
    temp.remove();
    std::_Exit(0); // As in ui_tests.cpp
#endif
    return 0;
}
