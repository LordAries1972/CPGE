#include "Includes.h"
#include "Configuration.h"
#include "Debug.h"
#include "WinSystem.h"
#include "RenderAngle.h"
#include "PUNPack.h"
#include <random>

// ---- the config FILE is stored sealed: encrypted and checksummed (PunStatic: usable here, the global Configuration is built before punPack) ----
// Layout: "CFG1" | CRC32 of the plain JSON | plain size | key length | random key | encrypted JSON.  The key is stored with the data, so this keeps
// the settings from being read or edited casually and detects corruption / tampering; it is not a secret held elsewhere.  A plain JSON file
// (older versions, or hand-edited) is still accepted and is rewritten sealed by the next save.
extern PUNPack punPack;                                   // the game's PUNPack (main.cpp); initialised at the top of main(), before the first config.loadConfig()

namespace
{
    // Use the initialised PUNPack instance when there is one; during static initialisation (the Configuration global is built before main runs) the
    // instance-free PunStatic versions give identical results, so the file can be read at any time.
    inline uint32_t CfgCrc(const void* d, size_t n) { return punPack.IsInitialized() ? punPack.CalculateChecksum(d, n) : PunStatic::Crc32(d, n); }
    inline void CfgCipher(std::vector<uint8_t>& d, const std::vector<uint8_t>& k) { if (punPack.IsInitialized()) punPack.StreamCipher(d, k); else PunStatic::StreamCipher(d, k); }
    constexpr uint8_t kCfgMagic[4] = { 'C', 'F', 'G', '1' };
    inline void CfgPut32(std::vector<uint8_t>& v, uint32_t x) { for (int i = 0; i < 4; ++i) v.push_back(static_cast<uint8_t>(x >> (8 * i))); }
    inline uint32_t CfgGet32(const uint8_t* p) { return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24); }
    // Plain JSON text -> sealed bytes.
    std::vector<uint8_t> CfgSeal(const std::string& text)
    {
        std::random_device rd; std::vector<uint8_t> key(32);
        for (uint8_t& b : key) b = static_cast<uint8_t>(rd() & 0xFFu);        // a fresh key every save
        std::vector<uint8_t> body(text.begin(), text.end());
        std::vector<uint8_t> blob(kCfgMagic, kCfgMagic + 4);
        CfgPut32(blob, CfgCrc(body.data(), body.size())); CfgPut32(blob, static_cast<uint32_t>(body.size())); CfgPut32(blob, static_cast<uint32_t>(key.size()));
        blob.insert(blob.end(), key.begin(), key.end());
        CfgCipher(body, key);
        blob.insert(blob.end(), body.begin(), body.end());
        return blob;
    }
    // Sealed bytes -> JSON text.  Returns 0 = opened and the checksum matched, 1 = not sealed (plain text: caller parses it as is), 2 = sealed but corrupt.
    int CfgOpen(const std::vector<uint8_t>& raw, std::string& text)
    {
        if (raw.size() < 4 || std::memcmp(raw.data(), kCfgMagic, 4) != 0) { text.assign(raw.begin(), raw.end()); return 1; }
        if (raw.size() < 16) return 2;
        const uint32_t crc = CfgGet32(&raw[4]), size = CfgGet32(&raw[8]), keyLen = CfgGet32(&raw[12]);
        if (keyLen == 0 || keyLen > 4096 || 16 + static_cast<size_t>(keyLen) + size != raw.size()) return 2;     // exact layout
        const std::vector<uint8_t> key(raw.begin() + 16, raw.begin() + 16 + keyLen);
        std::vector<uint8_t> body(raw.begin() + 16 + keyLen, raw.end());
        CfgCipher(body, key);
        if (CfgCrc(body.data(), body.size()) != crc) return 2;                                       // checksum verification
        text.assign(body.begin(), body.end());
        return 0;
    }
}

extern Debug debug;
extern SystemUtils sysUtils;

// Constructor
Configuration::Configuration() : configFile(L"GameConfig.cfg") {
    loadConfig();
}

// Destructor
Configuration::~Configuration() {
	if (bShutdownComplete) return;                                      // Prevent double destruction
    // Optionally save the configuration before destruction
    saveConfig();
    bShutdownComplete = true;
}

// Instance method to get the current configuration
MyConfig Configuration::GetConfig() const {
    return myConfig;
}

// Instance method to load the configuration from a file
bool Configuration::loadConfig() {
#if defined(PLATFORM_WINDOWS)
    std::ifstream configStream(configFile, std::ios::binary);
#else
    std::ifstream configStream(NarrowPathForFstream(configFile), std::ios::binary);
#endif
    if (!configStream.is_open()) {
        debug.logLevelMessage(LogLevel::LOG_WARNING,
            L"[Configuration] GameConfig.cfg not found - saving and using default configuration.");
        myConfig = MyConfig();
        // First start on this machine (packages ship without GameConfig.cfg): the
        // saved defaults must already name a renderer this binary was built with.
        myConfig.rendererType = ValidateRendererForPlatform(myConfig.rendererType);
        if (!saveConfig()) {
            debug.logLevelMessage(LogLevel::LOG_WARNING,
                L"[Configuration] Failed to save default GameConfig.cfg!");
        }
        return true;
    }

    // Deserialize the configuration from JSON
    try {
        // Read the whole file; open it if sealed (decrypt + verify the file checksum), or take it as plain JSON (older / hand-edited file).
        const std::vector<uint8_t> raw((std::istreambuf_iterator<char>(configStream)), std::istreambuf_iterator<char>());
        configStream.close();                   // before ANY saveConfig() below: Windows cannot replace a file that is still open
        std::string text;
        const int sealState = CfgOpen(raw, text);
        if (sealState == 2) throw std::runtime_error("GameConfig.cfg failed its checksum (corrupt or tampered)");   // handled below: log and keep the defaults
        if (sealState == 1) debug.logLevelMessage(LogLevel::LOG_INFO, L"[Configuration] GameConfig.cfg is plain text: it will be saved encrypted from now on.");
        json j = json::parse(text);
        myConfig.current_money = j["current_money"];
        myConfig.level = j["level"];
        myConfig.playMusic = j["playMusic"];
        myConfig.musicVolume = j["musicVolume"];
        myConfig.masterVolume = j["masterVolume"];
        myConfig.ambientVolume = j["ambientVolume"];
        myConfig.dialogVolume = j["dialogVolume"];
        myConfig.enableVSync = j["enableVSync"];
        myConfig.msaaEnabled = j["msaaEnabled"];
        myConfig.antiAliasingEnabled = j["antiAliasingEnabled"];
        myConfig.msaaSamples = std::clamp(j.value("msaaSamples", 4), 2, 8);
        if (myConfig.msaaSamples != 2 && myConfig.msaaSamples != 4 && myConfig.msaaSamples != 8)
            myConfig.msaaSamples = 4;
        myConfig.MipMapping = j["MipMapping"];
        myConfig.BackCulling = j["BackCulling"];
        myConfig.aiRecordSessions = j.value("aiRecordSessions", true);
        myConfig.aiRecallRecent = j.value("aiRecallRecent", false);
        myConfig.aiAdaptiveStrategies = j.value("aiAdaptiveStrategies", true);
        myConfig.aiRestartCountdown = j.value("aiRestartCountdown", false);
        // Recording master enable: the default is the platform-guarded field default, so it applies only when the key is absent.
        // NOT part of calculateChecksum(): adding it there would fail validation on every existing config and reset it.
        myConfig.enableRecording = j.value("enableRecording", myConfig.enableRecording);
        myConfig.autoFire = j.value("autoFire", false);
        myConfig.language = j.value("language", std::string("en"));
        myConfig.demoLengthMinutes = kDemoLengthMinutes[DemoLengthIndex(j.value("demoLengthMinutes", kDemoLengthDefault))];
        myConfig.showDebugInfo = j.value("showDebugInfo", false);
        myConfig.buildVersion = j["buildVersion"];
        myConfig.buildSubVersion = j["buildSubVersion"];
        myConfig.build = j["build"];
        myConfig.fov = j["fov"];
        myConfig.autoFov = j.value("autoFov", false);
        myConfig.maxPitch = j["maxPitch"];
        myConfig.minPitch = j["minPitch"];
        myConfig.nearPlane = j["nearPlane"];
        myConfig.farPlane = j["farPlane"];
        myConfig.aspectRatio = j.value("aspectRatio", 16.0 / 9.0);
        myConfig.zoomSensitivity = j["zoomSensitivity"];
        myConfig.moveSensitivity = j["moveSensitivity"];
        myConfig.joystickSensitivity = j.value("joystickSensitivity", 0.01);
        myConfig.joystickRotationSensitivity = j.value("joystickRotationSensitivity", 0.001);
        // Clamp to the 0.0 - 1.0 mic gain range (older configs stored up to 20.0)
        myConfig.microphoneVolume = std::clamp(j.value("microphoneVolume", 0.8), 0.0, 1.0);
        // Clamp to 0.0 - 1.0 (the settings slider used to allow up to 5.0 and such a value may be saved; the speech engine's volume is 0 - 100 % and cannot go above 1.0)
        myConfig.TTSVolume = std::clamp(j.value("TTSVolume", 1.0), 0.0, 1.0);
        myConfig.UseTTS = j["UseTTS"];
        myConfig.displayMode      = j.value("displayMode",      2);
        myConfig.resolutionWidth  = j.value("resolutionWidth",  1152);
        myConfig.resolutionHeight = j.value("resolutionHeight", 864);
        myConfig.refreshRate      = j.value("refreshRate",      60);
        myConfig.rendererType     = j.value("rendererType", 0);
        myConfig.buffering        = j.value("buffering", 1);
        // Shadow + image settings: optional keys (older configs do not have them).
        myConfig.shadowsEnabled   = j.value("shadowsEnabled",  true);
        myConfig.shadowQuality    = std::clamp(j.value("shadowQuality",   1), 0, 2);
        myConfig.maxSpotShadows   = std::clamp(j.value("maxSpotShadows",  8), 0, 8);
        myConfig.maxPointShadows  = std::clamp(j.value("maxPointShadows", 4), 0, 4);
        myConfig.shadowDistance   = std::clamp(j.value("shadowDistance", 200.0), 50.0, 1000.0);
        myConfig.reflectionsEnabled = j.value("reflectionsEnabled", true);
        myConfig.reflectionQuality  = std::clamp(j.value("reflectionQuality", 1), 0, 2);
        myConfig.reflectionStrength = std::clamp(j.value("reflectionStrength", 1.0), 0.0, 2.0);
        myConfig.reflectionBlur     = std::clamp(j.value("reflectionBlur", 0.0), 0.0, 3.0);
        myConfig.reflectionUpdate   = std::clamp(j.value("reflectionUpdate", 1), 0, 2);
        myConfig.planarEnabled    = j.value("planarEnabled", true);
        myConfig.planarQuality    = std::clamp(j.value("planarQuality", 1), 0, 2);
        myConfig.planarStrength   = std::clamp(j.value("planarStrength", 1.0), 0.0, 1.0);
        myConfig.planarDistortion = std::clamp(j.value("planarDistortion", 0.3), 0.0, 1.0);
        myConfig.planarUpdate     = std::clamp(j.value("planarUpdate", 0), 0, 2);
        myConfig.planarMaxPlanes  = std::clamp(j.value("planarMaxPlanes", 2), 1, 4);
        myConfig.reflectionLive   = j.value("reflectionLive", true);
        myConfig.brightness       = std::clamp(j.value("brightness", 1.0), 0.5, 1.5);
        myConfig.contrast         = std::clamp(j.value("contrast",   1.0), 0.5, 1.5);
        myConfig.renderAngle      = std::clamp(j.value("renderAngle", 0), 0, 3);   // Render Angle: 0 / 90 / 180 / 270 deg
        myConfig.emissionEnabled   = j.value("emissionEnabled", true);
        myConfig.emissionIntensity = std::clamp(j.value("emissionIntensity", 1.0), 0.0, 3.0);
        // Vector system quality: optional keys (older configs do not have them), clamped to the ranges the Video tab offers.
        myConfig.vectorQuality    = std::clamp(j.value("vectorQuality", 0), 0, 3);
        myConfig.buildingMapQuality = std::clamp(j.value("buildingMapQuality", 1), 0, 2);
        myConfig.showMiniMap = j.value("showMiniMap", true);
        myConfig.vectorAutoOptimizeGames = j.value("vectorAutoOptimizeGames", false);
        myConfig.vectorLighting   = std::clamp(j.value("vectorLighting", 2), 0, 3);
        myConfig.vectorTargetFps  = std::clamp(j.value("vectorTargetFps", 60), 20, 240);
        myConfig.vectorDetailDist = std::clamp(j.value("vectorDetailDist", 1.0), 0.5, 2.0);
        myConfig.vectorShadows    = j.value("vectorShadows", true);
        myConfig.vectorParticles  = std::clamp(j.value("vectorParticles", 1.0), 0.25, 1.0);
        myConfig.vectorEffects    = j.value("vectorEffects", true);
        myConfig.vectorInterleaveH = j.value("vectorInterleaveH", false);
        myConfig.vectorInterleaveV = j.value("vectorInterleaveV", false) && !myConfig.vectorInterleaveH;     // never both (Horiz wins a hand-edited file)
        myConfig.chksum = j["chksum"];
    }
    catch (const std::exception& e) {
        // An empty, unreadable, corrupt or tampered file must NEVER stop the program: log it as a warning (an error would close the application),
        // reset every setting to its default and write a fresh sealed file, then carry on.
        std::wstring msg = L"[Configuration] GameConfig.cfg could not be used (" + sysUtils.widen(e.what()) + L") - resetting ALL settings to defaults.";
        debug.logLevelMessage(LogLevel::LOG_WARNING, msg);
        myConfig = MyConfig();
        myConfig.rendererType = ValidateRendererForPlatform(myConfig.rendererType);
        if (!saveConfig()) debug.logLevelMessage(LogLevel::LOG_WARNING, L"[Configuration] Could not save the default configuration; continuing with defaults in memory.");
        return true;
    }

    // Validate checksum, if fails, reset to defaults and force save
    if (!validateChecksum(myConfig)) 
    {
        debug.logLevelMessage(LogLevel::LOG_WARNING, L"Checksum validation failed / Tamper Proof Protection detected - RESETTING!!!!");   // a warning, not an error: an error dialog would close the program

        // Set to default base configuration
        myConfig = MyConfig();  // Default initialization
        debug.logLevelMessage(LogLevel::LOG_WARNING, L"Adopting default base configuration due to checksum failure.");

        // Save default config immediately
        if (!saveConfig()) {
            debug.logLevelMessage(LogLevel::LOG_WARNING, L"Failed to save default configuration after checksum failure!");
        }
        else {
            #if defined(_DEBUG_CONFIGURATION_)
                debug.logLevelMessage(LogLevel::LOG_DEBUG, L"Default configuration saved successfully.");
            #endif
        }
    }

    // Validate renderer against the compiled backend AFTER checksum check so the
    // raw stored value is used for checksum verification, not the adjusted one.
    {
        int corrected = ValidateRendererForPlatform(myConfig.rendererType);
        if (corrected != myConfig.rendererType) {
            debug.logLevelMessage(LogLevel::LOG_WARNING,
                L"[Configuration] rendererType in config does not match compiled backend — overriding and saving.");
            myConfig.rendererType = corrected;
            saveConfig();
        } else {
            myConfig.rendererType = corrected;
        }
    }

    // Always stamp the current build identity so the next saveConfig() records it.
    myConfig.buildVersion    = CURRENT_BUILD_VERSION;
    myConfig.buildSubVersion = CURRENT_BUILD_SUBVERSION;
    myConfig.build           = CURRENT_BUILD;

    #if defined(_DEBUG)
        debug.logLevelMessage(LogLevel::LOG_DEBUG, L"Configuration file loaded successfully.");
    #endif
    return true;
}

// Instance method to save the current configuration to a file
bool Configuration::saveConfig() {
#if defined(PLATFORM_WINDOWS)
    // Written to GameConfig.cfg.tmp first and renamed over the real file only after a complete write, so a failed or interrupted save can never leave an
    // empty or half-written GameConfig.cfg behind (that was the cause of the empty-input startup error).
    const std::wstring tmpFile = configFile + L".tmp";
    std::ofstream configStream(tmpFile, std::ios::binary | std::ios::trunc);   // binary: the file is sealed bytes, not text
#else
    const std::wstring tmpFile = configFile + L".tmp";
    std::ofstream configStream(NarrowPathForFstream(tmpFile), std::ios::binary | std::ios::trunc);
#endif
    if (!configStream.is_open()) {
        std::wstring msg = L"Error opening config file for saving: " + configFile;
        debug.logLevelMessage(LogLevel::LOG_ERROR, msg);
        return false;
    }

    // Serialize the configuration to JSON
    try {
        json j;
        j["buildVersion"] = myConfig.buildVersion;
        j["buildSubVersion"] = myConfig.buildSubVersion;
        j["build"] = myConfig.build;
        j["current_money"] = myConfig.current_money;
        j["level"] = myConfig.level;
        j["playMusic"] = myConfig.playMusic;
        j["musicVolume"] = myConfig.musicVolume;
        j["masterVolume"] = myConfig.masterVolume;
        j["ambientVolume"] = myConfig.ambientVolume;
        j["dialogVolume"] = myConfig.dialogVolume;
        j["enableVSync"] = myConfig.enableVSync;
        j["msaaEnabled"] = myConfig.msaaEnabled;
        j["antiAliasingEnabled"] = myConfig.antiAliasingEnabled;
        j["msaaSamples"] = myConfig.msaaSamples;
        j["MipMapping"] = myConfig.MipMapping;
        j["BackCulling"] = myConfig.BackCulling;
        j["aiRecordSessions"] = myConfig.aiRecordSessions;
        j["aiRecallRecent"] = myConfig.aiRecallRecent;
        j["aiAdaptiveStrategies"] = myConfig.aiAdaptiveStrategies;
        j["aiRestartCountdown"] = myConfig.aiRestartCountdown;
        j["enableRecording"] = myConfig.enableRecording;
        j["autoFire"] = myConfig.autoFire;
        j["language"] = myConfig.language;
        j["demoLengthMinutes"] = myConfig.demoLengthMinutes;
        j["showDebugInfo"] = myConfig.showDebugInfo;
        j["fov"] = myConfig.fov;
        j["autoFov"] = myConfig.autoFov;
        j["maxPitch"] = myConfig.maxPitch;
        j["minPitch"] = myConfig.minPitch;
        j["zoomSensitivity"] = myConfig.zoomSensitivity;
        j["moveSensitivity"] = myConfig.moveSensitivity;
        j["joystickSensitivity"] = myConfig.joystickSensitivity;
        j["joystickRotationSensitivity"] = myConfig.joystickRotationSensitivity;
        j["microphoneVolume"] = myConfig.microphoneVolume;
        j["nearPlane"] = myConfig.nearPlane;
		j["farPlane"] = myConfig.farPlane;
        j["aspectRatio"] = myConfig.aspectRatio;
        j["UseTTS"] = myConfig.UseTTS;
        j["TTSVolume"] = myConfig.TTSVolume;
        j["displayMode"]      = myConfig.displayMode;
        j["resolutionWidth"]  = myConfig.resolutionWidth;
        j["resolutionHeight"] = myConfig.resolutionHeight;
        j["refreshRate"]      = myConfig.refreshRate;
        j["rendererType"]     = myConfig.rendererType;
        j["buffering"]        = myConfig.buffering;
        j["shadowsEnabled"]   = myConfig.shadowsEnabled;
        j["shadowQuality"]    = myConfig.shadowQuality;
        j["maxSpotShadows"]   = myConfig.maxSpotShadows;
        j["maxPointShadows"]  = myConfig.maxPointShadows;
        j["shadowDistance"]   = myConfig.shadowDistance;
        j["reflectionsEnabled"] = myConfig.reflectionsEnabled;
        j["reflectionQuality"]  = myConfig.reflectionQuality;
        j["reflectionStrength"] = myConfig.reflectionStrength;
        j["reflectionBlur"]     = myConfig.reflectionBlur;
        j["reflectionUpdate"]   = myConfig.reflectionUpdate;
        j["planarEnabled"]    = myConfig.planarEnabled;
        j["planarQuality"]    = myConfig.planarQuality;
        j["planarStrength"]   = myConfig.planarStrength;
        j["planarDistortion"] = myConfig.planarDistortion;
        j["planarUpdate"]     = myConfig.planarUpdate;
        j["planarMaxPlanes"]  = myConfig.planarMaxPlanes;
        j["reflectionLive"]   = myConfig.reflectionLive;
        j["brightness"]       = myConfig.brightness;
        j["contrast"]         = myConfig.contrast;
        j["renderAngle"]      = myConfig.renderAngle;
        j["emissionEnabled"]   = myConfig.emissionEnabled;
        j["emissionIntensity"] = myConfig.emissionIntensity;
        j["vectorQuality"]     = myConfig.vectorQuality;
        j["buildingMapQuality"] = myConfig.buildingMapQuality;
        j["showMiniMap"] = myConfig.showMiniMap;
        j["vectorAutoOptimizeGames"] = myConfig.vectorAutoOptimizeGames;
        j["vectorLighting"]    = myConfig.vectorLighting;
        j["vectorInterleaveH"] = myConfig.vectorInterleaveH;
        j["vectorInterleaveV"] = myConfig.vectorInterleaveV;
        j["vectorTargetFps"]   = myConfig.vectorTargetFps;
        j["vectorDetailDist"]  = myConfig.vectorDetailDist;
        j["vectorShadows"]     = myConfig.vectorShadows;
        j["vectorParticles"]   = myConfig.vectorParticles;
        j["vectorEffects"]     = myConfig.vectorEffects;
        j["chksum"] = calculateChecksum(myConfig);

        const std::vector<uint8_t> sealed = CfgSeal(j.dump(4));                  // encrypt + checksum before it touches the disk
        configStream.write(reinterpret_cast<const char*>(sealed.data()), static_cast<std::streamsize>(sealed.size()));
        configStream.flush();
        if (!configStream.good()) throw std::runtime_error("write failed");
        configStream.close();
        std::error_code renameEc;
        std::filesystem::rename(std::filesystem::path(tmpFile), std::filesystem::path(configFile), renameEc);   // replaces the old file in one step
        if (renameEc) throw std::runtime_error("could not replace GameConfig.cfg");
    }
    catch (const std::exception& e) {
		std::wstring msg = L"Error saving configuration: " + sysUtils.widen(e.what());
        debug.logLevelMessage(LogLevel::LOG_WARNING, msg);   // a warning, not an error: an error dialog would close the program
        std::error_code removeEc;
        std::filesystem::remove(std::filesystem::path(tmpFile), removeEc);   // the old file is untouched; drop the partial one
        return false;
    }

    return true;
}

// Instance method to update the configuration
void Configuration::updateConfig(const MyConfig& newConfig) {
    myConfig = newConfig;
    if (onApply) onApply(myConfig);
}

void Configuration::setOnApplyCallback(std::function<void(const MyConfig&)> cb) {
    onApply = std::move(cb);
}

void Configuration::applyLive() const {
    if (onApply) onApply(myConfig);
}

// Validate the renderer type against what is actually compiled in for this platform.
// Returns the requested type if a matching backend was compiled; otherwise returns 0.
int Configuration::ValidateRendererForPlatform(int type)
{
#if defined(PLATFORM_WINDOWS)
    // Windows: 0=DX11  1=DX12  2=OpenGL  3=Vulkan
    // Each case only accepts the type if its backend define is present.
    switch (type)
    {
        case 0:
#if defined(__USE_DIRECTX_11__)
            return 0;
#else
            break;
#endif
        case 1:
#if defined(__USE_DIRECTX_12__)
            return 1;
#else
            break;
#endif
        case 2:
#if defined(__USE_OPENGL__)
            return 2;
#else
            break;
#endif
        case 3:
#if defined(__USE_VULKAN__)
            return 3;
#else
            break;
#endif
    }
    // Fall back to whatever renderer was compiled into this binary.
    #if defined(__USE_OPENGL__)
        return 2;
    #elif defined(__USE_DIRECTX_12__)
        return 1;
    #elif defined(__USE_VULKAN__)
        return 3;
    #else
        return 0;
    #endif
#elif defined(PLATFORM_LINUX) || defined(PLATFORM_ANDROID)
    // Linux/Android: 0=OpenGL  1=Vulkan
    switch (type)
    {
        case 0:
#if defined(__USE_OPENGL__)
            return 0;
#else
            break;
#endif
        case 1:
#if defined(__USE_VULKAN__)
            return 1;
#else
            break;
#endif
    }
    // Fall back to whatever renderer was compiled into this binary (mirrors
    // the Windows branch above). Returning a hard-coded 0 here broke every
    // Vulkan-only build: a config (or a checksum reset to defaults) with
    // rendererType 0 stayed 0, and CreateRendererInstance has no case 0
    // without __USE_OPENGL__ — "No valid renderer selected".
    #if defined(__USE_VULKAN__)
        return 1;
    #else
        return 0;
    #endif
#else
    // Apple (iOS / macOS): 0=OpenGL  1=Metal
    // Each case only accepts the type if its backend define is present.
    switch (type)
    {
        case 0:
#if defined(__USE_OPENGL__)
            return 0;
#else
            break;
#endif
        case 1:
#if defined(__USE_METAL__)
            return 1;
#else
            break;
#endif
    }
    // Fall back to whatever renderer was compiled into this binary (Metal
    // first on Apple — a Metal build defines __USE_METAL__; an OpenGL-only
    // Apple build falls back to 0).
    #if defined(__USE_METAL__)
        return 1;
    #elif defined(__USE_OPENGL__)
        return 0;
    #else
        return 0;
    #endif
#endif
}

// Calculate checksum for the configuration
long double Configuration::calculateChecksum(const MyConfig& cfg) const
{
    // Create a single string that contains the important values, 
    // that is everything, but the cksum field.
    std::ostringstream ss;
    ss << static_cast<int>(cfg.playMusic)
        << static_cast<int>(cfg.enableVSync)
        << static_cast<int>(cfg.msaaEnabled)
        << static_cast<int>(cfg.antiAliasingEnabled)
        << static_cast<int>(cfg.MipMapping)
        << static_cast<int>(cfg.BackCulling)
        << static_cast<int>(cfg.showDebugInfo)
        << static_cast<int>(cfg.UseTTS)
        << cfg.musicVolume
        << cfg.masterVolume
        << cfg.ambientVolume
        << cfg.dialogVolume
        << cfg.buildVersion
		<< cfg.buildSubVersion
		<< cfg.build
		<< cfg.fov
        << cfg.maxPitch
        << cfg.minPitch
        << cfg.zoomSensitivity
        << cfg.moveSensitivity
        << cfg.joystickSensitivity
        << cfg.joystickRotationSensitivity
        << cfg.microphoneVolume
        << cfg.nearPlane
		<< cfg.farPlane
        << cfg.aspectRatio
        << cfg.level
        << cfg.TTSVolume
        << cfg.rendererType
        << cfg.buffering
        << std::fixed << std::setprecision(4) << cfg.current_money
        ;

    std::string combined = ss.str();
    // FNV-1a 64-bit hash implementation
    uint64_t hash = 14695981039346656037ULL;
    for (char c : combined) {
        hash ^= static_cast<uint8_t>(c);
        hash *= 1099511628211ULL;
    }

    // Convert in a way that's not obviously tied to input.  Computed in double because JSON stores a double:
    // long double is wider on Android arm64 (and x86 Linux), so the saved value never matched on reload there.
    // MSVC long double is double, so existing Windows config files keep validating.
    const double obscured = static_cast<double>(hash) / 1337.77;

    return obscured;
}

// Validate checksum
bool Configuration::validateChecksum(const MyConfig& cfg) const
{
    long double calculatedChecksum = calculateChecksum(cfg);

    // Use tighter and cleaner comparison logic
    constexpr long double epsilon = 0.00001;

    if (std::fabs(calculatedChecksum - cfg.chksum) < epsilon) {
        return true;
    }

    // Optional: logging/debugging here
    debug.logLevelMessage(LogLevel::LOG_WARNING, L"Configuration checksum mismatch detected.");

    return false;
}

// Getters and setters for the configFile
std::wstring Configuration::getConfigFile() const {
    return configFile;
}

void Configuration::setConfigFile(const std::wstring& filename) {
    configFile = filename;
}
