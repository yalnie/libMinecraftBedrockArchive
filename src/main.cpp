#include <filesystem>
#include <fstream>
#include <functional>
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

void saveJson(const std::string &path, const nlohmann::ordered_json &j) {
    std::error_code ec;
    fs::create_directories(fs::path(path).parent_path(), ec);
    FILE *f = std::fopen(path.c_str(), "w");
    if (!f) {
        LOGE("Failed to open config file for writing: %s", path.c_str());
        return;
    }
    std::string jsonStr = j.dump(4);
    std::fwrite(jsonStr.data(), 1, jsonStr.size(), f);
    std::fclose(f);
}

// OreUI hook
void (*orig_OreUi_init)(OreUi&, void*, void*, void*, void*, void*);

void hook_OreUi_init(OreUi &a1, void *a2, void *a3, void *a4, void *a5, void *a6) {
    orig_OreUi_init(a1, a2, a3, a4, a5, a6);

    std::string filePath = getConfigDir() + "ForceCloseOreUI.json";
    nlohmann::ordered_json oreUiJson;
    bool updated = false;

    if (fs::exists(filePath)) {
        std::ifstream inFile(filePath);
        if (inFile.is_open()) {
            inFile >> oreUiJson;
            inFile.close();
        }
    }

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

    if (updated || !fs::exists(filePath)) {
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
    const char* p = sig;
    while (*p) {
        if (*p == ' ') { p++; continue; }
        if (*p == '?') { pattern.push_back(-1); p++; if(*p=='?') p++; continue; }
        pattern.push_back(strtol(p, nullptr, 16));
        p += 2;
    }

    FILE* fp = fopen("/proc/self/maps", "r");
    if (!fp) return 0;

    char line[512];
    while (fgets(line, sizeof(line), fp)) {
        if (!strstr(line, "libminecraftpe.so") || !strstr(line, "r-x")) continue; 
        
        uintptr_t start, end;
        if (sscanf(line, "%lx-%lx", &start, &end) != 2) continue;

        uint8_t* scan_base = (uint8_t*)start;
        size_t size = end - start;
        if (size < pattern.size()) continue;

        for (size_t i = 0; i < size - pattern.size(); i++) {
            bool found = true;
            for (size_t j = 0; j < pattern.size(); j++) {
                if (pattern[j] != -1 && scan_base[i + j] != pattern[j]) {
                    found = false;
                    break;
                }
            }
            if (found) {
                fclose(fp);
                return (uintptr_t)(scan_base + i);
            }
        }
    }
    fclose(fp);
    return 0;
}

void* InjectionThread(void* arg) {
    LOGI("MinecraftBedrockArchive Turbo Thread started.");

    bool isLoaded = false;
    while (!isLoaded) {
        FILE* fp = fopen("/proc/self/maps", "r");
        if (fp) {
            char line[512];
            while (fgets(line, sizeof(line), fp)) {
                if (strstr(line, "libminecraftpe.so") && strstr(line, "r-x")) {
                    isLoaded = true;
                    break;
                }
            }
            fclose(fp);
        }
        if (!isLoaded) usleep(10000); 
    }

    LOGI("libminecraftpe.so mapped! Scanning memory instantly...");

    // NoDisconnect config
    std::string noDisconnectPath = getConfigDir() + "NoDisconnect.json";
    nlohmann::ordered_json noDisconnectJson;
    nlohmann::ordered_json newNdJson;
    bool ndUpdated = false;
    bool ndEnabled = true;

    if (fs::exists(noDisconnectPath)) {
        std::ifstream inFile(noDisconnectPath);
        if (inFile.is_open()) {
            inFile >> noDisconnectJson;
            inFile.close();
        }
    }

    if (noDisconnectJson.contains("Settings") && noDisconnectJson["Settings"].contains("enabled") && noDisconnectJson["Settings"]["enabled"].is_boolean()) {
        ndEnabled = noDisconnectJson["Settings"]["enabled"];
    } else {
        ndUpdated = true;
    }
    
    newNdJson["Settings"]["enabled"] = ndEnabled;

    if (ndUpdated || !fs::exists(noDisconnectPath)) {
        saveJson(noDisconnectPath, newNdJson);
    }

    // MaxPlayers config
    std::string maxPlayersPath = getConfigDir() + "MaxPlayers.json";
    nlohmann::ordered_json maxPlayersJson;
    nlohmann::ordered_json newMpJson;
    bool mpUpdated = false;
    bool mpEnabled = true;
    int mpValue = 5; 

    if (fs::exists(maxPlayersPath)) {
        std::ifstream inFile(maxPlayersPath);
        if (inFile.is_open()) {
            inFile >> maxPlayersJson;
            inFile.close();
        }
    }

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

    if (mpUpdated || !fs::exists(maxPlayersPath)) {
        saveJson(maxPlayersPath, newMpJson);
    }

    // Hook application loop
    bool oreUiHooked = false;
    bool noDisconnectHooked = false;
    bool maxPlayersHooked = false;

    for (int attempts = 1; attempts <= 100; attempts++) {
        if (!oreUiHooked) {
            uintptr_t addr = ResolveSignature(OREUI_PATTERN);
            if (addr != 0) {
                LOGI("SUCCESS: Found OreUI signature! Applying DobbyHook...");
                DobbyHook((void*)addr, (void*)hook_OreUi_init, (void**)&orig_OreUi_init);
                oreUiHooked = true;
            }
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

        if (oreUiHooked && noDisconnectHooked && maxPlayersHooked) break;
        usleep(50000); 
    }

    if (!oreUiHooked) LOGE("FATAL: Could not find OreUI pattern in memory.");
    if (ndEnabled && !noDisconnectHooked) LOGE("FATAL: Could not find EduMultiplayer pattern in memory.");
    if (mpEnabled && mpValue != 5 && !maxPlayersHooked) LOGE("FATAL: Could not find MaxPlayers pattern in memory.");

    return nullptr;
}

__attribute__((constructor))
void MinecraftBedrockArchive_Init() {
    pthread_t thread;
    pthread_create(&thread, nullptr, InjectionThread, nullptr);
    pthread_detach(thread);
}
