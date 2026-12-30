#include <windows.h>
#include <shobjidl.h>
#include <commctrl.h>
#include <wrl.h>
#include <wrl/module.h>

#include <archive.h>
#include <archive_entry.h>

#include <atomic>
#include <memory>
#include <string>
#include <vector>

namespace {

using Microsoft::WRL::ClassicCom;
using Microsoft::WRL::RuntimeClass;
using Microsoft::WRL::RuntimeClassFlags;

constexpr ULONG maxPreviewBytes = 16 * 1024 * 1024;
constexpr unsigned maxPreviewEntries = 200;

struct PreviewWork {
    Microsoft::WRL::ComPtr<IStream> marshaled;
    std::atomic<bool> cancelled = false;
    std::atomic<bool> ready = false;
    std::wstring text;
};

std::wstring entryLabel(archive_entry* item) {
    const auto* name = archive_entry_pathname_utf8(item);
    if (!name) return L"(Unreadable file name)";
    const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name, -1, nullptr, 0);
    if (length <= 1 || length > 4096) return L"(Unreadable file name)";
    std::wstring label(length, L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name, -1, label.data(), length);
    label.pop_back();
    for (auto& character : label) {
        if (character < L' ') character = L' ';
    }
    return label;
}

std::wstring archiveListing(IStream* stream, const PreviewWork& work) {
    STATSTG information{};
    if (FAILED(stream->Stat(&information, STATFLAG_NONAME))) return L"Could not read this archive.";
    if (information.cbSize.QuadPart > maxPreviewBytes) return L"Open in BitSquash to preview this large archive.";
    std::vector<unsigned char> bytes(static_cast<size_t>(information.cbSize.QuadPart));
    LARGE_INTEGER start{};
    if (FAILED(stream->Seek(start, STREAM_SEEK_SET, nullptr))) return L"Could not read this archive.";
    size_t offset = 0;
    while (offset < bytes.size()) {
        if (work.cancelled) return {};
        ULONG received = 0;
        const auto result = stream->Read(bytes.data() + offset, static_cast<ULONG>(bytes.size() - offset), &received);
        if (FAILED(result) || !received) return L"Could not read this archive.";
        offset += received;
    }

    std::unique_ptr<archive, decltype(&archive_read_free)> reader(archive_read_new(), archive_read_free);
    if (!reader || archive_read_support_format_zip_seekable(reader.get()) != ARCHIVE_OK ||
        archive_read_open_memory(reader.get(), bytes.data(), bytes.size()) != ARCHIVE_OK) {
        return L"Could not read this ZIP archive.";
    }
    std::wstring listing;
    for (unsigned index = 0; index < maxPreviewEntries; ++index) {
        if (work.cancelled) return {};
        archive_entry* entry = nullptr;
        const auto result = archive_read_next_header(reader.get(), &entry);
        if (result == ARCHIVE_EOF) return listing.empty() ? L"This archive is empty." : listing;
        if (result < ARCHIVE_WARN || !entry) return listing.empty() ? L"Could not read this ZIP archive." : listing;
        listing += entryLabel(entry);
        if (archive_entry_is_encrypted(entry)) listing += L" [encrypted]";
        listing += L"\r\n";
    }
    return listing + L"\r\nOpen in BitSquash to view the complete archive.";
}

struct PreviewThread {
    std::shared_ptr<PreviewWork> work;
    HMODULE module;
};

DWORD WINAPI loadPreview(void* argument) {
    std::unique_ptr<PreviewThread> thread(static_cast<PreviewThread*>(argument));
    const auto module = thread->module;
    auto& work = *thread->work;
    const auto initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (SUCCEEDED(initialized)) {
        {
            Microsoft::WRL::ComPtr<IStream> stream;
            const auto result = CoGetInterfaceAndReleaseStream(work.marshaled.Detach(), IID_PPV_ARGS(&stream));
            try {
                work.text = SUCCEEDED(result) ? archiveListing(stream.Get(), work) : L"Could not read this archive.";
            } catch (...) {
                work.text.clear();
            }
        }
        CoUninitialize();
    }
    work.ready = true;
    thread.reset();
    FreeLibraryAndExitThread(module, 0);
}

class __declspec(uuid("5B18E27E-BAC7-4D1C-BEA3-EBD3918593AD")) Preview final
    : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IInitializeWithStream, IPreviewHandler,
                          IObjectWithSite, IOleWindow> {
public:
    ~Preview() { Unload(); }

    IFACEMETHODIMP Initialize(IStream* stream, DWORD) override {
        if (!stream) return E_INVALIDARG;
        if (stream_) return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
        stream_ = stream;
        return S_OK;
    }
    IFACEMETHODIMP SetWindow(HWND parent, const RECT* rect) override {
        if (!rect) return E_POINTER;
        parent_ = parent;
        if (window_) SetParent(window_, parent);
        return SetRect(rect);
    }
    IFACEMETHODIMP SetRect(const RECT* rect) override {
        if (!rect) return E_POINTER;
        bounds_ = *rect;
        if (window_) MoveWindow(window_, bounds_.left, bounds_.top,
                                bounds_.right - bounds_.left, bounds_.bottom - bounds_.top, TRUE);
        return S_OK;
    }
    IFACEMETHODIMP DoPreview() override {
        if (!parent_ || !stream_) return E_UNEXPECTED;
        if (window_) return S_OK;
        try {
            work_ = std::make_shared<PreviewWork>();
            window_ = CreateWindowExW(0, L"EDIT", L"Loading archive…",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_READONLY,
                bounds_.left, bounds_.top, bounds_.right - bounds_.left, bounds_.bottom - bounds_.top,
                parent_, nullptr, nullptr, nullptr);
            if (!window_ ||
                !SetWindowSubclass(window_, windowProc, 1, reinterpret_cast<DWORD_PTR>(this)) ||
                !SetTimer(window_, 1, 50, nullptr)) {
                Unload();
                return E_FAIL;
            }
            SendMessageW(window_, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
            auto argument = std::make_unique<PreviewThread>();
            argument->work = work_;
            if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                                    reinterpret_cast<PCWSTR>(&loadPreview), &argument->module)) {
                Unload();
                return E_FAIL;
            }
            const auto marshaled = CoMarshalInterThreadInterfaceInStream(IID_IStream, stream_.Get(), &work_->marshaled);
            if (FAILED(marshaled)) {
                FreeLibrary(argument->module);
                Unload();
                return marshaled;
            }
            auto* context = argument.release();
            const HANDLE worker = CreateThread(nullptr, 0, loadPreview, context, 0, nullptr);
            if (!worker) {
                CoReleaseMarshalData(context->work->marshaled.Get());
                FreeLibrary(context->module);
                delete context;
                Unload();
                return E_FAIL;
            }
            CloseHandle(worker);
            return S_OK;
        } catch (...) {
            Unload();
            return E_OUTOFMEMORY;
        }
    }
    IFACEMETHODIMP Unload() override {
        if (work_) work_->cancelled = true;
        work_.reset();
        if (window_) DestroyWindow(window_);
        window_ = nullptr;
        stream_.Reset();
        return S_OK;
    }
    IFACEMETHODIMP SetFocus() override {
        if (!window_) return E_UNEXPECTED;
        ::SetFocus(window_);
        return S_OK;
    }
    IFACEMETHODIMP QueryFocus(HWND* focus) override {
        if (!focus) return E_POINTER;
        *focus = ::GetFocus();
        return S_OK;
    }
    IFACEMETHODIMP TranslateAccelerator(MSG* message) override {
        Microsoft::WRL::ComPtr<IPreviewHandlerFrame> frame;
        return site_ && SUCCEEDED(site_.As(&frame)) ? frame->TranslateAccelerator(message) : S_FALSE;
    }
    IFACEMETHODIMP SetSite(IUnknown* site) override { site_ = site; return S_OK; }
    IFACEMETHODIMP GetSite(REFIID iid, void** value) override {
        if (!value) return E_POINTER;
        *value = nullptr;
        return site_ ? site_.CopyTo(iid, value) : E_FAIL;
    }
    IFACEMETHODIMP GetWindow(HWND* window) override {
        if (!window) return E_POINTER;
        *window = parent_;
        return S_OK;
    }
    IFACEMETHODIMP ContextSensitiveHelp(BOOL) override { return E_NOTIMPL; }
private:
    static LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wParam,
                                       LPARAM lParam, UINT_PTR id, DWORD_PTR context) {
        auto* self = reinterpret_cast<Preview*>(context);
        if (message == WM_TIMER && wParam == 1 && self->work_ && self->work_->ready) {
            KillTimer(window, 1);
            const auto& text = self->work_->text;
            SetWindowTextW(window, text.empty() ? L"Could not read this archive." : text.c_str());
            self->work_.reset();
        } else if (message == WM_NCDESTROY) {
            self->window_ = nullptr;
            RemoveWindowSubclass(window, windowProc, id);
        }
        return DefSubclassProc(window, message, wParam, lParam);
    }

    std::shared_ptr<PreviewWork> work_;
    Microsoft::WRL::ComPtr<IStream> stream_;
    Microsoft::WRL::ComPtr<IUnknown> site_;
    HWND parent_ = nullptr;
    HWND window_ = nullptr;
    RECT bounds_{};
};

CoCreatableClass(Preview);

} // namespace

STDAPI DllGetClassObject(REFCLSID clsid, REFIID iid, void** object) {
    return Microsoft::WRL::Module<Microsoft::WRL::InProc>::GetModule().GetClassObject(clsid, iid, object);
}

STDAPI DllCanUnloadNow() {
    return Microsoft::WRL::Module<Microsoft::WRL::InProc>::GetModule().Terminate() ? S_OK : S_FALSE;
}
