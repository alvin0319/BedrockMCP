#include "game_control.hpp"

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <sstream>
#include <vector>

#include "wait_until.hpp"

namespace fs = std::filesystem;

namespace game_control {
namespace {

constexpr auto kStartTimeout = std::chrono::seconds(300);
constexpr auto kMenuTimeout = std::chrono::seconds(150);
constexpr auto kServerTimeout = std::chrono::seconds(30);
constexpr auto kCloseTimeout = std::chrono::seconds(15);
constexpr auto kKillTimeout = std::chrono::seconds(5);

// Minecraft writes these right after drawing its main menu; a DLL loaded before that
// lands mid-startup. Measured by BedrockOnLinux (bol/inject.py, _MENU_MARKERS).
constexpr const char* kGameDataDirs[] = {"Minecraft Bedrock", "Minecraft Bedrock Preview"};
constexpr const char* kMenuMarkers[] = {"Flighting/currentTreatments",
                                        "bootstrapStorage/bootstrap_settings.json"};

// File descriptors the parent Wine process handed to the game; meaningless elsewhere.
constexpr const char* kInheritedWineVars[] = {"WINESERVERSOCKET=", "WINELOADERNOEXEC="};
constexpr const char* kLibraryTriplets[] = {"x86_64-linux-gnu", "aarch64-linux-gnu",
                                            "i386-linux-gnu"};

std::string lower(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

std::string trim(const std::string& s)
{
    auto first = s.find_first_not_of(" \t\r\n");
    if (first == std::string::npos)
        return "";
    return s.substr(first, s.find_last_not_of(" \t\r\n") - first + 1);
}

fs::path proc_path(long pid)
{
    return fs::path("/proc") / std::to_string(pid);
}

std::vector<std::string> read_null_separated(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    std::vector<std::string> items;
    for (std::string item; std::getline(in, item, '\0');)
        items.push_back(item);
    return items;
}

std::vector<std::string> stat_fields_after_name(long pid)
{
    std::ifstream stat(proc_path(pid) / "stat");
    std::string line;
    std::getline(stat, line);
    auto paren = line.rfind(')');
    if (paren == std::string::npos)
        return {};
    std::istringstream rest(line.substr(paren + 1));
    std::vector<std::string> fields;
    for (std::string field; rest >> field;)
        fields.push_back(field);
    return fields;
}

bool process_alive(long pid)
{
    auto fields = stat_fields_after_name(pid);
    return !fields.empty() && fields[0] != "Z";
}

std::time_t process_start_time(long pid)
{
    auto fields = stat_fields_after_name(pid);
    constexpr size_t kStartTimeField = 19;
    if (fields.size() <= kStartTimeField)
        return std::time(nullptr);
    std::ifstream stat("/proc/stat");
    long long boot = 0;
    for (std::string key; stat >> key;)
    {
        if (key == "btime")
        {
            stat >> boot;
            break;
        }
    }
    return static_cast<std::time_t>(boot + std::stoll(fields[kStartTimeField]) / sysconf(_SC_CLK_TCK));
}

bool is_game_process(long pid)
{
    auto argv = read_null_separated(proc_path(pid) / "cmdline");
    if (argv.empty())
        return false;
    auto cut = argv[0].find_last_of("/\\");
    return lower(cut == std::string::npos ? argv[0] : argv[0].substr(cut + 1)) ==
           "minecraft.windows.exe";
}

std::vector<std::string> game_wine_variables(long pid)
{
    std::vector<std::string> vars;
    for (auto& entry : read_null_separated(proc_path(pid) / "environ"))
    {
        bool inherited = std::any_of(std::begin(kInheritedWineVars), std::end(kInheritedWineVars),
                                     [&](const char* var) { return entry.rfind(var, 0) == 0; });
        if (entry.rfind("WINE", 0) == 0 && !inherited)
            vars.push_back(entry);
    }
    return vars;
}

std::string env_key(const std::string& entry)
{
    return entry.substr(0, entry.find('='));
}

std::string env_value(const std::vector<std::string>& env, const std::string& key)
{
    for (const auto& entry : env)
        if (env_key(entry) == key)
            return entry.substr(key.size() + 1);
    return "";
}

void set_env(std::vector<std::string>& env, const std::string& entry)
{
    std::string key = env_key(entry);
    auto it = std::find_if(env.begin(), env.end(),
                           [&](const std::string& e) { return env_key(e) == key; });
    if (it == env.end())
        env.push_back(entry);
    else
        *it = entry;
}

// The host's own environment with the game's Wine settings on top, and the loader's
// bundled libraries first, the way a launcher runs a helper in the game's prefix.
std::vector<std::string> injector_environment(const std::vector<std::string>& game_vars,
                                              const fs::path& loader)
{
    std::vector<std::string> env;
    for (char** e = environ; *e; ++e)
        env.emplace_back(*e);
    for (const auto& var : game_vars)
        set_env(env, var);

    std::string libraries;
    for (const char* triplet : kLibraryTriplets)
    {
        fs::path dir = loader.parent_path().parent_path() / "lib" / triplet;
        if (fs::is_directory(dir))
            libraries += (libraries.empty() ? "" : ":") + dir.string();
    }
    std::string existing = env_value(env, "LD_LIBRARY_PATH");
    if (!libraries.empty())
        set_env(env, "LD_LIBRARY_PATH=" + libraries + (existing.empty() ? "" : ":" + existing));
    return env;
}

bool is_executable(const fs::path& path)
{
    return !path.empty() && access(path.c_str(), X_OK) == 0;
}

fs::path wine_loader(long pid, const std::vector<std::string>& env, const std::string& configured)
{
    if (!configured.empty())
        return configured;
    fs::path from_env = env_value(env, "WINELOADER");
    if (is_executable(from_env))
        return from_env;

    std::error_code ec;
    fs::path exe_dir = fs::read_symlink(proc_path(pid) / "exe", ec).parent_path();
    if (ec)
        return {};
    for (const fs::path& dir : {exe_dir, exe_dir.parent_path().parent_path().parent_path() / "bin"})
        for (const char* name : {"wine", "wine64"})
            if (is_executable(dir / name))
                return dir / name;
    return {};
}

bool menu_reached(const fs::path& prefix, std::time_t since)
{
    std::error_code ec;
    for (const auto& home : fs::directory_iterator(prefix / "drive_c" / "users", ec))
    {
        for (const char* data : kGameDataDirs)
        {
            for (const char* marker : kMenuMarkers)
            {
                fs::path path = home.path() / "AppData" / "Roaming" / data / marker;
                struct stat st{};
                if (::stat(path.c_str(), &st) == 0 && st.st_mtime >= since)
                    return true;
            }
        }
    }
    return false;
}

std::string windows_path(const fs::path& path)
{
    std::string out = "Z:" + fs::absolute(path).string();
    std::replace(out.begin(), out.end(), '/', '\\');
    return out;
}

std::vector<char*> c_strings(std::vector<std::string>& strings)
{
    std::vector<char*> out;
    for (auto& s : strings)
        out.push_back(s.data());
    out.push_back(nullptr);
    return out;
}

std::string spawn_detached(std::vector<std::string> args)
{
    std::vector<char*> argv = c_strings(args);
    int status_pipe[2];
    if (pipe2(status_pipe, O_CLOEXEC) != 0)
        return std::string("pipe2: ") + std::strerror(errno);

    pid_t child = fork();
    if (child < 0)
        return std::string("fork: ") + std::strerror(errno);
    if (child == 0)
    {
        close(status_pipe[0]);
        setsid();
        if (fork() != 0)
            _exit(0);
        int null = open("/dev/null", O_RDWR);
        dup2(null, STDIN_FILENO);
        dup2(null, STDOUT_FILENO);
        dup2(null, STDERR_FILENO);
        execvp(argv[0], argv.data());
        int err = errno;
        ssize_t ignored = write(status_pipe[1], &err, sizeof(err));
        (void)ignored;
        _exit(127);
    }

    close(status_pipe[1]);
    waitpid(child, nullptr, 0);
    int err = 0;
    ssize_t n = read(status_pipe[0], &err, sizeof(err));
    close(status_pipe[0]);
    if (n == static_cast<ssize_t>(sizeof(err)))
        return "could not run " + args[0] + ": " + std::strerror(err);
    return "";
}

int run_capture(std::vector<std::string> args, std::vector<std::string> env, std::string& output)
{
    std::vector<char*> argv = c_strings(args);
    std::vector<char*> envp = c_strings(env);
    int out_pipe[2];
    if (pipe2(out_pipe, O_CLOEXEC) != 0)
    {
        output = std::string("pipe2: ") + std::strerror(errno);
        return -1;
    }

    pid_t child = fork();
    if (child < 0)
    {
        output = std::string("fork: ") + std::strerror(errno);
        close(out_pipe[0]);
        close(out_pipe[1]);
        return -1;
    }
    if (child == 0)
    {
        int null = open("/dev/null", O_RDONLY);
        dup2(null, STDIN_FILENO);
        dup2(out_pipe[1], STDOUT_FILENO);
        dup2(out_pipe[1], STDERR_FILENO);
        execve(argv[0], argv.data(), envp.data());
        const char message[] = "exec failed\n";
        ssize_t ignored = write(STDERR_FILENO, message, sizeof(message) - 1);
        (void)ignored;
        _exit(127);
    }

    close(out_pipe[1]);
    char buffer[4096];
    for (ssize_t n; (n = read(out_pipe[0], buffer, sizeof(buffer))) != 0;)
    {
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0)
            break;
        output.append(buffer, static_cast<size_t>(n));
    }
    close(out_pipe[0]);
    int status = 0;
    waitpid(child, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

} // namespace

fs::path executable_dir()
{
    return fs::read_symlink("/proc/self/exe").parent_path();
}

long running_pid()
{
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator("/proc", ec))
    {
        const std::string name = entry.path().filename().string();
        if (name.empty() || !std::all_of(name.begin(), name.end(), ::isdigit))
            continue;
        long pid = std::stol(name);
        if (is_game_process(pid) && process_alive(pid))
            return pid;
    }
    return 0;
}

std::string start_and_inject(const HostConfig& config, const std::function<bool()>& server_ready)
{
    for (const auto& file : {config.dll, config.injector})
        if (!fs::exists(file))
            return "not found: " + file.string();

    long pid = running_pid();
    if (pid == 0)
    {
        if (config.launch_command.empty())
            return "Minecraft is not running and launch_command is not set in config.json";
        std::string error = spawn_detached({"/bin/sh", "-c", config.launch_command});
        if (!error.empty())
            return error;
        if (!wait_until([&] { return (pid = running_pid()) != 0; }, kStartTimeout))
            return "Minecraft.Windows.exe did not start within 300 s of launch_command";
    }

    std::vector<std::string> game_vars = game_wine_variables(pid);
    fs::path loader = wine_loader(pid, game_vars, config.wine_loader);
    if (loader.empty())
        return "could not find the Wine loader that runs the game; set wine_loader in config.json";
    std::vector<std::string> env = injector_environment(game_vars, loader);
    std::string prefix = env_value(env, "WINEPREFIX");
    if (prefix.empty())
        prefix = std::string(std::getenv("HOME") ? std::getenv("HOME") : "") + "/.wine";

    std::time_t started = process_start_time(pid);
    wait_until([&] { return !process_alive(pid) || menu_reached(prefix, started); }, kMenuTimeout);
    if (!process_alive(pid))
        return "Minecraft exited before reaching its main menu";

    std::string output;
    int status = run_capture({loader.string(), config.injector.string(), windows_path(config.dll)},
                             env, output);
    if (status != 0)
        return "injector failed (" + loader.string() + "): " + trim(output);
    if (!wait_until(server_ready, kServerTimeout))
        return "the DLL was injected but its MCP server did not answer within 30 s";
    return "";
}

CloseOutcome shut_down(long pid, std::string& error)
{
    if (kill(static_cast<pid_t>(pid), SIGTERM) != 0)
    {
        error = std::string("kill: ") + std::strerror(errno);
        return CloseOutcome::Failed;
    }
    if (wait_until([pid] { return !process_alive(pid); }, kCloseTimeout))
        return CloseOutcome::Closed;
    kill(static_cast<pid_t>(pid), SIGKILL);
    wait_until([pid] { return !process_alive(pid); }, kKillTimeout);
    return CloseOutcome::Terminated;
}

} // namespace game_control
