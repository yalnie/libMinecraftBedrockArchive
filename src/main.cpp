#include <atomic>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <nlohmann/json.hpp>
#include <unordered_map>
#include <string>
#include <vector>
#include <pthread.h>
#include <unistd.h>
#include <android/log.h>
#include <dobby.h>

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "MinecraftBedrockArchive", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "MinecraftBedrockArchive", __VA_ARGS__)

namespace fs = std::filesystem;

class OreUIConfig {
public:
    void *mUnknown1;
    void *mUnknown2;
    std::function<bool()> mUnknown3;
    std::function<bool()> mUnknown4;
};

class OreUi {
public:
    std::unordered_map<std::string, OreUIConfig> mConfigs;
};

#ifndef USE_PATH_MOD
std::string getPackageName() {
    std::ifstream cmdline("/proc/self/cmdline");
    std::string pkgName;
    if (std::getline(cmdline, pkgName, '\0') && !pkgName.empty()) {
        return pkgName;
    }
    return "com.mojang.minecraftpe"; 
}
#endif

std::string getConfigDir() {
    std::string primary = "";
#ifdef USE_PATH_MOD
    primary = "/sdcard/games/MinecraftBedrockArchive/";
#else
    std::string pkgName = getPackageName();
    primary = "/sdcard/Android/data/" + pkgName + "/files/mods/MinecraftBedrockArchive/";
#endif
    std::error_code ec;
    fs::create_directories(primary, ec); 
    return primary;
}

bool loadJson(const std::string &path, nlohmann::ordered_json &out) {
    std::error_code ec;
    if (!fs::exists(path, ec)) {
        return false;
    }
    std::ifstream inFile(path);
    if (!inFile.is_open()) {
        return false;
    }
    try {
        inFile >> out;
        return out.is_object();
    } catch (const std::exception &e) {
        LOGE("Failed to parse config %s: %s", path.c_str(), e.what());
        out = nlohmann::ordered_json::object();
        return false;
    }
}

void saveJson(const std::string &path, const nlohmann::ordered_json &j) {
    std::error_code ec;
    fs::create_directories(fs::path(path).parent_path(), ec);
    std::string tmpPath = path + ".tmp";
    FILE *f = std::fopen(tmpPath.c_str(), "w");
    if (!f) {
        LOGE("Failed to open config file for writing: %s", path.c_str());
        return;
    }
    std::string jsonStr = j.dump(4);
    size_t written = std::fwrite(jsonStr.data(), 1, jsonStr.size(), f);
    std::fclose(f);
    if (written != jsonStr.size()) {
        std::remove(tmpPath.c_str());
        LOGE("Failed to write full config file: %s", path.c_str());
        return;
    }
    if (std::rename(tmpPath.c_str(), path.c_str()) != 0) {
        std::remove(tmpPath.c_str());
        LOGE("Failed to replace config file: %s", path.c_str());
    }
}

// OreUI hook
void (*orig_OreUi_init)(OreUi&, void*, void*, void*, void*, void*);

void hook_OreUi_init(OreUi &a1, void *a2, void *a3, void *a4, void *a5, void *a6) {
    orig_OreUi_init(a1, a2, a3, a4, a5, a6);

    std::string filePath = getConfigDir() + "ForceCloseOreUI.json";
    nlohmann::ordered_json oreUiJson;
    bool loaded = loadJson(filePath, oreUiJson);
    bool updated = !loaded;

    nlohmann::ordered_json newJson;
    bool isEnabled = true;

    if (oreUiJson.contains("Settings") && oreUiJson["Settings"].contains("enabled") && oreUiJson["Settings"]["enabled"].is_boolean()) {
        isEnabled = oreUiJson["Settings"]["enabled"];
    } else {
        updated = true;
    }
    newJson["Settings"]["enabled"] = isEnabled;

    for (auto &data : a1.mConfigs) {
        bool value = false;
        
        if (oreUiJson.contains("Screens") && oreUiJson["Screens"].contains(data.first) && oreUiJson["Screens"][data.first].is_boolean()) {
            value = oreUiJson["Screens"][data.first];
        } else {
            updated = true;
        }

        newJson["Screens"][data.first] = value;

        if (isEnabled) {
            data.second.mUnknown3 = [value]() { return value; };
            data.second.mUnknown4 = [value]() { return value; };
        }
    }

    std::error_code ec;
    if (updated || !fs::exists(filePath, ec)) {
        saveJson(filePath, newJson);
    }
}

// NoDisconnect hook
bool (*orig_isInEDUMultiplayerSession)(void*);

bool hook_isInEDUMultiplayerSession(void* _this) {
    return true;
}

// Signatures
const char* OREUI_PATTERN = "? ? ? A9 ? ? ? A9 ? ? ? A9 ? ? ? A9 ? ? ? A9 ? ? ? A9 ? ? ? 91 ? ? ? D1 ? ? ? B9 ? ? ? D5 F7 03 04 AA ? ? ? F9 F6 03 02 2A";
const char* EDU_MULTIPLAYER_PATTERN = "? ? ? D1 ? ? ? A9 ? ? ? F9 ? ? ? A9 ? ? ? 91 55 D0 3B D5 F3 03 00 AA ? ? ? F9 ? ? ? F8 ? ? ? F9 ? ? ? F9 ? ? ? 91 20 01 3F D6 ? ? ? F9 ? ? ? B4 ? ? ? 39 ? ? ? 34 ? ? ? F9 ? ? ? F9";
const char* MAX_PLAYERS_PATTERN = "A8 73 40 B9 09 F0 A7 52 6A A2 0C 91 69 4A 03 B9 68 22 03 B9 7F C2 01 F9 40 01 00 AD 60 82 1A AD 60 DE 80 3D 69 8A 03 B9 E8 02 40 F9 EA 07 00 F9";

static uintptr_t ResolveSignature(const char* sig) {
    std::vector<int> pattern;
    size_t firstFixedIdx = std::string::npos;
    const char* p = sig;
    while (*p) {
        if (*p == ' ') { p++; continue; }
        if (*p == '?') { pattern.push_back(-1); p++; if (*p == '?') p++; continue; }
        if (firstFixedIdx == std::string::npos) firstFixedIdx = pattern.size();
        pattern.push_back(static_cast<int>(strtol(p, nullptr, 16)));
        p += 2;
    }
    if (pattern.empty() || firstFixedIdx == std::string::npos) return 0;

    FILE* fp = fopen("/proc/self/maps", "r");
    if (!fp) return 0;

    const uint8_t firstFixedByte = static_cast<uint8_t>(pattern[firstFixedIdx]);
#ifdef __aarch64__
    constexpr size_t kStep = 4;
#else
    constexpr size_t kStep = 1;
#endif

    char line[512];
    while (fgets(line, sizeof(line), fp)) {
        if (!strstr(line, "libminecraftpe.so") || !strstr(line, "r-x")) continue;

        uintptr_t start, end;
        if (sscanf(line, "%lx-%lx", &start, &end) != 2) continue;

        uint8_t* scan_base = reinterpret_cast<uint8_t*>(start);
        size_t size = end - start;
        if (size < pattern.size()) continue;

        for (size_t i = 0; i + pattern.size() <= size; i += kStep) {
            if (scan_base[i + firstFixedIdx] != firstFixedByte) continue;

            bool found = true;
            for (size_t j = 0; j < pattern.size(); j++) {
                if (pattern[j] != -1 && scan_base[i + j] != pattern[j]) {
                    found = false;
                    break;
                }
            }
            if (found) {
                fclose(fp);
                return reinterpret_cast<uintptr_t>(scan_base + i);
            }
        }
    }
    fclose(fp);
    return 0;
}

static bool isMinecraftPeLoaded() {
    FILE* fp = fopen("/proc/self/maps", "r");
    if (!fp) return false;
    char line[512];
    bool loaded = false;
    while (fgets(line, sizeof(line), fp)) {
        if (strstr(line, "libminecraftpe.so") && strstr(line, "r-x")) {
            loaded = true;
            break;
        }
    }
    fclose(fp);
    return loaded;
}

static std::mutex gHookMutex;
static std::atomic<bool> gOreUiHooked{false};

static bool TryApplyOreUiHook() {
    if (gOreUiHooked.load(std::memory_order_acquire)) {
        return true;
    }
    std::lock_guard<std::mutex> lock(gHookMutex);
    if (gOreUiHooked.load(std::memory_order_relaxed)) {
        return true;
    }
    uintptr_t addr = ResolveSignature(OREUI_PATTERN);
    if (addr != 0) {
        LOGI("SUCCESS: Found OreUI signature! Applying DobbyHook...");
        DobbyHook(reinterpret_cast<void*>(addr), reinterpret_cast<void*>(hook_OreUi_init), reinterpret_cast<void**>(&orig_OreUi_init));
        gOreUiHooked.store(true, std::memory_order_release);
        return true;
    }
    return false;
}

static void* (*orig_dlopen)(const char*, int) = nullptr;
static void* (*orig_android_dlopen_ext)(const char*, int, const void*) = nullptr;

static void* hook_dlopen(const char* filename, int flag) {
    void* handle = orig_dlopen(filename, flag);
    if (handle && filename && strstr(filename, "libminecraftpe.so")) {
        TryApplyOreUiHook();
    }
    return handle;
}

static void* hook_android_dlopen_ext(const char* filename, int flag, const void* extinfo) {
    void* handle = orig_android_dlopen_ext(filename, flag, extinfo);
    if (handle && filename && strstr(filename, "libminecraftpe.so")) {
        TryApplyOreUiHook();
    }
    return handle;
}

void* InjectionThread(void* arg) {
    LOGI("MinecraftBedrockArchive Turbo Thread started.");

    while (!isMinecraftPeLoaded()) {
        usleep(1000);
    }

    LOGI("libminecraftpe.so mapped! Scanning memory instantly...");

    // Hook OreUI before doing any slow config file I/O
    TryApplyOreUiHook();

    // NoDisconnect config
    std::string noDisconnectPath = getConfigDir() + "NoDisconnect.json";
    nlohmann::ordered_json noDisconnectJson;
    bool ndLoaded = loadJson(noDisconnectPath, noDisconnectJson);
    nlohmann::ordered_json newNdJson;
    bool ndUpdated = !ndLoaded;
    bool ndEnabled = true;

    if (noDisconnectJson.contains("Settings") && noDisconnectJson["Settings"].contains("enabled") && noDisconnectJson["Settings"]["enabled"].is_boolean()) {
        ndEnabled = noDisconnectJson["Settings"]["enabled"];
    } else {
        ndUpdated = true;
    }
    
    newNdJson["Settings"]["enabled"] = ndEnabled;

    std::error_code ec;
    if (ndUpdated || !fs::exists(noDisconnectPath, ec)) {
        saveJson(noDisconnectPath, newNdJson);
    }

    // MaxPlayers config
    std::string maxPlayersPath = getConfigDir() + "MaxPlayers.json";
    nlohmann::ordered_json maxPlayersJson;
    bool mpLoaded = loadJson(maxPlayersPath, maxPlayersJson);
    nlohmann::ordered_json newMpJson;
    bool mpUpdated = !mpLoaded;
    bool mpEnabled = true;
    int mpValue = 5; 

    if (maxPlayersJson.contains("Settings") && maxPlayersJson["Settings"].contains("enabled") && maxPlayersJson["Settings"]["enabled"].is_boolean()) {
        mpEnabled = maxPlayersJson["Settings"]["enabled"];
    } else {
        mpUpdated = true;
    }

    if (maxPlayersJson.contains("Settings") && maxPlayersJson["Settings"].contains("value") && maxPlayersJson["Settings"]["value"].is_number()) {
        mpValue = maxPlayersJson["Settings"]["value"];
    } else {
        mpUpdated = true;
    }
    
    newMpJson["Settings"]["enabled"] = mpEnabled;
    newMpJson["Settings"]["value"] = mpValue;

    if (mpUpdated || !fs::exists(maxPlayersPath, ec)) {
        saveJson(maxPlayersPath, newMpJson);
    }

    // Hook application loop
    bool noDisconnectHooked = false;
    bool maxPlayersHooked = false;

    for (int attempts = 1; attempts <= 100; attempts++) {
        if (!gOreUiHooked.load(std::memory_order_acquire)) {
            TryApplyOreUiHook();
        }

        if (!noDisconnectHooked) {
            if (ndEnabled) {
                uintptr_t addr = ResolveSignature(EDU_MULTIPLAYER_PATTERN);
                if (addr != 0) {
                    LOGI("SUCCESS: Found EduMultiplayer signature! Applying NoDisconnect DobbyHook...");
                    DobbyHook((void*)addr, (void*)hook_isInEDUMultiplayerSession, (void**)&orig_isInEDUMultiplayerSession);
                    noDisconnectHooked = true;
                }
            } else {
                noDisconnectHooked = true;
            }
        }

        if (!maxPlayersHooked) {
            if (mpEnabled && mpValue != 5) {
                uintptr_t addr = ResolveSignature(MAX_PLAYERS_PATTERN);
                if (addr != 0) {
                    LOGI("SUCCESS: Found MaxPlayers signature! Applying MaxPlayers Hook...");
                    
                    uint32_t patchInstruction = 0x52800008 | (mpValue << 5);
                    DobbyCodePatch((void*)addr, (uint8_t*)&patchInstruction, 4);
                    
                    maxPlayersHooked = true;
                }
            } else {
                maxPlayersHooked = true;
            }
        }

        if (gOreUiHooked.load(std::memory_order_acquire) && noDisconnectHooked && maxPlayersHooked) break;
        usleep(50000); 
    }

    if (!gOreUiHooked.load(std::memory_order_acquire)) LOGE("FATAL: Could not find OreUI pattern in memory.");
    if (ndEnabled && !noDisconnectHooked) LOGE("FATAL: Could not find EduMultiplayer pattern in memory.");
    if (mpEnabled && mpValue != 5 && !maxPlayersHooked) LOGE("FATAL: Could not find MaxPlayers pattern in memory.");

    return nullptr;
}

__attribute__((constructor))
void MinecraftBedrockArchive_Init() {
    if (isMinecraftPeLoaded()) {
        TryApplyOreUiHook();
    } else {
        if (void* sym = dlsym(RTLD_DEFAULT, "android_dlopen_ext")) {
            DobbyHook(sym, reinterpret_cast<void*>(hook_android_dlopen_ext), reinterpret_cast<void**>(&orig_android_dlopen_ext));
        }
        if (void* sym = dlsym(RTLD_DEFAULT, "dlopen")) {
            DobbyHook(sym, reinterpret_cast<void*>(hook_dlopen), reinterpret_cast<void**>(&orig_dlopen));
        }
    }

    pthread_t thread;
    pthread_create(&thread, nullptr, InjectionThread, nullptr);
    pthread_detach(thread);
}
