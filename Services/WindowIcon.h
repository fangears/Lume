#pragma once
#include <windows.h>
#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lume::window_icon {
using Icon=std::shared_ptr<HICON__>;

struct Resource {
    std::wstring path;
    int index{};
};
// 单独校验应用通过任务栏声明的资源。校验期间不访问文件、展开变量或解析快捷方式。
std::optional<Resource> Resolve(std::wstring_view image,std::wstring_view value,std::wstring_view localData);

inline constexpr wchar_t settingsPackage[]=L"windows.immersivecontrolpanel_cw5n1h2txyewy!microsoft.windows.immersivecontrolpanel";
// 仅接受实际进程路径或系统核实的包身份，不能传入窗口标题和任意程序自报的分组标识。
Icon SystemSettings(std::wstring_view image,std::wstring_view appId);

struct Request {
    HWND window{};
    DWORD pid{},thread{};
    ULONGLONG ticket{};
    std::wstring image;
    Icon previous;
    bool needDefault{};
    std::wstring appId;
};

enum class Source { None, Executable, Window, Taskbar, Package, SettingsFrame };
struct Result {
    HWND window{};
    DWORD pid{},thread{};
    ULONGLONG ticket{};
    Icon icon;
    Source source{};
};

// 每批窗口只提交一次系统线程池任务，完成后由主线程在下一次快照交换结果。
class Queue final {
public:
    Queue()=default;
    Queue(const Queue&)=delete;
    Queue& operator=(const Queue&)=delete;
    ~Queue();
    bool Start(HWND target,UINT message);
    void Submit(std::vector<Request> jobs);
    std::vector<Result> Take();
private:
    static void CALLBACK Run(PTP_CALLBACK_INSTANCE,void* context,PTP_WORK);
    void Drain();
    PTP_WORK work_{};
    HWND target_{};
    UINT message_{};
    std::atomic_bool stop_{};
    std::mutex mutex_;
    bool running_{},notified_{};
    std::vector<Request> jobs_;
    std::vector<Result> ready_;
};
} // namespace lume::window_icon
