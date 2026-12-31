#include <windows.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <wrl.h>
#include <wrl/module.h>

#include <algorithm>
#include <array>
#include <optional>
#include <vector>
#include <cwchar>
#include <filesystem>
#include <string>
#include <utility>

namespace {

using Microsoft::WRL::ClassicCom;
using Microsoft::WRL::Make;
using Microsoft::WRL::RuntimeClass;
using Microsoft::WRL::RuntimeClassFlags;

struct Action {
    std::wstring title;
    const wchar_t* verb;
    bool archivesOnly;
    std::wstring preset;
};

const std::array actions{
    Action{L"Open in BitSquash", L"open", true},
    Action{L"Compress with BitSquash…", L"compress", false},
    Action{L"Extract with BitSquash…", L"extract", true},
    Action{L"Extract here", L"extract-here", true},
    Action{L"Extract to Desktop", L"extract-desktop", true},
    Action{L"Test archives", L"test", true},
    Action{L"Collect checksums", L"checksums", false},
};

// The order of the Right-click menu choices in Settings.
enum MenuLevel { NoMenus, BasicMenus, AdvancedMenus };

int menuLevel() {
    constexpr auto key = LR"(Software\BitSquash\BitSquash\preferences\prefs-explorer)";
    // QSettings picks the registry type from the size of the number.
    unsigned long long number = 0;
    DWORD bytes = sizeof(number);
    if (RegGetValueW(HKEY_CURRENT_USER, key, L"right-click-menu", RRF_RT_REG_DWORD | RRF_RT_REG_QWORD,
                     nullptr, &number, &bytes) == ERROR_SUCCESS) {
        return static_cast<int>(number);
    }
    wchar_t text[16]{};
    bytes = sizeof(text);
    if (RegGetValueW(HKEY_CURRENT_USER, key, L"right-click-menu", RRF_RT_REG_SZ, nullptr, text, &bytes) == ERROR_SUCCESS) {
        return _wtoi(text);
    }
    return AdvancedMenus;
}

std::vector<Action> menuActions() {
    const bool advanced = menuLevel() != BasicMenus;
    std::vector<Action> result;
    for (const auto& action : actions) {
        const std::wstring_view verb(action.verb);
        if (advanced || (verb != L"test" && verb != L"checksums")) result.push_back(action);
    }
    if (!advanced) return result;
    for (const auto* key : {L"save-presets", L"extract-presets"}) {
        const bool extracting = std::wstring_view(key) == L"extract-presets";
        std::array<wchar_t, 8192> values{};
        DWORD bytes = sizeof(values);
        if (RegGetValueW(HKEY_CURRENT_USER, LR"(Software\BitSquash\BitSquash\extensions)",
                         key, RRF_RT_REG_MULTI_SZ, nullptr, values.data(), &bytes) != ERROR_SUCCESS) continue;
        const wchar_t* entry = values.data();
        const auto* end = entry + bytes / sizeof(wchar_t);
        for (unsigned count = 0; count < 12 && entry < end && *entry; ++count) {
            const auto* terminator = std::find(entry, end, L'\0');
            if (terminator == end) break;
            const std::wstring_view row(entry, terminator - entry);
            const auto separator = row.find(L'|');
            if (separator != row.npos && separator > 0 && separator + 1 < row.size()) {
                const auto title = extracting ? L"Extract with " : L"Compress with ";
                result.push_back({title + std::wstring(row.substr(separator + 1)),
                                  extracting ? L"extract" : L"compress", extracting,
                                  std::wstring(row.substr(0, separator))});
            }
            entry = terminator + 1;
        }
    }
    return result;
}

HMODULE moduleHandle = nullptr;

std::wstring quote(const std::wstring& value) {
    std::wstring result = L"\"";
    size_t slashes = 0;
    for (const wchar_t character : value) {
        if (character == L'\\') {
            ++slashes;
            continue;
        }
        result.append(character == L'"' ? slashes * 2 + 1 : slashes, L'\\');
        slashes = 0;
        result += character;
    }
    result.append(slashes * 2, L'\\');
    return result + L'"';
}

bool supportsArchive(PCWSTR name) {
    PCWSTR extension = PathFindExtensionW(name);
    constexpr const wchar_t* extensions[]{L".zip", L".7z", L".tar", L".gz", L".bz2",
        L".xz", L".zst", L".br", L".rar", L".cab", L".iso", L".tgz"};
    for (auto candidate : extensions) {
        if (_wcsicmp(extension, candidate) == 0) return true;
    }
    return false;
}

HRESULT selectionState(IShellItemArray* items, const Action& action, EXPCMDSTATE* state) {
    *state = ECS_HIDDEN;
    DWORD count = 0;
    if (!items || FAILED(items->GetCount(&count)) || !count) return S_OK;
    for (DWORD index = 0; index < count; ++index) {
        Microsoft::WRL::ComPtr<IShellItem> item;
        if (FAILED(items->GetItemAt(index, &item))) return S_OK;
        SFGAOF attributes = 0;
        if (FAILED(item->GetAttributes(SFGAO_FILESYSTEM | SFGAO_FOLDER | SFGAO_STREAM, &attributes)) ||
            !(attributes & SFGAO_FILESYSTEM)) return S_OK;
        if (!action.archivesOnly) continue;
        // Explorer can browse ZIP files, so it calls them folders too. Only files have a stream.
        if ((attributes & SFGAO_FOLDER) && !(attributes & SFGAO_STREAM)) return S_OK;
        PWSTR name = nullptr;
        if (FAILED(item->GetDisplayName(SIGDN_PARENTRELATIVEPARSING, &name))) return S_OK;
        const bool supported = supportsArchive(name);
        CoTaskMemFree(name);
        if (!supported) return S_OK;
    }
    *state = ECS_ENABLED;
    return S_OK;
}

HRESULT writeRequest(const std::wstring& payload, std::wstring& path) {
    constexpr size_t maxUnits = 2 * 1024 * 1024;
    if (payload.size() > maxUnits) return HRESULT_FROM_WIN32(ERROR_BUFFER_OVERFLOW);
    std::wstring directory(32768, L'\0');
    const DWORD length = GetTempPathW(static_cast<DWORD>(directory.size()), directory.data());
    if (!length || length >= directory.size()) return E_FAIL;
    directory.resize(length);
    GUID id{};
    if (FAILED(CoCreateGuid(&id))) return E_FAIL;
    wchar_t uuid[40]{};
    if (!StringFromGUID2(id, uuid, static_cast<int>(std::size(uuid)))) return E_FAIL;
    path = directory + L"BitSquash-Explorer-" + uuid + L".request";
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                    FILE_ATTRIBUTE_TEMPORARY, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        path.clear();
        return HRESULT_FROM_WIN32(GetLastError());
    }
    const DWORD byteCount = static_cast<DWORD>(payload.size() * sizeof(wchar_t));
    DWORD written = 0;
    const bool success = WriteFile(file, payload.data(), byteCount, &written, nullptr) && written == byteCount;
    CloseHandle(file);
    if (success) return S_OK;
    DeleteFileW(path.c_str());
    path.clear();
    return E_FAIL;
}

HRESULT invoke(IShellItemArray* items, const Action& action) {
    EXPCMDSTATE state;
    selectionState(items, action, &state);
    if (state != ECS_ENABLED) return E_INVALIDARG;
    std::wstring modulePath(32768, L'\0');
    const auto length = GetModuleFileNameW(moduleHandle, modulePath.data(), static_cast<DWORD>(modulePath.size()));
    if (!length || length == modulePath.size()) return E_FAIL;
    modulePath.resize(length);
    // The Windows package keeps this DLL next to the app. The classic menu has it in a folder of its own beside "app".
    const auto folder = std::filesystem::path(modulePath).parent_path();
    auto executable = folder / L"BitSquash.exe";
    if (!PathFileExistsW(executable.c_str())) executable = folder.parent_path() / L"app" / L"BitSquash.exe";
    auto arguments = quote(executable.native()) + L" --explorer " + action.verb;
    if (!action.preset.empty()) arguments += L" --preset " + quote(action.preset);
    arguments += L" --";
    std::wstring payload;
    payload.append(action.verb);
    payload.push_back(L'\0');
    payload.append(action.preset);
    DWORD count = 0;
    HRESULT result = items->GetCount(&count);
    if (FAILED(result)) return result;
    for (DWORD index = 0; index < count; ++index) {
        Microsoft::WRL::ComPtr<IShellItem> item;
        if (FAILED(result = items->GetItemAt(index, &item))) return result;
        PWSTR name = nullptr;
        if (FAILED(result = item->GetDisplayName(SIGDN_FILESYSPATH, &name))) return result;
        if (arguments.size() < 32767) arguments += L' ' + quote(name);
        payload.push_back(L'\0');
        payload.append(name);
        CoTaskMemFree(name);
        if (payload.size() > 2 * 1024 * 1024) return HRESULT_FROM_WIN32(ERROR_BUFFER_OVERFLOW);
    }
    std::wstring request;
    if (arguments.size() >= 32767) {
        result = writeRequest(payload, request);
        if (FAILED(result)) return result;
        arguments = quote(executable.native()) + L" --explorer-request " + quote(request);
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(executable.c_str(), arguments.data(), nullptr, nullptr, FALSE,
                        0, nullptr, nullptr, &startup, &process)) {
        const HRESULT error = HRESULT_FROM_WIN32(GetLastError());
        if (!request.empty()) DeleteFileW(request.c_str());
        return error;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return S_OK;
}

class Command;
class CommandList final : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IEnumExplorerCommand> {
public:
    explicit CommandList(std::vector<Action> items, size_t index = 0) : items_(std::move(items)), index_(index) {}
    IFACEMETHODIMP Next(ULONG count, IExplorerCommand** commands, ULONG* fetched) override;
    IFACEMETHODIMP Skip(ULONG count) override {
        const auto remaining = items_.size() - index_;
        index_ += (std::min)(remaining, static_cast<size_t>(count));
        return count <= remaining ? S_OK : S_FALSE;
    }
    IFACEMETHODIMP Reset() override { index_ = 0; return S_OK; }
    IFACEMETHODIMP Clone(IEnumExplorerCommand** output) override {
        try {
            auto copy = Make<CommandList>(items_, index_);
            return copy ? copy.CopyTo(output) : E_OUTOFMEMORY;
        } catch (...) {
            return E_OUTOFMEMORY;
        }
    }
private:
    std::vector<Action> items_;
    size_t index_;
};

class __declspec(uuid("C529EFFD-70CC-4F80-8F41-DAAC3D5F3DF3")) Command final
    : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IExplorerCommand> {
public:
    explicit Command(std::optional<Action> action = {}) : action_(std::move(action)) {}
    IFACEMETHODIMP GetTitle(IShellItemArray*, PWSTR* title) override {
        return SHStrDupW(action_ ? action_->title.c_str() : L"BitSquash", title);
    }
    IFACEMETHODIMP GetIcon(IShellItemArray*, PWSTR* icon) override { *icon = nullptr; return E_NOTIMPL; }
    IFACEMETHODIMP GetToolTip(IShellItemArray*, PWSTR* tip) override { *tip = nullptr; return E_NOTIMPL; }
    IFACEMETHODIMP GetCanonicalName(GUID* name) override { *name = __uuidof(Command); return S_OK; }
    IFACEMETHODIMP GetState(IShellItemArray* items, BOOL, EXPCMDSTATE* state) override {
        if (!action_ && state && menuLevel() == NoMenus) {
            *state = ECS_HIDDEN;
            return S_OK;
        }
        return selectionState(items, action_ ? *action_ : actions[1], state);
    }
    IFACEMETHODIMP Invoke(IShellItemArray* items, IBindCtx*) override {
        try {
            return action_ ? invoke(items, *action_) : E_NOTIMPL;
        } catch (...) {
            return E_FAIL;
        }
    }
    IFACEMETHODIMP GetFlags(EXPCMDFLAGS* flags) override {
        *flags = action_ ? ECF_DEFAULT : ECF_HASSUBCOMMANDS;
        return S_OK;
    }
    IFACEMETHODIMP EnumSubCommands(IEnumExplorerCommand** output) override {
        *output = nullptr;
        if (action_) return E_NOTIMPL;
        auto list = Make<CommandList>(menuActions());
        return list ? list.CopyTo(output) : E_OUTOFMEMORY;
    }
private:
    std::optional<Action> action_;
};

HRESULT CommandList::Next(ULONG count, IExplorerCommand** commands, ULONG* fetched) {
    if (!commands || (!fetched && count != 1)) return E_POINTER;
    ULONG moved = 0;
    while (moved < count && index_ < items_.size()) {
        auto command = Make<Command>(items_[index_]);
        if (!command) break;
        commands[moved++] = command.Detach();
        ++index_;
    }
    if (fetched) *fetched = moved;
    return moved == count ? S_OK : S_FALSE;
}

CoCreatableClass(Command);

} // namespace

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        moduleHandle = instance;
        DisableThreadLibraryCalls(instance);
    }
    return TRUE;
}

STDAPI DllGetClassObject(REFCLSID clsid, REFIID iid, void** object) {
    return Microsoft::WRL::Module<Microsoft::WRL::InProc>::GetModule().GetClassObject(clsid, iid, object);
}

STDAPI DllCanUnloadNow() {
    return Microsoft::WRL::Module<Microsoft::WRL::InProc>::GetModule().Terminate() ? S_OK : S_FALSE;
}
