#include <windows.h>
#include <shobjidl.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <uxtheme.h>
#include <wrl.h>
#include <wrl/module.h>

#include "PreviewArchive.h"
#include "PreviewIcon.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// Version 6 of the common controls draws the themed list.
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

namespace {

using Microsoft::WRL::ClassicCom;
using Microsoft::WRL::RuntimeClass;
using Microsoft::WRL::RuntimeClassFlags;

constexpr UINT slideMilliseconds = 4000;
constexpr UINT_PTR pollTimer = 1;
constexpr UINT_PTR slideTimer = 2;

struct Slide {
    slides::Kind kind = slides::Kind::None; // None shows the message.
    slides::Picture picture;
    std::wstring text;
    std::wstring message;
    bool squash = true; // Shows that BitSquash looked at the file.
    bool warning = false;
};

struct Request {
    unsigned generation = 0;
    std::uint64_t index = 0;
    std::uint64_t bytes = 0;
    slides::Kind kind = slides::Kind::None;
};

// Shared by the window and the thread that reads the archive.
struct PreviewWork : PreviewState {
    Microsoft::WRL::ComPtr<IStream> marshaled;
    COLORREF background = 0;
    std::mutex mutex;
    std::condition_variable wake;
    std::optional<Request> request;
    std::optional<std::vector<PreviewRow>> rows;
    std::optional<Slide> slide;
    unsigned slideGeneration = 0;
    std::wstring problem; // Set when the archive cannot be read.
};

Slide loadingSlide() {
    Slide slide;
    slide.message = L"Loading archive…";
    slide.squash = false;
    return slide;
}

Slide tooLarge(std::uint64_t bytes) {
    Slide slide;
    slide.warning = true;
    slide.message = L"This file is too large to preview.";
    // The size of a single compressed file is only known up to the limit.
    if (bytes > maxFileBytes + 1) slide.message += L'\n' + sizeText(bytes);
    return slide;
}

Slide makeSlide(PreviewArchive& archive, const Request& request, const PreviewWork& work) {
    if (request.bytes > maxFileBytes) return tooLarge(request.bytes);
    Slide slide;
    slide.message = L"This file could not be previewed.";
    const bool text = request.kind == slides::Kind::Text;
    const bool cut = text && request.bytes > maxTextBytes;
    std::vector<std::uint8_t> bytes;
    if (!archive.read(request.index, static_cast<size_t>(cut ? maxTextBytes : request.bytes), bytes)) return slide;
    if (text) {
        if (slides::readText(bytes, cut, slide.text)) slide.kind = slides::Kind::Text;
        return slide;
    }
    std::vector<std::uint8_t> page;
    const bool pdf = request.kind == slides::Kind::Pdf;
    if (bytes.empty() || (pdf && !slides::renderPdf(bytes, page))) return slide;
    const auto outcome = slides::readPicture(pdf ? page : bytes, work.background, slide.picture);
    if (outcome == slides::Outcome::TooLarge) return tooLarge(request.bytes);
    if (outcome == slides::Outcome::Ready) slide.kind = slides::Kind::Image;
    return slide;
}

void readArchive(IStream* stream, PreviewWork& work) {
    const auto archive = PreviewArchive::open(stream, work);
    std::vector<PreviewRow> rows;
    const bool listed = archive && archive->list(rows);
    {
        const std::lock_guard lock(work.mutex);
        if (!listed) work.problem = L"Could not read this archive.";
        work.rows = std::move(rows);
    }
    while (listed) {
        Request request;
        {
            std::unique_lock lock(work.mutex);
            work.wake.wait(lock, [&work] { return work.cancelled || work.request; });
            if (work.cancelled) return;
            request = *std::exchange(work.request, std::nullopt);
        }
        Slide slide;
        try {
            slide = makeSlide(*archive, request, work);
        } catch (...) {
            slide = {};
            slide.message = L"This file could not be previewed.";
        }
        const std::lock_guard lock(work.mutex);
        work.slide = std::move(slide);
        work.slideGeneration = request.generation;
    }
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
    bool read = false;
    if (SUCCEEDED(initialized)) {
        {
            Microsoft::WRL::ComPtr<IStream> stream;
            if (SUCCEEDED(CoGetInterfaceAndReleaseStream(work.marshaled.Detach(), IID_PPV_ARGS(&stream)))) {
                try {
                    readArchive(stream.Get(), work);
                    read = true;
                } catch (...) {
                }
            }
        }
        CoUninitialize();
    }
    if (!read) {
        const std::lock_guard lock(work.mutex);
        work.problem = L"Could not read this archive.";
        work.rows.emplace();
    }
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
            // A plain static control holds the rest, so the DLL has no window class to unregister.
            window_ = CreateWindowExW(WS_EX_CONTROLPARENT, L"STATIC", nullptr, WS_CHILD | WS_CLIPCHILDREN,
                bounds_.left, bounds_.top, bounds_.right - bounds_.left, bounds_.bottom - bounds_.top,
                parent_, nullptr, nullptr, nullptr);
            if (!window_ ||
                !SetWindowSubclass(window_, windowProc, 1, reinterpret_cast<DWORD_PTR>(this)) ||
                !createControls() || !SetTimer(window_, pollTimer, 40, nullptr)) {
                Unload();
                return E_FAIL;
            }
            ShowWindow(window_, SW_SHOWNA);
            work_->background = backColor_;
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
        if (work_) {
            {
                const std::lock_guard lock(work_->mutex);
                work_->cancelled = true;
            }
            work_->wake.notify_all();
        }
        work_.reset();
        if (window_) DestroyWindow(window_);
        window_ = list_ = caption_ = counter_ = text_ = previous_ = play_ = next_ = nullptr;
        for (auto* font : {&font_, &glyphs_, &fixed_}) {
            if (*font) DeleteObject(*font);
            *font = nullptr;
        }
        if (background_) DeleteObject(background_);
        background_ = nullptr;
        for (auto* icon : {&warning_, &squash_}) {
            if (*icon) DestroyIcon(*icon);
            *icon = nullptr;
        }
        rows_.clear();
        slides_.clear();
        icons_.clear();
        slide_ = loadingSlide();
        current_ = -1;
        shownProgress_ = 0;
        waiting_ = playing_ = false;
        stream_.Reset();
        return S_OK;
    }
    IFACEMETHODIMP SetFocus() override {
        if (!window_) return E_UNEXPECTED;
        ::SetFocus(IsWindowVisible(list_) ? list_ : play_);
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
    int scaled(int value) const { return MulDiv(value, static_cast<int>(GetDpiForWindow(window_)), USER_DEFAULT_SCREEN_DPI); }

    void chooseColors() {
        HIGHCONTRASTW contrast{sizeof(contrast)};
        const bool highContrast = SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) &&
                                  (contrast.dwFlags & HCF_HIGHCONTRASTON);
        DWORD light = 1;
        DWORD bytes = sizeof(light);
        RegGetValueW(HKEY_CURRENT_USER, LR"(Software\Microsoft\Windows\CurrentVersion\Themes\Personalize)",
                     L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &bytes);
        dark_ = !highContrast && !light;
        textColor_ = dark_ ? RGB(240, 240, 240) : GetSysColor(COLOR_WINDOWTEXT);
        backColor_ = dark_ ? RGB(32, 32, 32) : GetSysColor(COLOR_WINDOW);
        stripeColor_ = dark_ ? RGB(43, 43, 43) : highContrast ? backColor_ : RGB(245, 247, 250);
        currentColor_ = dark_ ? RGB(0, 74, 135) : highContrast ? GetSysColor(COLOR_HIGHLIGHT) : RGB(204, 232, 255);
        currentTextColor_ = highContrast ? GetSysColor(COLOR_HIGHLIGHTTEXT) : textColor_;
        pressedColor_ = dark_ ? RGB(70, 70, 70) : highContrast ? backColor_ : RGB(220, 224, 230);
        background_ = CreateSolidBrush(backColor_);
    }

    HWND addControl(const wchar_t* type, const wchar_t* title, DWORD style, HFONT font) {
        const HWND control = CreateWindowExW(0, type, title, WS_CHILD | style, 0, 0, 0, 0, window_, nullptr, nullptr, nullptr);
        if (control) SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
        return control;
    }

    HFONT makeFont(const wchar_t* face, int size) {
        return CreateFontW(-scaled(size), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                           CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, face);
    }

    bool createControls() {
        chooseColors();
        LOGFONTW face{};
        if (SystemParametersInfoForDpi(SPI_GETICONTITLELOGFONT, sizeof(face), &face, 0, GetDpiForWindow(window_))) {
            font_ = CreateFontIndirectW(&face);
        }
        glyphs_ = makeFont(L"Segoe MDL2 Assets", 14);
        fixed_ = makeFont(L"Consolas", 12);
        LoadIconWithScaleDown(nullptr, IDI_WARNING, scaled(36), scaled(36), &warning_);
        HMODULE module = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<PCWSTR>(&loadPreview), &module);
        LoadIconWithScaleDown(module, MAKEINTRESOURCEW(IDI_SQUASH), scaled(72), scaled(72), &squash_);
        const wchar_t* theme = dark_ ? L"DarkMode_Explorer" : L"Explorer";

        text_ = addControl(L"EDIT", nullptr, WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_READONLY, fixed_);
        previous_ = addControl(L"BUTTON", L"Previous", WS_VISIBLE | WS_TABSTOP | WS_DISABLED | BS_OWNERDRAW, glyphs_);
        play_ = addControl(L"BUTTON", L"Play", WS_VISIBLE | WS_TABSTOP | WS_DISABLED | BS_OWNERDRAW, glyphs_);
        next_ = addControl(L"BUTTON", L"Next", WS_VISIBLE | WS_TABSTOP | WS_DISABLED | BS_OWNERDRAW, glyphs_);
        counter_ = addControl(L"STATIC", nullptr, WS_VISIBLE | SS_RIGHT | SS_CENTERIMAGE | SS_NOPREFIX, font_);
        caption_ = addControl(L"STATIC", nullptr, WS_VISIBLE | SS_PATHELLIPSIS | SS_CENTERIMAGE | SS_NOPREFIX, font_);
        list_ = addControl(WC_LISTVIEWW, L"Archive contents", WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_OWNERDATA | LVS_SINGLESEL |
                           LVS_SHOWSELALWAYS | LVS_SHAREIMAGELISTS | LVS_NOSORTHEADER, font_);
        if (!text_ || !previous_ || !play_ || !next_ || !counter_ || !caption_ || !list_ ||
            !SetWindowSubclass(list_, listProc, 1, reinterpret_cast<DWORD_PTR>(this))) return false;
        SendMessageW(text_, EM_SETLIMITTEXT, 0, 0);
        SetWindowTheme(text_, theme, nullptr);
        SetWindowTheme(list_, theme, nullptr);
        if (dark_) SetWindowTheme(ListView_GetHeader(list_), L"DarkMode_ItemsView", nullptr);
        ListView_SetExtendedListViewStyle(list_, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
        ListView_SetBkColor(list_, backColor_);
        ListView_SetTextBkColor(list_, backColor_);
        ListView_SetTextColor(list_, textColor_);
        SHFILEINFOW info{};
        const auto images = SHGetFileInfoW(L"file", FILE_ATTRIBUTE_NORMAL, &info, sizeof(info),
                                           SHGFI_USEFILEATTRIBUTES | SHGFI_SYSICONINDEX | SHGFI_SMALLICON);
        ListView_SetImageList(list_, reinterpret_cast<HIMAGELIST>(images), LVSIL_SMALL);
        const struct { const wchar_t* title; int width; int format; } columns[]{
            {L"Name", 190, LVCFMT_LEFT}, {L"Size", 70, LVCFMT_RIGHT}, {L"Modified", 135, LVCFMT_LEFT}};
        int index = 0;
        for (const auto& item : columns) {
            LVCOLUMNW column{};
            column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
            column.pszText = const_cast<wchar_t*>(item.title);
            column.cx = scaled(item.width);
            column.fmt = item.format;
            ListView_InsertColumn(list_, index++, &column);
        }
        layout();
        return true;
    }

    // From top to bottom: the slide, its path, the buttons and the folders of the archive.
    void layout() {
        if (!list_) return;
        RECT area{};
        GetClientRect(window_, &area);
        const int width = area.right;
        const int row = scaled(28);
        const int margin = scaled(8);
        const bool showList = area.bottom >= scaled(320);
        const int listHeight = showList ? area.bottom * 2 / 5 : 0;
        const int bar = (std::max)(0, static_cast<int>(area.bottom) - listHeight - 2 * row);
        slideArea_ = {0, 0, width, bar};
        const int button = scaled(36);
        MoveWindow(text_, margin, margin, (std::max)(0, width - margin), (std::max)(0, bar - margin), TRUE);
        MoveWindow(caption_, margin, bar, (std::max)(0, width - 2 * margin), row, TRUE);
        MoveWindow(previous_, margin, bar + row, button, row, TRUE);
        MoveWindow(play_, margin + button, bar + row, button, row, TRUE);
        MoveWindow(next_, margin + 2 * button, bar + row, button, row, TRUE);
        const int left = 2 * margin + 3 * button;
        MoveWindow(counter_, left, bar + row, (std::max)(0, width - left - margin), row, TRUE);
        MoveWindow(list_, 0, area.bottom - listHeight, width, listHeight, TRUE);
        ShowWindow(list_, showList ? SW_SHOWNA : SW_HIDE);
        if (current_ >= 0) {
            // The list keeps an odd position when it grows from nothing.
            ListView_EnsureVisible(list_, 0, FALSE);
            ListView_EnsureVisible(list_, current_, FALSE);
        }
        InvalidateRect(window_, nullptr, FALSE);
    }

    void showSlide(Slide slide) {
        slide_ = std::move(slide);
        const bool text = slide_.kind == slides::Kind::Text;
        if (text) SetWindowTextW(text_, slide_.text.c_str());
        ShowWindow(text_, text ? SW_SHOWNA : SW_HIDE);
        InvalidateRect(window_, &slideArea_, FALSE);
    }

    void showMessage(const wchar_t* message) {
        Slide slide;
        slide.message = message;
        showSlide(std::move(slide));
    }

    void setPlaying(bool playing) {
        playing_ = playing && slides_.size() > 1;
        SetWindowTextW(play_, playing_ ? L"Pause" : L"Play");
        InvalidateRect(play_, nullptr, FALSE);
        KillTimer(window_, slideTimer);
        if (playing_ && !waiting_) SetTimer(window_, slideTimer, slideMilliseconds, nullptr);
    }

    void setCurrent(int index) {
        const int before = std::exchange(current_, index);
        if (before >= 0) ListView_RedrawItems(list_, before, before);
        ListView_RedrawItems(list_, index, index);
    }

    // Shows one file. The previous slide stays until the new one is ready.
    void showRow(int index) {
        const auto& row = rows_[index];
        setCurrent(index);
        ++generation_;
        waiting_ = false;
        KillTimer(window_, slideTimer);
        SetWindowTextW(caption_, row.path.c_str());
        const auto place = std::lower_bound(slides_.begin(), slides_.end(), index);
        const bool isSlide = place != slides_.end() && *place == index;
        SetWindowTextW(counter_, isSlide ? (std::to_wstring(place - slides_.begin() + 1) + L" of " +
                                            std::to_wstring(slides_.size())).c_str() : L"");
        if (row.encrypted) return showMessage(L"This file is encrypted. Open the archive in BitSquash to see it.");
        if (row.bytes == 0) return showMessage(L"This file is empty.");
        if (row.kind == slides::Kind::None) return showMessage(L"Unsupported format");
        waiting_ = true;
        {
            const std::lock_guard lock(work_->mutex);
            work_->request = Request{generation_, row.index, row.bytes, row.kind};
        }
        work_->wake.notify_all();
        SetTimer(window_, pollTimer, 40, nullptr);
    }

    void selectRow(int index) {
        selecting_ = true;
        ListView_SetItemState(list_, index, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        ListView_EnsureVisible(list_, index, FALSE);
        selecting_ = false;
    }

    // Goes to the next or previous slide in folder order, and around at the ends.
    void step(int offset) {
        if (slides_.empty()) return;
        const auto count = static_cast<ptrdiff_t>(slides_.size());
        const auto after = std::upper_bound(slides_.begin(), slides_.end(), current_) - slides_.begin();
        const auto from = std::lower_bound(slides_.begin(), slides_.end(), current_) - slides_.begin();
        const auto target = offset > 0 ? after % count : (from - 1 + count) % count;
        selectRow(slides_[target]);
        showRow(slides_[target]);
    }

    void chooseRow(int index) {
        setPlaying(false);
        if (!rows_[index].directory) return showRow(index);
        // A folder shows the first slide inside it.
        const auto first = std::upper_bound(slides_.begin(), slides_.end(), index);
        if (first != slides_.end() && rows_[*first].path.starts_with(rows_[index].path + L'/')) return showRow(*first);
        ++generation_;
        waiting_ = false;
        setCurrent(index);
        SetWindowTextW(caption_, rows_[index].path.c_str());
        SetWindowTextW(counter_, L"");
        showMessage(L"Nothing in this folder can be previewed.");
    }

    // Takes what the reading thread has finished.
    void poll() {
        if (!work_) return;
        std::optional<std::vector<PreviewRow>> rows;
        std::optional<Slide> slide;
        std::wstring problem;
        bool current = false;
        {
            const std::lock_guard lock(work_->mutex);
            rows.swap(work_->rows);
            slide.swap(work_->slide);
            problem = work_->problem;
            current = work_->slideGeneration == generation_;
        }
        if (rows) {
            KillTimer(window_, pollTimer);
            rows_ = std::move(*rows);
            for (int index = 0; index < static_cast<int>(rows_.size()); ++index) {
                if (rows_[index].kind != slides::Kind::None && !rows_[index].encrypted && rows_[index].bytes > 0) slides_.push_back(index);
            }
            ListView_SetItemCountEx(list_, static_cast<int>(rows_.size()), 0);
            for (const HWND button : {previous_, play_, next_}) EnableWindow(button, slides_.size() > 1);
            if (!problem.empty()) showMessage(problem.c_str());
            else if (rows_.empty()) showMessage(L"This archive is empty.");
            else if (slides_.empty()) showMessage(L"Nothing in this archive can be previewed.");
            else {
                step(1);
                setPlaying(true);
            }
        } else if (slide && current && waiting_) {
            KillTimer(window_, pollTimer);
            waiting_ = false;
            showSlide(std::move(*slide));
            setPlaying(playing_);
        } else if (current_ < 0 && rows_.empty()) {
            // Large archives take a while, so show that something happens.
            const unsigned found = work_->progress;
            if (found >= 1000 && found / 1000 != shownProgress_) {
                shownProgress_ = found / 1000;
                auto slide = loadingSlide();
                slide.message += L'\n' + std::to_wstring(found) + L" items";
                showSlide(std::move(slide));
            }
        }
    }

    int iconFor(const PreviewRow& row) {
        const std::wstring key = row.directory ? L"/" : PathFindExtensionW(row.name.c_str());
        const auto known = icons_.find(key);
        if (known != icons_.end()) return known->second;
        SHFILEINFOW info{};
        SHGetFileInfoW(row.directory ? L"folder" : (L"file" + key).c_str(),
                       row.directory ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL, &info, sizeof(info),
                       SHGFI_USEFILEATTRIBUTES | SHGFI_SYSICONINDEX | SHGFI_SMALLICON);
        return icons_[key] = info.iIcon;
    }

    LRESULT listNotification(NMHDR* header) {
        if (header->code == LVN_GETDISPINFOW) {
            auto& item = reinterpret_cast<NMLVDISPINFOW*>(header)->item;
            if (item.iItem < 0 || static_cast<size_t>(item.iItem) >= rows_.size()) return 0;
            auto& row = rows_[item.iItem];
            if (item.mask & LVIF_TEXT) {
                const std::wstring* cells[]{&row.name, &row.size, &row.modified};
                item.pszText = const_cast<wchar_t*>(cells[item.iSubItem]->c_str());
            }
            if (item.mask & LVIF_IMAGE) {
                if (row.icon < 0) row.icon = iconFor(row);
                item.iImage = row.icon;
            }
            if (item.mask & LVIF_INDENT) item.iIndent = (std::min)(row.depth, 8);
        } else if (header->code == LVN_ITEMCHANGED) {
            const auto* change = reinterpret_cast<NMLISTVIEW*>(header);
            if (!selecting_ && change->iItem >= 0 && (change->uNewState & LVIS_SELECTED) && !(change->uOldState & LVIS_SELECTED)) {
                chooseRow(change->iItem);
            }
        } else if (header->code == NM_CUSTOMDRAW) {
            auto* draw = reinterpret_cast<NMLVCUSTOMDRAW*>(header);
            if (draw->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
            if (draw->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
                // The theme's own selection is hard to see while the list is not in use.
                draw->nmcd.uItemState &= ~static_cast<UINT>(CDIS_SELECTED);
                const bool shown = static_cast<int>(draw->nmcd.dwItemSpec) == current_;
                draw->clrText = shown ? currentTextColor_ : textColor_;
                draw->clrTextBk = shown ? currentColor_ : draw->nmcd.dwItemSpec % 2 ? stripeColor_ : backColor_;
                return CDRF_NEWFONT;
            }
        }
        return 0;
    }

    void drawButton(const DRAWITEMSTRUCT& item) {
        const HBRUSH fill = CreateSolidBrush(item.itemState & ODS_SELECTED ? pressedColor_ : backColor_);
        FillRect(item.hDC, &item.rcItem, fill);
        DeleteObject(fill);
        const wchar_t* glyph = item.hwndItem == previous_ ? L"\xE892" : item.hwndItem == next_ ? L"\xE893" : playing_ ? L"\xE769" : L"\xE768";
        const auto old = SelectObject(item.hDC, glyphs_);
        SetBkMode(item.hDC, TRANSPARENT);
        SetTextColor(item.hDC, item.itemState & ODS_DISABLED ? GetSysColor(COLOR_GRAYTEXT) : textColor_);
        RECT place = item.rcItem;
        DrawTextW(item.hDC, glyph, 1, &place, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(item.hDC, old);
        if ((item.itemState & ODS_FOCUS) && !(item.itemState & ODS_NOFOCUSRECT)) DrawFocusRect(item.hDC, &item.rcItem);
    }

    void drawSlide(HDC target) {
        if (slide_.kind == slides::Kind::Text) return;
        RECT place = slideArea_;
        InflateRect(&place, -scaled(8), -scaled(8));
        const int width = place.right - place.left;
        const int height = place.bottom - place.top;
        if (width <= 0 || height <= 0) return;
        if (slide_.kind == slides::Kind::Image) {
            const auto& picture = slide_.picture;
            // Small pictures keep their size.
            const double scale = (std::min)({static_cast<double>(width) / picture.width,
                                             static_cast<double>(height) / picture.height, scaled(100) / 100.0});
            const int shownWidth = (std::max)(1, static_cast<int>(picture.width * scale));
            const int shownHeight = (std::max)(1, static_cast<int>(picture.height * scale));
            BITMAPINFO info{};
            info.bmiHeader.biSize = sizeof(info.bmiHeader);
            info.bmiHeader.biWidth = picture.width;
            info.bmiHeader.biHeight = -picture.height;
            info.bmiHeader.biPlanes = 1;
            info.bmiHeader.biBitCount = 32;
            SetStretchBltMode(target, HALFTONE);
            SetBrushOrgEx(target, 0, 0, nullptr);
            StretchDIBits(target, place.left + (width - shownWidth) / 2, place.top + (height - shownHeight) / 2, shownWidth, shownHeight,
                          0, 0, picture.width, picture.height, picture.pixels.data(), &info, DIB_RGB_COLORS, SRCCOPY);
            return;
        }
        const auto old = SelectObject(target, font_);
        SetBkMode(target, TRANSPARENT);
        SetTextColor(target, textColor_);
        RECT text = place;
        DrawTextW(target, slide_.message.c_str(), -1, &text, DT_CENTER | DT_WORDBREAK | DT_NOPREFIX | DT_CALCRECT);
        const int icon = slide_.squash && squash_ && height >= scaled(130) ? scaled(72) : 0;
        const int gap = icon ? scaled(12) : 0;
        int top = place.top + (std::max)(0, (height - icon - gap - static_cast<int>(text.bottom - text.top)) / 2);
        if (icon) DrawIconEx(target, place.left + (width - icon) / 2, top, squash_, icon, icon, 0, nullptr, DI_NORMAL);
        if (slide_.warning && warning_) {
            // The warning sits on the corner of the squash.
            const int badge = scaled(36);
            const int left = icon ? place.left + (width + icon) / 2 - badge * 2 / 3 : place.left + (width - badge) / 2;
            DrawIconEx(target, left, icon ? top + icon - badge : place.top, warning_, badge, badge, 0, nullptr, DI_NORMAL);
        }
        text = {place.left, top + icon + gap, place.right, place.bottom};
        DrawTextW(target, slide_.message.c_str(), -1, &text, DT_CENTER | DT_WORDBREAK | DT_NOPREFIX);
        SelectObject(target, old);
    }

    void paint() {
        PAINTSTRUCT paint{};
        const HDC target = BeginPaint(window_, &paint);
        RECT area{};
        GetClientRect(window_, &area);
        // Drawing off screen first avoids flicker between slides.
        const HDC memory = CreateCompatibleDC(target);
        const HBITMAP bitmap = CreateCompatibleBitmap(target, (std::max)(1L, area.right), (std::max)(1L, area.bottom));
        const auto old = SelectObject(memory, bitmap);
        FillRect(memory, &area, background_);
        drawSlide(memory);
        BitBlt(target, 0, 0, area.right, area.bottom, memory, 0, 0, SRCCOPY);
        SelectObject(memory, old);
        DeleteObject(bitmap);
        DeleteDC(memory);
        EndPaint(window_, &paint);
    }

    // The column titles report to the list. Their dark theme does not set a text color.
    static LRESULT CALLBACK listProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR context) {
        auto* self = reinterpret_cast<Preview*>(context);
        if (message == WM_NOTIFY && self->dark_ && reinterpret_cast<NMHDR*>(lParam)->code == NM_CUSTOMDRAW) {
            const auto* draw = reinterpret_cast<NMCUSTOMDRAW*>(lParam);
            if (draw->dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
            if (draw->dwDrawStage == CDDS_ITEMPREPAINT) {
                SetTextColor(draw->hdc, self->textColor_);
                return CDRF_DODEFAULT;
            }
        }
        if (message == WM_NCDESTROY) RemoveWindowSubclass(window, listProc, id);
        return DefSubclassProc(window, message, wParam, lParam);
    }

    static LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wParam,
                                       LPARAM lParam, UINT_PTR id, DWORD_PTR context) {
        auto* self = reinterpret_cast<Preview*>(context);
        switch (message) {
        case WM_TIMER:
            if (wParam == pollTimer) self->poll();
            else if (wParam == slideTimer) self->step(1);
            return 0;
        case WM_SIZE:
            self->layout();
            break;
        case WM_NOTIFY:
            if (reinterpret_cast<NMHDR*>(lParam)->hwndFrom == self->list_) {
                return self->listNotification(reinterpret_cast<NMHDR*>(lParam));
            }
            break;
        case WM_COMMAND:
            if (HIWORD(wParam) == BN_CLICKED) {
                const auto button = reinterpret_cast<HWND>(lParam);
                if (button == self->play_) self->setPlaying(!self->playing_);
                else if (button == self->previous_ || button == self->next_) {
                    self->setPlaying(false);
                    self->step(button == self->next_ ? 1 : -1);
                }
            }
            return 0;
        case WM_DRAWITEM:
            self->drawButton(*reinterpret_cast<DRAWITEMSTRUCT*>(lParam));
            return TRUE;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT:
            self->paint();
            return 0;
        case WM_CTLCOLORSTATIC:
            SetTextColor(reinterpret_cast<HDC>(wParam), self->textColor_);
            SetBkColor(reinterpret_cast<HDC>(wParam), self->backColor_);
            return reinterpret_cast<LRESULT>(self->background_);
        case WM_NCDESTROY:
            self->window_ = self->list_ = nullptr;
            RemoveWindowSubclass(window, windowProc, id);
            break;
        default:
            break;
        }
        return DefSubclassProc(window, message, wParam, lParam);
    }

    std::shared_ptr<PreviewWork> work_;
    Microsoft::WRL::ComPtr<IStream> stream_;
    Microsoft::WRL::ComPtr<IUnknown> site_;
    HWND parent_ = nullptr;
    HWND window_ = nullptr;
    HWND text_ = nullptr;
    HWND caption_ = nullptr;
    HWND previous_ = nullptr;
    HWND play_ = nullptr;
    HWND next_ = nullptr;
    HWND counter_ = nullptr;
    HWND list_ = nullptr;
    HFONT font_ = nullptr;
    HFONT glyphs_ = nullptr;
    HFONT fixed_ = nullptr;
    HBRUSH background_ = nullptr;
    HICON warning_ = nullptr;
    HICON squash_ = nullptr;
    COLORREF textColor_ = 0;
    COLORREF backColor_ = 0;
    COLORREF stripeColor_ = 0;
    COLORREF pressedColor_ = 0;
    COLORREF currentColor_ = 0;
    COLORREF currentTextColor_ = 0;
    RECT bounds_{};
    RECT slideArea_{};
    Slide slide_ = loadingSlide();
    std::vector<PreviewRow> rows_;
    std::vector<int> slides_; // Rows that have a preview, in folder order.
    std::map<std::wstring, int> icons_;
    int current_ = -1;
    unsigned generation_ = 0;
    unsigned shownProgress_ = 0;
    bool dark_ = false;
    bool waiting_ = false;
    bool playing_ = false;
    bool selecting_ = false;
};

CoCreatableClass(Preview);

} // namespace

STDAPI DllGetClassObject(REFCLSID clsid, REFIID iid, void** object) {
    return Microsoft::WRL::Module<Microsoft::WRL::InProc>::GetModule().GetClassObject(clsid, iid, object);
}

STDAPI DllCanUnloadNow() {
    return Microsoft::WRL::Module<Microsoft::WRL::InProc>::GetModule().Terminate() ? S_OK : S_FALSE;
}
