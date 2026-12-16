#include "App.h"
#include <algorithm>

namespace lume {

void App::ShowMission(MissionScope scope) {
    if (closing_ || switchingSpace_ || preparing_!=Preparing::Ready || drag_.source ||
        menuOpen_ || updatePrompt_ || input_.worker.joinable()) return;
    if (mission_.Active()) {
        if (scope==mission_.Scope()) FinishMission(true);
        else mission_.SetScope(scope);
        return;
    }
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
    if (!switchingSpace_ && result.Valid() && space_.id==windows_.CurrentDesktop().id) {
        if (result.selected) {
            const auto& apps=model_.windows;
            const auto item=std::ranges::find(apps,result.window,&WindowItem::handle);
            if (item!=apps.end() && item->processId==result.pid && result.Valid())
                SwitchTo(dock_,int(item-apps.begin()),{},false,true,true);
        } else if (!IsIconic(result.window)) {
            // 取消时只归还焦点，避免改变手动移动过的窗口位置或展开最小化窗口。
            SetForegroundWindow(result.window);
        }
    }
    QueueRefresh(true);
    SetTimer(board_.hwnd,StageLayout,240,nullptr);
}

} // namespace lume
