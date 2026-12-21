# GamingAI System Usage Guide

## Overview

The GamingAI system is a comprehensive artificial intelligence framework designed for real-time player behavior analysis and adaptive enemy AI strategy generation in gaming environments. This guide provides detailed implementation examples and best practices for integrating the GamingAI system into your game engine.

## Table of Contents

1. [System Initialization](#system-initialization)
2. [Starting Player Behavior Monitoring](#starting-player-behavior-monitoring)
3. [Real-Time Data Collection](#real-time-data-collection)
4. [AI Command Injection](#ai-command-injection)
5. [Analysis Result Retrieval](#analysis-result-retrieval)
6. [Configuration Management](#configuration-management)
7. [Model Persistence](#model-persistence)
8. [Performance Monitoring](#performance-monitoring)
9. [Proper Shutdown Sequence](#proper-shutdown-sequence)
10. [Game Loop Integration](#game-loop-integration)
11. [Complete Usage Example](#complete-usage-example)

---

## System Initialization

### Basic Initialization

The GamingAI system must be initialized with proper configuration before use. The following example shows how to set up the AI system with optimal settings for real-time gaming performance:

```cpp
// Include required headers (already in your base set)
#include "GamingAI.h"

// Create GamingAI instance (should be global as per your base design)
GamingAI gamingAI;

// Initialize with custom configuration
AIModelConfiguration config;
config.maxModelSizeBytes = 256 * 1024 * 1024;        // 256MB model size limit
config.analysisIntervalSeconds = 15;                 // Analyze every 15 seconds
config.dataRetentionDays = 7.0f;                     // Keep data for 7 days
config.enableAdvancedPrediction = true;              // Enable advanced prediction algorithms
config.enableCrossSessionLearning = true;            // Learn across game sessions
config.learningRate = 0.15f;                         // Moderate learning rate
config.maxPlayerHistoryEntries = 500;                // 500 position history entries per player
config.enableRealTimeAnalysis = true;                // Enable real-time analysis

// Initialize the AI system
if (!gamingAI.Initialize(config)) {
    #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"Failed to initialize GamingAI system!");
    #endif
    return EXIT_FAILURE;
}
```

### Configuration Parameters Explained

/------------------------------|--------------------------------|-----------------------------------\
| Parameter                    | Purpose                        | Recommended Value                 |
|------------------------------|--------------------------------|-----------------------------------|
| `maxModelSizeBytes`          | Maximum memory for AI model    | 256MB for optimal performance     |
| `analysisIntervalSeconds`    | How often to perform analysis  | 15-30 seconds for real-time games |
| `dataRetentionDays`          | How long to keep learning data | 7 days for adaptive learning      |
| `enableAdvancedPrediction`   | Enable predictive algorithms   | `true` for advanced enemy AI      |
| `enableCrossSessionLearning` | Learn across play sessions     | `true` for persistent improvement |
| `learningRate`               | Speed of AI adaptation         | 0.15f for balanced learning       |
| `maxPlayerHistoryEntries`    | Position history per player    | 500-1000 for movement analysis    |
| `enableRealTimeAnalysis`     | Real-time processing           | `true` for immediate responses    |
\------------------------------|--------------------------------|-----------------------------------/

---

## Starting Player Behavior Monitoring

### Begin Monitoring Process

Once the system is initialized, start monitoring player behavior to begin data collection:

```cpp
// Start monitoring player behavior
if (!gamingAI.StartMonitoring()) {
    #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logLevelMessage(LogLevel::LOG_ERROR, L"Failed to start player behavior monitoring");
    #endif
    return false;
}

#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
    debug.logLevelMessage(LogLevel::LOG_INFO, L"GamingAI monitoring started successfully");
#endif
```

### Monitoring State Verification

You can verify the monitoring state at any time:

```cpp
// Check if monitoring is active
bool isMonitoringActive = gamingAI.IsMonitoring();
if (isMonitoringActive) {
    #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logLevelMessage(LogLevel::LOG_INFO, L"AI monitoring is currently active");
    #endif
} else {
    #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logLevelMessage(LogLevel::LOG_WARNING, L"AI monitoring is not active");
    #endif
}
```

---

## Real-Time Data Collection

### Player Position Data Collection

The AI system requires continuous player position data to analyze movement patterns and predict behavior:

```cpp
// In your main game loop, collect player position data
void UpdateGameLoop() {
    // Get active players from GamePlayer system
    std::vector<int> activePlayerIDs = gamePlayer.GetActivePlayerIDs();
    
    for (int playerID : activePlayerIDs) {
        const PlayerInfo* playerInfo = gamePlayer.GetPlayerInfo(playerID);
        if (playerInfo != nullptr && playerInfo->isActive) {
            // Feed current player position to AI for analysis
            gamingAI.CollectPlayerPositionData(
                static_cast<uint32_t>(playerID), 
                playerInfo->position2D
            );
            
            #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
                debug.logDebugMessage(LogLevel::LOG_DEBUG, 
                    L"Collected position data for player %d: (%.2f, %.2f)", 
                    playerID, playerInfo->position2D.x, playerInfo->position2D.y);
            #endif
        }
    }
}
```

### Input Event Data Collection

The system analyzes input patterns to understand player behavior and skill level:

```cpp
// In your input handling system, collect input events
void HandleKeyboardInput(WPARAM key, bool isPressed) {
    if (isPressed) {
        // Feed keyboard input data to AI
        gamingAI.CollectInputEventData(INPUT_TYPE_KEYBOARD, static_cast<uint32_t>(key));
        
        #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_DEBUG, L"Collected keyboard input: key 0x%X", key);
        #endif
    }
}

void HandleMouseInput(int button, bool isPressed) {
    if (isPressed) {
        // Feed mouse input data to AI
        gamingAI.CollectInputEventData(INPUT_TYPE_MOUSE, static_cast<uint32_t>(button));
        
        #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_DEBUG, L"Collected mouse input: button %d", button);
        #endif
    }
}

void HandleJoystickInput(int joystickID, uint32_t inputValue) {
    // Feed joystick input data to AI
    gamingAI.CollectInputEventData(INPUT_TYPE_JOYSTICK, inputValue);
    
    #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_DEBUG, L"Collected joystick input: value 0x%X", inputValue);
    #endif
}
```

### Combat Data Collection (Optional)

For games with combat systems, collect combat-related data:

```cpp
// Collect combat data when events occur
void HandleCombatEvent(uint32_t playerID, CombatEventType eventType, float damage) {
    // Additional combat data collection can be implemented here
    // This requires extending the base GamingAI class with combat-specific methods
    
    #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_DEBUG, 
            L"Combat event for player %u: type %d, damage %.2f", 
            playerID, static_cast<int>(eventType), damage);
    #endif
}
```

---

## AI Command Injection

### Basic Command Injection

The AI system uses a command queue to process analysis requests with different priorities:

```cpp
// Request immediate player movement analysis
bool RequestMovementAnalysis(uint32_t playerID = 0) {
    if (!gamingAI.InjectAICommand(
        AICommandType::CMD_ANALYZE_PLAYER_MOVEMENT, 
        AICommandPriority::PRIORITY_HIGH, 
        playerID)) {
        
        #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_ERROR, 
                L"Failed to inject movement analysis command for player %u", playerID);
        #endif
        return false;
    }
    
    #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_INFO, 
            L"Movement analysis requested for player %u", playerID);
    #endif
    return true;
}
```

### Comprehensive Analysis Request

Request multiple analysis types for complete player assessment:

```cpp
// Request comprehensive player analysis
bool RequestFullPlayerAnalysis() {
    bool allCommandsSuccessful = true;
    
    // Queue multiple analysis commands
    if (!gamingAI.InjectAICommand(AICommandType::CMD_ANALYZE_PLAYER_MOVEMENT, AICommandPriority::PRIORITY_HIGH)) {
        allCommandsSuccessful = false;
    }
    
    if (!gamingAI.InjectAICommand(AICommandType::CMD_ANALYZE_PLAYER_COMBAT, AICommandPriority::PRIORITY_HIGH)) {
        allCommandsSuccessful = false;
    }
    
    if (!gamingAI.InjectAICommand(AICommandType::CMD_ANALYZE_INPUT_PATTERNS, AICommandPriority::PRIORITY_HIGH)) {
        allCommandsSuccessful = false;
    }
    
    if (!gamingAI.InjectAICommand(AICommandType::CMD_GENERATE_ENEMY_STRATEGY, AICommandPriority::PRIORITY_CRITICAL)) {
        allCommandsSuccessful = false;
    }
    
    #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_INFO, 
            L"Full player analysis requested - Success: %s", 
            allCommandsSuccessful ? L"Yes" : L"Partial");
    #endif
    
    return allCommandsSuccessful;
}
```

### Difficulty Adjustment Request

Request dynamic difficulty adjustment based on player performance:

```cpp
// Request difficulty adjustment
bool RequestDifficultyUpdate() {
    if (!gamingAI.InjectAICommand(AICommandType::CMD_UPDATE_DIFFICULTY, AICommandPriority::PRIORITY_NORMAL)) {
        #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_ERROR, L"Failed to inject difficulty update command");
        #endif
        return false;
    }
    
    #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logLevelMessage(LogLevel::LOG_INFO, L"Difficulty update requested");
    #endif
    return true;
}
```

### Command Queue Management

Monitor and manage the command queue:

```cpp
// Check command queue status
void CheckCommandQueueStatus() {
    size_t queueSize = gamingAI.GetCommandQueueSize();
    
    #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_DEBUG, 
            L"Command queue size: %zu commands pending", queueSize);
    #endif
    
    // Clear queue if it becomes too large (prevents memory issues)
    if (queueSize > 100) {
        gamingAI.ClearCommandQueue();
        
        #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_WARNING, 
                L"Command queue cleared due to size overflow");
        #endif
    }
}
```

---

## Analysis Result Retrieval

### Getting AI Analysis Results

Retrieve comprehensive analysis results for enemy AI strategy implementation:

```cpp
// Get current AI analysis results
AIAnalysisResult GetCurrentAIAnalysis() {
    AIAnalysisResult analysis = gamingAI.ReturnAIAnalysis();
    
    if (!analysis.isAnalysisValid) {
        #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_WARNING, L"AI analysis results are not valid");
        #endif
        return analysis;
    }
    
    #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_INFO, 
            L"Retrieved AI analysis - Players: %u, Difficulty: %.3f, Valid: %s",
            analysis.analyzedPlayerCount, 
            analysis.overallDifficultyRecommendation,
            analysis.isAnalysisValid ? L"Yes" : L"No");
    #endif
    
    // Process individual player analysis
    for (const PlayerAnalysisData& playerData : analysis.playerAnalysis) {
        #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_DEBUG,
                L"Player %u: Skill=%u, Predictability=%.3f, Aggression=%.3f",
                playerData.playerID,
                playerData.skillLevel,
                playerData.movementData.movementPredictability,
                playerData.movementData.aggressivenessFactor);
        #endif
    }
    
    return analysis;
}
```

### Applying AI Recommendations

Use analysis results to modify enemy behavior and game difficulty:

```cpp
// Apply AI recommendations to enemy behavior
void ApplyEnemyAIStrategy(const AIAnalysisResult& analysis) {
    if (!analysis.isAnalysisValid) {
        return;
    }
    
    const EnemyAIStrategy& strategy = analysis.recommendedStrategy;
    
    // Apply difficulty settings
    float newDifficulty = analysis.overallDifficultyRecommendation;
    
    // Apply enemy count recommendations
    uint32_t recommendedEnemies = strategy.recommendedEnemyCount;
    
    // Apply tactical recommendations
    for (const std::string& tactic : strategy.recommendedTactics) {
        #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_INFO, 
                L"Applying tactic: %S", tactic.c_str());
        #endif
        
        // Implement specific tactics based on string recommendations
        if (tactic == "advanced_flanking") {
            // Enable advanced flanking AI behavior
            EnableAdvancedFlankingAI(true);
        }
        else if (tactic == "coordinated_attacks") {
            // Enable coordinated enemy attacks
            EnableCoordinatedAttacks(true);
        }
        else if (tactic == "predictive_movement") {
            // Enable predictive enemy movement
            EnablePredictiveMovement(true);
        }
        else if (tactic == "adaptive_difficulty") {
            // Enable adaptive difficulty scaling
            EnableAdaptiveDifficulty(true);
        }
        // Add more tactical implementations as needed
    }
    
    #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_INFO,
            L"Applied AI strategy - Difficulty: %.3f, Enemies: %u, Tactics: %zu",
            newDifficulty, recommendedEnemies, strategy.recommendedTactics.size());
    #endif
}
```

### Analysis Readiness Check

Check if new analysis results are available:

```cpp
// Check if analysis is ready
bool CheckForNewAnalysis() {
    if (gamingAI.IsAnalysisReady()) {
        #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"New AI analysis results are ready");
        #endif
        
        // Get and process new analysis
        AIAnalysisResult newAnalysis = GetCurrentAIAnalysis();
        if (newAnalysis.isAnalysisValid) {
            ApplyEnemyAIStrategy(newAnalysis);
            return true;
        }
    }
    
    return false;
}
```

---

## Configuration Management

### Runtime Configuration Updates

Update AI settings during gameplay without restarting the system:

```cpp
// Update specific configuration parameters
bool UpdateAIConfiguration() {
    // Get current configuration
    AIModelConfiguration currentConfig = gamingAI.GetConfiguration();
    
    // Modify specific parameters
    currentConfig.analysisIntervalSeconds = 20;              // Increase analysis interval
    currentConfig.learningRate = 0.2f;                      // Increase learning rate
    currentConfig.maxPlayerHistoryEntries = 750;            // Increase history size
    
    // Apply updated configuration
    if (!gamingAI.UpdateConfiguration(currentConfig)) {
        #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_ERROR, L"Failed to update AI configuration");
        #endif
        return false;
    }
    
    #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_INFO,
            L"AI configuration updated - Interval: %u, Learning rate: %.3f",
            currentConfig.analysisIntervalSeconds, currentConfig.learningRate);
    #endif
    
    return true;
}
```

### Individual Parameter Updates

Update specific configuration parameters individually:

```cpp
// Update individual configuration parameters
bool UpdateSpecificParameter(const std::string& paramName, const std::string& value) {
    if (!gamingAI.UpdateConfigurationParameter(paramName, value)) {
        #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_ERROR,
                L"Failed to update parameter %S to %S", paramName.c_str(), value.c_str());
        #endif
        return false;
    }
    
    #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_INFO,
            L"Updated parameter %S to %S", paramName.c_str(), value.c_str());
    #endif
    
    return true;
}
```

### Configuration Examples

Common configuration updates during gameplay:

```cpp
// Example configuration updates for different game scenarios
void UpdateConfigurationForGameMode(GameMode mode) {
    switch (mode) {
        case GameMode::EASY:
            UpdateSpecificParameter("learningRate", "0.05");
            UpdateSpecificParameter("analysisIntervalSeconds", "45");
            break;
            
        case GameMode::NORMAL:
            UpdateSpecificParameter("learningRate", "0.15");
            UpdateSpecificParameter("analysisIntervalSeconds", "30");
            break;
            
        case GameMode::HARD:
            UpdateSpecificParameter("learningRate", "0.25");
            UpdateSpecificParameter("analysisIntervalSeconds", "15");
            break;
            
        case GameMode::EXPERT:
            UpdateSpecificParameter("learningRate", "0.35");
            UpdateSpecificParameter("analysisIntervalSeconds", "10");
            break;
    }
    
    #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_INFO, 
            L"Configuration updated for game mode: %d", static_cast<int>(mode));
    #endif
}
```

---

## Model Persistence

### Saving AI Models

Save the current AI learning model to persistent storage:

```cpp
// Save current AI model
bool SaveAIModel(const std::string& filename = "") {
    if (!gamingAI.SaveAIModel(filename)) {
        #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_ERROR, 
                L"Failed to save AI model to file: %S", 
                filename.empty() ? L"default" : std::wstring(filename.begin(), filename.end()).c_str());
        #endif
        return false;
    }
    
    #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_INFO,
            L"AI model saved successfully - Size: %zu bytes",
            gamingAI.GetCurrentModelSize());
    #endif
    
    return true;
}
```

### Loading AI Models

Load existing AI models from storage:

```cpp
// Load existing AI model
bool LoadAIModel(const std::string& filename = "") {
    if (!gamingAI.ModelFileExists(filename)) {
        #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_WARNING,
                L"AI model file does not exist: %S",
                filename.empty() ? L"default" : std::wstring(filename.begin(), filename.end()).c_str());
        #endif
        return false;
    }
    
    if (!gamingAI.LoadAIModel(filename)) {
        #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_ERROR, L"Failed to load AI model");
        #endif
        return false;
    }
    
    #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_INFO,
            L"AI model loaded successfully - Size: %zu bytes",
            gamingAI.GetCurrentModelSize());
    #endif
    
    return true;
}
```

### Automatic Model Management

Implement automatic saving and loading for seamless persistence:

```cpp
// Automatic model management
class AIModelManager {
private:
    std::chrono::steady_clock::time_point lastSaveTime;
    const std::chrono::minutes saveInterval{10}; // Save every 10 minutes
    
public:
    void Initialize() {
        lastSaveTime = std::chrono::steady_clock::now();
        
        // Try to load existing model on startup
        if (gamingAI.ModelFileExists("")) {
            LoadAIModel("");
        }
    }
    
    void Update() {
        auto currentTime = std::chrono::steady_clock::now();
        if (currentTime - lastSaveTime >= saveInterval) {
            SaveAIModel("");
            lastSaveTime = currentTime;
        }
    }
    
    void Shutdown() {
        // Save model before shutdown
        SaveAIModel("");
    }
};
```

---

## Performance Monitoring

### Basic Performance Metrics

Monitor AI system performance to ensure optimal gameplay experience:

```cpp
// Get AI performance metrics
void DisplayAIPerformanceMetrics() {
    // Get basic performance data
    size_t modelSize = gamingAI.GetCurrentModelSize();
    uint64_t totalAnalysis = gamingAI.GetTotalAnalysisCount();
    std::chrono::milliseconds avgTime = gamingAI.GetAverageAnalysisTime();
    size_t queueSize = gamingAI.GetCommandQueueSize();
    
    // Get detailed thread performance
    float cpuUsage = 0.0f;
    uint64_t memoryUsage = 0;
    bool perfValid = gamingAI.GetThreadPerformanceMetrics(cpuUsage, memoryUsage);
    
    #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_INFO,
            L"AI Performance Metrics:");
        debug.logDebugMessage(LogLevel::LOG_INFO,
            L"  Model Size: %zu bytes (%.2f MB)",
            modelSize, static_cast<float>(modelSize) / (1024.0f * 1024.0f));
        debug.logDebugMessage(LogLevel::LOG_INFO,
            L"  Total Analysis: %llu operations", totalAnalysis);
        debug.logDebugMessage(LogLevel::LOG_INFO,
            L"  Average Time: %lld ms", avgTime.count());
        debug.logDebugMessage(LogLevel::LOG_INFO,
            L"  Queue Size: %zu commands", queueSize);
        
        if (perfValid) {
            debug.logDebugMessage(LogLevel::LOG_INFO,
                L"  CPU Usage: %.1f%%", cpuUsage * 100.0f);
            debug.logDebugMessage(LogLevel::LOG_INFO,
                L"  Memory Usage: %llu bytes", memoryUsage);
        }
    #endif
}
```

### Performance Optimization

Automatically optimize performance based on system metrics:

```cpp
// Performance optimization based on metrics
void OptimizeAIPerformance() {
    float cpuUsage = 0.0f;
    uint64_t memoryUsage = 0;
    
    if (gamingAI.GetThreadPerformanceMetrics(cpuUsage, memoryUsage)) {
        // Adjust analysis interval based on CPU usage
        if (cpuUsage > 0.8f) { // 80% CPU usage
            // Reduce AI processing frequency
            UpdateSpecificParameter("analysisIntervalSeconds", "45");
            
            #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
                debug.logLevelMessage(LogLevel::LOG_WARNING, 
                    L"High CPU usage detected, reducing AI analysis frequency");
            #endif
        }
        else if (cpuUsage < 0.3f) { // 30% CPU usage
            // Increase AI processing frequency
            UpdateSpecificParameter("analysisIntervalSeconds", "15");
            
            #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
                debug.logLevelMessage(LogLevel::LOG_INFO, 
                    L"Low CPU usage detected, increasing AI analysis frequency");
            #endif
        }
        
        // Check memory usage
        const uint64_t maxMemoryBytes = 512 * 1024 * 1024; // 512MB limit
        if (memoryUsage > maxMemoryBytes) {
            // Reduce model size or clear old data
            AIModelConfiguration config = gamingAI.GetConfiguration();
            config.maxPlayerHistoryEntries = std::max(100u, config.maxPlayerHistoryEntries / 2);
            gamingAI.UpdateConfiguration(config);
            
            #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
                debug.logLevelMessage(LogLevel::LOG_WARNING, 
                    L"High memory usage detected, reducing model complexity");
            #endif
        }
    }
}
```

---

## Proper Shutdown Sequence

### Clean Shutdown Process

Properly shutdown the AI system to prevent data loss:

```cpp
// Shutdown GamingAI system properly
void ShutdownGamingAI() {
    #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logLevelMessage(LogLevel::LOG_INFO, L"Beginning GamingAI shutdown sequence");
    #endif
    
    // Stop monitoring if active
    if (gamingAI.IsMonitoring()) {
        if (!gamingAI.EndMonitoring()) {
            #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
                debug.logLevelMessage(LogLevel::LOG_WARNING, L"Failed to properly end monitoring");
            #endif
        }
    }
    
    // Save current model before shutdown
    if (gamingAI.GetCurrentModelSize() > 0) {
        if (!SaveAIModel()) {
            #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
                debug.logLevelMessage(LogLevel::LOG_WARNING, L"Failed to save AI model during shutdown");
            #endif
        }
    }
    
    // Clear command queue
    gamingAI.ClearCommandQueue();
    
    // Perform cleanup
    gamingAI.Cleanup();
    
    #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logLevelMessage(LogLevel::LOG_INFO, L"GamingAI shutdown completed");
    #endif
}
```

---

## Game Loop Integration

### Main Game Loop Integration

Integrate AI analysis with your main game loop for seamless operation:

```cpp
// Add to your main game loop (in main.cpp, line ~300+ in SCENE_GAMEPLAY case)
case SceneType::SCENE_GAMEPLAY:
{
    // Existing gameplay code...
    guiManager.HandleAllInput(myMouseCoords, isLeftClicked);
    js.processJoystickInput();
    js.processJoystickMovement(PLAYER_1);
    
    // Add GamingAI integration here
    static std::chrono::steady_clock::time_point lastAIUpdate = std::chrono::steady_clock::now();
    auto currentTime = std::chrono::steady_clock::now();
    auto timeSinceAIUpdate = std::chrono::duration_cast<std::chrono::seconds>(currentTime - lastAIUpdate);
    
    // Update AI analysis every 30 seconds or when analysis is ready
    if (timeSinceAIUpdate.count() >= 30 || gamingAI.IsAnalysisReady()) {
        // Get current AI analysis
        AIAnalysisResult aiAnalysis = GetCurrentAIAnalysis();
        
        // Apply AI recommendations to enemy behavior
        if (aiAnalysis.isAnalysisValid) {
            ApplyEnemyAIStrategy(aiAnalysis);
        }
        
        lastAIUpdate = currentTime;
    }
    
    // Monitor AI performance periodically
    static int aiPerformanceCounter = 0;
    if (++aiPerformanceCounter >= 1800) {  // Every ~30 seconds at 60fps
        DisplayAIPerformanceMetrics();
        aiPerformanceCounter = 0;
    }
    
    // Existing gameplay code continues...
    break;
}
```

### Integration with Scene Manager

Integrate with the SceneManager for scene-specific AI behavior:

```cpp
// In SceneManager.cpp, add AI integration for different scenes
void SceneManager::UpdateSceneAI(SceneType currentScene) {
    switch (currentScene) {
        case SceneType::SCENE_GAMEPLAY:
            // Full AI analysis during gameplay
            if (gamingAI.IsMonitoring()) {
                CheckForNewAnalysis();
            }
            break;
            
        case SceneType::SCENE_INTRO:
            // Minimal AI processing during intro
            // Could analyze menu navigation patterns
            break;
            
        case SceneType::SCENE_GAMEOVER:
            // Process final session data
            RequestFullPlayerAnalysis();
            SaveAIModel();
            break;
            
        default:
            // Pause AI analysis for other scenes
            break;
    }
}
```

---

## Complete Usage Example

### Full Implementation Example

This complete example shows a full integration of the GamingAI system:

```cpp
//==============================================================================
// Complete GamingAI Integration Example
//==============================================================================

class GameAIManager {
private:
    // AI system instance
    GamingAI gamingAI;
    
    // Timing variables for periodic updates
    std::chrono::steady_clock::time_point lastAIUpdate;
    std::chrono::steady_clock::time_point lastPerformanceCheck;
    std::chrono::steady_clock::time_point lastModelSave;
    
    // Performance tracking
    int frameCounter;
    bool isInitialized;
    
public:
    // Constructor
    GameAIManager() : frameCounter(0), isInitialized(false) {
        lastAIUpdate = std::chrono::steady_clock::now();
        lastPerformanceCheck = std::chrono::steady_clock::now();
        lastModelSave = std::chrono::steady_clock::now();
    }
    
    // Initialize the AI system
    bool Initialize() {
        #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"Initializing GameAI Manager");
        #endif
        
        // Configure AI system
        AIModelConfiguration config;
        config.maxModelSizeBytes = 256 * 1024 * 1024;        // 256MB model size limit
        config.analysisIntervalSeconds = 15;                  // Analyze every 15 seconds
        config.dataRetentionDays = 7.0f;                     // Keep data for 7 days
        config.enableAdvancedPrediction = true;              // Enable advanced prediction algorithms
        config.enableCrossSessionLearning = true;            // Learn across game sessions
        config.learningRate = 0.15f;                         // Moderate learning rate
        config.maxPlayerHistoryEntries = 500;                // 500 position history entries per player
        config.enableRealTimeAnalysis = true;                // Enable real-time analysis
        
        // Initialize the AI system
        if (!gamingAI.Initialize(config)) {
            #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
                debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"Failed to initialize GamingAI system!");
            #endif
            return false;
        }
        
        // Load existing AI model if available
        if (gamingAI.ModelFileExists("")) {
            LoadAIModel("");
        }
        
        // Start monitoring
        if (!gamingAI.StartMonitoring()) {
            #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
                debug.logLevelMessage(LogLevel::LOG_ERROR, L"Failed to start AI monitoring");
            #endif
            return false;
        }
        
        isInitialized = true;
        
        #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"GameAI Manager initialized successfully");
        #endif
        
        return true;
    }
    
    // Main update function - call this every frame
    void Update() {
        if (!isInitialized) return;
        
        frameCounter++;
        auto currentTime = std::chrono::steady_clock::now();
        
        // Collect player data every frame
        CollectPlayerData();
        
        // Check for AI analysis updates every 30 seconds
        auto timeSinceAIUpdate = std::chrono::duration_cast<std::chrono::seconds>(currentTime - lastAIUpdate);
        if (timeSinceAIUpdate.count() >= 30 || gamingAI.IsAnalysisReady()) {
            ProcessAIAnalysis();
            lastAIUpdate = currentTime;
        }
        
        // Performance check every 60 seconds
        auto timeSincePerformanceCheck = std::chrono::duration_cast<std::chrono::seconds>(currentTime - lastPerformanceCheck);
        if (timeSincePerformanceCheck.count() >= 60) {
            CheckPerformance();
            lastPerformanceCheck = currentTime;
        }
        
        // Auto-save model every 10 minutes
        auto timeSinceModelSave = std::chrono::duration_cast<std::chrono::minutes>(currentTime - lastModelSave);
        if (timeSinceModelSave.count() >= 10) {
            SaveAIModel("");
            lastModelSave = currentTime;
        }
    }
    
    // Collect player data for AI analysis
    void CollectPlayerData() {
        // Get active players from GamePlayer system
        std::vector<int> activePlayerIDs = gamePlayer.GetActivePlayerIDs();
        
        for (int playerID : activePlayerIDs) {
            const PlayerInfo* playerInfo = gamePlayer.GetPlayerInfo(playerID);
            if (playerInfo != nullptr && playerInfo->isActive) {
                // Feed current player position to AI for analysis
                gamingAI.CollectPlayerPositionData(
                    static_cast<uint32_t>(playerID), 
                    playerInfo->position2D
                );
            }
        }
    }
    
    // Process input events for AI analysis
    void HandleInputEvent(InputType inputType, uint32_t inputValue) {
        if (!isInitialized) return;
        
        gamingAI.CollectInputEventData(inputType, inputValue);
        
        #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_DEBUG, 
                L"Input event collected: type %d, value 0x%X", 
                static_cast<int>(inputType), inputValue);
        #endif
    }
    
    // Process AI analysis and apply results
    void ProcessAIAnalysis() {
        // Request comprehensive analysis
        RequestFullPlayerAnalysis();
        
        // Get analysis results
        AIAnalysisResult analysis = gamingAI.ReturnAIAnalysis();
        
        if (analysis.isAnalysisValid) {
            // Apply AI recommendations
            ApplyAIRecommendations(analysis);
            
            #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
                debug.logDebugMessage(LogLevel::LOG_INFO,
                    L"AI analysis processed - Players: %u, Difficulty: %.3f",
                    analysis.analyzedPlayerCount, 
                    analysis.overallDifficultyRecommendation);
            #endif
        }
    }
    
    // Apply AI recommendations to game systems
    void ApplyAIRecommendations(const AIAnalysisResult& analysis) {
        const EnemyAIStrategy& strategy = analysis.recommendedStrategy;
        
        // Apply difficulty adjustment
        float newDifficulty = analysis.overallDifficultyRecommendation;
        SetGameDifficulty(newDifficulty);
        
        // Apply enemy count recommendations
        uint32_t recommendedEnemies = strategy.recommendedEnemyCount;
        AdjustEnemyCount(recommendedEnemies);
        
        // Apply tactical recommendations
        for (const std::string& tactic : strategy.recommendedTactics) {
            ApplyTactic(tactic);
        }
        
        // Update player-specific settings
        for (const PlayerAnalysisData& playerData : analysis.playerAnalysis) {
            ApplyPlayerSpecificSettings(playerData);
        }
    }
    
    // Check AI system performance
    void CheckPerformance() {
        // Get performance metrics
        float cpuUsage = 0.0f;
        uint64_t memoryUsage = 0;
        
        if (gamingAI.GetThreadPerformanceMetrics(cpuUsage, memoryUsage)) {
            #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
                debug.logDebugMessage(LogLevel::LOG_INFO,
                    L"AI Performance - CPU: %.1f%%, Memory: %llu bytes",
                    cpuUsage * 100.0f, memoryUsage);
            #endif
            
            // Auto-optimize if needed
            OptimizePerformance(cpuUsage, memoryUsage);
        }
    }
    
    // Optimize AI performance based on current metrics
    void OptimizePerformance(float cpuUsage, uint64_t memoryUsage) {
        // Adjust analysis frequency based on CPU usage
        if (cpuUsage > 0.8f) {
            UpdateSpecificParameter("analysisIntervalSeconds", "45");
        } else if (cpuUsage < 0.3f) {
            UpdateSpecificParameter("analysisIntervalSeconds", "15");
        }
        
        // Manage memory usage
        const uint64_t maxMemoryBytes = 512 * 1024 * 1024; // 512MB limit
        if (memoryUsage > maxMemoryBytes) {
            ReduceModelComplexity();
        }
    }
    
    // Request specific AI analysis
    bool RequestAnalysis(AICommandType commandType, AICommandPriority priority, uint32_t playerID = 0) {
        return gamingAI.InjectAICommand(commandType, priority, playerID);
    }
    
    // Get current AI analysis results
    AIAnalysisResult GetAnalysisResults() {
        return gamingAI.ReturnAIAnalysis();
    }
    
    // Save AI model to file
    bool SaveModel(const std::string& filename = "") {
        return SaveAIModel(filename);
    }
    
    // Load AI model from file
    bool LoadModel(const std::string& filename = "") {
        return LoadAIModel(filename);
    }
    
    // Shutdown the AI system
    void Shutdown() {
        if (!isInitialized) return;
        
        #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"Shutting down GameAI Manager");
        #endif
        
        // Save current model
        SaveAIModel("");
        
        // Stop monitoring
        if (gamingAI.IsMonitoring()) {
            gamingAI.EndMonitoring();
        }
        
        // Clear command queue
        gamingAI.ClearCommandQueue();
        
        // Cleanup
        gamingAI.Cleanup();
        
        isInitialized = false;
        
        #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"GameAI Manager shutdown completed");
        #endif
    }
    
private:
    // Helper function to request comprehensive analysis
    bool RequestFullPlayerAnalysis() {
        bool success = true;
        
        success &= gamingAI.InjectAICommand(AICommandType::CMD_ANALYZE_PLAYER_MOVEMENT, AICommandPriority::PRIORITY_HIGH);
        success &= gamingAI.InjectAICommand(AICommandType::CMD_ANALYZE_PLAYER_COMBAT, AICommandPriority::PRIORITY_HIGH);
        success &= gamingAI.InjectAICommand(AICommandType::CMD_ANALYZE_INPUT_PATTERNS, AICommandPriority::PRIORITY_HIGH);
        success &= gamingAI.InjectAICommand(AICommandType::CMD_GENERATE_ENEMY_STRATEGY, AICommandPriority::PRIORITY_CRITICAL);
        
        return success;
    }
    
    // Helper function to save AI model
    bool SaveAIModel(const std::string& filename) {
        if (!gamingAI.SaveAIModel(filename)) {
            #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
                debug.logLevelMessage(LogLevel::LOG_ERROR, L"Failed to save AI model");
            #endif
            return false;
        }
        
        #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_INFO,
                L"AI model saved - Size: %zu bytes", gamingAI.GetCurrentModelSize());
        #endif
        
        return true;
    }
    
    // Helper function to load AI model
    bool LoadAIModel(const std::string& filename) {
        if (!gamingAI.ModelFileExists(filename)) {
            #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
                debug.logLevelMessage(LogLevel::LOG_WARNING, L"AI model file does not exist");
            #endif
            return false;
        }
        
        if (!gamingAI.LoadAIModel(filename)) {
            #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
                debug.logLevelMessage(LogLevel::LOG_ERROR, L"Failed to load AI model");
            #endif
            return false;
        }
        
        #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_INFO,
                L"AI model loaded - Size: %zu bytes", gamingAI.GetCurrentModelSize());
        #endif
        
        return true;
    }
    
    // Helper function to update specific configuration parameter
    bool UpdateSpecificParameter(const std::string& paramName, const std::string& value) {
        return gamingAI.UpdateConfigurationParameter(paramName, value);
    }
    
    // Helper function to reduce model complexity for memory management
    void ReduceModelComplexity() {
        AIModelConfiguration config = gamingAI.GetConfiguration();
        config.maxPlayerHistoryEntries = std::max(100u, config.maxPlayerHistoryEntries / 2);
        gamingAI.UpdateConfiguration(config);
        
        #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_WARNING, L"Reduced AI model complexity due to memory constraints");
        #endif
    }
    
    // Game-specific implementation functions (to be implemented based on your game)
    void SetGameDifficulty(float difficulty) {
        // Implement difficulty adjustment for your specific game
        #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_INFO, L"Setting game difficulty to %.3f", difficulty);
        #endif
    }
    
    void AdjustEnemyCount(uint32_t count) {
        // Implement enemy count adjustment for your specific game
        #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_INFO, L"Adjusting enemy count to %u", count);
        #endif
    }
    
    void ApplyTactic(const std::string& tactic) {
        // Implement tactic application for your specific game
        #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_INFO, L"Applying tactic: %S", tactic.c_str());
        #endif
    }
    
    void ApplyPlayerSpecificSettings(const PlayerAnalysisData& playerData) {
        // Implement player-specific adjustments for your specific game
        #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_INFO, 
                L"Applying settings for player %u", playerData.playerID);
        #endif
    }
};

// Global AI manager instance
GameAIManager aiManager;

//==============================================================================
// Integration with Main Game Loop
//==============================================================================

// Add this to your main.cpp initialization (around line 150-200)
bool InitializeGameAI() {
    return aiManager.Initialize();
}

// Add this to your main game loop in WinMain (in SCENE_GAMEPLAY case, around line 300+)
void UpdateGameAI() {
    aiManager.Update();
}

// Add this to your input handling functions
void HandleGameAIInput(InputType inputType, uint32_t inputValue) {
    aiManager.HandleInputEvent(inputType, inputValue);
}

// Add this to your shutdown sequence (around line 400+ in main.cpp)
void ShutdownGameAI() {
    aiManager.Shutdown();
}

//==============================================================================
// Example Integration in Main.cpp
//==============================================================================

/*
// In WinMain function, add AI initialization after renderer initialization:

    // Initialize the renderer system
    if (CreateRendererInstance() == EXIT_FAILURE) {
        debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"Failed to create renderer instance.");
        return EXIT_FAILURE;
    }

    // Initialize GamingAI system (ADD THIS)
    if (!InitializeGameAI()) {
        debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"Failed to initialize GamingAI system.");
        return EXIT_FAILURE;
    }

// In the main game loop, add AI updates:

    case SceneType::SCENE_GAMEPLAY:
    {
        // Existing code...
        guiManager.HandleAllInput(myMouseCoords, isLeftClicked);
        js.processJoystickInput();
        js.processJoystickMovement(PLAYER_1);
        
        // Add GamingAI update (ADD THIS)
        UpdateGameAI();
        
        // Rest of existing code...
        break;
    }

// In input handling functions, add AI input collection:

    case WM_KEYDOWN:
    {
        // Existing key handling...
        
        // Add AI input collection (ADD THIS)
        HandleGameAIInput(INPUT_TYPE_KEYBOARD, static_cast<uint32_t>(wParam));
        
        break;
    }
    
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
    {
        // Existing mouse handling...
        
        // Add AI input collection (ADD THIS)
        uint32_t mouseButton = (message == WM_LBUTTONDOWN) ? 1 : 
                              (message == WM_RBUTTONDOWN) ? 2 : 3;
        HandleGameAIInput(INPUT_TYPE_MOUSE, mouseButton);
        
        break;
    }

// In shutdown sequence, add AI cleanup:

    // Cleanup sequence before exit
    ShutdownGameAI();  // ADD THIS
    scene.CleanUp();
    lightsManager.CleanUp();
    renderer->Cleanup();
    
*/
```

---

## Key Usage Notes

### Thread Safety
- The GamingAI class uses **ThreadManager** and **ThreadLockHelper** internally for thread safety
- All public methods are thread-safe and can be called from any thread
- Internal analysis processing occurs in a separate thread to maintain performance

### Performance Considerations
- All mathematical operations use **MathPrecalculation** for optimal gaming performance
- Analysis intervals are configurable to balance accuracy with performance
- Automatic performance optimization adjusts settings based on system load
- Memory usage is actively monitored and managed

### Memory Management
- The system automatically manages memory with configurable limits
- Model complexity automatically reduces under memory pressure
- Data retention policies prevent unlimited memory growth
- Compressed model storage minimizes disk space usage

### Data Persistence
- Models are automatically saved at configurable intervals
- Cross-session learning preserves AI improvements between games
- Model files use compression for efficient storage
- Automatic backup and recovery for model corruption protection

### Real-time Operation
- Designed for real-time gameplay with minimal performance impact
- Analysis processing occurs in background threads
- Non-blocking API design prevents gameplay interruption
- Configurable priority system for time-critical operations

### Scalability
- Supports up to 8 players simultaneously with comprehensive analysis
- Configurable history buffer sizes for different memory constraints
- Adaptive analysis frequency based on player count and activity
- Modular design allows selective feature enabling/disabling

### Error Handling
- Comprehensive error checking with detailed debug output
- Graceful degradation when resources are limited
- Automatic recovery from temporary failures
- Debug mode provides detailed diagnostic information

### Integration Requirements
- Requires **Debug.h** for logging functionality
- Uses **ThreadManager** for thread management
- Integrates with existing **GamePlayer** system
- Compatible with **SceneManager** for scene-specific behavior

This comprehensive guide provides production-ready implementation patterns for integrating the GamingAI system into your gaming engine while maintaining optimal performance, thread safety, and code quality standards as specified in your enforced policies.
## Vector game session and board integration

Street Thug also uses `GamingAI::ObserveMissionProgress` and `PlanMissionMove`
for mission progress and adaptive local navigation. The adapter supplies legal
swept moves and threat facts; the core owns repeat avoidance, movement outcome
learning and mission/danger scoring. Fixed arrays bound the work and storage.
See [Street Thug navigation](StreetThug-Example-Usage.md) for the limits and the
static-only validation status; these new navigation values remain process-local.

See [GamingAI history, listener and strategy exchange](GamingAI-History-Example-Usage.md) for the current bounded recording API, 21-day retention limit, optional 72-hour recall, separate human/demo profiles, typed external commands and acknowledged board suggestions. Vector games submit through this API automatically; legacy `StartMonitoring` remains a separate opt-in interface for its existing scene.

## Space dogfight policy (System Explorer)
`GamingAI::StepDogfighter(AIDogfightMemory&, const AIDogfightFacts&) -> AIDogfightOrders` is a value-only pilot state machine modelled on Freelancer's
pilot blocks (`MISSIONS/pilots_population.ini`): Buzz (head toward, sliding) -> PassBy (break away) -> Trail (lock cone) -> Strafe (attack, run away),
Dodge (slide for skill 0-1, corkscrew for 2-3), Break (after heavy damage), EngineKill, Flee (nearly dead); guns fire in bursts inside a skill-based
accuracy cone, missiles and mines on their own intervals. The adapter measures the target in the pilot's local frame (x right, y up, z forward) and
executes the returned stick values (`yaw`, `pitch`, `roll`, `throttle`, `slideX/Y`, `fire`, `missile`, `mine`, `boost`, `countermeasure`, `disableEngine`).
`GamingAI::FlyToward(lx, ly, lz, dist, arriveDist, cruiseThrottle)` steers to a waypoint and eases off on arrival. Used for every enemy pilot, patrol,
trader, the autopilot (K) and the attract-mode pilot of System Explorer. Scene id: `system-explorer` (scene 38).
`GamingAI::QuoteMarket(AIMarketFacts) -> AIMarketQuote` (+ `MarketTrade`, `MarketRecover`) is the market policy: supply = baseline + player delta + wobble, price = base x exp(-0.85 supply) clamped to 0.42 - 2.35 (plenty = cheap, demand = dear). `GamingAI::AvoidObstacles` is the steer-round-bodies policy.
`GamingAI::StepLanding(AILandingMemory&, const AILandingFacts&) -> AILandingOrders` is the landing policy (planet entry portals, station bays): Approach -> Align -> Descend
-> `requestLand`. The adapter supplies the approach point and landing point in the pilot's local frame, `along` / `lateral` offsets from the landing axis, speed, the portal radius,
the standoff distance and the speed limit; the orders are `yaw`, `pitch`, `throttle`, `cruiseToggle` and `requestLand`. Used by the autopilot, the attract-mode pilot and traders.

## Vehicle intelligence (Racing rivals, Street Race traffic, Street Thug traffic) - uncompiled

Navigation says where a vehicle must go; **intelligence** decides how it gets there through traffic.  `GamingAI::PlanVehicle(memory, facts, profile)` is a pure function (fixed memory, no allocation, no globals except the debug switch): the game reports facts in a road-aligned frame and executes the returned order through its own steering / throttle / brake / physics.  The brain never moves a vehicle.

* **Frame.** `lat` is to the RIGHT of the vehicle's travel direction; a neighbour's `along` is centre-to-centre distance ahead (negative behind); `speed` is along the vehicle's direction (negative = oncoming).  Corridors: `minLat..maxLat` physical, `legalMinLat..legalMaxLat` the vehicle's own side (beyond it is the opposing side, used only when `allowOpposing`).
* **Cycle.** Observe (up to 16 neighbours, `AIVehicleNeighbour`) -> predict at 0, 0.25, 0.5, 1, 2, 3, 5 s (`kVHorizon`, limited by the driver's awareness) -> candidate lateral positions (navigation's wish, stay, an even grid, exact pass lines beside neighbours) -> eliminate (collision, physics/grip, boundary, oncoming conflict incl. the time to return, reserved by a higher-priority vehicle) -> utility score (progress, clearance, risk/TTC, route deviation, execution time, stability, opposing side, disruption, failed-manoeuvre memory, recent success) -> commitment/hysteresis -> smoothed order.  The maximum controlled stop is always available.
* **Emergency layer.** `ttcNow < emergTTC` (from awareness, experience, reaction) forces an immediate reassessment, bypasses commitment and smoothing, and brakes at full available deceleration.
* **Overtake phases** (`AIOvertakePhase`): opportunity, preparation, commitment, execution, return, complete; a plan that stops being safe with the leader still ahead is aborted and remembered.  An opposing-side overtake must finish (out, past, back) before any oncoming vehicle arrives (`Oncoming` rejection).
* **Stuck detection and eight stages** (times scale with patience / recovery): 1 reassess, 2 small nudge, 3 wider search, 4 lane change / opposing side, 5 cooperate (deadlock yield, `AIVehicleNeighbour::priority`), 6 reverse (needs `rearClear > 2`), 7 `replan`, 8 `resetAllowed` (only after a reverse, or when none is possible).  Teleport / fade-out is the adapters' last resort.
* **Reservations.** Every vehicle publishes the lateral target its brain is heading for (`claimed` / `claimLat`); equal-or-higher priority claims block the same gap.  `ResolveVehicleDeadlock` ranks waiting vehicles deterministically (waited, escape space, right of way, urgency, can-reverse, lowest id).
* **Drivers.** `VehicleDriverProfile(AIDriverType, difficulty)`: defensive / experienced / inexperienced civilian, aggressive / professional / opportunistic / defensive / reckless racer.  Difficulty changes reaction, awareness, experience, decision rate and recovery - never speed.
* **Performance.** Idle fast path (no neighbours, not stuck): zero cost.  Full evaluation only when due: `decisionRate` per second (lowered by `lod`), at once on an emergency, every 0.05 s while in danger.  Everything is per-vehicle memory plus an immutable neighbour snapshot, so it can run on worker threads; the games currently call it inline on the simulation thread (a decision is at most ~3000 float operations).
* **Debug.** `GamingAI::SetVehicleDebug(true)` logs every manoeuvre / stage change via `debug.logLevelMessage`; `AIVehicleMemory::dbg` carries candidates, viable count, rejection counts per reason, TTC, score, confidence, evaluation / emergency / recovery counters.  `GamingAI::RunVehicleScenarios(results, capacity, log)` runs five repeatable scenarios (slow vehicle, overtake with oncoming traffic, head-on, boxed in, mutual deadlock) and reports collisions, min gap, evaluations, failed manoeuvres.  On-screen visualisation is not drawn yet.

Adapters: Racing `RcBrainDrive` (rivals; Street Race and the demo car), `RcTrafficBrain` (oncoming traffic, the player is excluded on purpose), Street Thug `StBrainDrive` (straight lane following only; the reverse reuses `StUnstick`).


## Strategic Intelligence layer (SIALS) - Phase 1: `AIStrategyManager`

A reusable strategic layer **above** the existing planners (`PlanStreet*`, `PlanMissionMove`, `PlanSpaceMission` ...). Those keep executing individual actions; the manager decides *which objective* the agent is pursuing, validates instructions, suspends / resumes / retries work and explains why. Declared in `GamingAI.h`, implemented at the end of `GamingAI.cpp`. One manager per agent; no allocation in `Update()`.

**Flow**

1. Game builds an instruction plus up to 8 task specs (`StratTaskSpec`, `kind` is game defined) and calls `SubmitInstruction` -> `StratVerdict` (`Accepted`, `Deferred`, or `Rejected` with a `StratReject` reason: no steps, too many steps, duplicate, unknown / failed dependency, unauthorised task kind, invalid values, capacity full).
2. Each tick the game calls `Update(StratContext, dt)` (flags, threat, health, resources). Evaluation runs every `evalInterval` (0.2 s) and immediately on a flag change or `RequestReplan()`.
3. The game executes the returned `StratDecision` (`taskKind`, target, `progress`) with its existing movement / combat code and reports back with `ReportProgress` and `ReportTaskResult(id, success)`. Compare `revision` to detect a new order cheaply.

**Task states:** Pending, Ready, Evaluating, Executing, Blocked, Interrupted, Suspended, Completed, Failed, Cancelled, Replanning. A suspended objective keeps its step, progress and executed time. Before it resumes it is re-validated (expiry, conditions, dependencies).

**Selection rules:** utility score (importance, urgency, success, reward, survival minus cost, risk, time; weights in `StratConfig`) plus a priority band (`Background` .. `Critical`), instruction authority and aging (anti-starvation). A challenger must beat the active objective by `hysteresis`, after `minExecute` seconds and `switchCooldown`. A non-interruptible objective yields only to strictly higher Critical work. Failed tasks replan after `retryCooldown` (alternatives run meanwhile) and fail after `retryLimit`. Conditions (`StratCondition`: `set`, `clear`, `any` bit masks over `StratFlag` + game bits) gate start, completion and failure; completion / failure only count once the work has started. `blockTimeout = 0` makes a trigger objective (e.g. "escape pursuit") wait forever.

**Example (Street Thug job interrupted by a pursuit)**

```cpp
AIStrategyManager brain(StratGame::StreetThug);              // presets: DefaultConfig(game); tune with Configure()
StratInstruction job; job.priority = StratPriority::High; job.objectiveKind = 10; job.source = StratSource::JobManager;
StratTaskSpec steps[3]; steps[0].kind = 1; steps[1].kind = 2; steps[2].kind = 3;      // travel, interact, return
uint32_t jobId = brain.SubmitInstruction(job, steps, 3).id;

StratInstruction flee; flee.priority = StratPriority::Critical; flee.objectiveKind = 20; flee.source = StratSource::Environment;
flee.pre.set = StratFlag::InPursuit; flee.done.clear = StratFlag::InPursuit; flee.blockTimeout = 0;
StratTaskSpec fleeStep; fleeStep.kind = 4; fleeStep.survivalBenefit = 1.0f; fleeStep.exposure = 0.1f;
brain.SubmitInstruction(flee, &fleeStep, 1);

StratContext ctx; ctx.flags = wanted ? StratFlag::InPursuit : 0; ctx.threat = threat01; ctx.health = hp01;
StratDecision d = brain.Update(ctx, dt);                     // job runs; on InPursuit it is Interrupted, flee runs; afterwards the job resumes
if (d.changed) { /* switch the adapter to d.taskKind / d.x,d.z */ }
```

**Diagnostics:** `[MasterAI][Strategy|Task|Recovery]` lines through `debug.logLevelMessage` (LOG_DEBUG, state changes only; `SetLogging(false)` to silence). `Explain()` returns the reason, hold-back cause and alternatives; `GetStats()` has switches, preemptions, resumes, retries, evaluation timing.

**Tests:** `GamingAI::RunStrategyScenarios(results, capacity, log)` runs 34 repeatable scenarios (Phase 1: job suspended by pursuit then resumed, conflicting instructions, dependencies, expiry while suspended, retry limit and replanning, no thrashing, aging; Phase 2: target is not the nearest, target commitment, threat response, no-movement recovery, collision escalation, invalid target, state loop, personality bias; Phase 3: short-term memory, learning improves choices, learning persistence; Phase 4: Street Thug job and pursuit, needs, pursuit states, personalities; Phase 5: Soldier On mission, needs, retreat, orders and classes; Phase 6: prediction, team coordination, Space Explorer profile, Neon Arena profile; Phase 7: planning and replanning, behaviour tree, optimisation, observations / policies / config / external validation, multithreaded stress, population benchmark). Run them all with `GamingAI::RunStrategySelfTest(true)` or define `DEFINE_SIALS_SELFTEST` in Includes.h (start-up run, results in the log).

**Threading:** every public method takes one internal mutex; critical sections are bounded by the fixed capacities (8 objectives x 8 steps), so other threads may submit instructions while the owner updates.

### Phase 2: threat assessment, personality, failure recovery

**Threat assessment** (`StratThreatAssessment`, or `brain.AssessThreats(entities, count, alliesNearby)` which also feeds `Update()`). The game fills one `StratThreatEntity` per entity the agent *perceives* (class Hostile / Neutral / Friendly, `hostility` 0-4, `engaged`, `eligible`, `elite`, `difficulty`, `recentDamage`, `missionImportance`, `vulnerability`, `confidence`, a minor `distance`). Friendly and neutral entities are protected: never a threat, never a target.

- Level 0-5 per entity and overall: hostility sets the floor, the weighted score can raise it, an engaged elite is always level 4, level 5 = survival emergency (health below `emergencyHealth` with an active threat, or a crowd of critical threats against a weakened agent).
- The target is chosen by score, not distance, and is kept: a challenger must lead by `switchMargin` after `targetMinHold` seconds; an invalid / ineligible / unseen target is dropped at once.
- `StratThreatReport::response`: Monitor, Defend, Engage, RequestAssistance, ChangeTarget, Disengage, Relocate, Retreat, SuspendObjective. Engage needs a positive advantage (health, resources, personality vs danger); a calm target is not engaged while an important objective runs. Responses are held `responseHold` seconds unless the threat escalates. `suspendObjective` is advisory: the game submits a Critical flee / defend objective and the manager preempts the job as in Phase 1.
- A rising level re-evaluates the strategy immediately (`[MasterAI][Threat]` log). The report raises `ctx.threat` and sets `StratFlag::InCombat` for `staleTime` (2 s), so keep calling `AssessThreats` while hostiles are around.

**Personality** (`StratPersonality`, 13 traits clamped to 0.05-0.95; `Preset(StratArchetype)`, `Varied(archetype, seed)`): `brain.SetPersonality(p)`. Traits shift risk tolerance, survival / cost / reward weights, commitment (minimum run time and hysteresis) and the retry allowance, and bias the engage decision. Effects are bounded, so no profile can disable core intelligence.

**Failure analysis.** `StratContext` carries `hasPosition`, `expectMoving`, `x`, `z`; the game calls `brain.ReportEvent(StratEventKind, param)` for navigation requests, collisions, action failed / succeeded, invalid target, unreachable, resource unavailable and state transitions. Categories: NoMovement, RepeatedNavigation, RepeatedCollision, RepeatedAction, ObjectiveTimeout, InvalidTarget, UnavailableResources, ConflictingInstructions, Unreachable, ExcessiveInterruption, StateLoop (thresholds in `StratConfig`; evidence fades over `failureWindow`). On detection the manager records the context (`GetFailureHistory`), applies a temporary score penalty to the failed (objective kind, task kind) pair, retries after a cooldown while alternatives run, and escalates (`StratEnd::Unrecoverable`) when the same category repeats `escalationLimit` times or the failure is unrecoverable (InvalidTarget, Unreachable). Soft categories (ExcessiveInterruption, ConflictingInstructions) only produce a hint and, for interruptions, double commitment for 10 s.

The decision carries `failure`, `recovery` (Repath, Unstick, BackOff, AlternativeAction, Replan, ChooseNewTarget, Replenish, HoldCommitment, BreakLoop), `escalated` and the threat picture (`threatLevel`, `response`, `threatTarget`); `d.changed` is set when a new failure appears. The adapter maps `recovery` onto its existing stall solvers (`SolveMovementStall`, `PlanStreetEdgeRecovery`, `UnstickChoose` ...).

```cpp
brain.SetPersonality(StratPersonality::Varied(StratArchetype::Cautious, npcId));
StratThreatEntity seen[2];                       // filled from what this NPC can see / has been told
brain.AssessThreats(seen, 2, /*alliesNearby*/ false);
brain.ReportEvent(StratEventKind::Collision);    // from the physics callback of the active task
StratDecision d = brain.Update(ctx, dt);         // ctx.hasPosition / expectMoving / x / z enable the no-movement check
if (d.recovery == StratRecovery::Unstick) { /* run the game's unstick manoeuvre */ }
```

### Phase 3: short-term memory, learning and long-term persistence

**Short-term memory** (`StratShortTermMemory`, inside every manager). Entries (`StratMemoryEntry`: kind, id, position, value, confidence, relevance, time) fade: strength = confidence x relevance x exp(-age / lifetime of the kind); weak entries (< 0.05) are dropped about once a second, and a full memory (64) only forgets something weaker than the newcomer. Remembering the same kind + id refreshes the entry. Kinds and lifetimes: Observation 8 s, Damage 12 s, Target 15 s, Pursuit 30 s, Encounter 40 s, FailedAction 45 s, Instruction 60 s, BlockedRoute 90 s, Visited 120 s. The manager fills it itself (instructions, failed actions, blocked routes from failures, encounters / damage / target changes from `AssessThreats`, pursuit changes, visited places every 5 s); the game may add its own with `Remember(...)`. Query with `RecallMemory(kind, out, cap)` (strongest first), `MemoryCount`, `IsRouteBlocked(x, z, radius)` and `WasVisited(x, z, radius)`.

**Learning store** (`StratLearningStore`, long-term memory and model of ONE scope: game + AI profile + map + difficulty + model version). Each manager owns one; attach a shared one with `brain.AttachLearning(&store)` so every NPC of a profile learns together (the store must outlive the managers; all store methods are thread safe). `brain.SetLearningScope(profile, map, difficulty)` starts a fresh isolated scope.

- *What is learned:* a tabular Q-value per (abstract state, objective kind), Q(s,a) += alpha (R + gamma max Q(s',a') - Q(s,a)). States: 4 threat x 3 health x 3 resources x 4 combat/pursuit flags = 144 (`StratLearningStore::StateIndex`). Up to 16 objective kinds; a full table recycles the least used. The manager reinforces a strategy when a step finishes / fails and when the objective ends (completed, expired, condition failed, retry limit, unrecoverable, incapacitated); cancellation, a missing dependency or a never-satisfied precondition are not the strategy's fault and teach nothing.
- *Rewards* are per game (`StratRewardConfig`: objective / step complete, time bonus, resource penalty, survival bonus, failure, expired, retry limit, unrecoverable, incapacitated); presets differ for Street Thug and Soldier On. `Configure(StratLearningConfig)` clamps everything.
- *How it influences decisions:* a bounded score bias, capped at `maxInfluence` (0.15, always below one priority band of 0.25) and scaled by trust (visits / (visits + 5)), so learning reorders similar objectives but never overrides priorities, mandatory rules or Critical survival work. Exploration is a small deterministic bonus (`exploreBonus` / sqrt(1 + visits)) for rarely tried objectives; it is never applied to Critical objectives or when threat >= 0.6.
- *Statistics:* per objective kind attempts / successes / failures / time / resources / failures by category (`GetActionStats`), recovery success rates (`GetRecoveryStats`), a history of the last 32 experiences with plan vs outcome (`GetHistory`), `Summary()` and `Describe()` for inspection. A `StratExperience` is the learning event: state, action, expected success / time, actual outcome, time, resources, failure category, recovery used, reward, profile.
- *Controls:* `SetEnabled(false)` disables learning, bias and recording (data is kept); `Reset()` forgets the scope's data; `ExportJson()` / `ImportJson()` for transfer.

**Persistence** (versioned, scoped, checksummed JSON). `Save(path)` writes atomically (temporary file + rename); `Load(path)` returns `StratLoadResult` (Ok, FileMissing, ParseError, BadMagic, VersionMismatch, ScopeMismatch, ChecksumMismatch, Invalid). The whole file is validated (ranges, ids, array sizes, FNV checksum) before anything is replaced, so a corrupted, truncated or foreign file changes nothing. A file of another game / profile / map / difficulty / model version is refused (`ScopeMismatch`): learned behaviour is never transferred between scopes. `SaveAsync(path)` snapshots on the calling thread and writes on a worker; `AutosaveIfDue(path, now, interval)` does that periodically when something changed. `DefaultFilename()` gives `SIALS_g<game>_p<profile>_m<map>_d<difficulty>_v<version>.json`; the game picks the folder (for example the existing config directory).

```cpp
StratScope scope; scope.game = StratGame::StreetThug; scope.profile = npcProfileId; scope.map = mapId; scope.difficulty = level;
static StratLearningStore thugLearning(scope);                 // shared by every thug of this profile
thugLearning.Load(dir + thugLearning.DefaultFilename());        // ScopeMismatch / corrupt file: starts empty, nothing is overwritten
brain.AttachLearning(&thugLearning);
// each frame, from a worker or the game loop: periodic asynchronous save
thugLearning.AutosaveIfDue(dir + thugLearning.DefaultFilename(), gameSeconds, 30.0f);
```

Learning should only be kept when it demonstrably helps: scenario "Learning improves choices" compares identical agents with learning on and off (one repeated failure versus ten).

### Phase 4: the Street Thug profile (`AIStreetThugBrain`)

A game-independent profile in GamingAI that turns Street Thug facts into strategic objectives, runs them through an `AIStrategyManager` and answers with a goal. The game (`BotStreetThug` in StreetThugBot.inl) only fills `StreetThugFacts` and executes the answer with its existing walking, driving, tactics and combat code; every decision lives in GamingAI.

- **Facts** (`StreetThugFacts`): position, health / ammo fractions, cash, wanted level, time since police saw him, bust progress, `hunted` (the game's own serious-pursuit definition), vehicle / building flags, interacting / fighting, the current job (key, reward, time limit, actionable, done / failed, phase 0 travel / 1 work / 2 leave, running completed count), needs (heal, shop, safehouse distance) and the perceived hostile entities (`StratThreatEntity`, at most 16).
- **Objectives** (one live objective per kind, resubmitted after a short pause): Job (High; steps travel -> work -> leave, driven by the job phase; reward sets importance, a time limit sets urgency and expiry; waits, never fails, while it has nowhere to go), Pursuit (Critical, cannot be interrupted, waits for `InPursuit`, done when it clears), MildPursuit (VeryHigh, police about but no serious pursuit: an important, urgent job or a bold personality can outweigh it), Heal (VeryHigh, only when near death, the original "hp < 30 %, cash >= 200, safehouse < 120 m, not hunted" rule), Safehouse (Medium), Shopping (Low), Wander (Background, open ended). A survival emergency (threat level 5) outdoors counts as a pursuit.
- **Goal mapping:** travel / work / leave -> `AIStreetGoal::Objective`, escape -> Evade, safehouse -> Safehouse, shop -> Shopping, otherwise Wander. The game takes the strategic goal only when its goal code can carry it out this frame (an objective needs somewhere to go, shopping needs a shop); otherwise the original `PlanStreetPriority` decides, and it remains the fallback.
- **Job suspension:** a pursuit preempts the job (state Interrupted, progress, step and executed time kept) and the job resumes at the same task when the pursuit objective completes. A job that expires, fails or is dropped by the game is cancelled (not learned from); a job that vanishes because the completed count went up completes and is learned from; a job that fails strategically (retry limit, timeout) is resubmitted after 20 s.
- **Pursuit states** (`StreetPursuitState`): Normal, Alert, PursuitDetected, EscapeObjectiveActive, SearchState, Recovery, ResumeJob, Surrendered (bust progress >= 50 %), Captured. Logged as `[MasterAI][Pursuit]`; returned in `StreetThugOrder::pursuit`.
- **Personality:** thug class -> archetype (Brawler Aggressive, Wheelman Opportunistic, Safecracker Disciplined, Ghost Cautious) with a small deterministic variation per class and difficulty (`PersonalityFor`).
- **Learning:** scoped by thug class (profile), game mode (map) and difficulty; saved as `Assets/AIHistory/Strategy/SIALS_g1_p<class+1>_m<mode>_d<difficulty>_v1.json` (asynchronously every 30 s when something changed, synchronously on a scope change and at exit). A rejected file (corrupt, wrong version) is renamed to `.rejected` and the thug starts fresh.
- **Failure recovery:** a recognised failure (for example no movement for 8 s while travelling) sets `StreetThugOrder::replan`, which the game maps onto its existing route-forgetting hook (`g_stBotReplan`). The strategic no-movement check is deliberately patient because the game's own stall solvers act first.
- **Telemetry:** `brain.Strategy().ReportEvent(...)` is available for collisions, failed actions and the like; the Street Thug adapter does not send any yet.

```cpp
static AIStreetThugBrain brain;
brain.SetStorageFolder("Assets/AIHistory/Strategy");             // empty folder = no persistence
brain.Configure(g.cls, g.diff, g.mode);                           // cheap when nothing changed
StreetThugFacts f; /* fill from the game */  f.hostiles = seen; f.hostileCount = n;
StreetThugOrder o = brain.Step(f, dt);                            // o.goal, o.pursuit, o.jobSuspended, o.replan
if (o.replan) forgetRoute();
```

### Phase 5: the Soldier On profile (`AISoldierBrain`)

A game-independent profile in GamingAI for the demo soldier. The game (`BotSoldierOn` in SoldierOnUI.inl) reports `SoldierFacts` and applies the returned **focus** to the goal candidates it built itself; walking, shooting, healing and routing stay with its existing code (`PlanDemoGoal`, `DecideDemoCombat`, `PlanNavigationStep`).

- **The wave is the mission.** Objective Mission (High): steps Assault -> Advance. When the game reports the way out is the task (`extracting`: wave clear or tower stair wait) the step advances; a higher wave number means the previous mission was finished, so it completes and is learned from; a lost life fails the running mission once (Incapacitated, with the incapacitated reward) and it restarts.
- **Survival needs** (each a prioritised objective with its own precondition and done condition): HealCritical (VeryHigh, hp < 42 % and a healing goal exists), ResupplyDry (VeryHigh, every weapon dry and an ammunition goal exists), Heal (Medium, hp < 70 %), Resupply (Medium, ammunition < 35 %), Collect (Low, a useful pick-up exists), Explore (Background, open ended). Moderate needs do not outrank the mission; critical ones do.
- **Retreat** (Critical, cannot be interrupted): a survival emergency from the threat engine (level 5, e.g. low health under fire) preempts everything, and the mission resumes at the same step afterwards.
- **Focus** (`SoldierFocus`): Free (the planner is unrestricted: assault, advance, defend, explore), Heal, Resupply, Collect, Retreat. The adapter tags each candidate goal (enemy, healing - a station or a medkit pick-up, ammunition, other pick-up, exploration) and, for a focus other than Free, disables the other kinds, but only when at least one candidate of the allowed kind exists. Retreat disables enemy goals. The focus never invents a goal and never overrides the planner's own survival scoring.
- **Combat state** (`SoldierCombatState`): Calm, Engaged, Defending, Retreating, Extracting, for HUD and diagnostics.
- **Mission orders** (`IssueOrder(SoldierMissionOrder)`, `CompleteOrder`, `CancelOrder`): Assault, Collect, Extract or Defend orders from a script, a squad commander, the player or another agent are validated and arbitrated like every objective (priority, authority, duplicates rejected, expiry). Soldier On has no allies, so the adapter issues none and reports `alliesNearby = false`; the API is there for squad games and is covered by a scenario.
- **Personality:** soldier class -> archetype (Rifleman Disciplined, Assault Aggressive, Heavy Defensive, Recon Cautious, Medic Adaptive, Demolition Reckless), with a small deterministic variation.
- **Learning:** scoped by class (profile), game mode (map) and wave band (difficulty = (wave - 1) / 25, at most 3); saved as `Assets/AIHistory/Strategy/SIALS_g2_p<class+1>_m<mode>_d<band>_v1.json` like the Street Thug files. Rejected files are renamed `.rejected`.
- **Failure recovery:** a recognised failure (for example no movement for 10 s while travelling) sets `SoldierOrder::replan`; the adapter then rejects the current planner goal and forgets the route. The strategic no-movement check is patient because the game's own stall watchdog and loiter watch act first.

```cpp
static AISoldierBrain brain;
brain.SetStorageFolder("Assets/AIHistory/Strategy");               // empty folder = no persistence
brain.Configure(g.cls, g.mode, waveBand);                           // cheap when nothing changed
SoldierFacts f; /* fill from the game */  f.hostiles = seen; f.hostileCount = n;
SoldierOrder o = brain.Step(f, dt);                                  // o.focus, o.combat, o.replan
// restrict the game's own goal candidates according to o.focus, then let the planner choose
```

### Phase 6: prediction, team coordination, and the Space Explorer and Neon Arena profiles

**Predictive intelligence** (`AIStrategyManager::Predict`, public `PredictObjective(id, StratPrediction&)` and `PredictAll`). A bounded look-ahead for the current task of every live objective: fixed arithmetic, no recursion or simulation, at most 8 objectives per evaluation. `StratPrediction` holds the success probability, expected reward, expected resources, time left in the task and in the whole objective, interruption probability, navigation feasibility, expected damage, impact on other waiting objectives, the fraction that fits in the planning horizon and a net value.

- *Success* = the plan's own figure (adjusted for threat and risk tolerance) blended with the learned track record of that objective kind (attempts and wins from the learning store, trusted as attempts / (attempts + 5) x `predictionBlend`) and multiplied by route feasibility (a remembered blocked route within 8 units of the target halves it; each retry costs 15 %, down to 30 %). With no learned data and no route memory it equals the plan's figure, so prediction only changes a decision when it has something to add.
- *Scoring:* the success estimate replaces the plan's in the utility score. `wImpact` and `wInterrupt` (default 0) can additionally penalise harm to other objectives and the chance of interruption. `predictionHorizon` (30 s) bounds the look-ahead; a 300 s task only counts a tenth.
- `Explain()` and the diagnostics stay the same; use the prediction for game logic or debug overlays.

**Team coordination** (`AITeamCoordinator`, thread safe, shared by cooperating agents; the managers join with `AttachTeam(&team, memberId)`; the team must outlive them).
- *Shared knowledge* (`TeamMessage`: kind, source, timestamp, confidence, position, value): observations, threats, assistance requests, navigation difficulties, completions, resources, objectives. Confidence fades with age by kind (observations 8 s, navigation 60 s). `Poll` returns what other members shared since the last poll; `KnownObservations` is the merged picture of hostiles (best entry per entity).
- *What the manager shares automatically:* hostiles it sees (so team mates can use them), blocked routes found by a failure, a request for assistance when the threat response says so, completions, and a low-resources notice. Once a second it reads the others' messages into its own short-term memory (blocked routes, encounters, assistance requests), trusted by `teamTrust` (0.7) times the faded confidence, and the team's sightings join its threat assessment as suspicious, less trusted entries. Own perception always comes first.
- *Duplicate prevention:* an instruction with `teamKey != 0` is refused (`Duplicate`) while another member holds an unexpired claim on that key; the claim is released when the objective ends.
- *Assignment:* `Assign(TeamTask)` gives the work to the best placed member (near, healthy, below 95 % load) and claims it for them; the member turns it into an ordinary Squad instruction with `ApplyTeamAssignments()`, so it still competes on priority and the agent keeps reacting to what is in front of it.

**Space Explorer profile** (`AISpaceBrain`, adapter in `SxMaiPlan`, SysExpMaster.inl). Objectives: Job (High, travel then work, advanced by `jobWorkHere`; a vanished job whose completed count went up completes and is learned from), SeekWork (Medium), Explore (Low), Repair (VeryHigh, hull under 40 % with a haven), Retreat (Critical, a survival emergency from the threat engine), Patrol (Background). The result is a `SpaceOrder` with a focus and four scales (job, work, explore, haven) that the adapter applies to the goal values it hands to `PlanSpaceMission` (a job focus raises the job's goal values by half and mutes exploring to a fifth; repair and retreat raise every station and planet to at least 0.9). The pilot's own policy still chooses the goal, the fight and the evasion. Learning is scoped by ship profile, the system's faction and a band; personalities by ship profile.

**Neon Arena profile** (`AIArenaBrain`, adapter in `BotNeon`, main.cpp). The wave's objective class (hunt, collect geoms, survive) is a High objective that completes when the wave number rises and fails once when a life is lost; near geoms (Medium), pressure (VeryHigh: three or more foes close, one within 3.5 units, a sniper charging) and a survival emergency (Critical) break away. The `ArenaOrder` focus (Hunt, Collect, Survive, Evade) replaces the bot's objective checks in its attraction step (evade pulls nothing, collect always pulls geoms, survive never chases), and the profile also decides **when to bomb**: crowd at or above a limit set by personality (5 by default), or an emergency with a foe within 6 units, then a 1.5 s cooldown. Steering, aiming and avoidance stay with the bot.

All profiles save learning under `Assets/AIHistory/Strategy/` (Soldier On and Street Thug as before; Space Explorer `SIALS_g3_...`, Neon Arena `SIALS_g4_...`), asynchronously and only when something changed, and rename files that fail validation to `.rejected`.

```cpp
AITeamCoordinator team;                                   // shared by the squad
a.AttachTeam(&team, 1); b.AttachTeam(&team, 2);
team.Assign(task, now);                                   // best placed member gets it + the claim
b.ApplyTeamAssignments();                                 // becomes a Squad instruction on that member
StratPrediction p; if (brain.Strategy().PredictObjective(id, p)) { /* p.successProb, p.completionTime, p.impactOnOthers ... */ }
```

### Phase 7: hybrid planning, optimisation and the finishing gaps

The complete architecture, class map, tuning guide and test list are in **Docs/MasterAI-SIALS.md**. This section covers what Phase 7 added.

**GOAP + HTN planner** (`AIStrategicPlanner`). A game registers a library of `StratAction`s (task kind, preconditions and effects over the `StratFlag` bits, cost, task figures) and optionally `StratMethod`s (ordered alternative decompositions of compound tasks). `PlanGoap(flags, goal, banned, depth, nodeBudget)` is a bounded uniform-cost search over the 32-bit world state; `Decompose(compound, flags, banned, depth)` expands an HTN task through its methods in preference order with backtracking. Fixed arrays, no allocation, depth and node limits (`planDepth`, `planNodeBudget`). `AIStrategyManager::SetPlanner` + `SubmitGoal(instruction, goal, compound)` plans and submits the steps; when such an objective's task keeps failing (retry limit, or an unrecoverable failure) the manager excludes the failed action and takes an **alternative plan** (up to `maxReplans`, `[MasterAI][Planner]` log lines) before the objective fails.

**Behaviour trees and state machines.** `StratBehaviourTree` is a small reactive tree (Sequence, Selector, Inverter, Condition over the flags, Action callbacks) re-evaluated from the root every tick. `SetBehaviourTree(tree, callback, user)` makes it monitor the executing objective: Failure is a failed attempt (category RepeatedAction) and goes through the normal recovery. The strategy's own state machines are the task lifecycle (11 states), the pursuit states (Street Thug) and the combat states (Soldier On).

**Optimisation.**
- *Level of detail* (`StratLod`: Full, Reduced, Minimal, Dormant): `manager.SetLod(lod)` stretches the evaluation interval x1 / x2 / x4 / x8 and lets a distant agent reuse its last threat assessment; the four profile brains have `SetLod` too (their `Step` runs less often and returns the last order in between; the skipped time is passed on, capped at 0.45 s per step, so far agents' strategic clocks run a little slower). `StratLodForDistance(distance)` maps a distance to a level. Events (flag changes, instructions, failures) always evaluate at once.
- *Frame budget* (`StratEvalBudget`): call `BeginFrame(microseconds)` once per frame, attach with `manager.SetBudget(&budget)`; scheduled evaluations that do not fit are deferred to a later frame (`stats.deferred`), event-driven ones are always allowed. Lock free.
- *Adaptive throttle*: an evaluation slower than `evalBudgetMicros` (2000 us) stretches the interval up to `throttleMax` (x4) and relaxes again when evaluations are fast (`stats.throttle`).
- *Worker thread* (`AIStrategyWorker`): `Submit(manager, contextSnapshot, dt)` copies an immutable snapshot, one pending job per manager (a newer snapshot replaces an older one, time steps add up), bounded queue (64), `Flush()`, a deterministic mode that runs inline for repeatable tests. The managers are thread safe on their own (one mutex, microsecond critical sections), so the worker is an opt-in scheduling choice; the shipped adapters call the manager inline because a frame's work is a few microseconds. Flush before destroying managers.
- *Memory:* everything is fixed size. `MemoryBytes()` reports the size of a manager (it includes its own learning store); give a crowd one shared store per profile (`AttachLearning`) rather than one each.
- *Profiling:* `GetStats()` (evaluations, deferred, replans, last / average / max evaluation microseconds, throttle) and `DebugReport()`.

**Diagnostics** (`DebugReport()` / `LogReport()`): current objective and task, decision confidence and reason, every live objective with priority, state, score, retries and plan, threat level / response / target, personality, resource state, learning summary, previous failures, evaluation timing and memory use.

**Environmental intelligence.** `Observe(StratObservation)` stores what is known about an entity or event (id, position, time, confidence, visible, classification, associated event bits) in short-term memory; memory kinds Sound (5 s) and Hazard (restricted areas, weather modifiers; 60 s) were added.

**Target selection policies.** `StratThreatConfig::targetPolicy`: 0 balanced (highest threat), 1 weakest first, 2 strongest first, 3 closest first, 4 mission first. The policy adds a bounded preference to the selection score only; threat levels and responses are unchanged, and target commitment (hold time, switch margin) still applies.

**Configuration as JSON.** `ExportConfigJson()` / `ImportConfigJson()` write and read the whole profile (schema `cpge-sials-config/1`); every value is clamped through `Configure`, keys that are absent keep their value.

**External (for example language model) instructions.** `AIStrategyManager::ValidateExternalInstruction(json, registry, ...)` is a pure check: schema `cpge-sials-instruction/1`, unknown keys refused, numbers range checked, objective and task kinds must be in the `StratActionRegistry`, the priority is capped (never Critical), and the source is always `Dialogue` (the lowest authority), whatever the sender claims. `SubmitExternalInstruction` dispatches a validated instruction, but only when `DEFINE_EXT_CMD_SEQUENCE` is defined in Includes.h (otherwise it returns `Disabled`), and it writes an audit record and a log line before dispatching (`GetAudit`). Nothing in the engine requires an external service: it is a development / authoring path only.

**Benchmarks and self test.** `GamingAI::RunStrategyBenchmark` runs a crowd (default 128 agents) at full detail and with level of detail, measures the cost of an `Update`, bytes per agent, and compares learning on against learning off in the same hidden environment. `GamingAI::RunStrategySelfTest(log)` runs every scenario and the benchmark and returns the number of failures (0 = healthy).

```cpp
AIStrategicPlanner planner; planner.SetActions(lib, n); planner.SetMethods(methods, m);   // once, shared
brain.SetPlanner(&planner);
StratCondition goal; goal.set = kLooted;
brain.SubmitGoal(instruction, goal);                    // GOAP; or SubmitGoal(instruction, {}, kRobCompound) for HTN

StratEvalBudget budget;                                  // once per frame: budget.BeginFrame(1500.0f);
for (auto& npc : npcs) { npc.brain.SetBudget(&budget); npc.brain.SetLod(StratLodForDistance(npc.distanceToPlayer)); }
```

All planned phases of the directive are now implemented.

## Hearts policy (Ctrl+Alt+F7)
`GamingAI::ChooseHeartsCard(const AIHeartsFacts&)` returns the index of the card a computer player plays and `GamingAI::ChooseHeartsPass(const AIHeartsPassFacts&, int out[3])` the three hand indices it passes
(both static, integer maths, no allocation; GamingAI.h / .cpp beside `ScoreGoMove`). The game (`HeartsCore.inl`, `HtAiPickCard` / `HtAiPickPass`) only reports facts: the cards held, the legal-play bit mask,
the trick so far, penalty points on the table, the scores, a mask of the cards already played, hearts broken, first trick, the difficulty (0 EASY .. 3 EXPERT) and one random number from the caller. Cards are
ids `suit * 13 + rank` (clubs, diamonds, spades, hearts); `kHeartsQueenSpades` (36) is Rickety Kate. The policy follows suit as low as the trick allows, dumps Kate and the high hearts / spades when void,
empties short suits, leads low cards of a safe suit and never leads spades while holding Kate; HARD / EXPERT count the unplayed higher cards and the score pressure grows with the player's own total.
See `Docs/Hearts-Example-Usage.md`.

## Space-flight policies: dogfight, landing, avoidance, space command, steady aim, warp (merged 2026-11-19, uncompiled)

All of these are value-only policies in `GamingAI` (no game types): the caller measures the world in the pilot's LOCAL frame (x right, y up, z forward) - or in world space where noted - and executes the orders returned.

| Routine | Memory / facts / orders | What it does |
| --- | --- | --- |
| `StepDogfighter` | `AIDogfightMemory`, `AIDogfightFacts`, `AIDogfightOrders` | The Freelancer pilot state machine (buzz, pass-by, trail, strafe, dodge, break, engine kill, flee) with skill tiers 0 - 3; guns in bursts, missiles, mines, countermeasures. |
| `FlyToward` | - | Steering and throttle toward a local-frame point, easing off on arrival. |
| `StepLanding` | `AILandingMemory`, `AILandingFacts`, `AILandingOrders` | Approach (cruise when far) -> align -> descend funnel -> land; goes straight in when already on the bay's side inside the standoff distance. |
| `AvoidObstacles` | `AIObstacle[]`, `AIAvoidOrders` | Aim point beside the sphere that lies across the path; clearance grows with speed (capped at 900 m/s) but is limited near the goal; `dropCruise` only when a body is really close. |
| `QuoteMarket`, `MarketTrade`, `MarketRecover` | `AIMarketFacts`, `AIMarketQuote` | Supply / demand prices, trade impact and drift back to the baseline. |
| `ReputationPriceMul`, `PoliceHostileToPlayer`, `MissionBounty` | - | Standing -> price factor, law enforcement rule, job pay (quadratic in jumps and in danger). |
| `PlanSpaceMission`, `ResetSpaceMemory` | `AISpaceMemory`, `AISpaceFacts`, `AISpaceContact[]`, `AISpaceGoal[]`, `AISpaceOrders` | The MASTER AI space command: threat assessment (role x skill x proximity x aiming against the pilot's strength), task priority (survive > repair > fight what presses > job > explore), a 10 s "attacked first" window, a stall solver (a goal with no progress is rejected for 2 minutes), warp hysteresis and `warping` awareness. |
| `SteadyAim` | `AISteadyAim`, `AISteadyAimFacts` | Velocity-compensated, smoothed aim (world space): the velocity, not the nose, closes on the goal; no drift at speed, no snapping when an avoidance waypoint flips sides. |
| `StepWarp` | `AIWarpMemory`, `AIWarpFacts` | One steady rule for a drive that takes seconds to spin up: engage on trips over 4.5 km when lined up, drop on arrival / stand-down / a close obstacle, and lock the drive out for 10 s after an obstacle drop. Returns true when the pilot should press the cruise key. |

Typical per-frame flow of an autopilot: `AvoidObstacles` -> `SteadyAim` -> `FlyToward` -> `StepWarp`; a demo pilot adds `PlanSpaceMission` a few times a second and executes the goal / contact it names.

---

## AI Thread Shutdown (24 November 2026)

**What changed:** nothing in `GamingAI` itself - this entry documents a
shutdown-ordering rule that the Linux/Android crash fixes depend on.

`GamingAI::AIThreadTasking()` runs on `THREAD_AI_PROCESSING` (registered
with `ThreadManager` in `GamingAI::Initialize`). Its loop exits on one
condition only:

```cpp
// GamingAI.cpp - AIThreadTasking:
while (!m_shouldShutdown.load()) {
    // ... process commands, periodic analysis ...
    m_commandAvailableCV.wait_for(lock, std::chrono::milliseconds(500),
        [this] { return !m_commandQueue.empty() || m_shouldShutdown.load(); });
}
```

`m_shouldShutdown` is set only by `GamingAI::Cleanup()` (which also clears
the command queue, notifies `m_commandAvailableCV`, and calls
`threadManager.TerminateThread(THREAD_AI_PROCESSING)`). It is **not** set by
`ThreadManager::Cleanup()`, which only sets `threadVars.bIsShuttingDown` and
notifies `pauseCV` - a different flag and a different condition variable.
So joining the AI thread before the AI shutdown deadlocks: gdb proved it
during verification of the Linux shutdown-order fix (24 November 2026) -
the main thread stuck in `std::thread::join()` at `ThreadManager.cpp:622`
while the AI thread waited out its 500 ms timeouts forever.

**The rule:** on Linux/Android, `RunEngine` (`main.cpp`) calls
`gamingAI.EndMonitoring()` and `gamingAI.Cleanup()` *before* the early
`threadManager.Cleanup()` that joins the worker threads. Both calls are
idempotent - `EndMonitoring()` returns at once when not monitoring, and
`Cleanup()` returns at once when `m_hasCleanedUp` is set - so the shared
calls later in the shutdown sequence (after `renderer->Cleanup()`) become
safe no-ops. On Windows the order is unchanged (AI shutdown after the
renderer cleanup, worker join last).

**How to use it:** always shut the AI system down through `Cleanup()` (or
`EndMonitoring()` + `Cleanup()`), never by joining the thread directly:

```cpp
// Correct shutdown - the AI thread stops itself via m_shouldShutdown:
gamingAI.EndMonitoring();
gamingAI.Cleanup();

// WRONG - deadlocks: ThreadManager::Cleanup() cannot stop the AI thread:
// threadManager.Cleanup();   // joins THREAD_AI_PROCESSING, which never exits
```

See also `Docs/ThreadManager-Example-Usage.md`, 24 November 2026 section,
for the full Linux/Android shutdown order and the exit conditions of every
worker thread.

## Boss firing order and Time Agent policy (2026-12-03, uncompiled)
* `int GamingAI::ChooseBossPattern(int seed, int turn, int slots)`: which of a boss's `slots` firing patterns turn `turn` uses. Every pattern appears exactly once in each cycle of `slots` turns (an odd stride with no common factor), the start and stride come from the seed, and each cycle begins one slot further on. Squadron Fighter calls it with `level * 16 + kind` and 5 slots; Time Agent with `level * 8 + kind + 3 * boss` and 5 slots.
* `AICrestaPace` gained `bossFire` (EASY 1.3 .. INSANE 0.6, x 0.85 by area 2000: multiplies the fortress's pause between attacks, the gaps inside bursts and its laser warning) and `bossShot` (0.85 .. 1.36: fortress bullet speed).
* `AITimePace GamingAI::PlanTimePace(int level, int difficulty)`: Time Agent's pressure over 2000 levels (p = climb / (climb + 150)): enemy speed and turn rate, fire interval, shot speed and aim lead, the sky's cap and arrival gap, the kill quota, extra armour, ace / heavy / formation / missile shares, and the boss's armour, fire, shot speed and flying speed.
* `AITimeOrder GamingAI::PilotTimeAgent(const AITimeFacts& f)`: the attract-mode plane. Sixteen headings are flown ahead for one second (turning at the plane's turn rate first); the heading whose closest approach to every reported danger stays widest wins, preferring to point at a parachutist, the boss or the nearest enemy. It drops a time bomb when boxed in.

## Time Agent afterburner (2026-12-03, uncompiled)
`AITimeFacts::boostGauge` reports the afterburner gauge and `AITimeOrder::boost` asks for it: `PilotTimeAgent` lights it when a danger behind the plane is closing within six units, or when even the best heading passes close. `PlanTimePace` caps `foeSpeed` at 8.5 so ordinary fighters never out-run the plane's 9.5 cruise.

## High Rise Agent 2027 (Alt+F3, scene 48 = `kRiseScene`; 2026-12-04, uncompiled)
The game owns the building, elevators, bullets and drawing; GamingAI owns three pure policies (no state, no allocation). History id `high-rise-agent-2027`; `kAiLastArcadeScene` is now 48.
* `AIRisePace GamingAI::PlanRisePace(int level, int difficulty)`: building 1 .. 2000 at difficulty 0 .. 3. Pressure p = climb / (climb + 100) rises with every building, so enemy walk speed (capped below the agent's 4.2), fire gap, aim time, bullet speed, crouch-fire share, dodge chance, enemies inside, spawn gap and alarm time all get harder each building; extra hit points start late; enemy kinds unlock at buildings 3, 6, 10, 15 and 25.
* `AIRiseFoeOrder GamingAI::ChooseRiseFoe(const AIRiseFoeFacts& f, const AIRisePace& pace)`: one security agent. On another floor he takes the stairs (`climb` -1 / +1 at the stair) or a lift (`car` to board it, `rideTo` while riding, `exitCar` at the agent's floor), whichever costs fewer seconds (walk + wait + ride + flights left; each enemy has a hashed liking for lifts so a squad splits); on the agent's floor he faces him, keeps his kind's range, aims (slower in the dark, and blind beyond 4 units when the light is under 0.3), aims only while he is on screen (`onScreen`) and fires once the aim time is met (a LOW shot only after squatting for `pace.squatTime`, reported as `crouchedFor`) - LOW from a crouch at a ducking agent (and by `duckShare`), HIGH at a jumping one - and ducks / jumps the agent's bullets he sees coming with `pace.dodge`. Choices are held for half a second by a hashed roll per enemy id.
* `AIRiseOrder GamingAI::PilotRise(const AIRiseFacts& f)`: the attract-mode agent. 1 dodge (duck a head-height bullet, jump a knee-height one within 0.45 s); 2 fight the nearest enemy within 13 (turn, crouch and fire; jump-fire to drop a lamp on an enemy standing under it; never crouch on a stair head); 3 objective - the adapter's goal (nearest secret door, then the getaway car), reached by stairs or an elevator, whichever costs fewer seconds (walk + wait + ride + remaining flights), riding a car until it nears the goal floor.

```cpp
AIRiseFoeFacts F; /* floor, x, kind, face, player floor / x / ducking / airborne / hidden, light, stairs, gun timers, incoming bullets */
const AIRiseFoeOrder o = gamingAI.ChooseRiseFoe(F, gamingAI.PlanRisePace(level, difficulty));
```

## Vault Runner 2026 (Alt+F5, scene 49 = `kVaultScene`; 2026-12-04, uncompiled)
The game owns the grid, holes, gold and drawing; GamingAI owns three pure policies (no state, no allocation) over a 28 x 16 navigation map of `AIVaultCell` flags (Solid, Ladder, Bar, Hole, Trap, Head = a trapped warden to stand on, Guard, Brick) that the game rebuilds every step (`VrBuildNav`). History id `vault-runner-2026`; `kAiLastArcadeScene` is now 49.
* `AIVaultPace GamingAI::PlanVaultPace(int level, int difficulty)`: vault 1 .. 2000 at difficulty 0 .. 3. Pressure p = climb / (climb + 120) rises with every vault: warden speed ratio (0.46 / 0.54 / 0.62 / 0.70 of the runner at vault 1, toward 0.95 - never as fast as him), vault height `rows` (16 at vault 1 .. 48 at 2000, square-root growth; `kAiVaultRows` = 48 is the most, and `AIVaultFacts::topRow` tells `PilotVault` where the exit row is), warden count (1 - 2, up to 14 in the tallest vaults), seconds trapped in a hole, seconds a hole stays open, gold-pickup chance, how far a warden carries gold, route skill, bark gap, and how many warden kinds are unlocked (vaults 5, 12, 20, 35).
* `AIVaultGuardOrder GamingAI::ChooseVaultGuard(const AIVaultGuardFacts& f)`: one warden's next cell step. With chance `skill` a breadth-first route to the runner (scored by (3|dr| + |dc|) * 64 + path length, so he first fixes the row), otherwise the classic greedy chase. He never steps first into a cell another warden holds.
* `AIVaultOrder GamingAI::PilotVault(const AIVaultFacts& f)`: the attract-mode runner. 1 dig toward a free warden 2 - 4 cells away on its row; 2 a breadth-first route to the nearest gold (or to row 0 once the escape ladder stands), first avoiding cells within one of a warden, never through pits; 3 chase a warden carrying gold; 4 otherwise flee to the reachable cell furthest from the wardens.

```cpp
AIVaultFacts f; f.nav = g.nav; f.col = c; f.row = r; f.face = face; /* gold cells, wardens (trapped / carrying), escapeOpen */
const AIVaultOrder o = gamingAI.PilotVault(f);   // o.dx / o.dy = the step (dy < 0 = up), o.dig = -1 / +1 = dig that side
```

### Vault Runner 2026: the adaptive demo runner (2026-12-04, uncompiled)
`PilotVault(facts, AIVaultMemory&)` now learns. The game holds one `AIVaultMemory g_vrBrain` for the session and calls `BeginVaultRun(memory, seed, true)` at every demo vault and `LearnVault(memory, event, col, row)` on gold, trap, burial, caught and cleared (demo only). STYLES: GREEDY / CAUTIOUS (berth 2, dig range 2 - 3, gap-weighted targets) / TRAPPER (dig range 2 - 6, prefers gold on warden rows) / SWEEPER (highest storey first), chosen by UCB1 with a 20 % seeded exploration roll; values move at rate 0.3 (caught -> 0 and the style is swapped at once; cleared -> 1.5; gold +0.04, burial +0.04, trap +0.015). DANGER MAP: capture cells (+1, neighbours +0.5) are avoided by the first routing pass and weigh on target scores. VISIT MAP (decays 12 %/s): a cell visited 5+ times or 14 s without gold = stuck: the style pays 0.1, is swapped, and the runner takes a random target for 4 s. Targets are committed for 3 s (kept unless 5 points worse). Seeds break ties so runs differ. Memory is session-only (not saved).

### Street Thug: the demo thug's learning playing styles (2026-12-04, uncompiled)
The Vault Runner learning approach, applied to Street Thug. `AIStreetStyleMemory g_stStyle` (StreetThugBot.inl) is held by the bot; `BeginStreetRun(memory, seed, citySize, true)` on each new city (seed / level change), `LearnStreet(memory, event, x, z, amount)` for a lost life (killed or busted: danger +1 at its last street spot, neighbours +0.5, value -> 0, style swapped, new seed), a finished job (value -> 1.5), points (+0.00004 per point, at most +0.05), street damage (value -0.0006 per hp, light danger mark) and loop-guard strikes (-0.1, swapped). Styles (`StreetStyleKnobs`): BALANCED; AGGRESSIVE (fight on sight, dps x1.4, hunted 4 s, danger x0.6); STEALTHY (dps x0.8, hunted 10 s, danger x2, car past 120 m); DRIVER (car past 40 m); PREPARED (heal below 60 %, danger x1.3). `StreetMovePenalty` adds the 64 x 64 danger map (x weight x 0.12, capped at 4) and a 0.02 seeded tie-break to each street move candidate. Both games now share `StyleBanditPick` (UCB1 + 20 % seeded exploration). The AIStreetThugBrain strategic layer is unchanged and still chooses goals and persists its own learning; the style memory is session-only.

## Speed Raider 2026 (Alt+F6, scene 51 = `kSpeedScene`; 2026-12-05, uncompiled)
* `AISpeedPace PlanSpeedPace(int level, int difficulty)` - the pace of a track (1-2000): scroll, trackLength, density, gapWidth, narrow, curve, fireInterval, shotSpeed, armour, variety (hazard kinds unlocked), rivalSkill, laserCycle, scrollRise (in-track speed-up to the finish line). Enemy fleets: fleetKinds (1-5: interceptors, gunships, saucers, bombers, kamikazes; open from track 1); capital ships: capitalKinds (0-2: carrier from track 6, dreadnought from 12 on NORMAL), capitalChance; reverseChance; variety unlocks a kind every 2nd track (28 kinds); trackLength 700 + 5 lv + 60 d, fleetChance (per 12-unit stretch), fleetSize, fleetSpeed, fleetFire (multiplier on time between shots). Every value eases in exponentially and saturates; scroll climbs steeply (NORMAL: 10 on track 1, 24 by track 40, 40 by track 200, cap 44, steeper on harder difficulties).
* `AISpeedOrder PilotSpeed(const AISpeedFacts&)` - the attract-mode raider: picks the cheapest of 15 lanes (walls, rails ahead, shots over the next 1.2 s, reachability, targets, pickups), hops low walls, backs off for live laser gates, fires, and spends the special when energy is low or the air is full.
* `AISpeedOrder SteerSpeedRival(const AISpeedFacts&, float skill)` - a rival raider: the same lane choice pulled toward the player's lane; weaker rivals react late.
* The game supplies `AISpeedFacts` from `ZrDriveFacts` (SpeedRaiderPlay.inl) and applies the order; see `Docs/SpeedRaider-Example-Usage.md`.

Speed Raider 2026: `kAiSpeedKinds` is 20 (2026-12-05: bollards, flame vents, piston rams, shock plates, gunships, bombers, interceptors, lancer towers, spiral turrets, mortars). The adapter reports live vents / shock plates, a lancer's locked line and bomb / shell landing spots as blocks, so `SpeedBestLane` steers round them with no policy change.


## Card and pool policies (Alt+F9 / F10 / F11)
`ChooseFiveHundredBid / Kitty / Card` (3, 4 or 6 players; `AIFhBidFacts::players`), `ChooseCribbageDiscard / Peg`, `CribbageScoreShow`, `CribbagePegPoints`, `PlanPoolShot`, `PlanPoolPlacement`. See `Docs/FiveHundred-Example-Usage.md`, `Docs/Cribbage-Example-Usage.md`, `Docs/Pool-Example-Usage.md`.


## Texas Hold'em (Alt+F12)
`HoldemHandRank` (best five of 5-7 cards: category << 20 | five kickers), `HoldemHandName` and `ChooseHoldemAction(AIHoldemFacts)` (fold / check-call / raise-to). See `Docs/Holdem-Example-Usage.md`.

---

## Merge of 2026-12-21 (from the Vectors project)

* **`GamingAI::DemoTimeLimit(int configuredMinutes)`** returns how long one attract (demo) run lasts, in seconds, from the player's Demo Play Length setting (clamped to 3 - 60 minutes). The setting lives in `MyConfig::demoLengthMinutes` (one of `kDemoLengthMinutes`, `Configuration.h`); `DemoLengthIndex()` snaps a hand-edited value to the nearest offered length. A game reads it live: `gamingAI.DemoTimeLimit(config.myConfig.demoLengthMinutes)`.
* New game policies kept in this class by the project rule that all AI lives here (the master has no game using them yet): Deadly Driving (`PlanDeadlyDriving`, `PickDrivingPlan`, `LearnDrivingPlan`), Summit Watch (`PlanSummitWatch`), Deadly Disc (`SteerDisc`, `RouteDisc`, `DiscSpace`, `RouteLanes`, `AIDiscLearner`), Boss Leader (`PilotBossCrew`, `ChooseBossWeapon`, `ChooseBossTarget`, `AIBossLearner`), Victoria Racing history id, and the Classic Pinball stuck-ball nudge policy. Every one is a pure function of the facts a game hands in: no state, no allocation per call.
