#include "process_launcher.h"
#include "gimp_log.h"

#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace gimp_android {

namespace {

bool isExecutableFile(const std::string &path) {
    struct stat st{};
    return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode) && access(path.c_str(), X_OK) == 0;
}

void buildGimpEnvironment(const LaunchConfig &cfg, std::vector<std::string> &envStorage) {
    const std::string configHome = cfg.prefixDir + "/../config";
    const std::string dataHome = cfg.prefixDir + "/../data";
    const std::string gimpDir = configHome + "/GIMP/3.0";

    auto addEnv = [&](const std::string &k, const std::string &v) {
        envStorage.push_back(k + "=" + v);
    };

    addEnv("HOME", cfg.workspaceDir);
    addEnv("PATH", "/system/bin:" + cfg.nativeLibDir);
    addEnv("TMPDIR", cfg.cacheDir);
    addEnv("XDG_RUNTIME_DIR", cfg.runtimeDir);
    addEnv("XDG_CONFIG_HOME", configHome);
    addEnv("XDG_DATA_HOME", dataHome);
    addEnv("XDG_CACHE_HOME", cfg.cacheDir + "/gimp-cache");
    addEnv("XDG_DATA_DIRS", cfg.prefixDir + "/share");

    // Wayland + GTK 3 configuration
    addEnv("WAYLAND_DISPLAY", cfg.waylandDisplay);
    addEnv("GDK_BACKEND", "wayland");
    addEnv("GTK_CSD", "1");
    addEnv("GDK_SCALE", cfg.displayScale >= 1.75f ? "2" : "1");
    addEnv("GTK_IM_MODULE", "gtk-im-context-simple");
    addEnv("NO_AT_BRIDGE", "1");

    // Dynamic linker & module directories (Android 16 nativeLibraryDir)
    addEnv("LD_LIBRARY_PATH", cfg.nativeLibDir);
    addEnv("FONTCONFIG_FILE", cfg.prefixDir + "/etc/fonts/fonts.conf");
    addEnv("FONTCONFIG_PATH", cfg.prefixDir + "/etc/fonts");
    addEnv("GDK_PIXBUF_MODULE_FILE", cfg.prefixDir + "/etc/loaders.cache");
    addEnv("GSETTINGS_SCHEMA_DIR", cfg.prefixDir + "/share/glib-2.0/schemas");
    addEnv("GTK_DATA_PREFIX", cfg.prefixDir);
    addEnv("GTK_EXE_PREFIX", cfg.prefixDir);
    addEnv("GTK_PATH", cfg.prefixDir + "/lib/gtk-3.0");
    addEnv("XKB_CONFIG_ROOT", cfg.prefixDir + "/share/X11/xkb");
    addEnv("XLOCALEDIR", cfg.prefixDir + "/share/X11/locale");
    addEnv("GIO_MODULE_DIR", cfg.prefixDir + "/lib/gio/modules");
    addEnv("BABL_PATH", cfg.nativeLibDir);
    addEnv("GEGL_PATH", cfg.nativeLibDir);
    addEnv("GEGL_USE_OPENCL", "no");

    // GIMP 3.2.8 relocatable bundle & Android plug-in overrides
    addEnv("GIMP3_DIRECTORY", gimpDir);
    addEnv("GIMP3_DATADIR", cfg.prefixDir + "/share/gimp/3.0");
    addEnv("GIMP3_LOCALEDIR", cfg.prefixDir + "/share/locale");
    addEnv("GIMP3_SYSCONFDIR", cfg.prefixDir + "/etc/gimp/3.0");
    addEnv("GIMP3_PLUGINDIR", cfg.nativeLibDir);
    addEnv("GIMP3_ANDROID_PLUGINDIR", cfg.nativeLibDir);
    addEnv("GIMP3_TEMPDIR", cfg.cacheDir + "/gimp-tmp");
    addEnv("GIMP3_CACHEDIR", cfg.cacheDir + "/gimp-cache");
    addEnv("LC_ALL", "C.UTF-8");
    addEnv("LANG", "C.UTF-8");
}

} // namespace

ProcessLauncher::~ProcessLauncher() {
    stop();
}

std::string ProcessLauncher::resolveClientBinary(const std::string &nativeLibDir) const {
    // Priority order:
    // 1. Full GIMP 3.2.8 main executable packaged in nativeLibraryDir
    // 2. GTK 3 demo executable (Milestone 2 verification)
    // 3. Minimal Wayland test client (Milestone 1 verification)
    const char *candidates[] = {
        "libgimp_main.so",
        "libgtk3_demo.so",
        "libwayland_test_client.so"
    };
    for (const char *name : candidates) {
        std::string full = nativeLibDir + "/" + name;
        if (isExecutableFile(full)) {
            return full;
        }
    }
    return {};
}

bool ProcessLauncher::launch(const LaunchConfig &cfg, const std::string &openFilePath) {
    if (running_.load()) {
        return true;
    }

    std::string binPath = resolveClientBinary(cfg.nativeLibDir);
    if (binPath.empty()) {
        LOGW("No Wayland client binary found in %s yet (bootstrap mode)", cfg.nativeLibDir.c_str());
        return false;
    }

    launchedBinaryName_ = binPath.substr(binPath.find_last_of('/') + 1);
    LOGI("Launching client binary: %s", binPath.c_str());

    int pipeFds[2];
    if (pipe(pipeFds) != 0) {
        LOGE("pipe() failed: %s", strerror(errno));
        return false;
    }

    std::vector<std::string> envStorage;
    buildGimpEnvironment(cfg, envStorage);
    std::vector<char *> envp;
    envp.reserve(envStorage.size() + 1);
    for (auto &s : envStorage) envp.push_back(&s[0]);
    envp.push_back(nullptr);

    std::vector<std::string> argStorage;
    argStorage.push_back(binPath);
    if (launchedBinaryName_ == "libgimp_main.so") {
        argStorage.push_back("--new-instance");
        argStorage.push_back("--no-splash");
        argStorage.push_back("--verbose");
        if (!openFilePath.empty()) {
            argStorage.push_back(openFilePath);
        }
    }
    std::vector<char *> argv;
    argv.reserve(argStorage.size() + 1);
    for (auto &s : argStorage) argv.push_back(&s[0]);
    argv.push_back(nullptr);

    appendLog("Launching " + launchedBinaryName_ + " ...");

    pid_t pid = fork();
    if (pid < 0) {
        LOGE("fork() failed: %s", strerror(errno));
        appendLog(std::string("fork() failed: ") + strerror(errno));
        close(pipeFds[0]);
        close(pipeFds[1]);
        return false;
    }

    if (pid == 0) {
        // Child process
        close(pipeFds[0]);
        dup2(pipeFds[1], STDOUT_FILENO);
        dup2(pipeFds[1], STDERR_FILENO);
        close(pipeFds[1]);
        chdir(cfg.workspaceDir.c_str());
        execve(binPath.c_str(), argv.data(), envp.data());
        int err = errno;
        const char *msg = "execve() failed: ";
        const char *errStr = strerror(err);
        ssize_t r1 = write(STDERR_FILENO, msg, strlen(msg));
        ssize_t r2 = write(STDERR_FILENO, errStr, strlen(errStr));
        ssize_t r3 = write(STDERR_FILENO, "\n", 1);
        (void)r1; (void)r2; (void)r3;
        _exit(127);
    }

    // Parent process
    close(pipeFds[1]);
    childPid_.store(pid);
    hasExited_.store(false);
    lastExitCode_.store(-1);
    running_.store(true);
    {
        std::lock_guard<std::mutex> lk(logMutex_);
        processState_ = "Running (pid " + std::to_string(pid) + ")";
    }

    if (logThread_.joinable()) logThread_.join();
    if (waitThread_.joinable()) waitThread_.join();

    logThread_ = std::thread(&ProcessLauncher::logPumpThread, this, pipeFds[0]);
    waitThread_ = std::thread(&ProcessLauncher::reaperThread, this, pid);
    return true;
}

bool ProcessLauncher::openFileInRunningInstance(const LaunchConfig &cfg, const std::string &filePath) {
    if (filePath.empty()) return false;
    std::string binPath = cfg.nativeLibDir + "/libgimp_main.so";
    if (!isExecutableFile(binPath)) return false;

    if (!running_.load()) {
        return launch(cfg, filePath);
    }

    // Forward the file path to the running GIMP instance via our Android Unix socket
    // ($XDG_RUNTIME_DIR/gimp-open.sock, handled in app/gui/gui-unique.c).
    std::string sockPath = cfg.runtimeDir + "/gimp-open.sock";
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        LOGE("openFileInRunningInstance: socket() failed: %s", strerror(errno));
        return false;
    }

    struct sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    if (sockPath.size() >= sizeof(addr.sun_path)) {
        close(fd);
        return false;
    }
    memcpy(addr.sun_path, sockPath.c_str(), sockPath.size() + 1);

    bool connected = false;
    for (int attempt = 0; attempt < 5; ++attempt) {
        if (connect(fd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)) == 0) {
            connected = true;
            break;
        }
        if (errno != ENOENT && errno != ECONNREFUSED) {
            break;
        }
        usleep(100000);
    }
    if (!connected) {
        LOGW("openFileInRunningInstance: connect(%s) failed: %s", sockPath.c_str(), strerror(errno));
        close(fd);
        return false;
    }

    std::string payload = filePath + "\n";
    size_t sent = 0;
    while (sent < payload.size()) {
        ssize_t n = write(fd, payload.data() + sent, payload.size() - sent);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            break;
        }
        sent += static_cast<size_t>(n);
    }
    close(fd);
    LOGI("Forwarded file to running GIMP instance: %s", filePath.c_str());
    return sent == payload.size();
}

void ProcessLauncher::stop() {
    pid_t pid = childPid_.exchange(-1);
    if (pid > 0) {
        kill(pid, SIGTERM);
        // Give GIMP up to 1.2s to shut down cleanly before forcing SIGKILL so Android onDestroy never ANRs
        for (int i = 0; i < 24 && running_.load(); ++i) {
            usleep(50000);
        }
        if (running_.load()) {
            kill(pid, SIGKILL);
        }
    }
    running_.store(false);
    if (waitThread_.joinable()) waitThread_.join();
    if (logThread_.joinable()) logThread_.join();
}

void ProcessLauncher::appendLog(const std::string &line) {
    if (line.empty()) return;
    std::lock_guard<std::mutex> lk(logMutex_);
    recentLogs_.push_back(line);
    while (recentLogs_.size() > 32) {
        recentLogs_.pop_front();
    }
}

std::string ProcessLauncher::getProcessState() const {
    std::lock_guard<std::mutex> lk(logMutex_);
    return processState_;
}

std::string ProcessLauncher::getRecentLogs() const {
    std::lock_guard<std::mutex> lk(logMutex_);
    std::string out = "State: " + processState_;
    for (const auto &l : recentLogs_) {
        out.push_back('\n');
        out += l;
    }
    return out;
}

void ProcessLauncher::logPumpThread(int pipeFd) {
    char buf[1024];
    std::string line;
    ssize_t n;
    while ((n = read(pipeFd, buf, sizeof(buf))) > 0) {
        for (ssize_t i = 0; i < n; ++i) {
            if (buf[i] == '\n') {
                if (!line.empty()) {
                    LOGI("[GIMP] %s", line.c_str());
                    appendLog(line);
                    line.clear();
                }
            } else if (buf[i] != '\r') {
                line.push_back(buf[i]);
            }
        }
    }
    if (!line.empty()) {
        LOGI("[GIMP] %s", line.c_str());
        appendLog(line);
    }
    close(pipeFd);
}

void ProcessLauncher::reaperThread(pid_t pid) {
    int status = 0;
    waitpid(pid, &status, 0);
    std::string stateStr;
    int code = -1;
    if (WIFEXITED(status)) {
        code = WEXITSTATUS(status);
        stateStr = "Exited with code " + std::to_string(code);
        LOGI("Client pid=%d exited with code %d", pid, code);
    } else if (WIFSIGNALED(status)) {
        code = -WTERMSIG(status);
        stateStr = "Terminated by signal " + std::to_string(WTERMSIG(status));
        LOGE("Client pid=%d terminated by signal %d", pid, WTERMSIG(status));
    } else {
        stateStr = "Stopped (status " + std::to_string(status) + ")";
    }
    appendLog("[Process] " + stateStr);
    if (childPid_.load() == pid) {
        childPid_.store(-1);
        lastExitCode_.store(code);
        hasExited_.store(true);
        running_.store(false);
        std::lock_guard<std::mutex> lk(logMutex_);
        processState_ = stateStr;
    }
}

} // namespace gimp_android
