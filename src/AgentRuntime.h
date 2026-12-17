#pragma once
#include "Services/Agent.h"
#include "Services/AgentActions.h"

namespace lume {
class App;

struct AgentRuntime final:agent::Runtime {
    static constexpr const wchar_t* desktopActions[]{L"show",L"restore",L"restoreAll",L"zones"};
    explicit AgentRuntime(App& owner):app(owner) {}
    ~AgentRuntime() override;
    agent::JsonObject Inspect() const override;
    desktop::Result Execute(const agent::JsonObject&) override;
    bool PrepareKeys(const std::array<MissionKey,2>&,const std::array<bool,2>&) override;
    void CommitKeys() override;
    bool Committed(const Model& before) override;
private:
    App& app;
    std::array<int,2> prepared{};
    bool WindowAction(agent::Verb,const agent::JsonObject&);
    bool LookupAction(agent::Verb,const agent::JsonObject&,const WindowItem&,agent::JsonObject&);
    bool FileAction(agent::Verb,const agent::JsonObject&,agent::JsonObject& response);
    bool OpenSystem(const std::wstring& target);
};
} // namespace lume
