#pragma once

#include <atomic>
#include <deque>
#include <mutex>
#include <string>
#include <sys/types.h>
#include <thread>

namespace gimp_android {

struct LaunchConfig {
    std::string runtimeDir;
    std::string waylandDisplay;
    std::string nativeLibDir;
    std::string prefixDir;
    std::string cacheDir;
    std::string workspaceDir;
    float displayScale = 1.5f;
};

class ProcessLauncher {
public:
    ProcessLauncher() = default;
    ~ProcessLauncher();

    bool launch(const LaunchConfig &cfg, const std::string &openFilePath);
    bool openFileInRunningInstance(const LaunchConfig &cfg, const std::string &filePath);
    void stop();

    bool isRunning() const { return running_.load(); }
    bool hasExited() const { return hasExited_.load(); }
    int lastExitCode() const { return lastExitCode_.load(); }
    std::string launchedBinaryName() const { return launchedBinaryName_; }
    std::string getProcessState() const;
    std::string getRecentLogs() const;
    void appendLog(const std::string &line);

private:
    std::string resolveClientBinary(const std::string &nativeLibDir) const;
    void logPumpThread(int pipeFd);
    void reaperThread(pid_t pid);

    std::atomic<pid_t> childPid_{-1};
    std::atomic<bool> running_{false};
    std::atomic<bool> hasExited_{false};
    std::atomic<int> lastExitCode_{-1};
    std::string launchedBinaryName_;
    mutable std::mutex logMutex_;
    std::deque<std::string> recentLogs_;
    std::string processState_ = "Not started";
    std::thread logThread_;
    std::thread waitThread_;
};

} // namespace gimp_android
