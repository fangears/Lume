#include "DesktopService.h"

#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <algorithm>
#include <array>
#include <mutex>
#include <string_view>
#include <unordered_map>
#include <queue>

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "uuid.lib")

namespace lume {
namespace {

// 使用系统线程池等待目录通知，空闲时无定时器和专用线程。
class DirectoryWatch {
public:
    DirectoryWatch(const std::wstring& path, HWND window, UINT message)
        : window_(window), message_(message) {
        handle_ = FindFirstChangeNotificationW(path.c_str(), FALSE,
            FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
            FILE_NOTIFY_CHANGE_ATTRIBUTES | FILE_NOTIFY_CHANGE_LAST_WRITE |
            FILE_NOTIFY_CHANGE_CREATION | FILE_NOTIFY_CHANGE_SIZE);
        if (handle_ == INVALID_HANDLE_VALUE) return;
        wait_ = CreateThreadpoolWait(Notify, this, nullptr);
        if (wait_) SetThreadpoolWait(wait_, handle_, nullptr);
    }

    ~DirectoryWatch() {
        if (wait_) {
            {
                // 互斥地取消监听，防止正在执行的回调再次注册。
                std::lock_guard guard(mutex_);
                window_ = nullptr;
                SetThreadpoolWait(wait_, nullptr, nullptr);
            }
            WaitForThreadpoolWaitCallbacks(wait_, TRUE);
            CloseThreadpoolWait(wait_);
        }
        if (handle_ != INVALID_HANDLE_VALUE) FindCloseChangeNotification(handle_);
    }

private:
    static void CALLBACK Notify(PTP_CALLBACK_INSTANCE, void* context, PTP_WAIT wait, TP_WAIT_RESULT) {
        auto& self = *static_cast<DirectoryWatch*>(context);
        std::lock_guard guard(self.mutex_);
        if (!self.window_) return;
        if (FindNextChangeNotification(self.handle_)) SetThreadpoolWait(wait, self.handle_, nullptr);
        PostMessageW(self.window_, self.message_, 0, 0);
    }

    HWND window_;
    UINT message_;
    HANDLE handle_ = INVALID_HANDLE_VALUE;
    PTP_WAIT wait_{};
    std::mutex mutex_;
};

constexpr std::array<std::wstring_view, 5> categories{
    L"文件夹", L"应用", L"文档", L"图片", L"其他"
};

std::wstring_view Classify(std::wstring& name, DWORD attributes) {
    if (attributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_TEMPORARY)) return {};
    if (name == L"." || name == L"..") return {};
    if (attributes & FILE_ATTRIBUTE_DIRECTORY) return categories[0];
    if (name.starts_with(L"~$") || !_wcsicmp(name.c_str(), L"desktop.ini") ||
        !_wcsicmp(name.c_str(), L"thumbs.db")) return {};

    const auto dot = name.rfind(L'.');
    if (dot == std::wstring::npos || dot == 0) return categories[4];
    std::wstring ext = name.substr(dot);
    CharLowerBuffW(ext.data(), static_cast<DWORD>(ext.size()));
    if (ext == L".tmp" || ext == L".part" || ext == L".crdownload") return {};
    if (ext == L".lnk" || ext == L".url" || ext == L".appref-ms") {
        name.resize(dot);
        return categories[1];
    }
    if (ext == L".exe" || ext == L".msi" || ext == L".msix" || ext == L".cmd" || ext == L".bat")
        return categories[1];
    if (ext == L".txt" || ext == L".md" || ext == L".rtf" || ext == L".pdf" || ext == L".doc" ||
        ext == L".docx" || ext == L".docm" || ext == L".xls" || ext == L".xlsx" || ext == L".xlsm" ||
        ext == L".csv" || ext == L".ppt" || ext == L".pptx" || ext == L".pptm" || ext == L".wps" ||
        ext == L".et" || ext == L".dps" || ext == L".odt" || ext == L".ods" || ext == L".odp" ||
        ext == L".epub") return categories[2];
    if (ext == L".jpg" || ext == L".jpeg" || ext == L".jfif" || ext == L".png" || ext == L".gif" ||
        ext == L".bmp" || ext == L".webp" || ext == L".svg" || ext == L".ico" || ext == L".heic" ||
        ext == L".heif" || ext == L".avif" || ext == L".tif" || ext == L".tiff") return categories[3];
    return categories[4];
}

} // namespace

struct DesktopService::Impl {
    struct CachedIcon {
        FILETIME written{};
        DWORD attributes{};
        std::shared_ptr<HICON__> icon;
        bool seen{};
    };
    std::vector<std::wstring> roots;
    bool rootsAvailable{true};
    std::vector<std::unique_ptr<DirectoryWatch>> watchers;
    std::shared_ptr<HICON__> plainFolder;
    std::unordered_map<std::wstring, CachedIcon> paths;
    std::unordered_map<int, std::weak_ptr<HICON__>> icons;

    bool customRoots{};
    HWND watchWindow_{};
    UINT watchMessage_{};

    void ResolveRoots() {
        if (customRoots) return;
        roots.clear();
        rootsAvailable=true;
        for (auto id : {FOLDERID_Desktop, FOLDERID_PublicDesktop}) {
            PWSTR raw{};
            const auto hr = SHGetKnownFolderPath(id, KF_FLAG_DONT_VERIFY, nullptr, &raw);
            std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> path(raw, CoTaskMemFree);
            if (FAILED(hr) || !raw || !*raw) {rootsAvailable=false;continue;}
            std::wstring clean(raw);
            while (clean.size()>3 && clean.back()==L'\\') clean.pop_back();
            if (roots.empty() || _wcsicmp(roots.front().c_str(), clean.c_str()))
                roots.emplace_back(std::move(clean));
        }
    }

    static std::wstring JoinPath(const std::wstring& root,const wchar_t* leaf) {
        if (!root.empty() && root.back()==L'\\') return root+leaf;
        return root+L"\\"+leaf;
    }

    std::shared_ptr<HICON__> IconFor(const std::wstring& path, const WIN32_FIND_DATAW& file) {
        // 普通文件夹共用系统文件夹图标，避免逐个触发外壳扩展和磁盘查询。
        // 只读文件夹可通过 desktop.ini 指定图标，仍需按真实路径读取。
        constexpr DWORD folderMask = FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_READONLY |
                                     FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE;
        if ((file.dwFileAttributes & folderMask) == FILE_ATTRIBUTE_DIRECTORY) {
            if (!plainFolder) {
                SHSTOCKICONINFO info{};
                info.cbSize = sizeof(info);
                if (SUCCEEDED(SHGetStockIconInfo(SIID_FOLDER, SHGSI_ICON | SHGSI_LARGEICON, &info)) &&
                    info.hIcon) plainFolder.reset(info.hIcon, DestroyIcon);
            }
            if (plainFolder) return plainFolder;
        }
        auto& cached = paths[path];
        cached.seen = true;
        if (cached.icon && cached.attributes == file.dwFileAttributes &&
            !CompareFileTime(&cached.written, &file.ftLastWriteTime)) return cached.icon;

        // 其他项目若在系统图标列表中索引相同，也只保留一个句柄。
        SHFILEINFOW info{};
        auto list = reinterpret_cast<HIMAGELIST>(SHGetFileInfoW(path.c_str(), 0, &info,
            sizeof(info), SHGFI_SYSICONINDEX | SHGFI_LARGEICON));
        if (!list) return {};
        auto& weak = icons[info.iIcon];
        auto icon = weak.lock();
        if (!icon) {
            if (auto raw = ImageList_GetIcon(list, info.iIcon, ILD_TRANSPARENT)) {
                icon.reset(raw, DestroyIcon);
                weak = icon;
            }
        }
        cached = {file.ftLastWriteTime, file.dwFileAttributes, icon, true};
        return icon;
    }
};

DesktopService::DesktopService(std::vector<std::wstring> roots) : impl_(std::make_unique<Impl>()) {
    impl_->customRoots=!roots.empty();
    for (auto& root:roots) {
        while (root.size()>3 && root.back()==L'\\') root.pop_back();
    }
    impl_->roots = std::move(roots);
}

DesktopService::DesktopService() : impl_(std::make_unique<Impl>()) {
    impl_->ResolveRoots();
}

DesktopService::~DesktopService() = default;

void DesktopService::Watch(HWND hwnd, UINT message) {
    impl_->watchers.clear();
    impl_->watchWindow_=hwnd;
    impl_->watchMessage_=message;
    if (!hwnd) return;
    if (!impl_->rootsAvailable || impl_->roots.empty()) impl_->ResolveRoots();
    for (const auto& root : impl_->roots)
        impl_->watchers.push_back(std::make_unique<DirectoryWatch>(root, hwnd, message));
}

void DesktopService::ReleaseIcons() {
    impl_->paths.clear();
    impl_->icons.clear();
    impl_->plainFolder.reset();
}

std::vector<DesktopItem> DesktopService::Snapshot(bool readIcons,bool* complete) {
    if (complete) *complete=false;
    if (!impl_->rootsAvailable || impl_->roots.empty()) impl_->ResolveRoots();
    bool ok=impl_->rootsAvailable && !impl_->roots.empty();
    auto timeValue=[](FILETIME t) {
        return (std::uint64_t(t.dwHighDateTime)<<32)|t.dwLowDateTime;
    };
    std::vector<DesktopItem> items;
    items.reserve(impl_->paths.size() + 16);
    if (readIcons) for (auto& entry : impl_->paths) entry.second.seen = false;
    for (const auto& root : impl_->roots) {
        WIN32_FIND_DATAW file{};
        auto search = FindFirstFileExW(Impl::JoinPath(root,L"*").c_str(), FindExInfoBasic, &file,
                                       FindExSearchNameMatch, nullptr, 0);
        if (search == INVALID_HANDLE_VALUE) {
            if (GetLastError()!=ERROR_FILE_NOT_FOUND) ok=false;
            continue;
        }
        std::unique_ptr<void, decltype(&FindClose)> close(search, FindClose);
        do {
            std::wstring name = file.cFileName;
            auto category = Classify(name, file.dwFileAttributes);
            if (category.empty()) continue;
            auto path = Impl::JoinPath(root, file.cFileName);
            auto icon = readIcons ? impl_->IconFor(path, file) : nullptr;
            // 目录枚举已经包含时间和文件长度，排序无需再打开任何项目或遍历子目录。
            items.push_back({std::move(path),std::move(name),std::wstring(category),std::move(icon),
                timeValue(file.ftLastWriteTime),timeValue(file.ftCreationTime),
                (std::uint64_t(file.nFileSizeHigh)<<32)|file.nFileSizeLow});
        } while (FindNextFileW(search, &file));
        if (GetLastError()!=ERROR_NO_MORE_FILES) ok=false;
    }
    if (complete) {
        if (!ok) return {};
        *complete=true;
    }
    if (readIcons) {
        std::erase_if(impl_->paths, [](const auto& pair) { return !pair.second.seen; });
        std::erase_if(impl_->icons, [](const auto& pair) { return pair.second.expired(); });
    }
    std::stable_sort(items.begin(), items.end(), [](const DesktopItem& a, const DesktopItem& b) {
        if (a.category != b.category)
            return std::find(categories.begin(), categories.end(), a.category) <
                   std::find(categories.begin(), categories.end(), b.category);
        return StrCmpLogicalW(a.name.c_str(), b.name.c_str()) < 0;
    });
    return items;
}

std::vector<DesktopItem> DesktopService::RecentDownloads(std::wstring folder) {
    if (folder.empty()) {
        PWSTR raw{};
        auto result=SHGetKnownFolderPath(FOLDERID_Downloads,KF_FLAG_DONT_VERIFY,nullptr,&raw);
        std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> path(raw,CoTaskMemFree);
        if (FAILED(result) || !raw || !*raw) return {};
        folder=raw;
    }
    WIN32_FIND_DATAW file{};
    auto search=FindFirstFileExW((folder+L"\\*").c_str(),FindExInfoBasic,&file,FindExSearchNameMatch,nullptr,0);
    if (search==INVALID_HANDLE_VALUE) return {};
    std::unique_ptr<void,decltype(&FindClose)> close(search,FindClose);
    // 只保留最新的八个项目，不为下载目录中的每个文件分配图标或常驻缓存。
    auto newer=[](const WIN32_FIND_DATAW& a,const WIN32_FIND_DATAW& b) {
        auto last=[](const WIN32_FIND_DATAW& f) {
            return CompareFileTime(&f.ftLastWriteTime,&f.ftCreationTime)>0?f.ftLastWriteTime:f.ftCreationTime;
        };
        auto one=last(a),two=last(b);
        const int cmp=CompareFileTime(&one,&two);
        return cmp?cmp>0:StrCmpLogicalW(a.cFileName,b.cFileName)<0;
    };
    std::priority_queue<WIN32_FIND_DATAW,std::vector<WIN32_FIND_DATAW>,decltype(newer)> latest(newer);
    do {
        std::wstring name=file.cFileName;
        if (Classify(name,file.dwFileAttributes).empty()) continue;
        if (latest.size()<8 || newer(file,latest.top())) {
            if (latest.size()==8) latest.pop();
            latest.push(file);
        }
    } while (FindNextFileW(search,&file));
    std::vector<DesktopItem> out;
    out.reserve(latest.size());
    while (!latest.empty()) {
        const auto& item=latest.top();
        std::wstring name=item.cFileName;
        const auto kind=Classify(name,item.dwFileAttributes);
        // 按类型取图标，不读取下载的程序、快捷方式内容或外部资源。
        SHFILEINFOW icon{};
        SHGetFileInfoW(item.cFileName,item.dwFileAttributes,&icon,sizeof(icon),
                       SHGFI_ICON|SHGFI_LARGEICON|SHGFI_USEFILEATTRIBUTES);
        std::shared_ptr<HICON__> iconPtr;
        if (icon.hIcon) iconPtr.reset(icon.hIcon,DestroyIcon);
        out.push_back({Impl::JoinPath(folder,item.cFileName),std::move(name),std::wstring(kind),
                       std::move(iconPtr)});
        latest.pop();
    }
    std::reverse(out.begin(),out.end());
    return out;
}

} // namespace lume
