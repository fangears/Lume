#include "App.h"
#include <algorithm>

namespace lume {

bool App::BindMissionKey(int index,MissionKey key) {
    if (!board_.hwnd || size_t(index)>=model_.missionKeys.size() || !key.Valid() ||
        key.Reserved() || (key.key && key==model_.missionKeys[1-index])) return false;
    const int old=missionHotkeys_[index];
    if (key==model_.missionKeys[index] && (old || !key.key)) return true;
    // 批量改键可以互换两种模式，编号不再固定属于某种模式。先申请空闲编号，再交还旧键。
    int next=key.key?3:0;
    while (next && std::ranges::find(missionHotkeys_,next)!=missionHotkeys_.end()) ++next;
    if (next && !RegisterHotKey(board_.hwnd,next,key.modifiers|MOD_NOREPEAT,key.key)) return false;
    if (old && !UnregisterHotKey(board_.hwnd,old)) {
        if (next) UnregisterHotKey(board_.hwnd,next);
        return false;
    }
    missionHotkeys_[index]=next;
    model_.missionKeys[index]=key;
    return true;
}

void App::RecordMissionKey(MissionKey key) {
    if (!preferences_ || !settingsWindow_ || closing_) return;
    auto& v=*preferences_;
    const int index=v.recording;
    if (size_t(index)>=model_.missionKeys.size()) return;
    if (key.key==VK_ESCAPE) v.EndRecording();
    else {
        if (!key.modifiers && (key.key==VK_BACK || key.key==VK_DELETE)) key={};
        if (key.key==VK_F12 || (key.modifiers==MOD_ALT && key.key==VK_F4))
            v.keyError=L"此键为系统操作保留，请换一组。";
        else if (!key.Valid()) v.keyError=L"可加 Ctrl（控制键）、Alt（交替键）或使用功能键。";
        else if (key.Reserved()) v.keyError=L"该组合已用于桌面分区或台前调度，请换一组。";
        else if (key.key && key==model_.missionKeys[1-index]) v.keyError=L"两种摊开方式需要不同的快捷键。";
        else if (!BindMissionKey(index,key)) v.keyError=L"系统未接受此组合，原设置已保留。请换一组。";
        else {
            v.EndRecording();
            Changed(false);
            return;
        }
    }
    InvalidateRect(settingsWindow_,nullptr,FALSE);
}

void App::SetMissionPinned(bool pinned) {
    if (model_.missionPinned==pinned) return;
    model_.missionPinned=pinned;
    dock_.motion.Clear();
    if (IsWindowVisible(dock_.hwnd)) PlaceDock(dock_,model_.Dock(),true);
    Changed(false);
}

void App::OnTouchpad(TouchpadGesture::Event event) {
    if (closing_ || !model_.missionGestures) return;
    using enum TouchpadGesture::Event;
    if (event==Changed) {RefreshSettings();return;}
    // 手势具有明确方向。重复散开不能把已打开的调度中心关掉。
    if (event==Spread && (!mission_.Active() || mission_.Scope()!=MissionScope::All))
        ShowMission(MissionScope::All);
    else if (event==Pinch && mission_.Active()) FinishMission(true);
}

void App::ShowMission(MissionScope scope) {
    if (closing_ || switchingSpace_ || preparing_!=Preparing::Ready || drag_.source ||
        menuOpen_ || updatePrompt_ || input_.worker.joinable()) return;
    if (mission_.Active()) {
        if (scope==mission_.Scope()) FinishMission(true);
        else mission_.SetScope(scope);
        return;
    }
    missionReturn_={};
    taskMenu_.canceled=true;
    if (active_) Board(false);
    Calendar(false);
    TrayPanel(false);
    StackDownloads(false);
    Control(false);
    desktopTap_={};
    dockPreview_.Hide();
    SetHot(dock_,-1);
    KillTimer(board_.hwnd,TipDelay);
    // 取回快捷键按下时的活动窗口。预览层接过焦点以后不再改变台前调度的收起名单。
    RefreshWindows(false);
    StopTransition();
    genie_.Stop();
    if (!mission_.Show(board_.hwnd,model_,palette_,scope,animations_ && model_.missionMotion)) {
        NotifyProblem(L"暂时无法打开调度中心，请检查显示器连接后重试。");
        return;
    }
    if (mission_.Moving()) clock_.Request();
}

void App::FinishMission(bool restore) {
    const auto result=mission_.Close(restore);
    if (closing_) return;
    refreshAfterMission_=true;
    FlushDeferred();
    Render(true);
    if (!switchingSpace_ && result.Valid() && space_.id==windows_.CurrentDesktop().id) {
        if (result.selected) {
            const auto& apps=model_.windows;
            const auto item=std::ranges::find(apps,result.window,&WindowItem::handle);
            if (item!=apps.end() && item->processId==result.pid && result.Valid()) {
                missionReturn_={item->handle,item->processId,GetTickCount()};
                SwitchTo(dock_,int(item-apps.begin()),{},false,true,true);
            }
        } else if (!IsIconic(result.window)) {
            // 取消时只归还焦点，避免改变手动移动过的窗口位置或展开最小化窗口。
            SetForegroundWindow(result.window);
        }
    }
    QueueRefresh(true);
    SetTimer(board_.hwnd,StageLayout,240,nullptr);
}

} // namespace lume
