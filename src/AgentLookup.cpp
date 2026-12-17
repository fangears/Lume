#include "AgentRuntime.h"
#include "App.h"
#include "Services/ZonePlan.h"
#include <objbase.h>

namespace lume {
using namespace agent;
using desktop::Invalid;

void App::ClearAgentLookup() {
    if (!agentLookup_) return;
    KillTimer(board_.hwnd,ForgetAgentLookup);
    agentLookup_->canceled=true;
    if (agentReader_.joinable()) {
        if (agentLookup_->ready) agentReader_.join();
        else if (closing_) agentReader_.detach();
        else {
            // 系统辅助功能可能正在等待其他程序。保留这个槽位，避免堆积后台线程。
            agentLookup_->expires=0;
            SetTimer(board_.hwnd,ForgetAgentLookup,500,nullptr);
            return;
        }
    }
    agentLookup_.reset();
}

bool AgentRuntime::LookupAction(Verb verb,const JsonObject& plan,const WindowItem& item,JsonObject& response) {
    const bool labels=verb==Verb::Tabs || verb==Verb::Tab;
    const bool reading=verb==Verb::Tabs || verb==Verb::WindowDocuments || verb==Verb::PinDocuments;
    const auto target=DockTarget::From(item);
    if (labels) {
        if (!app.model_.showDock || !app.model_.tabPreviews || !tabs::Supported(item))
            throw Invalid{L"需要开启程序坞和标签页预览，并选择支持预览的浏览器窗口。"};
    } else if (!target.CanOpenDocuments()) throw Invalid{L"该应用不支持最近文档。"};

    auto& active=app.agentLookup_;
    const auto now=GetTickCount64();
    if (active && now>=active->expires) app.ClearAgentLookup();
    const bool matches=active && !active->canceled && active->window==item.Identity() && active->tabs==labels &&
        active->target.Same(target) && active->target.name==target.name;
    if (reading && (!matches || active->delivered)) {
        if (active && !active->ready) throw Invalid{L"上一次数据读取仍在进行，请稍后重试。"};
        app.ClearAgentLookup();
        auto job=std::make_shared<App::AgentLookup>();
        job->target=target;
        job->window=item.Identity();
        job->tabs=labels;
        job->expires=now+30000;
        GUID id{};
        wchar_t token[40]{};
        if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id,token,int(std::size(token)))) return false;
        job->token=token;
        // 工作线程只持有本次查询的副本。退出、失效或超时后绝不回调窗口。
        if (!app.StartWorker(app.agentReader_,[job,item] {
            try {
                if (job->tabs) job->labels=tabs::ReadLabels(job->window);
                else job->documents=RequestTaskbarMenu(item,&job->canceled,true).documents;
            } catch (...) {job->failed=true;}
            job->ready=true;
        })) return false;
        active=job;
        if (!SetTimer(app.board_.hwnd,App::ForgetAgentLookup,30000,nullptr)) {
            app.ClearAgentLookup();
            return false;
        }
    } else if (!matches) throw Invalid{L"目标或清单已变化，请重新查询该应用。"};

    const auto result=active;
    if (!result->ready) {
        if (!reading) throw Invalid{L"请先等待读取完成。"};
        response.SetNamedValue(L"pending",Boolean(true));
        return true;
    }
    if (app.agentReader_.joinable()) app.agentReader_.join();
    if (result->failed || (item.handle && !item.Identity().Live())) {app.ClearAgentLookup();return false;}
    auto tabId=[&](size_t i){return result->token+L"-"+std::to_wstring(i);};
    if (reading) {
        response.SetNamedValue(L"pending",Boolean(false));
        JsonArray entries;
        if (labels) {
            for (size_t i=0;i<result->labels.items.size();++i) {
                const auto& tab=result->labels.items[i];
                if (tab.key.empty()) continue;
                JsonObject entry;
                entry.SetNamedValue(L"id",Text(tabId(i)));
                entry.SetNamedValue(L"title",Text(tab.title));
                entry.SetNamedValue(L"selected",Boolean(tab.selected));
                entries.Append(entry);
            }
        } else for (const auto& doc:result->documents) {
            JsonObject entry;
            entry.SetNamedValue(L"title",Text(doc.title));
            entry.SetNamedValue(L"path",Text(doc.path));
            entry.SetNamedValue(L"frequent",Boolean(doc.frequent));
            entries.Append(entry);
        }
        response.SetNamedValue(labels?L"tabs":L"documents",entries);
        result->delivered=true;
        return true;
    }
    if (!result->delivered) throw Invalid{L"请先读取该应用的清单。"};
    if (labels) {
        const auto id=String(plan,L"tab");
        const auto& tabs=result->labels.items;
        for (size_t i=0;i<tabs.size();++i) if (tabId(i)==id && !tabs[i].key.empty()) {
            const auto index=FindWindowItem(app.model_,WindowId(item));
            if (!app.SwitchTo(app.dock_,index,{},false,true) || !app.tabs_.Select(item.Identity(),tabs[i].key))
                return false;
            SetTimer(app.board_.hwnd,App::RecordTab,480,nullptr);
            app.ClearAgentLookup();
            return true;
        }
        throw Invalid{L"请使用刚刚读取到的标签标识。"};
    }
    const auto path=String(plan,L"path");
    if (std::ranges::find(result->documents,path,&TaskbarDocument::path)==result->documents.end())
        throw Invalid{L"路径不在该应用的最近或常用文档中。"};
    app.ClearAgentLookup();
    return target.OpenDocument(app.board_.hwnd,path);
}
} // namespace lume
