// Tests the File Explorer menu and preview DLLs the way Explorer uses them.
#include "core/AppLink.h"
#include "core/ArchiveAccess.h"
#include "ui/SaveDialog.h"

#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest>

#include <windows.h>
#include <commctrl.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <filesystem>
#include <iterator>
#include <optional>
#include <utility>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace {

constexpr CLSID explorerClass{0xC529EFFD, 0x70CC, 0x4F80, {0x8F, 0x41, 0xDA, 0xAC, 0x3D, 0x5F, 0x3D, 0xF3}};
constexpr CLSID previewClass{0x5B18E27E, 0xBAC7, 0x4D1C, {0xBE, 0xA3, 0xEB, 0xD3, 0x91, 0x85, 0x93, 0xAD}};

std::wstring nativePath(const QString& path) {
    return QDir::toNativeSeparators(path).toStdWString();
}

bool writeFile(const QString& path, const QByteArray& data) {
    QFile file(path);
    return QDir().mkpath(QFileInfo(path).absolutePath()) && file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}

// A shell extension, loaded without registering it.
class Extension {
public:
    explicit Extension(const QString& path) : module_(LoadLibraryW(nativePath(path).c_str())) {}
    ~Extension() { if (module_) FreeLibrary(module_); }
    Extension(const Extension&) = delete;
    Extension& operator=(const Extension&) = delete;

    HRESULT classFactory(REFCLSID type, IClassFactory** factory) const {
        const auto function = reinterpret_cast<decltype(&DllGetClassObject)>(address("DllGetClassObject"));
        return function ? function(type, IID_PPV_ARGS(factory)) : E_NOINTERFACE;
    }

    template <typename Interface>
    HRESULT create(REFCLSID type, Interface** object) const {
        ComPtr<IClassFactory> factory;
        const auto result = classFactory(type, &factory);
        return FAILED(result) ? result : factory->CreateInstance(nullptr, IID_PPV_ARGS(object));
    }

    bool canUnload() const {
        const auto function = reinterpret_cast<decltype(&DllCanUnloadNow)>(address("DllCanUnloadNow"));
        return function && function() == S_OK;
    }

private:
    FARPROC address(const char* name) const { return module_ ? GetProcAddress(module_, name) : nullptr; }
    HMODULE module_;
};

// Gives the menu its own settings, so that the choices of the person who runs the tests do not matter.
class TestRegistry {
public:
    TestRegistry() : path_(L"Software\\BitSquashWindowsTests-" + std::to_wstring(GetCurrentProcessId())) {
        if (RegCreateKeyExW(HKEY_CURRENT_USER, path_.c_str(), 0, nullptr, REG_OPTION_VOLATILE, KEY_ALL_ACCESS,
                            nullptr, &key_, nullptr) == ERROR_SUCCESS) {
            active_ = RegOverridePredefKey(HKEY_CURRENT_USER, key_) == ERROR_SUCCESS;
        }
    }
    ~TestRegistry() {
        if (active_) RegOverridePredefKey(HKEY_CURRENT_USER, nullptr);
        if (key_) RegCloseKey(key_);
        RegDeleteTreeW(HKEY_CURRENT_USER, path_.c_str());
    }
    TestRegistry(const TestRegistry&) = delete;
    TestRegistry& operator=(const TestRegistry&) = delete;

    bool active() const { return active_; }
    HKEY key() const { return key_; }
    bool set(const wchar_t* folder, const wchar_t* name, DWORD type, const void* data, size_t bytes) const {
        const auto key = std::wstring(LR"(Software\BitSquash\BitSquash\)") + folder;
        HKEY created = nullptr;
        if (RegCreateKeyExW(key_, key.c_str(), 0, nullptr, REG_OPTION_VOLATILE, KEY_SET_VALUE,
                            nullptr, &created, nullptr) != ERROR_SUCCESS) return false;
        const auto result = RegSetValueExW(created, name, 0, type, static_cast<const BYTE*>(data), static_cast<DWORD>(bytes));
        RegCloseKey(created);
        return result == ERROR_SUCCESS;
    }
    bool setMenu(DWORD level) const {
        return set(LR"(preferences\prefs-explorer)", L"right-click-menu", REG_DWORD, &level, sizeof(level));
    }

private:
    std::wstring path_;
    HKEY key_ = nullptr;
    bool active_ = false;
};

ComPtr<IShellItemArray> selection(const QStringList& paths) {
    std::vector<PIDLIST_ABSOLUTE> items;
    for (const auto& path : paths) {
        PIDLIST_ABSOLUTE item = nullptr;
        if (SUCCEEDED(SHParseDisplayName(nativePath(path).c_str(), nullptr, &item, 0, nullptr))) items.push_back(item);
    }
    ComPtr<IShellItemArray> result;
    if (items.size() == static_cast<size_t>(paths.size())) {
        SHCreateShellItemArrayFromIDLists(static_cast<UINT>(items.size()),
                                          const_cast<PCIDLIST_ABSOLUTE*>(items.data()), &result);
    }
    for (auto* item : items) CoTaskMemFree(item);
    return result;
}

QString titleOf(IExplorerCommand* command) {
    PWSTR text = nullptr;
    if (FAILED(command->GetTitle(nullptr, &text))) return {};
    const auto title = QString::fromWCharArray(text);
    CoTaskMemFree(text);
    return title;
}

std::vector<ComPtr<IExplorerCommand>> menuItems(IExplorerCommand* menu) {
    std::vector<ComPtr<IExplorerCommand>> result;
    ComPtr<IEnumExplorerCommand> list;
    if (FAILED(menu->EnumSubCommands(&list))) return result;
    ComPtr<IExplorerCommand> item;
    while (list->Next(1, item.ReleaseAndGetAddressOf(), nullptr) == S_OK) result.push_back(item);
    return result;
}

// The titles that show for a selection.
QStringList visibleTitles(IExplorerCommand* menu, IShellItemArray* items) {
    QStringList result;
    for (const auto& item : menuItems(menu)) {
        EXPCMDSTATE state = ECS_HIDDEN;
        if (SUCCEEDED(item->GetState(items, TRUE, &state)) && state == ECS_ENABLED) result << titleOf(item.Get());
    }
    return result;
}

std::vector<HWND> controls(HWND parent, const QString& type) {
    struct Search { QString type; std::vector<HWND> found; } search{type, {}};
    EnumChildWindows(parent, [](HWND window, LPARAM context) -> BOOL {
        auto& target = *reinterpret_cast<Search*>(context);
        wchar_t name[64]{};
        GetClassNameW(window, name, static_cast<int>(std::size(name)));
        if (!target.type.compare(QString::fromWCharArray(name), Qt::CaseInsensitive)) target.found.push_back(window);
        return TRUE;
    }, reinterpret_cast<LPARAM>(&search));
    return search.found;
}

QStringList controlTexts(HWND parent, const QString& type) {
    QStringList result;
    for (const HWND window : controls(parent, type)) {
        wchar_t text[512]{};
        GetWindowTextW(window, text, static_cast<int>(std::size(text)));
        result << QString::fromWCharArray(text);
    }
    return result;
}

const QStringList basicTitles{"Open in BitSquash", "Compress with BitSquash…", "Extract with BitSquash…",
                              "Extract here", "Extract to Desktop"};

class WindowsTests : public QObject {
    Q_OBJECT
private slots:
    void initTestCase();
    void menuFollowsSettings();
    void menuFollowsSelection();
    void menuNamesNewArchives_data();
    void menuNamesNewArchives();
    void menuSendsLargeSelections();
    void classicMenuTakesGroups_data();
    void classicMenuTakesGroups();
    void menuFindsAppNextToIt();
    void previewListsArchive();
    void previewReportsDamagedArchive();

private:
    // Chooses a menu item and returns what the app would receive.
    std::optional<bs::AppLink> choose(const QString& title, const QStringList& paths);
    // Waits for the request that the stand-in for the app writes.
    std::optional<bs::AppLink> received() const;

    QTemporaryDir temp_;
    QString app_;
    QString menu_;
};

void WindowsTests::initTestCase() {
    QVERIFY(temp_.isValid());
    // The folders of an installed copy. A copy of this program takes the place of the app and records the request.
    app_ = temp_.filePath("Bit Squash/app");
    menu_ = temp_.filePath("Bit Squash/menu/BitSquashExplorer.dll");
    QVERIFY(QDir().mkpath(app_));
    QVERIFY(QDir().mkpath(QFileInfo(menu_).path()));
    QVERIFY(QFile::copy(BITSQUASH_EXPLORER_DLL, menu_));
    QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(), app_ + "/BitSquash.exe"));
    QVERIFY(writeFile(temp_.filePath("Summer Photos/a.txt"), "a"));
    QVERIFY(writeFile(temp_.filePath("Winter.2026/b.txt"), "b"));
    QVERIFY(writeFile(temp_.filePath("one.txt"), "1"));
    QVERIFY(writeFile(temp_.filePath("Übung 二.txt"), "2"));
    QVERIFY(writeFile(temp_.filePath("photos.zip"), "zip"));
}

std::optional<bs::AppLink> WindowsTests::choose(const QString& title, const QStringList& paths) {
    QFile::remove(app_ + "/request.json");
    const Extension extension(menu_);
    ComPtr<IExplorerCommand> menu;
    const auto items = selection(paths);
    if (!items || FAILED(extension.create(explorerClass, menu.GetAddressOf()))) return {};
    bool started = false;
    for (const auto& item : menuItems(menu.Get())) {
        if (titleOf(item.Get()) == title) started = SUCCEEDED(item->Invoke(items.Get(), nullptr));
    }
    return started ? received() : std::nullopt;
}

std::optional<bs::AppLink> WindowsTests::received() const {
    const auto record = app_ + "/request.json";
    if (!QTest::qWaitFor([&] { return QFileInfo::exists(record); }, 30000)) return {};
    QFile file(record);
    if (!file.open(QIODevice::ReadOnly)) return {};
    const auto request = QJsonDocument::fromJson(file.readAll()).object();
    if (request.isEmpty()) return {};
    bs::AppLink link;
    link.action = request["action"].toString();
    link.preset = request["preset"].toString();
    link.files = request["files"].toVariant().toStringList();
    return link;
}

void WindowsTests::menuFollowsSettings() {
    const Extension extension(BITSQUASH_EXPLORER_DLL);
    {
        ComPtr<IExplorerCommand> menu;
        QCOMPARE(extension.create(explorerClass, menu.GetAddressOf()), S_OK);
        QCOMPARE(titleOf(menu.Get()), "BitSquash");
        EXPCMDFLAGS flags = ECF_DEFAULT;
        QCOMPARE(menu->GetFlags(&flags), S_OK);
        QCOMPARE(flags, EXPCMDFLAGS(ECF_HASSUBCOMMANDS));
        ComPtr<IUnknown> other;
        QVERIFY(FAILED(extension.create(previewClass, other.GetAddressOf())));

        const auto items = selection({temp_.filePath("one.txt")});
        QVERIFY(items);
        const auto titles = [&menu] {
            QStringList result;
            for (const auto& item : menuItems(menu.Get())) result << titleOf(item.Get());
            return result;
        };
        const TestRegistry registry;
        QVERIFY(registry.active());
        EXPCMDSTATE state = ECS_ENABLED;

        QVERIFY(registry.setMenu(0));
        QCOMPARE(menu->GetState(items.Get(), TRUE, &state), S_OK);
        QCOMPARE(state, EXPCMDSTATE(ECS_HIDDEN));

        QVERIFY(registry.setMenu(1));
        QCOMPARE(menu->GetState(items.Get(), TRUE, &state), S_OK);
        QCOMPARE(state, EXPCMDSTATE(ECS_ENABLED));
        QCOMPARE(titles(), basicTitles);

        QVERIFY(registry.setMenu(2));
        constexpr wchar_t saving[] = L"builtin-0|Zip for anyone\0broken\0builtin-3|One zip per item\0";
        constexpr wchar_t extracting[] = L"builtin-0|Unpack and tidy\0";
        QVERIFY(registry.set(L"extensions", L"save-presets", REG_MULTI_SZ, saving, sizeof(saving)));
        QVERIFY(registry.set(L"extensions", L"extract-presets", REG_MULTI_SZ, extracting, sizeof(extracting)));
        QCOMPARE(titles(), basicTitles + QStringList({"Test archives", "Collect checksums", "Compress with Zip for anyone",
                                                      "Compress with One zip per item", "Extract with Unpack and tidy"}));
    }
    QVERIFY(extension.canUnload());
}

void WindowsTests::menuFollowsSelection() {
    const Extension extension(BITSQUASH_EXPLORER_DLL);
    ComPtr<IExplorerCommand> menu;
    QCOMPARE(extension.create(explorerClass, menu.GetAddressOf()), S_OK);
    const auto folder = temp_.filePath("Summer Photos");
    const auto text = temp_.filePath("one.txt");
    const auto archive = temp_.filePath("photos.zip");
    const auto one = selection({archive});
    const auto mixed = selection({archive, text});
    const auto folders = selection({folder, temp_.filePath("Winter.2026")});
    // Explorer calls a ZIP file a folder, and a folder can have the name of an archive.
    QVERIFY(QDir().mkpath(temp_.filePath("old.zip")));
    const auto named = selection({temp_.filePath("old.zip")});
    QVERIFY(one && mixed && folders && named);
    const TestRegistry registry;
    QVERIFY(registry.active() && registry.setMenu(1));
    QCOMPARE(visibleTitles(menu.Get(), one.Get()), basicTitles);
    QCOMPARE(visibleTitles(menu.Get(), mixed.Get()), QStringList{"Compress with BitSquash…"});
    QCOMPARE(visibleTitles(menu.Get(), folders.Get()), QStringList{"Compress with BitSquash…"});
    QCOMPARE(visibleTitles(menu.Get(), named.Get()), QStringList{"Compress with BitSquash…"});
    QCOMPARE(visibleTitles(menu.Get(), nullptr), QStringList());
}

void WindowsTests::menuNamesNewArchives_data() {
    QTest::addColumn<QStringList>("names");
    QTest::addColumn<QString>("archive");
    QTest::newRow("folder") << QStringList{"Summer Photos"} << "Summer Photos.zip";
    QTest::newRow("folder with a dot") << QStringList{"Winter.2026"} << "Winter.2026.zip";
    QTest::newRow("file") << QStringList{"Übung 二.txt"} << "Übung 二.zip";
    QTest::newRow("folders") << QStringList{"Summer Photos", "Winter.2026"} << "Archive.zip";
    QTest::newRow("files") << QStringList{"one.txt", "Übung 二.txt"} << "Archive.zip";
    QTest::newRow("folder and file") << QStringList{"Summer Photos", "one.txt"} << "Archive.zip";
}

// Follows a selection from the menu, through the app's arguments, to the name in the New Archive window.
void WindowsTests::menuNamesNewArchives() {
    QFETCH(const QStringList, names);
    QFETCH(const QString, archive);
    QStringList paths;
    for (const auto& name : names) paths << temp_.filePath(name);
    const auto link = choose("Compress with BitSquash…", paths);
    QVERIFY(link);
    QCOMPARE(link->action, "compress");
    QCOMPARE(link->preset, "");
    QCOMPARE(link->files.size(), paths.size());

    QTimer::singleShot(0, qApp, [] {
        if (auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget())) dialog->accept();
    });
    const auto request = bs::chooseSave(nullptr, link->files, false, false, link->preset);
    QVERIFY(request);
    QCOMPARE(request->inputs, paths);
    QCOMPARE(request->path, temp_.filePath(archive));
}

// A command line holds about 32,000 characters, so the menu sends more than that in a file.
void WindowsTests::menuSendsLargeSelections() {
    QStringList paths;
    qsizetype length = 0;
    const QString padding(120, 'x');
    while (length < 40000) {
        paths << temp_.filePath(QStringLiteral("many/%1 %2.txt").arg(paths.size()).arg(padding));
        QVERIFY(writeFile(paths.constLast(), "x"));
        length += paths.constLast().size();
    }
    const QStringList pattern{"BitSquash-Explorer-*.request"};
    const auto before = QDir::temp().entryList(pattern, QDir::Files);
    const auto link = choose("Compress with BitSquash…", paths);
    QVERIFY(link);
    QCOMPARE(link->action, "compress");
    QStringList files;
    for (const auto& file : link->files) files << QDir::fromNativeSeparators(file);
    QCOMPARE(files, paths);
    QCOMPARE(QDir::temp().entryList(pattern, QDir::Files), before); // The app removes the file
}

// An item of a Windows menu, without the mark for its keyboard shortcut.
int findItem(HMENU menu, const QString& title) {
    for (int index = 0; index < GetMenuItemCount(menu); ++index) {
        wchar_t text[256]{};
        GetMenuStringW(menu, index, text, static_cast<int>(std::size(text)), MF_BYPOSITION);
        if (QString::fromWCharArray(text).remove('&') == title) return index;
    }
    return -1;
}

void WindowsTests::classicMenuTakesGroups_data() {
    QTest::addColumn<QStringList>("names");
    QTest::newRow("folder") << QStringList{"Summer Photos"};
    QTest::newRow("folders") << QStringList{"Summer Photos", "Winter.2026"};
    QTest::newRow("files") << QStringList{"one.txt", "Übung 二.txt"};
    QTest::newRow("folder and file") << QStringList{"Summer Photos", "one.txt"};
    QStringList many;
    for (int index = 0; index < 20; ++index) many << QStringLiteral("item %1.txt").arg(index); // Some menus stop at 15
    QTest::newRow("many files") << many;
}

// Lets Windows build its right-click menu from the registry values that the unsigned installer writes.
void WindowsTests::classicMenuTakesGroups() {
    QFETCH(const QStringList, names);
    QStringList paths;
    for (const auto& item : names) {
        paths << temp_.filePath(item);
        if (!QFileInfo::exists(paths.constLast())) QVERIFY(writeFile(paths.constLast(), "x"));
    }
    QFile::remove(app_ + "/request.json");
    const Extension extension(menu_);
    ComPtr<IClassFactory> factory;
    QCOMPARE(extension.classFactory(explorerClass, &factory), S_OK);
    // Windows only shows a class that is in the registry. An identifier of its own keeps an installed menu out of this.
    CLSID identifier{};
    wchar_t name[40]{};
    QCOMPARE(CoCreateGuid(&identifier), S_OK);
    QVERIFY(StringFromGUID2(identifier, name, static_cast<int>(std::size(name))));
    // Windows ignores the classes of a user in programs that run as administrator, as they do on GitHub.
    const HKEY root = IsUserAnAdmin() ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER;
    const auto classKey = std::wstring(LR"(Software\Classes\CLSID\)") + name;
    const auto server = nativePath(menu_);
    const auto removeClass = qScopeGuard([&] { RegDeleteTreeW(root, classKey.c_str()); });
    HKEY serverKey = nullptr;
    QCOMPARE(RegCreateKeyExW(root, (classKey + LR"(\InprocServer32)").c_str(), 0, nullptr, REG_OPTION_VOLATILE,
                             KEY_ALL_ACCESS, nullptr, &serverKey, nullptr), ERROR_SUCCESS);
    const auto written = RegSetValueExW(serverKey, nullptr, 0, REG_SZ, reinterpret_cast<const BYTE*>(server.c_str()),
                                        static_cast<DWORD>((server.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(serverKey);
    QCOMPARE(written, ERROR_SUCCESS);
    DWORD registration = 0;
    QCOMPARE(CoRegisterClassObject(identifier, factory.Get(), CLSCTX_INPROC_SERVER, REGCLS_MULTIPLEUSE, &registration), S_OK);
    const auto unregister = qScopeGuard([&] { CoRevokeClassObject(registration); });

    std::vector<PIDLIST_ABSOLUTE> items;
    const auto release = qScopeGuard([&] { for (auto* item : items) CoTaskMemFree(item); });
    std::vector<PCUITEMID_CHILD> children;
    ComPtr<IShellFolder> folder;
    for (const auto& path : paths) {
        PIDLIST_ABSOLUTE item = nullptr;
        QCOMPARE(SHParseDisplayName(nativePath(path).c_str(), nullptr, &item, 0, nullptr), S_OK);
        items.push_back(item);
        PCUITEMID_CHILD child = nullptr;
        QCOMPARE(SHBindToParent(item, IID_PPV_ARGS(folder.ReleaseAndGetAddressOf()), &child), S_OK);
        children.push_back(child);
    }

    const TestRegistry registry;
    QVERIFY(registry.active() && registry.setMenu(1));
    HKEY type = nullptr;
    HKEY verb = nullptr;
    QCOMPARE(RegCreateKeyExW(registry.key(), L"Type", 0, nullptr, REG_OPTION_VOLATILE, KEY_ALL_ACCESS, nullptr, &type, nullptr), ERROR_SUCCESS);
    const auto closeType = qScopeGuard([&] { RegCloseKey(type); });
    QCOMPARE(RegCreateKeyExW(type, LR"(shell\BitSquash)", 0, nullptr, REG_OPTION_VOLATILE, KEY_ALL_ACCESS, nullptr, &verb, nullptr), ERROR_SUCCESS);
    const auto closeVerb = qScopeGuard([&] { RegCloseKey(verb); });
    const std::pair<const wchar_t*, std::wstring> values[]{{L"MUIVerb", L"BitSquash"}, {L"MultiSelectModel", L"Player"},
        {L"ExplorerCommandHandler", name}};
    for (const auto& [key, value] : values) {
        QCOMPARE(RegSetValueExW(verb, key, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()),
                                static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t))), ERROR_SUCCESS);
    }

    DEFCONTEXTMENU definition{};
    definition.psf = folder.Get();
    definition.cidl = static_cast<UINT>(children.size());
    definition.apidl = children.data();
    definition.cKeys = 1;
    definition.aKeys = &type;
    ComPtr<IContextMenu> context;
    QCOMPARE(SHCreateDefaultContextMenu(&definition, IID_PPV_ARGS(&context)), S_OK);
    const HMENU menu = CreatePopupMenu();
    const auto destroy = qScopeGuard([&] { DestroyMenu(menu); });
    QVERIFY(SUCCEEDED(context->QueryContextMenu(menu, 0, 1, 0x7FFF, CMF_NORMAL)));
    const int entry = findItem(menu, "BitSquash");
    QVERIFY(entry >= 0);
    const HMENU commands = GetSubMenu(menu, entry);
    QVERIFY(commands);
    // Windows fills the submenu when it opens.
    ComPtr<IContextMenu2> opening;
    QCOMPARE(context.As(&opening), S_OK);
    opening->HandleMenuMsg(WM_INITMENUPOPUP, reinterpret_cast<WPARAM>(commands), MAKELPARAM(entry, FALSE));
    const int compress = findItem(commands, "Compress with BitSquash…");
    QVERIFY(compress >= 0);
    CMINVOKECOMMANDINFO command{};
    command.cbSize = sizeof(command);
    command.lpVerb = MAKEINTRESOURCEA(GetMenuItemID(commands, compress) - 1);
    command.nShow = SW_SHOWNORMAL;
    QCOMPARE(context->InvokeCommand(&command), S_OK);
    const auto link = received(); // One request for the entire group
    QVERIFY(link);
    QCOMPARE(link->action, "compress");
    QStringList files;
    for (const auto& file : link->files) files << QDir::fromNativeSeparators(file);
    files.sort();
    paths.sort();
    QCOMPARE(files, paths);
}

// The signed package keeps the menu in the app folder.
void WindowsTests::menuFindsAppNextToIt() {
    const auto separate = std::exchange(menu_, app_ + "/BitSquashExplorer.dll");
    const auto restore = qScopeGuard([&] { menu_ = separate; });
    QVERIFY(QFile::copy(separate, menu_));
    const auto link = choose("Compress with BitSquash…", {temp_.filePath("one.txt")});
    QVERIFY(link);
    QCOMPARE(link->files.size(), 1);
}

struct PreviewWindow {
    HWND window = CreateWindowExW(0, L"STATIC", L"", WS_OVERLAPPEDWINDOW, 0, 0, 500, 700, nullptr, nullptr,
                                  GetModuleHandleW(nullptr), nullptr);
    ~PreviewWindow() { DestroyWindow(window); }
};

HRESULT showPreview(const Extension& extension, const QString& path, HWND window, ComPtr<IPreviewHandler>& preview) {
    ComPtr<IInitializeWithStream> start;
    ComPtr<IStream> stream;
    auto result = extension.create(previewClass, preview.GetAddressOf());
    if (SUCCEEDED(result)) result = preview.As(&start);
    if (SUCCEEDED(result)) result = SHCreateStreamOnFileEx(nativePath(path).c_str(), STGM_READ | STGM_SHARE_DENY_WRITE,
                                                           0, FALSE, nullptr, &stream);
    if (SUCCEEDED(result)) result = start->Initialize(stream.Get(), STGM_READ);
    RECT area{};
    GetClientRect(window, &area);
    if (SUCCEEDED(result)) result = preview->SetWindow(window, &area);
    return SUCCEEDED(result) ? preview->DoPreview() : result;
}

void WindowsTests::previewListsArchive() {
    QVERIFY(writeFile(temp_.filePath("notes.txt"), "Hello from the preview"));
    const auto path = temp_.filePath("preview.zip");
    QVERIFY(bs::createArchive(std::filesystem::path(nativePath(path)),
                              {std::filesystem::path(nativePath(temp_.filePath("notes.txt")))},
                              bs::ArchiveFormat::Zip, bs::AddOptions{}));
    const Extension extension(BITSQUASH_PREVIEW_DLL);
    {
        const PreviewWindow parent;
        QVERIFY(parent.window);
        ComPtr<IPreviewHandler> preview;
        QCOMPARE(showPreview(extension, path, parent.window, preview), S_OK);
        QTRY_COMPARE_WITH_TIMEOUT(controlTexts(parent.window, "EDIT"), QStringList{"Hello from the preview"}, 15000);
        const auto labels = controlTexts(parent.window, "STATIC");
        QVERIFY2(labels.contains("notes.txt") && labels.contains("1 of 1"), qPrintable(labels.join('|')));
        const auto lists = controls(parent.window, "SysListView32");
        QCOMPARE(lists.size(), size_t(1));
        QCOMPARE(int(SendMessageW(lists.front(), LVM_GETITEMCOUNT, 0, 0)), 1);
        QCOMPARE(preview->Unload(), S_OK);
        QVERIFY(controls(parent.window, "SysListView32").empty());
    }
    QTRY_VERIFY(extension.canUnload());
    QVERIFY(QFile::remove(path)); // Nothing holds the archive open
}

void WindowsTests::previewReportsDamagedArchive() {
    const Extension extension(BITSQUASH_PREVIEW_DLL);
    const PreviewWindow parent;
    ComPtr<IPreviewHandler> preview;
    QCOMPARE(showPreview(extension, temp_.filePath("photos.zip"), parent.window, preview), S_OK);
    QTest::qWait(500);
    const auto lists = controls(parent.window, "SysListView32");
    QCOMPARE(lists.size(), size_t(1));
    QCOMPARE(int(SendMessageW(lists.front(), LVM_GETITEMCOUNT, 0, 0)), 0);
    QCOMPARE(preview->Unload(), S_OK);
}

// Runs in place of BitSquash.exe: writes down what the app would receive.
int recordRequest(const QStringList& arguments) {
    QJsonObject request;
    if (const auto link = bs::parseExplorerArguments(arguments)) {
        request = {{"action", link->action}, {"preset", link->preset}, {"files", QJsonArray::fromStringList(link->files)}};
    }
    const auto path = QCoreApplication::applicationDirPath() + "/request";
    return writeFile(path + ".part", QJsonDocument(request).toJson()) && QFile::rename(path + ".part", path + ".json") ? 0 : 1;
}

} // namespace

int main(int argc, char** argv) {
    if (argc > 1 && QByteArray(argv[1]).startsWith("--explorer")) {
        const QCoreApplication app(argc, argv);
        return recordRequest(app.arguments());
    }
    QApplication app(argc, argv);
    QTemporaryDir settings;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    app.setOrganizationName("BitSquashWindowsTest");
    app.setApplicationName("BitSquashWindowsTest");
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
    WindowsTests suite;
    const int result = QTest::qExec(&suite, argc, argv);
    CoUninitialize();
    return result;
}

#include "windows_tests.moc"
