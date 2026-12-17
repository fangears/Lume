#pragma once
#include "Services/Agent.h"
#include <filesystem>
#include <fstream>
#include <source_location>
#include <stdexcept>

namespace lume::test {
// 与正式程序使用同一套参数、输入输出、跨进程消息和超时处理，互斥量及目标窗口完全隔离。
class AgentClient {
    static constexpr wchar_t lockName[]=L"Local\\Lume.Test.AgentClient";
    winrt::handle lock{CreateMutexW(nullptr,FALSE,lockName)};
    static void require(bool ok,std::source_location line=std::source_location::current()) {
        if (!ok) throw std::runtime_error("agent client failed at "+std::to_string(line.line()));
    }
public:
    std::filesystem::path dir=std::filesystem::current_path()/("agent-session-"+std::to_string(GetCurrentProcessId()));
    AgentClient() {
        require(bool(lock));
        require(std::filesystem::create_directory(dir));
    }
    static int child() {
        // 必须持有测试锁。同名测试窗口未找到时也不得进入离线路径。
        winrt::handle existing(OpenMutexW(SYNCHRONIZE,FALSE,lockName));
        if (!existing) return 9;
        return DesktopPlanCommand(L"Lume.PanelTest.Board",lockName);
    }
    agent::JsonObject call(std::wstring command,std::string_view input={},int expected=0) {
        namespace fs=std::filesystem;
        const auto plan=dir/L"操作 计划.json",output=dir/L"新的 清单.json";
        require(!fs::exists(output) && !fs::exists(plan));
        const bool pipe=command.ends_with(L" -");
        if (!input.empty() && !pipe) {
            require((std::ofstream(plan,std::ios::binary)<<input).good());
            command+=L" \"操作 计划.json\"";
        }
        command+=L" --output \"新的 清单.json\"";
        auto executable=SettingsAgent::ProgramPath();
        require(!executable.empty());
        auto args=L"\""+executable+L"\" "+command;
        STARTUPINFOW start{sizeof(start)};
        PROCESS_INFORMATION child{};
        winrt::handle read,write;
        if (pipe) {
            SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE};
            require(CreatePipe(read.put(),write.put(),&sa,0)!=FALSE);
            require(SetHandleInformation(write.get(),HANDLE_FLAG_INHERIT,0)!=FALSE);
            start.dwFlags=STARTF_USESTDHANDLES;
            start.hStdInput=read.get();
        }
        require(CreateProcessW(executable.c_str(),args.data(),nullptr,nullptr,pipe,CREATE_NO_WINDOW,
                               nullptr,dir.c_str(),&start,&child)!=FALSE);
        winrt::handle process(child.hProcess),thread(child.hThread);
        if (pipe) {
            read.close();
            DWORD count{};
            require(WriteFile(write.get(),input.data(),DWORD(input.size()),&count,nullptr) && count==input.size());
            write.close();
        }
        const auto until=GetTickCount64()+17000;
        while (GetTickCount64()<until) {
            const auto state=MsgWaitForMultipleObjects(1,&child.hProcess,FALSE,150,QS_SENDMESSAGE);
            if (state==WAIT_OBJECT_0) break;
            require(state!=WAIT_FAILED);
            // 只派送同步消息。保持测试快照，避免真实桌面的定时扫描及焦点变化。
            MSG msg{};
            PeekMessageW(&msg,nullptr,WM_NULL,WM_NULL,PM_NOREMOVE);
        }
        DWORD code{};
        require(GetExitCodeProcess(process.get(),&code) && code==DWORD(expected));
        std::ifstream file(output,std::ios::binary);
        std::string bytes{std::istreambuf_iterator<char>(file),{}};
        file.close();
        require(fs::remove(output));
        if (!input.empty() && !pipe) require(fs::remove(plan));
        auto parsed=agent::JsonObject::Parse(winrt::to_hstring(bytes));
        require(parsed.GetNamedBoolean(L"ok")==!expected);
        if (expected) require(parsed.GetNamedNumber(L"code")==expected);
        return parsed;
    }
};
} // namespace lume::test
