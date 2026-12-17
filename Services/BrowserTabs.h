#pragma once
#include "WindowService.h"
#include <cstdint>
#include <thread>

namespace lume::tabs {
using Key=std::vector<int>;
struct Image {
    int width{},height{};
    std::vector<std::uint32_t> pixels;
};
struct Tab {
    Key key;
    std::wstring title;
    bool selected{};
    std::shared_ptr<const Image> image;
};
struct List {
    WindowIdentity window;
    std::vector<Tab> items;
};
bool Supported(const WindowItem&);

// 只保存前台实际显示过的标签。窗口身份和辅助功能运行时标识共同定位，
// 不根据标签位置或文字猜测。标题、快照和选中状态均不进入布局文件。
class Cache {
public:
    static constexpr size_t limit=48;
    void Remember(const List&,std::shared_ptr<const Image>);
    void Apply(List&);
    void Retain(std::span<const WindowIdentity> live);
    void Forget(WindowIdentity window);
    void Clear() {entries_.clear();}
    size_t Size() const {return entries_.size();}
private:
    struct Entry {
        WindowIdentity window;
        Key key;
        std::wstring title;
        std::shared_ptr<const Image> image;
    };
    std::vector<Entry> entries_;
};

// 辅助功能查询、缩图和标签切换均在单独的后台线程执行。
// 只向宿主发送序号，过期结果不能覆盖新的悬停对象。
class Service {
public:
    Service()=default;
    ~Service();
    Service(const Service&)=delete;
    Service& operator=(const Service&)=delete;
    void Watch(HWND owner,UINT message,std::span<const WindowItem> current);
    void Observe(WindowIdentity);
    void Inspect(WindowIdentity,UINT_PTR token);
    bool Take(UINT_PTR token,List&);
    void Select(WindowIdentity,Key);
    void Stop();
private:
    struct State;
    std::shared_ptr<State> state_;
    std::thread worker_;
};
} // namespace lume::tabs
