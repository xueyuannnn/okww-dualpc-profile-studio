#pragma once
#include "json.hpp"
#include <array>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>
#include <windows.h>
namespace studio {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
std::string utf8(const std::wstring &value);
std::wstring wide(const std::string &value);
std::string readFile(const fs::path &path);
void atomicWrite(const fs::path &path, const std::string &value);
std::string hex(const void *data, size_t size);
std::vector<unsigned char> unhex(const std::string &value);
std::string sha256(const std::string &data);
std::string timestamp();
std::string identity();
fs::path dataDirectory();
std::wstring errorText(DWORD error = GetLastError());
void require(bool valid, const std::string &message);
struct Display {
    std::wstring device, label;
    int width = 0, height = 0, hz = 0;
    bool primary = false;
    int targetCount = 1;
    std::vector<std::array<int, 3>> modes;
};
enum class Role { Host, Secondary, Local };
struct Options {
    Role role = Role::Host;
    bool preserveCaptureGeometry = false;
    int width = 1920, height = 1080, hz = 60, fps = 60;
    std::wstring device;
    fs::path gamePath, okwwPath;
    bool display = true, single = true, mouse = true, keys = true, power = true, hdr = true, game = true,
         capture = false, dvr = false;
};
struct Operation {
    std::string label, kind;
    Json target = Json::object(), before, after;
};
class System {
  public:
    virtual ~System() = default;
    virtual Json read(const Operation &op) = 0;
    virtual void write(const Operation &op, const Json &value) = 0;
    virtual std::string owner() const {
        return identity();
    }
};
class WindowsSystem : public System {
  public:
    Json read(const Operation &op) override;
    void write(const Operation &op, const Json &value) override;
};
class MemorySystem : public System {
  public:
    Json state = Json::object();
    int writes = 0, failAt = -1;
    Json read(const Operation &op) override;
    void write(const Operation &op, const Json &value) override;
    std::string owner() const override {
        return "simulation-only";
    }
};
class Session {
    fs::path root_;
    System &system_;
    Json journal_;
    void save();

  public:
    Session(fs::path root, System &system) : root_(std::move(root)), system_(system) {}
    bool active() const;
    Json summary() const;
    fs::path root() const {
        return root_;
    }
    void apply(std::vector<Operation> operations, const std::string &scenario,
               std::function<void(const std::string &)> log = {}, std::function<void()> protection = {});
    bool restore(std::function<void(const std::string &)> log = {}, bool recovery = false);
    void confirmDisplay();
};
std::vector<Display> enumerateDisplays();
Options recommendedOptions(Options options, const std::vector<Display> &displays, bool remote,
                           bool gameAvailable, bool okwwAvailable, std::vector<std::string> &notes);
std::vector<Operation> sdrPlan(const std::vector<Operation> &targets, System &system,
                             std::vector<std::string> &notes);
bool gameRunning();
bool okwwRunning();
bool isOkwwProcess(const std::wstring &name);
bool okwwRunning(const fs::path &config);
struct OkwwInstallation {
    fs::path root, config, draft;
    std::string version, kind, source;
    Role suggestedRole = Role::Secondary;
};
OkwwInstallation preferredInstallation(const OkwwInstallation &detected, const Json &preferences);
Role preferredRole(const OkwwInstallation &installation, const Json &preferences);
OkwwInstallation inspectOkww(const fs::path &selected);
OkwwInstallation detectOkww();
std::vector<Operation> okwwPlan(const Options &options, std::vector<std::string> &notes);
std::string describePlan(const std::vector<Operation> &operations);
fs::path findGameSaved(const fs::path &selected);
fs::path detectGame();
std::vector<Operation> buildPlan(const Options &options, WindowsSystem &system,
                                 std::vector<std::string> &notes);
std::vector<Operation> gamePlan(const fs::path &saved, int width, int height, int fps,
                                std::vector<std::string> &notes);
std::vector<std::string> gameGraphicsStatus(const fs::path &saved);
std::string patchIni(const std::string &input, const std::string &section,
                     const std::vector<std::pair<std::string, std::string>> &values);
Json diagnostic();
Json graphicsAudit(const fs::path &gamePath);
class Database {
    void *db_ = nullptr;

  public:
    explicit Database(const fs::path &path, bool writable = false);
    ~Database();
    Database(const Database &) = delete;
    std::optional<std::string> get(const std::string &key);
    void set(const std::string &key, const std::string &value);
    void exec(const std::string &sql);
    void backup(const fs::path &path);
};
struct NvidiaFilters {
    fs::path executable;
    std::string guidance;
    // Available when the current NVIDIA App settings page exposes its filter switch.
    std::optional<bool> enabled;
};
NvidiaFilters detectNvidiaFilters();
std::vector<Operation> nvidiaFilterPlan(const NvidiaFilters &filters);
bool readNvidiaFilterState();
void writeNvidiaFilterState(bool enabled);
} // namespace studio
