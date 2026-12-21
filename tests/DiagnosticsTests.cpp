#include "Services/Diagnostics.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <source_location>
#include <sstream>
#include <string>
#include <vector>

namespace {
using lume::Diagnostics;
using lume::DiagnosticsSummary;

void Check(bool ok, std::source_location loc = std::source_location::current()) {
    if (ok) return;
    std::fprintf(stderr, "诊断自愈测试失败，第 %u 行。\n", loc.line());
    std::abort();
}

std::string ReadAll(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

struct TempDir {
    std::filesystem::path path;
    TempDir() {
        wchar_t base[MAX_PATH]{};
        Check(GetTempPathW(MAX_PATH, base) != 0);
        path = std::filesystem::path(base) / (L"LumeDiagTest-" + std::to_wstring(GetCurrentProcessId()) +
                                              L"-" + std::to_wstring(GetTickCount64()));
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
        Check(std::filesystem::create_directories(path, ec));
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

void TestRedaction() {
    const auto a = Diagnostics::Redact(R"(path=C:\Users\alice\Desktop\report.docx and d:/users/Bob/AppData/Local/Lume)");
    Check(a.find("alice") == std::string::npos);
    Check(a.find("Bob") == std::string::npos);
    Check(a.find(R"(C:\Users\<USER>\Desktop\report.docx)") != std::string::npos);
    Check(a.find("d:/users/<USER>/AppData/Local/Lume") != std::string::npos);

    const auto b = Diagnostics::Redact(R"(share=\\fileserver01\finance\q4.xlsx mail=jane.doe@example.com)");
    Check(b.find("fileserver01") == std::string::npos);
    Check(b.find("finance") == std::string::npos);
    Check(b.find("jane.doe") == std::string::npos);
    Check(b.find(R"(\\<HOST>\<SHARE>)") != std::string::npos);
    Check(b.find("<EMAIL>") != std::string::npos);
}

void TestLogRollingAndPruning() {
    TempDir temp;
    Diagnostics diag(temp.path);
    // 写入 10 天日志，清理后只保留最近 7 天。
    for (int d = 1; d <= 10; ++d) {
        char date[16]{};
        std::snprintf(date, sizeof(date), "2026-12-%02d", d);
        diag.Log("info", "stage", "focus_reject", "cloaked",
                 R"(user=C:\Users\secretUser\file.txt)", date);
    }
    diag.PruneLogs();
    int count = 0;
    for (const auto& entry : std::filesystem::directory_iterator(diag.LogsDir())) {
        if (entry.is_regular_file()) ++count;
    }
    Check(count == Diagnostics::maxLogDays);
    Check(!std::filesystem::exists(diag.LogsDir() / L"lume-2026-12-01.jsonl"));
    Check(!std::filesystem::exists(diag.LogsDir() / L"lume-2026-12-03.jsonl"));
    Check(std::filesystem::exists(diag.LogsDir() / L"lume-2026-12-04.jsonl"));
    Check(std::filesystem::exists(diag.LogsDir() / L"lume-2026-12-10.jsonl"));

    // 验证日志内容结构化且已脱敏。
    const auto content = ReadAll(diag.LogsDir() / L"lume-2026-12-10.jsonl");
    Check(content.find("\"cat\":\"stage\"") != std::string::npos);
    Check(content.find("\"event\":\"focus_reject\"") != std::string::npos);
    Check(content.find("\"reason\":\"cloaked\"") != std::string::npos);
    Check(content.find("secretUser") == std::string::npos);
    Check(content.find("<USER>") != std::string::npos);
}

void TestPowerLossAndCrashLoop() {
    TempDir temp;
    Diagnostics diag(temp.path);
    constexpr std::int64_t t0 = 1700000000;

    // 1. 首次正常启动。
    auto s0 = diag.BeginSession(t0, 1001);
    Check(!s0.safeMode && !s0.recoveredFromUnclean && !s0.previousPowerLoss && s0.crashCount == 0);

    // 2. 模拟运行 10 分钟后突然断电重启（未调用 EndSession）：应请求外壳恢复，但不误进安全模式。
    auto s1 = diag.BeginSession(t0 + 600, 1002);
    Check(!s1.safeMode && s1.recoveredFromUnclean && s1.previousPowerLoss && s1.crashCount == 0);
    diag.EndSession(t0 + 650);

    // 3. 模拟 10 分钟内连续 3 次崩溃循环 -> 自动进入安全模式。
    auto c1 = diag.BeginSession(t0 + 1000, 2001);
    Check(!c1.safeMode && !c1.recoveredFromUnclean);
    diag.MarkCrash(t0 + 1005);

    auto c2 = diag.BeginSession(t0 + 1010, 2002);
    Check(!c2.safeMode && c2.recoveredFromUnclean && c2.crashCount == 1);
    diag.MarkCrash(t0 + 1015);

    auto c3 = diag.BeginSession(t0 + 1020, 2003);
    Check(!c3.safeMode && c3.recoveredFromUnclean && c3.crashCount == 2);
    diag.MarkCrash(t0 + 1025);

    auto c4 = diag.BeginSession(t0 + 1030, 2004);
    Check(c4.safeMode && c4.recoveredFromUnclean && c4.crashCount >= Diagnostics::crashLoopThreshold);

    // 4. 安全模式下正常退出后，下次启动恢复正常模式且计数清零。
    diag.EndSession(t0 + 1100);
    auto recovered = diag.BeginSession(t0 + 1110, 2005);
    Check(!recovered.safeMode && !recovered.recoveredFromUnclean && recovered.crashCount == 0);

    // 5. 连续短时强退（无异常回调，但存活不足 120s）3 次同样触发安全模式。
    auto q1 = diag.BeginSession(t0 + 2000, 3001);
    Check(!q1.safeMode);
    auto q2 = diag.BeginSession(t0 + 2010, 3002);
    Check(!q2.safeMode && q2.crashCount == 1);
    auto q3 = diag.BeginSession(t0 + 2020, 3003);
    Check(!q3.safeMode && q3.crashCount == 2);
    auto q4 = diag.BeginSession(t0 + 2030, 3004);
    Check(q4.safeMode && q4.crashCount == 3);

    // 6. 运行稳定后 MarkHealthy 清零计数与安全模式标记。
    diag.MarkHealthy(t0 + 2100);
    Check(!diag.SafeMode() && diag.CrashCount() == 0);
    diag.EndSession(t0 + 2110);
}

void TestMiniDumpAndRedactedBundle() {
    TempDir temp;
    Diagnostics diag(temp.path);
    diag.BeginSession(1700003000, GetCurrentProcessId());
    diag.Log("warn", "desktop_tap", "tap_reject", "cursor_drift",
             R"(from=C:\Users\privateOwner\Desktop mail=ops@company.org)");

    // 1. 生成小型转储并校验 MDMP 魔数与最多 5 份保留上限。
    for (int i = 0; i < 6; ++i) {
        const auto dump = diag.WriteMiniDump(nullptr);
        Check(!dump.empty() && std::filesystem::exists(dump));
        const auto header = ReadAll(dump);
        Check(header.size() >= 4 && header.substr(0, 4) == "MDMP");
    }
    int dumpCount = 0;
    for (const auto& entry : std::filesystem::directory_iterator(diag.DumpsDir())) {
        if (entry.is_regular_file() && entry.path().extension() == L".dmp") ++dumpCount;
    }
    Check(dumpCount == Diagnostics::maxDumps);

    // 2. 导出默认脱敏诊断包：合法 ZIP、含 summary.json 与脱敏日志、默认不含原始 .dmp 文件。
    DiagnosticsSummary summary{};
    summary.version = "0.19.1";
    summary.windowsVersion = "Windows 11";
    summary.showDock = true;
    summary.displayCount = 2;
    const auto exported = diag.ExportBundle(summary);
    Check(exported.ok && std::filesystem::exists(exported.path));
    Check(exported.logFiles >= 1 && exported.dumpFilesSkipped == Diagnostics::maxDumps);

    const auto zip = ReadAll(exported.path);
    Check(zip.size() > 64 && zip.substr(0, 4) == "PK\x03\x04");
    Check(zip.find("PK\x05\x06") != std::string::npos);
    Check(zip.find("summary.json") != std::string::npos);
    Check(zip.find("\"rawDumpsIncluded\": false") != std::string::npos);
    Check(zip.find("dumps/lume-") == std::string::npos);
    Check(zip.find("MDMP") == std::string::npos);
    Check(zip.find("privateOwner") == std::string::npos);
    Check(zip.find("ops@company.org") == std::string::npos);
    Check(zip.find("<USER>") != std::string::npos);
    Check(zip.find("<EMAIL>") != std::string::npos);

    diag.EndSession(1700003100);
}
} // namespace

int main() {
    TestRedaction();
    TestLogRollingAndPruning();
    TestPowerLossAndCrashLoop();
    TestMiniDumpAndRedactedBundle();
    std::puts("diagnostics: rolling logs, redaction, power-loss recovery, crash-loop safe mode, minidump and zip bundle verified");
    return 0;
}
