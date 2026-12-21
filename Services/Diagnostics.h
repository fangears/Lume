#pragma once

#include <windows.h>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace lume {

struct SessionOutcome {
    bool safeMode{};
    bool recoveredFromUnclean{};
    bool previousPowerLoss{};
    int crashCount{};
};

struct DiagnosticsSummary {
    std::string version;
    std::string windowsVersion;
    bool safeMode{};
    int crashCount{};
    bool showDock{};
    bool showMenuBar{};
    bool hideTaskbar{};
    bool showZones{};
    bool stageMode{};
    int displayCount{};
    std::string extraJson;
};

struct ExportResult {
    bool ok{};
    std::filesystem::path path;
    int logFiles{};
    int dumpFilesSkipped{};
    std::string error;
};

// 本机结构化滚动日志、异常小型转储、崩溃循环安全模式与一键导出脱敏诊断包。
// 全部留在本机，不联网、不收集遥测；原始转储默认不进入导出的诊断包。
class Diagnostics {
public:
    static constexpr int maxLogDays = 7;
    static constexpr std::uint64_t maxLogBytesPerDay = 2ull * 1024 * 1024;
    static constexpr int maxDumps = 5;
    static constexpr int crashLoopThreshold = 3;
    static constexpr std::int64_t crashWindowSeconds = 600;
    static constexpr std::int64_t healthyRuntimeSeconds = 120;

    explicit Diagnostics(std::filesystem::path root = {});

    static std::filesystem::path DefaultRoot();
    static std::int64_t NowEpochSeconds();

    const std::filesystem::path& Root() const { return root_; }
    std::filesystem::path LogsDir() const { return root_ / L"logs"; }
    std::filesystem::path DumpsDir() const { return root_ / L"dumps"; }
    std::filesystem::path ExportsDir() const { return root_ / L"exports"; }
    std::filesystem::path StateFile() const { return root_ / L"session.state"; }

    // 会话生命周期与安全模式自愈。可传入时间戳便于确定性测试。
    SessionOutcome BeginSession(std::int64_t nowSec = NowEpochSeconds(), DWORD pid = GetCurrentProcessId(),
                                bool forceSafeMode = false);
    void MarkHealthy(std::int64_t nowSec = NowEpochSeconds());
    void MarkCrash(std::int64_t nowSec = NowEpochSeconds());
    void EndSession(std::int64_t nowSec = NowEpochSeconds());

    bool SafeMode() const { return safeMode_; }
    int CrashCount() const { return crashCount_; }

    // 写入一行按天滚动的结构化 JSONL 日志（线程安全，可指定日期 YYYY-MM-DD 供测试）。
    void Log(std::string_view level, std::string_view category, std::string_view event,
             std::string_view reason = {}, std::string_view detail = {},
             std::string_view dateOverride = {});

    // 清理超期日志与超出数量上限的转储文件。
    void PruneLogs();
    void PruneDumps();

    // 使用 DbgHelp.dll 写出小型转储（MiniDumpNormal）。异常指针可为空（用于主动测试或自检）。
    std::filesystem::path WriteMiniDump(EXCEPTION_POINTERS* exceptionInfo = nullptr);

    // 脱敏：隐藏本机用户名路径（C:\Users\<name>）、UNC 路径与邮箱样式字符串。
    static std::string Redact(std::string_view input);

    // 导出一键脱敏诊断包（无压缩标准 ZIP，原始 .dmp 默认不入包）。
    ExportResult ExportBundle(const DiagnosticsSummary& summary,
                              const std::filesystem::path& targetZip = {},
                              bool includeRawDumps = false);

    // 全局进程级单例与未处理异常钩子（仅由桌面主程序调用）。
    static Diagnostics& Instance();
    static void InstallCrashHandler(Diagnostics& target, void (*onCrashRecover)() = nullptr);
    static void UninstallCrashHandler();

    // 节流日志：记录窗口决策与拒绝原因，避免高频刷新刷爆日志。
    static void LogDecision(std::string_view category, std::string_view event,
                            std::string_view reason, std::string_view detail = {});

private:
    struct State {
        bool active{};
        bool crashed{};
        bool safeMode{};
        DWORD pid{};
        std::int64_t startSec{};
        std::int64_t lastCrashSec{};
        int crashCount{};
    };

    State ReadState() const;
    bool WriteState(const State& state) const;
    static std::string UtcDateNow();
    static std::string UtcTimestampNow();
    static std::string EscapeJson(std::string_view text);

    std::filesystem::path root_;
    bool safeMode_{};
    int crashCount_{};
    DWORD sessionPid_{};
    std::int64_t sessionStart_{};
    std::int64_t lastCrash_{};
};

} // namespace lume
