// -------------------------------------------------------------------------------------------------------------
// GamingAI.h - Comprehensive Gaming AI Intelligence System
// 
// This class provides advanced AI analysis of player behavior, movement patterns, and strategic decision making
// to enhance enemy AI capabilities and provide dynamic difficulty adjustment based on player skill assessment.
// Supports cross-platform operation with optimized performance and thread-safe data collection.
// -------------------------------------------------------------------------------------------------------------
#pragma once

#include "Includes.h"
#include "Debug.h"
#include "ThreadManager.h"
#include "ThreadLockHelper.h"
#include "MathPrecalculation.h"
#include "GamePlayer.h"
#include "Joystick.h"
#include "Vectors.h"

#include <vector>
#include <queue>
#include <string>
#include <memory>
#include <chrono>
#include <atomic>
#include <mutex>
#include <fstream>
#include <unordered_map>
#include <functional>
#include <array>
#include <ctime>

// Forward declarations
extern Debug debug;
extern ThreadManager threadManager;
extern GamePlayer gamePlayer;

#if defined(__USING_JOYSTICKS__)
    extern Joystick js;
#endif

//==============================================================================
// Platform-specific conditional compilation blocks
//==============================================================================
#if defined(PLATFORM_WINDOWS)
    #if !defined(PLATFORM_WINDOWS)
        #define PLATFORM_WINDOWS
    #endif
    #include <windows.h>
#elif defined(PLATFORM_ANDROID)
    #if !defined(PLATFORM_ANDROID)
        #define PLATFORM_ANDROID
    #endif
    #include <unistd.h>
    #include <sys/stat.h>
#elif defined(PLATFORM_LINUX)
    #if !defined(PLATFORM_LINUX)
        #define PLATFORM_LINUX
    #endif
    #include <unistd.h>
    #include <sys/stat.h>
#elif defined(PLATFORM_MACOS) || defined(PLATFORM_IOS)
    #include <unistd.h>
    #include <sys/stat.h>
#endif

// Input type constants for data collection
const uint32_t INPUT_TYPE_KEYBOARD = 1;
const uint32_t INPUT_TYPE_MOUSE = 2;
const uint32_t INPUT_TYPE_JOYSTICK = 3;

//==============================================================================
// AI Command System - Priority-based command queue for AI operations
//==============================================================================
enum class AICommandType : uint32_t {
    CMD_ANALYZE_PLAYER_MOVEMENT = 0x00000001,                           // Analyze current player movement patterns
    CMD_ANALYZE_PLAYER_COMBAT = 0x00000002,                             // Analyze player combat behavior and tactics
    CMD_ANALYZE_PLAYER_STRATEGY = 0x00000004,                           // Analyze overall player strategic decisions
    CMD_UPDATE_DIFFICULTY = 0x00000008,                                 // Update AI difficulty based on player skill
    CMD_SAVE_AI_MODEL = 0x00000010,                                     // Save current AI learning model to disk
    CMD_LOAD_AI_MODEL = 0x00000020,                                     // Load AI learning model from disk
    CMD_CLEAR_OUTDATED_DATA = 0x00000040,                               // Remove outdated player behavior data
    CMD_GENERATE_ENEMY_STRATEGY = 0x00000080,                           // Generate new enemy behavior strategies
    CMD_ANALYZE_INPUT_PATTERNS = 0x00000100,                            // Analyze keyboard/mouse/joystick input patterns
    CMD_PREDICT_PLAYER_ACTION = 0x00000200,                             // Predict next likely player action
    CMD_EMERGENCY_SHUTDOWN = 0x80000000                                 // Emergency AI system shutdown
};

// AI Command Priority Levels - Higher values = Higher priority
enum class AICommandPriority : uint8_t {
    PRIORITY_LOW = 1,                                                   // Low priority background tasks
    PRIORITY_NORMAL = 5,                                                // Normal analysis operations
    PRIORITY_HIGH = 8,                                                  // Important strategic analysis
    PRIORITY_CRITICAL = 10,                                             // Critical system operations
    PRIORITY_EMERGENCY = 15                                             // Emergency shutdown or critical errors
};

// AI Command Structure for queue management
struct AICommand {
    AICommandType commandType;                                          // Type of AI command to execute
    AICommandPriority priority;                                         // Command execution priority
    std::chrono::steady_clock::time_point timestamp;                    // When command was issued
    std::string commandData;                                            // Additional command-specific data
    uint32_t playerID;                                                  // Target player ID for command
    bool requiresImmediate;                                             // Whether command needs immediate processing

    // Constructor with default initialization
    AICommand() :
        commandType(AICommandType::CMD_ANALYZE_PLAYER_MOVEMENT),
        priority(AICommandPriority::PRIORITY_NORMAL),
        timestamp(std::chrono::steady_clock::now()),
        commandData(""),
        playerID(0),
        requiresImmediate(false)
    {
    }

    // Parameterized constructor for easy command creation
    AICommand(AICommandType type, AICommandPriority prio, uint32_t player = 0, const std::string& data = "") :
        commandType(type),
        priority(prio),
        timestamp(std::chrono::steady_clock::now()),
        commandData(data),
        playerID(player),
        requiresImmediate(prio >= AICommandPriority::PRIORITY_CRITICAL)
    {
    }

    // Comparison operator for priority queue ordering (higher priority first)
    bool operator<(const AICommand& other) const {
        if (priority != other.priority) {
            return priority < other.priority;                           // Higher priority values come first
        }
        return timestamp > other.timestamp;                             // Earlier timestamps come first for same priority
    }
};

//==============================================================================
// Player Behavior Analysis Structures
//==============================================================================
// Player Movement Pattern Analysis Data
struct PlayerMovementPattern {
    Vector2 averageVelocity;                                            // Average movement velocity over time
    Vector2 preferredDirection;                                         // Most commonly used movement direction
    float movementPredictability;                                       // How predictable player movement is (0.0 - 1.0)
    float reactionTime;                                                 // Average reaction time to threats in milliseconds
    float aggressivenessFactor;                                         // How aggressive player movement is (0.0 - 1.0)
    uint32_t totalMovementSamples;                                      // Number of movement samples recorded
    std::chrono::milliseconds sessionDuration;                          // Duration of current analysis session
    std::vector<Vector2> recentPositions;                               // Recent position history for pattern analysis

    // Constructor with default initialization
    PlayerMovementPattern() :
        averageVelocity(Vector2(0.0f, 0.0f)),
        preferredDirection(Vector2(0.0f, 0.0f)),
        movementPredictability(0.5f),
        reactionTime(500.0f),
        aggressivenessFactor(0.3f),
        totalMovementSamples(0),
        sessionDuration(std::chrono::milliseconds(0))
    {
        recentPositions.reserve(1000);                                  // Reserve space for position history
    }
};

// Player Combat Behavior Analysis Data
struct PlayerCombatPattern {
    float accuracyPercentage;                                           // Player shooting accuracy (0.0 - 1.0)
    float preferredEngagementRange;                                     // Preferred distance for combat engagement
    Vector2 preferredCombatPosition;                                    // Preferred position type during combat
    float combatAggression;                                             // Combat aggressiveness factor (0.0 - 1.0)
    uint32_t totalCombatEngagements;                                    // Number of combat encounters analyzed
    uint32_t successfulEngagements;                                     // Number of successful combat encounters
    std::chrono::milliseconds averageCombatDuration;                    // Average length of combat encounters
    uint32_t weaponSwitchFrequency;                                     // How often player switches weapons

    // Constructor with default initialization
    PlayerCombatPattern() :
        accuracyPercentage(0.5f),
        preferredEngagementRange(10.0f),
        preferredCombatPosition(Vector2(0.0f, 0.0f)),
        combatAggression(0.5f),
        totalCombatEngagements(0),
        successfulEngagements(0),
        averageCombatDuration(std::chrono::milliseconds(5000)),
        weaponSwitchFrequency(0)
    {
    }
};

// Player Input Analysis Data
struct PlayerInputPattern {
    uint32_t keyboardActionsPerMinute;                                  // Keyboard actions per minute (APM)
    uint32_t mouseActionsPerMinute;                                     // Mouse actions per minute
    uint32_t joystickActionsPerMinute;                                  // Joystick/gamepad actions per minute
    float inputConsistency;                                             // Consistency of input timing (0.0 - 1.0)
    std::unordered_map<uint32_t, uint32_t> keyboardHeatmap;             // Most frequently used keyboard keys
    std::unordered_map<uint32_t, uint32_t> mouseButtonHeatmap;          // Most frequently used mouse buttons
    Vector2 mouseMovementPattern;                                       // Average mouse movement characteristics
    float inputLatency;                                                 // Average input response latency

    // Constructor with default initialization
    PlayerInputPattern() :
        keyboardActionsPerMinute(0),
        mouseActionsPerMinute(0),
        joystickActionsPerMinute(0),
        inputConsistency(0.5f),
        mouseMovementPattern(Vector2(0.0f, 0.0f)),
        inputLatency(50.0f)
    {
        keyboardHeatmap.reserve(50);                                    // Reserve space for common keys
        mouseButtonHeatmap.reserve(10);                                 // Reserve space for mouse buttons
    }
};

// Comprehensive Player Analysis Result Structure
struct PlayerAnalysisData {
    uint32_t playerID;                                                  // Player identifier
    std::string playerName;                                             // Player name for identification
    uint32_t skillLevel;                                                // Estimated player skill level (1-100)
    float adaptabilityFactor;                                           // How quickly player adapts to AI changes
    PlayerMovementPattern movementData;                                 // Movement pattern analysis
    PlayerCombatPattern combatData;                                     // Combat behavior analysis  
    PlayerInputPattern inputData;                                       // Input pattern analysis
    std::chrono::system_clock::time_point lastAnalysisTime;             // When this data was last updated
    uint32_t sessionsAnalyzed;                                          // Number of game sessions analyzed
    bool isDataValid;                                                   // Whether analysis data is valid and usable

    // Constructor with default initialization
    PlayerAnalysisData() :
        playerID(0),
        playerName("Unknown"),
        skillLevel(50),
        adaptabilityFactor(0.5f),
        lastAnalysisTime(std::chrono::system_clock::now()),
        sessionsAnalyzed(0),
        isDataValid(false)
    {
    }
};

//==============================================================================
// AI Strategic Decision Making Structures
//==============================================================================
// Enemy AI Behavior Strategy Recommendations
struct EnemyAIStrategy {
    float recommendedDifficulty;                                        // Recommended difficulty level (0.0 - 1.0)
    float aggressionLevel;                                              // Recommended AI aggression (0.0 - 1.0)
    float tacticalIntelligence;                                         // AI tactical decision making level (0.0 - 1.0)
    Vector2 recommendedPositioning;                                     // Recommended enemy positioning strategy
    float engagementRange;                                              // Optimal engagement range for enemies
    uint32_t recommendedEnemyCount;                                     // Suggested number of simultaneous enemies
    std::vector<std::string> recommendedTactics;                        // List of recommended tactical approaches
    float predictionAccuracy;                                           // Confidence level in predictions (0.0 - 1.0)
    std::chrono::steady_clock::time_point strategyTimestamp;            // When strategy was generated

    // Constructor with default initialization
    EnemyAIStrategy() :
        recommendedDifficulty(0.5f),
        aggressionLevel(0.5f),
        tacticalIntelligence(0.5f),
        recommendedPositioning(Vector2(0.0f, 0.0f)),
        engagementRange(15.0f),
        recommendedEnemyCount(3),
        predictionAccuracy(0.7f),
        strategyTimestamp(std::chrono::steady_clock::now())
    {
        recommendedTactics.reserve(10);                                 // Reserve space for tactical recommendations
    }
};

// Comprehensive AI Analysis Result for External Use
struct AIAnalysisResult {
    bool isAnalysisValid;                                               // Whether analysis results are valid
    uint32_t analyzedPlayerCount;                                       // Number of players analyzed
    std::vector<PlayerAnalysisData> playerAnalysis;                     // Per-player analysis data
    EnemyAIStrategy recommendedStrategy;                                // Recommended enemy AI strategy
    float overallDifficultyRecommendation;                              // Overall game difficulty recommendation
    std::string analysisNotes;                                          // Additional analysis notes and insights
    std::chrono::steady_clock::time_point analysisTimestamp;            // When analysis was completed
    uint32_t analysisVersion;                                           // Version number for tracking changes

    // Constructor with default initialization
    AIAnalysisResult() :
        isAnalysisValid(false),
        analyzedPlayerCount(0),
        overallDifficultyRecommendation(0.5f),
        analysisNotes(""),
        analysisTimestamp(std::chrono::steady_clock::now()),
        analysisVersion(1)
    {
        playerAnalysis.reserve(8);                                      // Reserve space for maximum players
    }
};

//==============================================================================
// AI Learning Model Configuration
//==============================================================================
struct AIModelConfiguration {
    size_t maxModelSizeBytes;                                           // Maximum AI model size in bytes (default 512MB)
    uint32_t analysisIntervalSeconds;                                   // Analysis interval in seconds (default 30)
    float dataRetentionDays;                                            // How many days to retain old data
    bool enableAdvancedPrediction;                                      // Enable advanced player prediction algorithms
    bool enableCrossSessionLearning;                                    // Enable learning across game sessions
    float learningRate;                                                 // How quickly AI adapts to new data (0.0 - 1.0)
    uint32_t maxPlayerHistoryEntries;                                   // Maximum history entries per player
    bool enableRealTimeAnalysis;                                        // Enable real-time analysis during gameplay

    // Constructor with default configuration values
    AIModelConfiguration() :
        maxModelSizeBytes(512 * 1024 * 1024),                           // 512MB default limit
        analysisIntervalSeconds(30),                                    // 30 second default interval
        dataRetentionDays(21.0f),                                       // 21 complete 24-hour periods maximum
        enableAdvancedPrediction(true),
        enableCrossSessionLearning(true),
        learningRate(0.1f),
        maxPlayerHistoryEntries(1000),
        enableRealTimeAnalysis(true)
    {
    }
};

//==============================================================================
// Main GamingAI Class Declaration
//==============================================================================
// CPGE-AI-LISTENER uses typed routes, never executable addresses or arbitrary code.
// Snapshots and replies are value types so game threads never own worker data.
enum class AIGameEnd : uint8_t { Reset, GameOver, Complete, Quit, Abort, SceneChange };
#ifdef None
#pragma push_macro("None")
#undef None
#define CPGE_NONE_SUSPENDED
#endif
// NOTE: X11 defines None as a macro (0L). It is suspended here, before the first
// enum that uses None as an enumerator, and restored once at the end of this
// header so X11 code (e.g. glXMakeCurrent(..., None, ...)) keeps working.
enum class AIGameCommand : uint8_t { None, Pause, Resume, Restart, Aggression };
struct AIGameStrategy {
    float aggression = 0.5f, predictionSeconds = 0.0f, preferredRange = 14.0f;
    float boardCaptureRate = 0.25f, boardCentreRate = 0.5f;
    float movementX = 0.0f, movementY = 0.0f, avoidance = 0.5f;
    uint32_t sessions = 0, recentSessions = 0;
    int recentScore = 0;
    bool ready = false;
};
struct AIDemoPerformance {
    int score = 0, wave = 1, lives = -1;
    float lastProgress = 0.0f, lastLoss = -100.0f;
};
// REPLAY CONTEXT.  Everything a game adapter can observe about HOW a session was being presented, so a recorded or demo session can be shown again the same way: the game mode, the camera
// view mode and angles, the world (weather, time of day, seed) and the music (file name plus time index).  Adapters fill it from their own state; GamingAI journals changes of it with the
// session, keeps the newest per scene/source and hands it back through GetReplayContext.  Restoring it is the adapter's job (it owns the game and audio objects).
struct AIReplayContext {
    bool valid = false;
    int mode = 0, view = 0, weather = 0;
    float yaw = 0, pitch = 0, distance = 0, timeOfDay = 0, musicSeconds = 0;
    uint32_t seed = 0;
    char track[64] = {};                 // music file name, UTF-8, truncated; empty when no music was playing
};
// DEMO STALL WATCHDOG.  Value-only state for GamingAI::ObserveDemoStall.  `strikes` counts the escalations since the last real progress (score / lives / wave change or movement).
struct AIDemoWatchdog {
    float idle = 0, hold = 0, anchorX = 0, anchorY = 0, dirX = 0, dirY = 0;
    int score = -1, lives = -1, wave = -1;
    uint32_t strikes = 0;
    bool anchored = false;
};
// DEMO LOITER WATCH.  The stall watchdog above only notices an actor that has not travelled 2 units; an actor that shuffles between two goals, orbits a room, or keeps rejecting goals while
// staying inside a small area makes "movement" yet achieves nothing.  This second, wider watch (state for GamingAI::ObserveDemoLoiter) measures the same facts over a longer window.
struct AIDemoLoiter {
    float time = 0, anchorX = 0, anchorY = 0;
    int score = -1, lives = -1, wave = -1, directives = 0;
    bool anchored = false;
};
enum class AIDemoUnstick : uint8_t { None, Refresh, Probe, Reposition };      // Reposition: the last resort - put the actor on a fresh free spot (a game with no such move treats it as a Probe)
struct AIGameFrame {
    int scene = -1, player = 1, score = 0, lives = 0, wave = 1, mode = 0, floor = -1, area = -1;
    int weapon = -1, ammo = -1, hostiles = -1;
    float height = 0, health = -1, armour = -1, cursorX = 0, cursorY = 0;
    float dt = 0, x = 0, y = 0, moveX = 0, moveY = 0, aimX = 0, aimY = 0;
    uint32_t buttons = 0; uint64_t actions = 0, playback = 0;
    float danger = 0, carryMass = -1, carryCapacity = -1;
    int inventoryCount = -1;
    bool inventoryOpen = false;
    bool demo = false, playing = true, hasPosition = false, over = false, complete = false;
    AIReplayContext replay;              // presentation facts for exact playback (see AIReplayContext); valid only when the adapter filled it
};
struct AIListenerReply {
    uint64_t sequence = 0;
    bool acknowledged = false, direct = false;
    AIGameStrategy strategy;
};
// A bounded, immutable advice snapshot published by the background analyzer.
// Game adapters copy this value on their thread; no worker-owned containers or
// pointers cross the boundary.
struct AITacticalAdvice {
    uint64_t version = 0;
    float aggression = 0.5f;
    float avoidance = 0.5f;
    float predictionSeconds = 0.0f;
    float preferredRange = 14.0f;
    float confidence = 0.0f;
    bool ready = false;
};
struct AIGameFlow {
    bool hold = false, restart = false, cancel = false;
    int stage = 0;                       // 1: recent activity/startup; 2: game-over restart
    float seconds = 0;
};
struct AINavigationCandidate { float x = 0, y = 0, danger = 0; bool clear = false; };
// Value-only worker messages: no game pointers cross the thread boundary.
struct AIRecoveryPlan {
    uint64_t request = 0, session = 0, revision = 0;
    int scene = -1, player = 1;
    float startX = 0, startY = 0, x = 0, y = 0;
    bool found = false;
};
struct AIRecoveryJob {
    AIRecoveryPlan plan;
    float goalX = 0, goalY = 0;
    int count = 0;
    std::array<AINavigationCandidate, 16> candidates{};
};
// Relative body geometry, independent of rendering visibility or enemy role.
// Adapters provide legal escape endpoints in their game's movement space.
struct AIDemoContact { float x = 0, y = 0, z = 0, radius = 1; };
struct AIDemoEscapeCandidate { float x = 0, y = 0, z = 0; bool clear = false; };
struct AIDemoEscapeMemory {
    float hold = 0, x = 0, y = 0, z = 0;
    bool active = false;
};
// Game adapters supply observable collision/attack facts; avoidance policy stays in GamingAI.
struct AICombatThreat {
    float x = 0, y = 0, vx = 0, vy = 0, radius = 0;
    float impactTime = -1.0f;               // negative: moving threat; otherwise seconds until a blast
    bool boss = false;
    bool crushing = false;
};
struct AINavigationMemory {
    std::array<std::array<float, 2>, 32> visited{};
    int count = 0, next = 0, failures = 0;
    float lastX = 0, lastY = 0, stalled = 0, sampleTime = 0;
};
enum class AIInventoryOperation : uint8_t { None, Open, Use, Equip, Drop, Close };
enum class AIInventoryKind : uint8_t { Equipment, Recovery, Resource, Weapon, Ammo, Key };
struct AIInventoryItem {
    int id = -1, count = 0, quality = 0, equippedQuality = 0;
    float weight = 0, need = 0;
    AIInventoryKind kind = AIInventoryKind::Resource;
    bool usable = false, essential = false;
};
struct AIInventoryState {
    float mass = 0, capacity = 0, requiredSpace = 0;
    bool full = false, open = false, safe = false, hasWindow = true, autonomous = false;
};
// SMOOTH STEERING for grid movers (4 directions, 0..3, opposite = +2): a chosen turn-back is held, and a threat is fled until it is well behind, so the demo never shivers.
struct AITurnCommit { int dir = -1; float until = 0.0f; };
struct AIInventoryMemory { float wait = 0; bool prompted = false; };
struct AIInventoryDecision { AIInventoryOperation operation = AIInventoryOperation::None; int item = -1, amount = 1; };
struct AIGroundVehicleMemory {
    float replan = 0, targetX = 0, targetY = 0, speed = 0;
};
struct AITerrainCell { float height = 0; bool clear = false, canyon = false, bridge = false; };
enum class AIDemoGoalKind : uint8_t { Enemy, Supply, Heal, Collect, Explore };
struct AIDemoGoal {
    uint64_t id = 0;
    float x = 0, y = 0;
    AIDemoGoalKind kind = AIDemoGoalKind::Explore;
    bool visible = false, sameArea = true, available = true;
    float value = 0;                     // how much the actor NEEDS this goal, 0..1 (a medkit when hurt, ammunition when low, armour when unarmoured ...): survival pick-ups are weighed by it
    float danger = 0;                    // Master-AI threat score for enemy goals; higher means kill this first
};
// Facts supplied by a game adapter for one live hostile.  The adapter does
// not choose a target; it reports bounded combat facts and GamingAI ranks the
// danger consistently for every demo-mode game.
struct AIDemoEnemyFact {
    float distance = 0, weaponRange = 0, damage = 0, attackCooldown = 1.0f;
    float healthFraction = 1.0f, closingSpeed = 0;
    bool visible = false, sameArea = true, boss = false, objective = false;
};
// Compact, value-only combat intent shared by demo adapters.  Games provide
// observable facts; the Master AI owns the priority between completing the
// objective, taking a shot, evading danger, and using a survival pickup.
struct AIDemoCombatDecision {
    bool engage = false;
    bool evade = false;
    bool useItem = false;
    float threat = 0.0f;
};
struct AIDemoPlan {
    uint64_t goal = 0;
    std::array<uint64_t, 8> rejected{};
    std::array<float, 8> retryAt{};
    int nextRejected = 0;
    float time = 0, progressTime = 0, bestDistance = 1.0e30f;
    float lastHealth = 1, damagePressure = 0;
    uint32_t decisions = 0, recoveries = 0;
};
using AITerrainReader = AITerrainCell (*)(const void*, int);
struct AIGroundVehicleState {
    float x = 0, y = 0, targetX = 0, targetY = 0;
    float baseSpeed = 0, range = 0, radius = 0, shotCooldown = 0;
    int level = 1;
    bool tracked = false, artillery = false, visible = false;
};

// ---- VEHICLE INTELLIGENCE (Racing rivals, Street Race oncoming traffic, Street Thug traffic / police / autopilot cars).
// NAVIGATION says where a vehicle must go (waypoints, racing line, lane); INTELLIGENCE decides how it gets there through the traffic around it:
//   Observe -> Understand -> Predict -> Evaluate -> Decide -> Execute -> Reassess.
// GamingAI::PlanVehicle is a PURE function of (memory, facts, profile): the game reports facts in a road-aligned frame (lat = lateral position, RIGHT of the vehicle's travel direction is +; along = distance
// ahead of the vehicle, speed = velocity component along the vehicle's travel direction, negative when the other vehicle is oncoming) and executes the returned order through its normal vehicle
// controls and physics - the brain never moves a vehicle itself.  No allocation, no globals touched (except the optional debug switch), so it is safe to call from worker threads when each
// vehicle owns its memory and the neighbour list is an immutable snapshot.
constexpr int kAIVehicleMaxNeighbours = 16, kAIVehicleMaxCandidates = 30, kAIVehicleFailSlots = 6, kAIVehicleStages = 8;
enum class AIDriverType : uint8_t { DefensiveCivilian, ExperiencedCivilian, InexperiencedCivilian, AggressiveRacer, ProfessionalRacer, OpportunisticRacer, DefensiveRacer, RecklessRacer };
// Driver character.  All fields 0..1 except reaction (seconds) and decisionRate (tactical decisions per second).  Difficulty scales competence (reaction, awareness, experience, decision speed), never speed.
struct AIDriverProfile {
    float aggression = 0.5f, patience = 0.5f, reaction = 0.35f, riskTolerance = 0.4f, overtakeConfidence = 0.5f, defensive = 0.5f;
    float brakingConfidence = 0.8f, awareness = 0.7f, experience = 0.7f, decisionRate = 12.0f, recovery = 0.6f;
};
enum class AIManoeuvre : uint8_t { Cruise, Follow, Brake, EmergencyBrake, LaneShift, Overtake, Yield, Wait, Reverse, Recover };
enum class AIOvertakePhase : uint8_t { None, Opportunity, Preparation, Commitment, Execution, Return, Complete };
enum class AIVehicleReject : uint8_t { None, Collision, Physics, Boundary, Oncoming, Reserved, Count };
// The physical capabilities the manoeuvres are judged against (real values from the vehicle's own physics model).
struct AIVehicleBody {
    float length = 4.5f, width = 1.8f;
    float accel = 5.0f, brake = 9.0f;         // m/s^2 actually available (brake already includes tyre grip and surface)
    float latRate = 4.0f;                     // fastest realistic sideways slide at the current speed (m/s)
    float grip = 1.0f, damage = 0.0f;         // tyre grip coefficient, 0..1 damage (a damaged car brakes worse)
};
struct AIVehicleNeighbour {
    float along = 0, lat = 0, latVel = 0, speed = 0, length = 4.5f, width = 1.8f;   // along: centre-to-centre, + ahead / - behind
    int id = -1;
    bool oncoming = false, stationary = false, stuck = false;
    bool claimed = false; float claimLat = 0;                                         // the lateral position it has RESERVED (its committed manoeuvre target)
    float priority = 0;                                                               // deadlock priority (waiting time + id tie-break), higher goes first
};
struct AIVehicleFacts {
    int id = 0; float time = 0, dt = 0.016f;
    AIVehicleBody body;
    float lat = 0, latVel = 0, speed = 0;
    float minLat = -6, maxLat = 6;            // physical corridor for the vehicle CENTRE (road edge / barrier minus half width)
    float legalMinLat = -6, legalMaxLat = 6;  // corridor the vehicle normally keeps to; beyond it is the OPPOSING side
    float desiredLat = 0, desiredSpeed = 20;  // what the navigation / racing line wants right now
    float cornerK = 0;                        // 0..1 how tight the road ahead is: limits lateral deviation
    float rearClear = 0;                      // free metres behind (for reversing)
    float facingError = 0;                    // radians the vehicle points away from its travel direction
    float lod = 0;                            // 0 important / near the player .. 1 distant: lowers the decision rate
    bool racing = false, allowOpposing = false, mayReverse = true, grace = false;     // grace: a standing start / launch, where the field is meant to be packed
    bool inContact = false, legitimateStop = false;                                   // touching another vehicle now; stopped on purpose (red light, bus stop)
    const AIVehicleNeighbour* neighbours = nullptr; int count = 0;
};
// THE RACE LANE PICKER (Racing and Victoria Racing master AI).  Everything solid on the road ahead - rivals, traffic, parked wrecks, police, road blocks, a train - is one obstacle; the
// planner tries lanes across the whole road and takes the one that runs clear the longest.  Road frame: along = metres ahead (centre to centre), lat = metres right of the centre line.
struct AIRaceObstacle { float along = 0, lat = 0, speed = 0, latVel = 0, halfW = 1.0f, halfL = 2.3f; };      // speed along the road: negative = oncoming, 0 = standing
struct AIRaceLaneFacts {
    float lat = 0, speed = 0, desiredLat = 0, previousLat = 0;
    float minLat = -6, maxLat = 6, keepMaxLat = 6;          // the drivable road, and the right-hand limit normally kept to (beyond it: the oncoming side)
    float halfW = 1.0f, halfL = 2.3f, brake = 10.0f, latRate = 4.0f;
    const AIRaceObstacle* obstacle = nullptr; int count = 0;
};
struct AIRaceLaneOrder { float lat = 0, maxSpeed = 1.0e9f, clear = 0, timeToHit = 1.0e9f; bool passing = false, nitro = false; };

struct AIVehicleDebug {
    float ttc = 1.0e9f, bestScore = 0, confidence = 0;
    uint8_t candidates = 0, viable = 0; uint16_t rejected[static_cast<int>(AIVehicleReject::Count)] = {};
    uint32_t evaluations = 0, emergencies = 0, recoveries = 0;                      // full tactical evaluations run, emergency events, completed recoveries (processing-cost accounting)
};
struct AIVehicleOrder {
    float targetLat = 0, targetSpeed = 0;     // lateral position to steer for and the speed to hold (negative while reversing)
    AIManoeuvre manoeuvre = AIManoeuvre::Cruise; AIOvertakePhase overtake = AIOvertakePhase::None;
    uint8_t stage = 0;                        // 0 free .. 8 (progressive recovery stage)
    bool reverse = false, emergency = false, yield = false, replan = false, resetAllowed = false;
    float confidence = 1.0f, ttc = 1.0e9f;
};
struct AIVehicleMemory {
    bool started = false, emergency = false, forceThink = false;
    float thinkT = 0, commitT = 0, cooldownT = 0, targetLat = 0, targetSpeed = 0, outLat = 0, outSpeed = 0;
    AIManoeuvre manoeuvre = AIManoeuvre::Cruise; AIOvertakePhase overtake = AIOvertakePhase::None; int overtakeLead = -1;
    uint8_t stage = 0; float stuckT = 0, movingT = 0, reverseT = 0, reverseCool = 0, reverseSide = 1.0f, yieldT = 0, lastDir = 0, flipT = 0; int flips = 0, reversals = 0;
    float failLat[kAIVehicleFailSlots] = {}, failUntil[kAIVehicleFailSlots] = {}; int failNext = 0;
    float winLat = 0, winUntil = 0, logT = 0;
    float confidence = 1.0f; bool resetAllowed = false, replan = false, yieldNow = false;
    AIVehicleDebug dbg;
};
struct AIVehicleDeadlockEntry { int id = 0; float waited = 0, escapeSpace = 0, rightOfWay = 0, urgency = 0; bool canReverse = false; };
struct AIVehicleScenarioResult { const wchar_t* name = L""; bool passed = false; int collisions = 0; float resolveTime = 0, minGap = 0; uint32_t evaluations = 0, failedManoeuvres = 0; };

enum class AIBoardGoal : uint8_t { Develop, KingSafety, Initiative, Endgame };
struct AIBoardPlan {
    uint64_t request = 0, position = 0;
    int scene = 33, iq = 100, moveNumber = 1, purpose = 0;
    AIBoardGoal goal = AIBoardGoal::Develop;
    bool acknowledged = false, demo = false;
    float humanCaptureRate = 0.25f, humanCentreRate = 0.5f;   // what the history has LEARNED about the human's habits (how often they capture / play toward the centre); Go's policy reads them
};
struct AIBoardCandidate {
    int from = -1, to = -1, promotion = 0, piece = 0, captured = 0;
    uint32_t flags = 0;                 // 1 capture, 2 check, 4 promotion, 8 castle
    float centre = 0;
    bool development = false;
};
// ---- GO (Ctrl+Alt+F6).  The game reports rule FACTS about one candidate stone (what it captures, how many liberties it leaves, whether it rescues or endangers a group, whether it
// fills an own eye, where it sits); GamingAI owns the POLICY that turns the facts into a priority (ScoreGoMove) and decides when to pass (ShouldPassGo).  The game's Monte-Carlo
// tree search uses the priority as its prior, so the strategy, the learned human profile and the opponent's character all act through this one class. ----
constexpr int kBoardSceneGo = 39;                       // the scene id of Go (the chess scenes are 33..35)
struct AIGoStyle { int aggr = 50, posi = 50, tact = 50, endg = 50, risk = 50; };      // the opponent's character (the same five numbers as the chess roster)
struct AIGoMoveFacts {
    int   point = -1, size = 19;                        // board index (y * size + x), board size
    int   captured = 0;                                 // enemy stones this move captures
    int   libertiesAfter = 0;                           // liberties of the placed stone's group afterwards
    int   ownSaved = 0;                                 // own stones of a group in atari that this move rescues
    int   enemyAtari = 0;                               // enemy stones this move leaves in atari
    int   connects = 0;                                 // own groups it touches
    int   lineFromEdge = 1;                             // 1 = edge line, 2 = second line, 3 = third ...
    int   nearOwn = 0, nearEnemy = 0, emptyAround = 0;  // stones / empty points within two cells
    float centre = 0.0f;                                // 0 at the corner .. 1 at the middle
    bool  starPoint = false, fillsOwnEye = false, selfAtari = false, koTake = false, isPass = false;
};
// ---- HEARTS / RICKETY KATE (Ctrl+Alt+F7).  The game owns the rules (dealing, legal plays, tricks, scoring); GamingAI owns the POLICY: which legal card an opponent plays (ChooseHeartsCard) and
// which three cards it passes (ChooseHeartsPass).  Cards are ids 0..51 = suit * 13 + rank (suits: 0 clubs, 1 diamonds, 2 spades, 3 hearts; rank 0 = two .. 12 = ace).  Every heart is one
// point and the queen of spades (Rickety Kate, id 36) is thirteen.  Difficulty 0 EASY .. 3 EXPERT: weaker levels add noise and ignore which cards are gone, EXPERT counts cards. ----
constexpr int kHeartsScene = 40;                        // the scene id of Hearts
constexpr int kHeartsQueenSpades = 36;                  // Rickety Kate
constexpr int kHeartsJackHearts  = 48;                  // Jack of Hearts (3 * 13 + 9): worth 5 points instead of 1, so a hand holds 12 + 5 + 13 = 30
struct AIHeartsFacts {
    int      hand[18] = {};                             // the cards held (ids)
    int      handN = 0;
    uint32_t legalMask = 0;                             // bit i = hand[i] may be played now (the game's rules; never empty)
    int      trick[6] = {};                             // the cards already on the table this trick, in play order
    int      trickN = 0;
    int      playersLeft = 0;                           // players still to act after this one in the trick
    int      ledSuit = -1;                              // -1 when this player leads
    int      pointsOnTable = 0;                         // penalty points already in the trick
    int      myScore = 0, bestOpponentScore = 0;        // running game scores (101 eliminates)
    uint64_t playedMask = 0;                            // bit c = card c was already played this hand (card counting for the stronger levels)
    bool     heartsBroken = false, firstTrick = false;
    int      difficulty = 1;                            // 0 EASY, 1 NORMAL, 2 HARD, 3 EXPERT
    float    noise = 0.0f;                              // a random number 0..1 from the caller (keeps the policy deterministic and allocation free)
};
struct AIHeartsPassFacts {
    int hand[18] = {};
    int handN = 0, difficulty = 1, myScore = 0;
    float noise[18] = {};                               // one random number 0..1 per card, from the caller
};
// ---- BACKGAMMON (Ctrl+Alt+F8).  The game owns the rules (dice, legal steps, the must-play-both-dice rule, hitting, the bar, bearing off, gammons); GamingAI owns the POLICY: which of the
// legal whole-turn plays a computer player makes (ChooseBackgammonTurn) and which single step the hint suggests.  The game lists every distinct position a legal turn can end in and the
// policy scores each resulting position (race, hits, blots, made points, primes, the bar).  Positions use the board's absolute numbering: pt[1..24] > 0 = White checkers (they move 24 -> 1 and
// bear off past 1), < 0 = Black checkers (they move 1 -> 24 and bear off past 24).  Difficulty 0 EASY .. 3 EXPERT: weaker levels add noise and ignore exposed blots. ----
constexpr int kBackgammonScene = 41;                    // the scene id of Backgammon
struct AIBgPosition {
    int8_t pt[26] = {};                                 // index 1..24 used: +n = n White checkers, -n = n Black checkers
    int8_t bar[2] = {};                                 // checkers on the bar: [0] White, [1] Black
    int8_t off[2] = {};                                 // checkers borne off: [0] White, [1] Black
};
struct AIBackgammonFacts {
    const AIBgPosition* cand = nullptr;                 // the positions the legal plays lead to (the game's rules; never empty when called)
    int      candN = 0;
    int      side = 0;                                  // who is choosing: 0 White, 1 Black
    int      difficulty = 1;                            // 0 EASY, 1 NORMAL, 2 HARD, 3 EXPERT
    float    noise = 0.0f;                              // a random number 0..1 from the caller (keeps the policy deterministic and allocation free)
};
struct AIBoardStatus {
    AIBoardPlan plan;
    AIBoardCandidate move;
    uint64_t resultingPosition = 0, observedPosition = 0;
    int score = 0, depth = 0;
    bool ready = false, accepted = false, human = false, applied = false;
};

// ---- DOMINION (RTS) MASTER AI STRATEGY.  The game owns the rules (buildings, units, costs, fog); GamingAI owns the POLICY: which building the enemy commander builds next, when it
// invests in its CITY (economy: extractors, refineries, supply depots, city halls), its ARSENAL (army production: barracks, factories, airfields, academies, armory ...) or its DEFENCES, and
// WHEN it attacks the player.  PlanRtsStrategy is a PURE function of the facts: the game reports counts and power figures about once a second and carries out the plan.
// The ids mirror the game's building enum (main.cpp static_asserts the count and the new entries).
enum AIRtsB : int { kAiRtsFortress = 0, kAiRtsExtractor, kAiRtsBarracks, kAiRtsFactory, kAiRtsAirfield, kAiRtsTurret, kAiRtsRepair, kAiRtsRefinery, kAiRtsSensor, kAiRtsAABattery, kAiRtsBunker,
                    kAiRtsMissile, kAiRtsHospital, kAiRtsHelipad, kAiRtsHangar, kAiRtsTech, kAiRtsWall, kAiRtsDepot, kAiRtsAcademy, kAiRtsArmory, kAiRtsWatch, kAiRtsCityHall,
                    kAiRtsPower, kAiRtsDroneHub, kAiRtsShield, kAiRtsSiegeWorks,
                    kAiRtsSilo, kAiRtsPillbox, kAiRtsHowitzer, kAiRtsSam, kAiRtsTesla, kAiRtsLaser, kAiRtsSpecOps, kAiRtsMechBay, kAiRtsAirbase, kAiRtsTrade, kAiRtsFoundry, kAiRtsFusion, kAiRtsBCount };
struct AIRtsFacts {
    int   level = 1, difficulty = 1, style = 1;             // difficulty 0 easy .. 3 brutal; style 0 BUILDER (economy + defence), 1 BALANCED, 2 RUSHER (army + early strikes)
    int   have[kAiRtsBCount] = {}, building[kAiRtsBCount] = {};      // finished / under construction, per building kind
    bool  unlocked[kAiRtsBCount] = {}, affordable[kAiRtsBCount] = {}, blocked[kAiRtsBCount] = {};   // prerequisite stands / the stockpile pays for it / no site could be found a moment ago
    int   freeMines = 0;                                    // mining spots still free near the base (caps the extractor target)
    int   unitsTotal = 0, unitCap = 80, armyUnits = 0;
    float armyPower = 0.0f;                                 // the combined strength of the fighting units
    float enemyPower = 0.0f;                                // what the AI believes the player fields (seen units, remembered, with a floor that grows with the level)
    float enemyDefensePower = 0.0f;                          // remembered strength of visible defences around the player's fortress
    float enemyAirShare = 0.0f;                             // 0..1: how much of that is aircraft
    float gold = 0.0f, copper = 0.0f, silver = 0.0f;
    float sinceAttack = 0.0f;                               // seconds since the last wave left
    float enemyFortHp = 1.0f, ownFortHp = 1.0f;             // fortress health fractions (0..1)
    bool  underThreat = false;                              // player units are near the AI base
    float time = 0.0f;                                      // seconds this level has run (strategic weapons are held back early on)
    bool  playerFound = false;                              // the commander has located the player's base (no wave marches before that)
    int   wavesSent = 0;                                    // attack waves already launched this level
    bool  siloNeedsWarhead = false;                         // a finished NUCLEAR SILO stands empty and idle
};
struct AIRtsPlan {
    int   build = -1;                                       // the building kind to start now (-1 = nothing: saving up, busy or nothing is needed)
    int   focus = 0;                                        // 0 city, 1 arsenal, 2 defences (what the commander is investing in)
    bool  saving = false;                                   // the wanted building is not affordable yet: wait rather than spend on something else
    bool  attack = false;                                   // launch a wave now
    float attackFraction = 1.0f;                            // share of the army that goes (the rest stays home)
    bool  recall = false;                                   // pull idle units back to defend
    float antiAir = 0.15f;                                  // 0..1: how much of the next production should be anti-aircraft
    bool  reserve = false;                                  // saving for the nuclear programme: most producers should hold back so the stockpile can grow
    int   wantScouts = 1;                                   // scouts that should be out (several while the player is still hidden)
    bool  press = false;                                    // survivors of earlier waves keep driving at the player's keep instead of standing idle
};
// DOMINION RECONNAISSANCE.  The map is cut into 8 x 8 sectors; the core picks which one a scout should search next.
struct AIRtsScoutFacts {
    float homeX = 0.0f, homeZ = 0.0f, mapSize = 128.0f;     // the commander's keep, and the square map's edge length in tiles
    float unitX = 0.0f, unitZ = 0.0f;                       // the scout asking
    uint64_t searched = 0, claimed = 0;                     // sectors already looked at / being searched by another scout
};
// DOMINION NUCLEAR STRIKE.  The game lists what a warhead could hit: the enemy's assets with a POSITIVE value, the commander's own with a NEGATIVE one.  PlanRtsNuke (pure, allocation-free) picks
// the centre that destroys the most net value, and says whether to fire now.  Fixed capacity: the game stops adding entries when the list is full.
constexpr int kAiRtsNukeMax = 160;
struct AIRtsNukeMark { float x = 0.0f, z = 0.0f, value = 0.0f; };
struct AIRtsNukeFacts {
    int level = 1, difficulty = 1, count = 0;
    float time = 0.0f, radius = 10.0f;                      // seconds this level has run; the warhead's blast radius in tiles
    AIRtsNukeMark mark[kAiRtsNukeMax];
};
struct AIRtsNukePlan { bool launch = false; float x = 0.0f, z = 0.0f, score = 0.0f; };
struct AIRtsProductionFacts {
    int producer = -1;                                      // AIRtsB id of the completed building asking what to train
    int wantScouts = 1;
    int workers = 0, armyUnits = 0, scouts = 0;
    bool hasTech = false, hasPower = false;
    float antiAir = 0.15f, enemyDefensePower = 0.0f, rollA = 0.0f, rollB = 0.0f; // visible base defences inform siege production; supplied rolls keep the policy pure
};
// ---- STREET THUG POLICE (Ctrl+Alt+F4).  The game reports FACTS (what the thug did, where the thug and each unit are); GamingAI owns the policy: how much heat a crime earns, how many
// units answer, what each unit is ordered to do, and how the department LEARNS the thug's habits (the way he runs, how fast, how often he got away) so later pursuits cut him off. ----
enum class AICrime : uint8_t { Shot, Assault, Kill, CarTheft, HitRun, CopHit, CopKill, BreakIn, Robbery, Alarm, Explosion };
enum class AIPoliceRole : uint8_t { Pursue, Intercept, Block, Flank, Ram, Surround, Search, Hold };
struct AIPoliceFacts {
    float px = 0, py = 0, pvx = 0, pvy = 0, speed = 0;      // the thug (ground plane) and his speed
    bool inVehicle = false, visible = false, inBuilding = false;
    int wanted = 0, level = 1;
    float aggression = 1.0f;                                  // the player's police-aggression setting (0.6 - 1.5)
    float sinceSeen = 0, lastX = 0, lastY = 0;                // seconds since a unit last saw him and where
    float alarmAge = 0;
};
struct AIPoliceUnit { float x = 0, y = 0, vx = 0, vy = 0; bool car = true; int slot = 0, squad = 1; };
struct AIPoliceOrder { AIPoliceRole role = AIPoliceRole::Pursue; float targetX = 0, targetY = 0, speedScale = 1.0f, reaction = 0.5f; bool ram = false, shoot = false; };
struct AIPoliceMemory {                                     // what the department has learned in this session
    float headX = 0, headY = 1, avgSpeed = 0, cunning = 0;  // the thug's smoothed escape heading, his usual speed, how sharp the force has become (0 - 1)
    int losses = 0, encounters = 0;
};

// A DRIVER'S RECOVERY MEMORY: when a car is wedged it can try one of three manoeuvres - 0 BACK UP straight first, 1 swing forward with the wheel hard over, 2 back up with the wheel hard over.
// Each attempt is scored (did the car get rolling again?) and the running value of each manoeuvre is learned, so the drivers settle on what works (backing up first is the prior).
// THE MASTER AI'S PROBLEM SOLVER.  A bot that is commanding a move but whose actor is not getting anywhere (a wall, a prop, a corner, a crowd) has a PROBLEM; this works out a SOLUTION instead of pressing
// on: it watches the progress of the actor, and when it has stalled for a second it tries one of four fixes - sidestep left, sidestep right, back off, or a detour toward a point off to one side - for
// about 0.9 s, then judges whether the actor got free.  The success rate of each fix is LEARNED (a running value per fix, epsilon-greedy, shared by every game), and after six failed attempts in a
// row the problem is declared unsolvable (`abandon`: the caller should drop that goal and plan another) with a cool-down before it starts again.
enum class AIFix : uint8_t { Direct = 0, SideLeft, SideRight, BackOff, Detour };
// THE GOAL SOLVER (one level above the movement solver): a bot that is working through a task but whose PROGRESS SIGNATURE has stopped changing (completed items, distance records, sustained lock work ...) has
// a problem with the TASK itself.  After eight seconds of nothing it picks a different STRATEGY - re-plan the route, EXPLORE somewhere new, take a VEHICLE, FIGHT whatever is in the way, or RECOVER
// (heal / lie low) - and holds it for ten seconds.  If the signature moves, that strategy is credited, otherwise it is blamed and a different one is tried next (never the same one twice running).  The
// value of each strategy is learned (running average, epsilon-greedy) and shared by every game that uses it.
enum class AIGoalFix : uint8_t { None = 0, Reroute, Explore, Vehicle, Fight, Recover };
struct AIGoalMemory { float value[5] = { 0.60f, 0.50f, 0.50f, 0.50f, 0.40f }; int tries[5] = { 0, 0, 0, 0, 0 }, wins[5] = { 0, 0, 0, 0, 0 }; };
struct AIGoalWatch { long sig = -1; float stallT = 0, fixT = 0; AIGoalFix fix = AIGoalFix::None; int lastFix = -1, fails = 0; bool fresh = false; };
// Progress is a high-water mark: pacing, losing cash and restarting an interaction
// must not reward a recovery. Reset this transient state when the mission changes.
struct AIMissionProgress {
    long signature = 0;
    int completed = -1;
    float bestDistance = 1.0e9f, bestWork = 0;
};
struct AIMissionNavigation {
    AINavigationMemory trail;
    std::array<float, 16> value{};
    float sampleT = 0, startX = 0, startY = 0, holdT = 0;
    int action = -1;
};
struct AIStreetAvoidanceMemory { float side = 0, clearTime = 0; };
// STREET THUG - THE LOOP GUARD (attract mode).  Whatever the cause (goals that flip, an unreachable target, a wedge, an in-and-out-of-doors cycle), a bot that stays in one small area
// without achieving anything must be got out of it.  The game reports where he is and what counts as progress; GuardStreetLoop decides when he is looping and escalates: break out to a
// far place and leave the job alone for a while, then (in a car) get out, and as the last resort move him somewhere else.  Fixed memory, no allocation.
struct AIStreetLoopFacts {
    float x = 0, z = 0, dt = 0;
    uint32_t area = 0;                          // changes when he goes in / out of a building, floor or car
    long progress = 0;                          // changes only when something was achieved (job step, score step)
    bool indoors = false, inCar = false;
    bool working = false;                       // holding on an item or shooting: standing still is expected
    bool arrived = false;                       // reached the break-out destination
};
struct AIStreetLoopMemory {
    static constexpr int Samples = 96;          // one position a second
    std::array<float, Samples> x{}, z{};
    std::array<uint8_t, Samples> busy{};
    std::array<float, 6> changeAt{};            // when the last area changes happened
    int count = 0, next = 0, changeNext = 0, changes = 0, strikes = 0;
    float clock = 0, sampleT = 0, breakT = 0, shelveT = 0, calmT = 0, centreX = 0, centreZ = 0;
    uint32_t area = 0;
    long progress = 0;
    bool primed = false;
};
struct AIStreetLoopOrder {
    bool breakOut = false;                      // head for a far destination, ignoring the job and other detours
    bool fresh = false;                         // a new break-out starts this frame: choose a new destination
    bool shelve = false;                        // leave the current job target alone for now
    bool leaveCar = false;                      // the car is part of the problem: stop and get out
    bool relocate = false;                      // last resort: put him somewhere else (or out of the building)
    int strikes = 0;
    float centreX = 0, centreZ = 0;             // the middle of the loop being escaped
};
// STREET THUG - FINISH WHAT YOU START (attract mode, indoors).  Once he is working on an item he stays on it until it is done, and once he has begun an objective in a building he
// neither wanders off to other things nor leaves until it is complete.  Both lapse only if the work stops making progress, so an impossible task cannot trap him.
struct AIStreetWorkFacts {
    float dt = 0;
    bool inBuilding = false;
    bool objectiveHere = false;                 // an unfinished objective that is done in this building
    int objective = -1, have = 0;               // which one, and how much of it is done
    float work = 0;                             // seconds of work on the current item
    bool atItem = false;                        // something workable is within reach
};
struct AIStreetWorkMemory { int objective = -1, have = 0; float work = 0, itemIdle = 0, idle = 0; bool started = false; };
struct AIStreetWorkOrder {
    bool holdItem = false;                      // stand and keep working (shoot back if need be, but do not move)
    bool finishHere = false;                    // stay on this objective: no detours, no leaving
};
// May a car leave junction (ix, iz) towards direction exit (0 +x, 1 +z, 2 -x, 3 -z)?  Supplied by the game for SelectStreetRouteExit.
using AIStreetExitTest = bool (*)(const void* context, int ix, int iz, int exit);
// STREET THUG - DELIVERY WATCHDOG: the best distance to the garage so far and how long since it improved.
struct AIStreetDeliveryMemory { float best = 1.0e9f, idle = 0; int rescues = 0; };
// Is the straight walk from the actor to (x, z) clear?  Supplied by the game for SelectStreetPathPoint.
using AIStreetSegmentTest = bool (*)(const void* context, float x, float z);
struct AIStreetShop { int building = -1; float x = 0, z = 0; };
struct AIStreetSupplyMemory { int target = -1; float nextVisit = 12, since = 0; bool serviced = false; };
struct AIStreetSupplyFacts {
    float x = 0, z = 0, time = 0;
    int cash = 0, upgrade = -1, upgradeCost = 0, ammoWeapon = -1, ammo = 0, pack = 1;
    bool insideShop = false, threatened = false, delivery = false, needsGun = false;
};
struct AIStreetSupplyOrder { int building = -1, buyWeapon = -1, buyAmmo = -1; bool leave = false; };
// SAFEHOUSE VISITS (Street Thug): the facts the policy needs - how hurt the thug is, his armour, whether his current gun is short of ammunition, his cash, the police situation and the distance
// (metres) to the nearest safehouse.  The order says whether to walk to it now (goTo) and whether to use it this instant (useNow).
struct AIStreetSafehouseFacts {
    float hpFrac = 1.0f, armor = 0.0f, distance = 1.0e9f, policeSeeT = 0.0f;
    int cash = 0, wanted = 0;
    bool hunted = false, inVehicle = false, recovering = false, ammoLow = false;
};
struct AIStreetSafehouseOrder { bool goTo = false, useNow = false; };
// SAFEHOUSE VISIT MEMORY (Street Thug).  The plain policy above says WHEN a safehouse would help; this layer makes sure a visit can never become a loop.  It learns from every visit:
//  * a visit is only wanted when the $200 is in hand (the old style "heal below x %" rule ignored the cash, so a broke thug walked round the safehouse pressing use for ever);
//  * every USE is checked on the following frames (the $200 must really leave the purse): a use that did nothing counts as a failure and locks safehouse visits out for longer each time
//    (25 s, 50 s, 75 s ... up to 3 minutes); a use that worked clears the failures and locks the next ordinary visit out for 20 s (a critical thug may still go);
//  * standing near the safehouse for 12 s without a successful use is also a failure (blocked pad, wrong spot) and locks it out the same way.
struct AIStreetSafehouseMemory
{
    float lockT = 0.0f;                // seconds until an ordinary visit is allowed again
    float useCool = 0.0f;              // seconds until the next use may be pressed
    float checkT = 0.0f;               // > 0: a use was pressed; waiting to see the cash leave
    float nearT = 0.0f;                // seconds spent within reach of the safehouse without success
    int   cashAtUse = 0, fails = 0, visits = 0;
};
struct AIStreetSafehouseVisitOrder { bool goTo = false, use = false; };
// CAR EGRESS (Street Thug).  When must the thug stop driving and get out?  (1) STUCK: the car has hardly moved for 9 s while it is meant to be travelling (2.5 s when it is off the road: the
// lane logic cannot free a car that is in a park); (2) OFF THE ROAD: the car has been on grass / paths / plazas for 2 s - it must not drive through parks; (3) FIGHT: an attacker is within
// 24 m and shooting at him (or his kill objective is in reach) and he is not being hunted by the police or delivering a stolen car.  The order is: brake, then get out.  After a stuck / off-road
// exit the car is BANNED as a goal for 30 s so he does not walk straight back into it.  A marked car (steal / deliver job) is never abandoned here - the delivery rescue owns it.
struct AIStreetCarEgressMemory { float slowT = 0.0f, offT = 0.0f, fightT = 0.0f, banT = 0.0f; int banCar = -1; };
struct AIStreetCarEgressFacts
{
    float dt = 0.0f, speed = 0.0f, hostileDist = 1.0e9f;
    int car = -1;
    bool inVehicle = false, travelling = false, offRoad = false, markedCar = false, hunted = false, hostileShooting = false, fightObjective = false;
};
struct AIStreetCarEgressOrder { bool brake = false, exit = false; int reason = 0; };     // reason: 1 stuck, 2 off the road, 3 fight
// GANG vs POLICE (Street Thug, outdoors): a gang member whom a policeman can see runs from him, breaks the line of sight by getting behind cover, and then keeps still for a while; the police,
// in turn, chase a gang member they can see.  The game supplies the sightlines (is a cop looking at him, which candidate spots are hidden from that cop); the policy lives here.
struct AIStreetGangFacts {
    bool copSees = false;                       // a policeman has a clear line to him
    float copDist = 1.0e9f, awayX = 0.0f, awayZ = 0.0f;       // distance to that cop and the unit direction AWAY from him
    float selfX = 0.0f, selfZ = 0.0f, hideX = 0.0f, hideZ = 0.0f, holdT = 0.0f, dt = 0.0f;
    bool hasHide = false;                       // a hiding spot has been chosen (hideX, hideZ)
};
enum class AIStreetGangAct : uint8_t { None, Flee, Hold };
// THE MASTER AI'S PRIORITIES ON THE STREET (Street Thug): 1 = the current task (the job objective, including its car / escape steps), 2 = the police (avoid them) and the safehouse, 3 = everything
// else (shopping, then free-roam wandering).  PlanStreetPriority picks which of these the bot heads for this frame.
enum class AIStreetGoal : uint8_t { Objective, Safehouse, Evade, Shopping, Wander };
struct AIStreetPriorityFacts {
    bool haveObjective = false;            // the live objective has somewhere to go (a car, a job door, the escape point)
    bool hunted = false, safehouseWanted = false, shoppingWanted = false, vehicleAvailable = false;
    float hpFrac = 1.0f, safehouseDist = 1.0e9f; int cash = 0;
};
// THE MASTER AI'S STREET TACTICS (Street Thug, on foot): against guards, gang members and police the thug does not just walk through fire.  He weighs the fight (can he kill them before they kill
// him?), then EVADES to ground none of them can see, or REPOSITIONS to a spot that sees one target from a good range while the others cannot see it, and ATTACKS from there.  The game supplies
// facts (the hostiles, line-of-sight flags, candidate spots with their exposure); every decision and the commitment timers live in GamingAI.
enum class AIStreetTacticMode : uint8_t { None, Evade, Reposition, Attack };
struct AIStreetTacticThreat { int id = -1; float x = 0, z = 0, range = 8, dps = 5, hp = 50; bool sees = false, los = false, cop = false, boss = false; };       // los: a clear shot line between him and the thug
struct AIStreetTacticFacts { float x = 0, z = 0, hp = 100, maxHp = 100, weaponRange = 8, weaponDps = 10, dt = 0; bool hasAmmo = true, melee = false; };
struct AIStreetTacticSpot { float x = 0, z = 0; bool clear = false, seesTarget = false; int exposure = 0; };       // exposure: how many hostiles have a line to this spot
struct AIStreetTacticMemory { AIStreetTacticMode mode = AIStreetTacticMode::None; int targetId = -1; float modeT = 0, spotT = 0, spotX = 0, spotZ = 0; bool haveSpot = false; };
struct AIStreetTacticOrder { AIStreetTacticMode mode = AIStreetTacticMode::None; int target = -1; bool fire = false, sprint = false, wantSpots = false, haveGoal = false; float goalX = 0, goalZ = 0, centerX = 0, centerZ = 0; };
struct AIStreetGangOrder { AIStreetGangAct act = AIStreetGangAct::None; float goalX = 0, goalZ = 0, speedK = 1.0f, holdT = 0.0f; bool pickHide = false, clearHide = false; };
struct AIStreetVehicleTask
{
    bool delivery = false, markedVehicle = false, hunted = false, escapeObjective = false;
    bool inVehicle = false;
    int vehicle = -1;
    float dt = 0;
    float distance = 0, completionRadius = 8;
    float damage = 0;                           // the car's damage, 0 (new) .. 1 (wrecked): smoke starts at 0.5, fire at 0.78, then the burn eats what is left
};
// Vehicle transitions need hysteresis: without it, a recently exited nearby car can
// immediately win the next on-foot plan and cause an endless enter/exit cycle.
struct AIStreetVehicleMemory
{
    float enterLock = 0, rideHold = 0;
    int vehicle = -1;
    bool wasInVehicle = false;
};
struct AIStreetVehicleOrder
{
    bool escape = false, recoverMarked = false, stop = false, allowEnter = true, allowExit = true;
    bool abandon = false;                       // the car is too damaged to keep driving: stop and get out before it explodes
    float pace = 1.3f;
};
struct AIStreetRampFacts
{
    float directDistance = 0, policeDistance = 1.0e9f, dt = 0;
    bool hunted = false, onFreeway = false, hasTarget = false;
};
struct AIStreetRampCandidate
{
    float junctionX = 0, junctionZ = 0, groundX = 0, groundZ = 0;
    float toRamp = 0, goalDistance = 0, policeDistance = 1.0e9f;
    bool clear = false;
    bool entry = true;      // the game's rules let a ground car CLIMB this ramp (only some ramps are entrances; every ramp can be used to come down)
};
struct AIStreetRampMemory { int candidate = -1; float hold = 0; bool onFreeway = false; };
struct AIStreetRampOrder { int candidate = -1; bool useRamp = false; };
struct AIStreetEdgeFacts
{
    float x = 0, z = 0, vx = 0, vz = 0, forwardX = 0, forwardZ = 1;
    float goalX = 0, goalZ = 0, mapSize = 0, dt = 0;
    int direction = 0; bool driving = false, oppositeClear = false;
};
struct AIStreetEdgeMemory { float hold = 0, targetX = 0, targetZ = 0; int direction = 0; bool active = false; };
struct AIStreetEdgeOrder { float targetX = 0, targetZ = 0; int direction = 0; bool turnAround = false; };
// ---- THE DEMO THUG'S PLAYING STYLES (Street Thug attract mode) - the same learning as Vault Runner's runner (AIVaultMemory): the adapter keeps ONE
// AIStreetStyleMemory for the session, calls BeginStreetRun for every new city and reports what happens (LearnStreet); every rule lives in GamingAI.cpp.
//  * STYLES - a five-armed bandit (UCB1 plus a seeded 20 % exploration roll, re-chosen every city and after every lost life): BALANCED (the plain
//    policy), AGGRESSIVE (fights every hostile it sees, trusts its gun more, minds danger less), STEALTHY (counts as hunted for longer, fears the danger
//    map most, trusts its gun less), DRIVER (takes a car for any goal past 40 m), PREPARED (heals below 60 % health, minds danger a little more).  The
//    style turns the bot's existing knobs (AIStreetStyleKnobs); the strategic brain (AIStreetThugBrain) still chooses the goals.
//  * REWARD - a finished job scores the style toward 1.5; score earned and kills nudge it up; damage nudges it down; a lost life (killed or busted)
//    scores it toward 0 and swaps it at once; a loop strike scores it down and swaps it.  Learning rate 0.3: a few jobs show a preference.
//  * DANGER MAP - a 64 x 64 grid over the city: a lost life marks the spot (+1, neighbours +0.5), damage marks it lightly.  The street moves pay
//    for it (StreetMovePenalty), weighted by the style, so the thug stops walking into the same crossfire.  Cleared for a new city.
//  * SEED - a fresh seed every city adds a small tie-break to the moves, so no two demos walk the same line.
constexpr int kAiStreetStyles = 5, kAiStreetDangerGrid = 64;
enum AIStreetStyle : uint8_t { kAiStreetBalanced = 0, kAiStreetAggressive, kAiStreetStealthy, kAiStreetDriver, kAiStreetPrepared };
enum AIStreetEvent : uint8_t { kAiStreetEvJobDone = 0, kAiStreetEvScore, kAiStreetEvHurt, kAiStreetEvLifeLost, kAiStreetEvStuck };
struct AIStreetStyleMemory {
    float    value[kAiStreetStyles] = { 0.60f, 0.55f, 0.55f, 0.50f, 0.50f };   // the learned worth of each style (0.05 .. 1.5)
    int      tries[kAiStreetStyles] = {};
    int      style = kAiStreetBalanced, runs = 0;
    uint32_t seed = 1u;
    float    cell = 16.0f;                                                      // world units per danger cell (the city's size / 64)
    float    danger[kAiStreetDangerGrid * kAiStreetDangerGrid] = {};           // where it was hurt, killed or busted in this city
};
struct AIStreetStyleKnobs {
    bool  fightOnSight = false;      // engage any hostile in view, not only a kill objective or someone already shooting
    float dpsScale = 1.0f;           // how much it trusts its own firepower in the tactics (more = stands and fights more)
    float carDistance = 100.0f;      // a goal further than this (m) on foot: take a car
    float huntSeeT = 6.0f;           // seconds since the police last saw it that still count as being hunted
    float dangerWeight = 1.0f;       // how much the danger map weighs on its moves
    float healBelow = 0.0f;          // heal at the safehouse below this health fraction (0 = the plain policy decides)
};
struct AIProblemMemory { float value[4] = { 0.55f, 0.55f, 0.65f, 0.60f }; int tries[4] = { 0, 0, 0, 0 }, wins[4] = { 0, 0, 0, 0 }; };
struct AIStall { bool init = false; float ax = 0, ay = 0, aT = 0, stallT = 0, fixT = 0, sx = 0, sy = 0, dx = 0, dy = 0, cooldown = 0; AIFix fix = AIFix::Direct; int attempts = 0; };
struct AIMoveAdvice { bool override = false, abandon = false; float mx = 0, my = 0; AIFix fix = AIFix::Direct; };
struct AIUnstickMemory { float value[3] = { 0.70f, 0.40f, 0.55f }; int tries[3] = { 0, 0, 0 }, wins[3] = { 0, 0, 0 }; };

// ================================================================================================
//  SPACE DOGFIGHT POLICY (System Explorer).  Value-only: the game adapter measures the target in the pilot's LOCAL frame (x right, y up, z forward) and executes the returned stick orders.
//  The state machine is modelled on the pilot blocks of Freelancer's MISSIONS/pilots_population.ini:
//    BUZZ (BuzzHeadToward: close at 0.8 throttle sliding left / right) -> PASSBY (BuzzPassBy: break away 90 deg) -> TRAIL (get on the tail, lock cone 30 deg) -> STRAFE (attack run, then run away)
//    EVADE_DODGE (slide / corkscrew when targeted), EVADE_BREAK (hard break after heavy damage), ENGINE_KILL (face the target to disable its engine), plus guns in bursts with an accuracy cone,
//    missiles (interval / range / cone) and mines when the target is on the pilot's tail.  Skill tiers 0 easy .. 3 ace use the INI's accuracy cones (15 -> 6 deg) and burst gaps.
// ================================================================================================
enum class AIDogState : uint8_t { Buzz = 0, PassBy, Trail, Strafe, Dodge, Break, EngineKill, Flee };
struct AIDogfightMemory {
    AIDogState state = AIDogState::Buzz;
    float stateT = 0, dodgeT = 0, dodgeSide = 1, dodgeUp = 0, burstT = 0, missileT = 6, mineT = 4, lastHp = -1, wobble = 0, rollDir = 1;
    bool burstOn = true; uint32_t rng = 2463534242u;
};
struct AIDogfightFacts {
    float lx = 0, ly = 0, lz = 1;       // direction to the target's lead point in the pilot's local frame (not necessarily unit length)
    float dist = 1000, closing = 0;     // metres to the target, closing speed (positive = approaching)
    float tgtFacingMe = 0;              // cosine of the angle between the target's nose and the line to the pilot (1 = the target is aiming at the pilot)
    float hpFrac = 1, gunRange = 700, dt = 0.016f;
    int skill = 1;                      // 0 easy, 1 medium, 2 hard, 3 ace
    bool hasMissile = false, hasMine = false, tgtEngineDead = false, missileInbound = false;
};
struct AIDogfightOrders {
    float yaw = 0, pitch = 0, roll = 0, throttle = 1, slideX = 0, slideY = 0;      // -1..1 stick values; slide = lateral / vertical thruster
    bool fire = false, missile = false, mine = false, boost = false, countermeasure = false, disableEngine = false;
};
// ================================================================================================
//  SPACE LANDING POLICY (System Explorer): how any ship (player autopilot, attract-mode pilot, traders) lands on a planet through its ENTRY PORTAL or docks at a station bay.
//  Value-only like the dogfight policy: the game measures the approach point, the landing point and the pilot's offset from the landing axis, and executes the returned stick orders.
//    APPROACH (fly to the standoff point out on the landing axis; cruise drive when far, with a detour flag when a body is in the way) ->
//    ALIGN    (creep onto the axis, nose toward the portal) -> DESCEND (a funnel: speed falls with distance, drifting out of the funnel sends the ship back to ALIGN) -> land.
// ================================================================================================
// OBSTACLE AVOIDANCE (System Explorer autopilot, attract-mode pilot, traders): spheres in the pilot's local frame (planets, stations, the star, a black hole) and the direction to the goal in, the
// direction to AIM at out.  When a sphere (grown by a clearance that rises with speed, because a fast ship turns wide) lies across the path, the aim point becomes a waypoint beside it, so the ship
// skirts the body and the path is flown safely; close in and fast it also asks for the cruise drive to be dropped and the throttle to be eased so the turn can be made.
struct AIObstacle { float x = 0, y = 0, z = 0, radius = 0; };
struct AIAvoidOrders { float ax = 0, ay = 0, az = 1; bool avoiding = false, dropCruise = false; float throttleScale = 1.0f; };
// MARKET POLICY (System Explorer): how a system's prices follow its supply and demand.  The game measures the system's baseline (what its faction specialises in: plentiful or in demand),
// the player's own trading (delta) and a slow wobble, and takes back the price: plentiful goods are cheap (down to x0.42), goods in demand are dear (up to x2.35), so carrying supplies INTO a
// system that lacks them pays.  Buying drains supply, selling feeds it, and the market drifts back to its baseline with time.
struct AIMarketFacts { int basePrice = 100; float baseline = 0, delta = 0, wobble = 0; };       // baseline / delta / wobble: supply contributions, +1 = plenty, -1 = scarce
struct AIMarketQuote { float supply = 0, mult = 1; int price = 100; };
enum class AILandPhase : uint8_t { Approach = 0, Align, Descend };
struct AILandingMemory {
    AILandPhase phase = AILandPhase::Approach;
    float phaseT = 0, totalT = 0;                                      // seconds in this phase / since the landing was started (a caller may abandon a landing that drags on)
};
struct AILandingFacts {
    float ax = 0, ay = 0, az = 1, apDist = 1000;                       // the approach point in the pilot's local frame (x right, y up, z forward) and its distance
    float lx = 0, ly = 0, lz = 1, dist = 1000;                         // the landing point (the portal's centre / the bay) likewise
    float along = 0, lateral = 0;                                      // the pilot's offset from the landing point: metres OUT along the landing axis (negative = on the wrong side) and metres off the axis
    float speed = 0, spdMax = 300, maxLandSpeed = 120, radius = 150, standoff = 1200, dt = 0.016f;
    bool cruising = false, cruiseCharging = false, detour = false;     // detour: the approach point given is a waypoint round a planet, not the real standoff point
};
struct AILandingOrders {
    float yaw = 0, pitch = 0, throttle = 0;                            // stick values, throttle as a fraction of the ship's top speed
    bool cruiseToggle = false;                                         // the pilot should press the cruise key (on when far and lined up, off when near)
    bool requestLand = false;                                          // inside the portal / bay at a safe speed: land now
    AILandPhase phase = AILandPhase::Approach;
};

// ================================================================================================
//  MASTER AI SPACE COMMAND (System Explorer demo / attract mode).  Value-only: the game adapter reports what it can observe (hostile contacts, candidate destinations, the pilot's condition, the jobs it
//  carries) and GamingAI::PlanSpaceMission answers with WHAT TO DO.  It does four things the old "nearest hostile, else a random point" pilot did not:
//    THREAT ASSESSMENT   every contact gets a danger score (role weight x skill x proximity x "is aiming at me"); the sum against the pilot's own strength (hull, shields, ammunition, energy) is the
//                        fight ratio that decides between engaging, evading, falling back and ignoring distant contacts.
//    TASK PRIORITIES     survive > repair > fight what is attacking > the JOB (work in this system, or the trip to the job's system) > explore.  A destination is therefore always a job's, and only
//                        without a job an exploration target or a task (picking up work at a station, discovering a planet, scanning an anomaly).
//    PROBLEM SOLVING     progress toward the current goal is watched; no progress for a while rejects the goal for a time and the next best is taken (a wedged approach, an unreachable pick).
//    FLIGHT PATHING      the answer names the goal; the adapter flies it with obstacle avoidance, the landing policy, cruise-drive rules and a lead-pursuit intercept for moving targets.
// ================================================================================================
enum class AISpaceMode : uint8_t { Patrol = 0, Travel, Job, Engage, Evade, Retreat, Repair };
enum class AISpaceGoalKind : uint8_t { Gate = 0, Station, Planet, Anomaly, Derelict, Hostile, Wander };
enum class AISpaceReason : uint8_t { Idle = 0, JobWork, JobTravel, SeekWork, Explore, Hostiles, Missile, Outgunned, Damaged, Stalled };
struct AISpaceContact { int id = -1; float dist = 9999, closing = 0, hpFrac = 1, weight = 1, skill = 1; bool facingMe = false; };       // one live hostile (weight: ordinary raider 1, an ace 1.5, a capital 3, a boss 6)
struct AISpaceGoal {
    int id = -1; AISpaceGoalKind kind = AISpaceGoalKind::Wander; float dist = 0;
    float jobValue = 0;          // 0..1: how much an ACCEPTED JOB needs this goal (the hostiles of a kill job, the derelict of a salvage job, the gate toward a job's system ...)
    float value = 0;             // 0..1: intrinsic interest when there is no job (unvisited system, undiscovered planet, work waiting at a station, an anomaly worth scanning)
    float hazard = 0;            // 0..1: how dangerous reaching it is (mine field, ion storm, pulsar beam)
    bool onRoute = false;        // a gate that leads toward the job's system
};
struct AISpaceFacts {
    float hull = 1, shield = 1, energy = 1, dt = 0.016f, havenDist = 1.0e9f;      // fractions 0..1; metres to the nearest station / portal (a haven where the police and a free refit wait)
    int missiles = 0; bool haveHaven = false, inSafeZone = false, missileInbound = false, hasJob = false, jobWorkHere = false, warping = false;       // warping: on an autopilot trip with the warp drive running - only a contact that is close or attacking breaks it
};
struct AISpaceMemory {
    AISpaceMode mode = AISpaceMode::Patrol; AISpaceReason reason = AISpaceReason::Idle;
    float modeT = 0, clock = 0, goalT = 0, bestDist = 1.0e30f, stallT = 0, lastVit = -1, pressure = 0, threatSm = 0, evadeT = 0, attackedT = 0;      // attackedT: seconds left of "someone attacked us first" - the pilot keeps fighting back for that long
    int goalId = -1; AISpaceGoalKind goalKind = AISpaceGoalKind::Wander; int targetId = -1; bool cruiseOk = true;                    // warp permitted (hysteresis around the nearest hostile)
    std::array<int, 6> rejId{}; std::array<uint8_t, 6> rejKind{}; std::array<float, 6> rejUntil{}; int nextRej = 0;
    uint32_t decisions = 0, stalls = 0;
};
// ---- FACTION POLITICS (System Explorer galaxy) ----
// The galaxy's powers each hold one of eight political STANCES.  The game (the adapter) reports FACTS - how many systems each faction holds, how many lanes join each pair of territories, what ships did
// to each other - and GamingAI owns the policy: how relations drift, which stance a faction adopts, who allies with whom, who fights whom, and how a border system's influence erodes or recovers.
// Everything is a fixed-size array (no allocation) and every query is O(1); the step runs once every few seconds, not per frame.
enum class AIFactionStance : uint8_t { Anarchy = 0, Hostile, Deceiving, Neutral, Welcoming, Friendly, Curious, War };
constexpr int kAIFactionMax = 16;
struct AIFactionWorld {
    float rel[kAIFactionMax][kAIFactionMax] = {};        // rel[a][b]: how faction a feels about b (-100 hated .. +100 devoted); not necessarily mutual
    float base[kAIFactionMax][kAIFactionMax] = {};       // the long-term feeling rel drifts back toward (history and temperament)
    float aggression[kAIFactionMax] = {}, deceit[kAIFactionMax] = {}, curiosity[kAIFactionMax] = {};     // 0..1 temperament traits
    float chaos[kAIFactionMax] = {}, chaosBase[kAIFactionMax] = {};   // 0..1 instability (rises when territory is lost, settles back to its base); above 0.62 the faction is in ANARCHY
    float power[kAIFactionMax] = {};                     // territory held (system count)
    float holdT[kAIFactionMax] = {}, warT[kAIFactionMax] = {};    // seconds before the stance may change again / how long the current war has lasted
    AIFactionStance stance[kAIFactionMax] = {};
    int8_t ally[kAIFactionMax] = {}, foe[kAIFactionMax] = {};     // the current ally / main enemy (-1 none)
    float calmT = 0;                                     // seconds of opening calm left: while positive every faction is NEUTRAL, nobody fights and no quarrel is declared (relations still evolve underneath)
    int count = 0; uint32_t rng = 1;
};
// What the game measured about one border system (an owned system next to a hostile territory): used by TerritoryDelta.
struct AITerritoryFacts {
    int owner = 0, attacker = 0;                         // the faction holding the system / the neighbouring faction pressing hardest
    float influence = 70.0f;                             // the owner's grip on the system, 0..100
    int attackerLinks = 0, attackerAllyLinks = 0, ownerLinks = 0, ownerAllyLinks = 0;     // linked systems held by the attacker / its ally / the owner / its ally
    int danger = 0;                                      // the system's danger level 0..5
};
struct AISpaceOrders {
    AISpaceMode mode = AISpaceMode::Patrol; AISpaceReason reason = AISpaceReason::Idle;
    int targetContact = -1;                    // index into the contact array to fight / evade (Engage, Evade)
    int goalIndex = -1;                        // index into the goal array to fly to (every mode but Engage / Evade); haven modes name the nearest station / portal goal
    bool goalChanged = false, allowCruise = false;
    float threat = 0, strength = 1, fightRatio = 0;
};

//==============================================================================
// Strategic Intelligence and Adaptive Learning System (SIALS) - Phase 1
//
// A game-independent strategic layer that sits ABOVE the existing GamingAI planners
// (PlanStreetTactics, PlanMissionMove, PlanSpaceMission ...). Those planners keep
// executing individual actions; this layer decides WHICH objective the agent is
// pursuing, validates incoming instructions, suspends / resumes / retries work and
// explains every decision.
//
// Phase 1 contents:
//   - AI instruction processing (validate, acknowledge, reject, defer, suspend,
//     cancel, complete, resume)
//   - hierarchical objective -> task decomposition (fixed capacity, no allocation)
//   - 11-state task lifecycle with resume data (progress, step, executed time)
//   - weighted utility scoring with priority bands, aging (anti-starvation),
//     commitment thresholds, minimum execution time and switch hysteresis
//   - retry / cooldown / replanning handling
//   - event driven re-evaluation plus a configurable evaluation interval
//   - [MasterAI] diagnostics through debug.logLevelMessage and a decision explainer
//
// Games own one AIStrategyManager per agent. A game supplies only facts
// (StratContext flags and normalised values), instructions and task specs, and it
// executes the resulting StratDecision with its existing movement / combat code.
// Game-specific tuning lives in StratConfig presets, never in the core logic.
//
// Threading: every public method takes one internal mutex. Critical sections are
// bounded by the fixed capacities below (8 objectives x 8 steps), i.e. a few
// microseconds, so any thread may submit instructions while the owner updates.
//==============================================================================
constexpr int kStratMaxObjectives = 8;                  // live + recently ended objectives held per agent
constexpr int kStratMaxSteps = 8;                       // tasks (steps) per objective
constexpr int kStratMaxDeps = 4;                        // objective dependencies per instruction
constexpr int kStratEndedRing = 32;                     // remembered outcomes, used to resolve dependencies

// Condition bits shared by every game. Games add their own from StratFlag::GameBase upwards.
namespace StratFlag {
    constexpr uint32_t Incapacitated = 1u << 0;         // the agent can no longer act
    constexpr uint32_t InCombat = 1u << 1;
    constexpr uint32_t InPursuit = 1u << 2;             // police / enemy pursuit active
    constexpr uint32_t AtDestination = 1u << 3;
    constexpr uint32_t ResourcesReady = 1u << 4;
    constexpr uint32_t ObjectiveDone = 1u << 5;
    constexpr uint32_t PursuitCleared = 1u << 6;
    constexpr uint32_t InVehicle = 1u << 7;
    constexpr uint32_t GameBase = 1u << 16;             // first bit free for game specific conditions
}

enum class StratGame : uint8_t { Generic, StreetThug, SoldierOn, SpaceExplorer, NeonArena };
// Priority categories: Critical = survival / mandatory interruption ... Background = learning, upkeep.
enum class StratPriority : uint8_t { Background = 0, Low, Medium, High, VeryHigh, Critical };
enum class StratSource : uint8_t { Script, Mission, JobManager, Dialogue, Player, Squad, Environment, Agent, MasterAI, Count };
enum class StratTaskState : uint8_t { Pending, Ready, Evaluating, Executing, Blocked, Interrupted, Suspended, Completed, Failed, Cancelled, Replanning };
enum class StratAck : uint8_t { Accepted, Deferred, Rejected };
enum class StratReject : uint8_t { None, Invalid, Duplicate, CapacityFull, UnknownDependency, DependencyFailed, TooManySteps, NoSteps, Unauthorised };
enum class StratEnd : uint8_t { None, Completed, Expired, ConditionFailed, TimedOut, RetryLimit, DependencyFailed, BlockedTimeout, Cancelled, Unrecoverable };
// Why the current objective is the current objective (changes only when the selection changes).
enum class StratReason : uint8_t { Idle, OnlyCandidate, HighestScore, Preempted, Resumed, ObjectiveComplete, TaskFailedRetry };
// Why a better-scoring candidate did NOT take over (None when nothing is being held back).
enum class StratHold : uint8_t { None, NonInterruptible, MinExecuteTime, SwitchCooldown, Hysteresis, CriticalActive };

//------------------------------------------------------------------------------
// SIALS Phase 2 - threat assessment, personality and failure analysis types
//------------------------------------------------------------------------------
constexpr int kStratMaxThreats = 16;                    // hostile / neutral entities assessed per call
constexpr int kStratFailureKinds = 11;                  // StratFailure categories (without None)
constexpr int kStratPenalties = 16;                     // temporarily discouraged (objective kind, task kind) pairs
constexpr int kStratFailureHistory = 8;                 // recent failure records kept for diagnostics / learning

enum class StratEntityClass : uint8_t { Hostile, Neutral, Friendly };
// What the agent should do about the current threat picture. Advisory: the game's own systems execute it.
enum class StratResponse : uint8_t { Monitor, Defend, Engage, RequestAssistance, ChangeTarget, Disengage, Relocate, Retreat, SuspendObjective };
enum class StratFailure : uint8_t { None, NoMovement, RepeatedNavigation, RepeatedCollision, RepeatedAction, ObjectiveTimeout, InvalidTarget, UnavailableResources, ConflictingInstructions, Unreachable, ExcessiveInterruption, StateLoop };
// Suggested recovery; the adapter maps it onto its existing stall / unstick / route code.
enum class StratRecovery : uint8_t { None, Repath, Unstick, BackOff, AlternativeAction, Replan, ChooseNewTarget, Replenish, HoldCommitment, BreakLoop };
// Telemetry the game reports so failures can be recognised (movement is read from StratContext).
enum class StratEventKind : uint8_t { NavigationRequest, Collision, ActionFailed, ActionSucceeded, InvalidTarget, ResourceUnavailable, Unreachable, StateTransition };
enum class StratArchetype : uint8_t { Balanced, Reckless, Cautious, Opportunistic, Disciplined, Defensive, Aggressive, Inexperienced, Adaptive };

// Thirteen behavioural traits, 0..1. They bias strategy scoring and threat responses; core intelligence stays intact
// because every trait is clamped to 0.05..0.95 and its effect is bounded.
struct StratPersonality {
    float aggression = 0.5f, caution = 0.5f, confidence = 0.5f, patience = 0.5f, riskTolerance = 0.5f, loyalty = 0.5f, persistence = 0.5f;
    float curiosity = 0.5f, discipline = 0.5f, selfPreservation = 0.5f, resourceConservation = 0.5f, adaptability = 0.5f, cooperation = 0.5f;
    void Clamp();
    static StratPersonality Preset(StratArchetype archetype);
    // A preset with a small deterministic per-agent variation (amount 0..0.2) so a crowd does not behave identically.
    static StratPersonality Varied(StratArchetype archetype, uint32_t seed, float amount = 0.08f);
};

// Scoring modifiers derived once from the personality (see AIStrategyManager::SetPersonality).
struct StratMods { float riskShift = 0, survivalMul = 1, costMul = 1, rewardMul = 1, commitMul = 1; int retryBonus = 0; };

// One perceived entity, as filled in by the game from what the agent legitimately knows. All 0..1 values are abstract
// gameplay attributes, not engine specifics.
struct StratThreatEntity {
    int id = -1;
    StratEntityClass cls = StratEntityClass::Hostile;   // friendly and neutral entities are protected: never a target, never a threat
    uint8_t hostility = 3;                              // 0 none, 1 potential, 2 suspicious, 3 active hostile, 4 critical combat threat
    bool engaged = false;                               // currently fighting the agent
    bool eligible = true;                               // the game's combat rules allow targeting it
    bool elite = false;                                 // boss / elite classification
    float difficulty = 0.3f;                            // game defined enemy difficulty
    float recentDamage = 0;                             // damage it recently dealt to the agent
    float missionImportance = 0;                        // scripted importance of this entity to the mission
    float vulnerability = 0.5f;                         // how exposed the agent is to it (range, line of sight, weapon match)
    float confidence = 1.0f;                            // observation confidence
    float distance = 0.5f;                              // 0 adjacent .. 1 far; only a minor factor, never "nearest wins"
    float x = 0, y = 0, z = 0;
};
struct StratThreatRecord { int id = -1; float score = 0; int level = 0; bool eligible = false, isTarget = false; };
struct StratThreatAgent { float health = 1, resources = 1, objectiveImportance = 0; bool objectiveInterruptible = true, alliesNearby = false; };
struct StratThreatReport {
    bool valid = false;
    int overallLevel = 0;                               // 0 none, 1 potential, 2 suspicious, 3 active hostile, 4 critical combat threat, 5 survival emergency
    float overallThreat = 0;                            // 0..1 combined danger
    int hostileCount = 0;
    int targetId = -1; float targetScore = 0; int targetLevel = 0; bool targetChanged = false;
    StratResponse response = StratResponse::Monitor;
    bool suspendObjective = false;                      // advisory: the current objective should be put on hold
    bool anyEngaged = false;
};
struct StratThreatConfig {
    float wHostility = 0.25f, wEngaged = 0.15f, wDifficulty = 0.15f, wDamage = 0.15f, wElite = 0.10f, wMission = 0.10f, wVulnerability = 0.10f, wProximity = 0.05f;
    float levelCut[4] = { 0.20f, 0.35f, 0.50f, 0.70f }; // score needed for level 1..4 (hostility can raise a level, never lower it)
    float targetMinHold = 2.0f;                         // seconds a target is kept before a better one may replace it
    float switchMargin = 0.15f;                         // score lead a challenger needs
    float emergencyHealth = 0.25f;                      // below this health an active threat is a survival emergency (level 5)
    float confidenceMin = 0.20f;                        // below this an observation is too uncertain to target
    float engageThreshold = 0.20f;                      // advantage needed before engaging is justified
    float responseHold = 1.5f;                          // seconds a response is kept unless the threat escalates
    float staleTime = 2.0f;                             // a threat report older than this no longer feeds the strategy
    uint8_t targetPolicy = 0;                           // target selection: 0 balanced (highest threat), 1 weakest first, 2 strongest first, 3 closest first, 4 mission first
};

// Evaluates hostile entities, keeps a committed combat target and recommends a response. Usable on its own or through
// AIStrategyManager::AssessThreats. Not thread safe by itself (the manager serialises access).
class StratThreatAssessment {
public:
    StratThreatAssessment() { Reset(); }
    void Reset();
    StratThreatReport Assess(const StratThreatEntity* entities, int count, const StratThreatAgent& agent, const StratPersonality& personality, const StratThreatConfig& config, float now);
    int GetRecords(StratThreatRecord* out, int capacity) const;
    static float ScoreEntity(const StratThreatEntity& entity, const StratThreatConfig& config);
private:
    StratThreatRecord m_records[kStratMaxThreats];
    int m_count = 0, m_target = -1, m_lastLevel = 0;
    float m_targetSince = -1000.0f, m_responseSince = -1000.0f;
    StratResponse m_response = StratResponse::Monitor;
};

// One recognised failure, kept in a short history for diagnostics and (later) the learning system.
struct StratFailureRecord {
    uint32_t objectiveId = 0; StratFailure kind = StratFailure::None; StratRecovery recovery = StratRecovery::None;
    int objectiveKind = -1, taskKind = -1, step = -1;
    uint32_t flags = 0; float threat = 0, health = 1, time = 0; bool escalated = false;
};

// A condition over the context flags: all `set` bits on, all `clear` bits off, and (when `any` is
// non zero) at least one `any` bit on. An empty condition is "met" as a precondition and "not
// defined" as a completion / failure condition.
struct StratCondition {
    uint32_t set = 0, clear = 0, any = 0;
    bool Defined() const { return (set | clear | any) != 0; }
    bool Met(uint32_t flags) const { return (flags & set) == set && (flags & clear) == 0 && (any == 0 || (flags & any) != 0); }
};

// The blackboard snapshot the game hands to Update(). Phase 1 carries the core facts; later phases
// (environment, threats, memory) extend it without changing the manager's interface.
struct StratContext {
    uint32_t flags = 0;                                 // StratFlag bits + game bits
    float threat = 0;                                   // 0..1 overall danger around the agent
    float health = 1;                                   // 0..1
    float resources = 1;                                // 0..1 ammo / fuel / supplies available
    bool hasPosition = false;                           // x / z valid (used by the no-movement failure check)
    bool expectMoving = false;                          // the current task should be moving the agent
    float x = 0, z = 0;                                 // agent position in game units
};

// One executable step of an objective (the "task"). `kind` is game defined; the game maps it to
// its own behaviour (travel, interact, flee, shoot ...).
struct StratTaskSpec {
    int kind = 0;
    bool hasTarget = false;                             // false: the step uses the instruction's target
    int targetEntity = -1; float x = 0, y = 0, z = 0;
    StratPriority minPriority = StratPriority::Background;  // raises this step above the instruction priority (e.g. a flee step)
    float estTime = 10.0f;                              // expected seconds to finish
    float resourceCost = 0;                             // 0..1 of the agent's resources this step consumes
    float exposure = 0.3f;                              // 0..1 how exposed to threats the step leaves the agent
    float survivalBenefit = 0;                          // 0..1 how much the step improves survival under threat
    float successProb = 0.8f;                           // 0..1 baseline chance of success
    float timeout = 0;                                  // seconds of execution before the step counts as failed (0 = none)
    StratCondition pre, done, fail;
};

// An instruction as received from a script, mission, job manager, dialogue, player, squad,
// environment trigger, another agent or the Master AI itself.
struct StratInstruction {
    uint32_t id = 0;                                    // 0 = assigned automatically
    StratSource source = StratSource::Script;
    StratPriority priority = StratPriority::Medium;
    int objectiveKind = 0;                              // game defined
    bool hasTarget = false;
    int targetEntity = -1; float x = 0, y = 0, z = 0;
    StratCondition pre, done, fail;                     // objective level conditions
    float lifetime = 0;                                 // seconds until the instruction expires (0 = never)
    float requiredResource = 0;                         // 0..1 minimum resources needed to start / continue
    uint32_t dependsOn[kStratMaxDeps] = { 0, 0, 0, 0 };
    uint8_t dependCount = 0;
    uint32_t permittedActions = 0xFFFFFFFFu;            // bit (kind & 31) per allowed task kind
    float riskTolerance = 0.5f;                         // 0..1
    bool interruptible = true;
    float importance = 0.5f, urgency = 0.3f, reward = 0.5f;  // 0..1
    float authority = -1.0f;                            // 0..1, <0 = default for the source
    float blockTimeout = -1.0f;                         // seconds blocked before failing (<0 = config default, 0 = wait forever)
    uint32_t teamKey = 0;                               // Phase 6: with a team attached, only one member may hold an objective with this key (0 = none)
};

struct StratVerdict { StratAck ack = StratAck::Rejected; StratReject reason = StratReject::None; uint32_t id = 0; };

// The result the game executes. `revision` increases whenever the selected objective, step or
// state changes, so an adapter can cheaply detect a new order.
struct StratDecision {
    uint32_t objectiveId = 0;                           // 0 = nothing to do
    int objectiveKind = -1, taskKind = -1, step = -1;
    StratTaskState state = StratTaskState::Pending;
    StratPriority priority = StratPriority::Background;
    float score = 0, confidence = 0, progress = 0;
    bool hasTarget = false; int targetEntity = -1; float x = 0, y = 0, z = 0;
    StratReason reason = StratReason::Idle;
    StratHold hold = StratHold::None;
    uint32_t interruptedId = 0;                         // the objective that was suspended by the last switch
    uint32_t revision = 0;
    bool changed = false;                               // true only on the Update() that changed the selection
    int liveObjectives = 0;
    // Phase 2: threat picture and failure / recovery hint (the hint stays for StratConfig::recoveryHold seconds).
    int threatLevel = 0; StratResponse response = StratResponse::Monitor; int threatTarget = -1;
    StratFailure failure = StratFailure::None; StratRecovery recovery = StratRecovery::None; uint32_t failureObjectiveId = 0; bool escalated = false;
};

struct StratStats {
    uint32_t evaluations = 0, switches = 0, preemptions = 0, interrupts = 0, resumes = 0, retries = 0;
    uint32_t completed = 0, failed = 0, cancelled = 0, rejected = 0;
    uint32_t deferred = 0, replans = 0; float throttle = 1.0f;       // Phase 7: evaluations deferred by a shared budget, alternative plans taken, adaptive throttle factor
    float lastEvalMicros = 0, avgEvalMicros = 0, maxEvalMicros = 0;
};

// All tunables. Weights are on normalised 0..1 inputs. Presets per game: AIStrategyManager::DefaultConfig.
struct StratConfig {
    float wImportance = 0.20f, wUrgency = 0.20f, wSuccess = 0.15f, wReward = 0.15f, wSurvival = 0.15f;   // positive terms
    float wCost = 0.10f, wRisk = 0.15f, wTime = 0.05f;                                                    // negative terms
    float wAuthority = 0.05f;                           // instruction authority bonus
    float bandWeight = 0.25f;                           // score added per priority rank (categories dominate close scores)
    float agingRate = 0.01f, agingMax = 0.5f;           // anti-starvation: score gained per second waited, and its cap
    float hysteresis = 0.08f;                           // a challenger must beat the active objective by this much
    float minExecute = 1.5f;                            // seconds an objective keeps control before a voluntary switch
    float switchCooldown = 1.0f;                        // minimum seconds between voluntary switches
    float evalInterval = 0.20f;                         // seconds between scheduled evaluations (events evaluate immediately)
    int retryLimit = 3;                                 // failed attempts of one step before the objective fails
    float retryCooldown = 2.0f;                         // seconds an objective replans after a failed attempt
    float blockedTimeout = 60.0f;                       // default seconds an objective may stay blocked
    float timeHorizon = 120.0f;                         // seconds that map to full "time" cost / expiry pressure
    bool logging = true;                                // [MasterAI] diagnostics (LOG_DEBUG)
    // Phase 2: failure detection and recovery (windows use leaky counters, so old evidence fades)
    float noMoveTime = 4.0f;                            // seconds without leaving moveEpsilon while the task expects movement
    float moveEpsilon = 1.0f;                           // game units the agent must travel to count as moving
    float failureWindow = 10.0f;                        // seconds over which navigation / collision / action evidence fades
    float timeoutFactor = 3.0f;                         // a step may run this many times its estimate before it is a timeout
    int navRequestLimit = 6, collisionLimit = 5, actionFailLimit = 3, interruptLimit = 5, conflictLimit = 4;
    int escalationLimit = 2;                            // the same failure category this often on one objective makes it unrecoverable
    float categoryCooldown = 3.0f;                      // seconds before the same category may be reported again
    float recoveryHold = 3.0f;                          // seconds a recovery hint stays in the decision
    float penaltyAmount = 0.25f, penaltyDecayTime = 30.0f;   // score penalty on a failed strategy and the time it takes to fade
    StratThreatConfig threat;
    // Phase 6: prediction and team
    float predictionBlend = 0.5f;                       // how much the learned track record of an objective kind counts in its predicted success (0 = plan only)
    float predictionHorizon = 30.0f;                    // seconds the look-ahead covers; longer tasks only partly count
    float wImpact = 0.0f, wInterrupt = 0.0f;            // optional score penalties: harm to other waiting objectives, chance of being interrupted (0 = informational only)
    float teamTrust = 0.7f;                             // information from team mates is trusted this much compared with own perception
    // Phase 7: planning and optimisation
    int planDepth = 5, planNodeBudget = 96, maxReplans = 2;   // GOAP / HTN depth, search node budget, alternative plans tried before an objective fails
    float evalBudgetMicros = 2000.0f;                   // an evaluation slower than this raises the adaptive throttle (0 = never throttle)
    float throttleMax = 4.0f;                           // the evaluation interval is stretched at most this much
};

struct AIStrategyScenarioResult { const wchar_t* name = L""; bool passed = false; uint32_t evaluations = 0, switches = 0; float avgEvalMicros = 0; };

constexpr int kPlanMaxActions = 16, kPlanMaxMethods = 16, kPlanMaxSubtasks = 6, kPlanMaxDepth = 6, kPlanMaxNodes = 96;   // GOAP / HTN limits (see AIStrategicPlanner)
// One objective slot: the instruction, its ordered tasks and all state needed to resume after an interruption.
struct StratObjective {
    bool used = false;
    StratInstruction ins;
    StratTaskState state = StratTaskState::Pending;
    StratEnd end = StratEnd::None;
    StratTaskSpec steps[kStratMaxSteps];
    StratTaskState stepState[kStratMaxSteps] = {};
    int stepCount = 0, current = 0;
    float progress = 0;                                 // 0..1 of the current step, reported by the game, kept across interruptions
    float executed = 0, stepExecuted = 0, waited = 0, blockedFor = 0;
    float acceptedAt = 0, expiresAt = 0, cooldownUntil = 0, score = 0;
    int retries = 0, interrupts = 0;
    bool started = false, stepStarted = false, externalHold = false;
    float interruptLeaky = 0;                           // recent interruptions (fades); too many is a failure
    uint8_t failureCount[kStratFailureKinds] = {};      // per failure category, for escalation
    // Phase 3 learning bookkeeping
    int learnState = 0;                                 // abstract state when the objective last took control (the "s" of Q(s,a))
    float resourceStart = 1; bool resourceSet = false;  // resources when it first started, to measure what it consumed
    StratRecovery recoveryUsed = StratRecovery::None;   // recovery applied after its last failure (judged when it ends)
    StratFailure lastFailureKind = StratFailure::None;
    // Phase 7: the plan this objective was built from (SubmitGoal), so it can be replaced by an alternative when it keeps failing
    bool planned = false; int compound = 0; uint8_t replans = 0; uint32_t banned = 0;
    int planCount = 0; int8_t planIdx[kPlanMaxDepth] = { -1, -1, -1, -1, -1, -1 };
};

//------------------------------------------------------------------------------
// SIALS Phase 3 - short-term memory, experience recording, bounded reinforcement
// learning and versioned long-term persistence
//------------------------------------------------------------------------------
constexpr int kStratMemoryCapacity = 64;                // short-term memory entries per agent
constexpr int kStratQStates = 144;                      // abstract states: 4 threat x 3 health x 3 resources x 4 combat/pursuit flags
constexpr int kStratQActions = 16;                      // distinct objective kinds a learning store tracks
constexpr int kStratExperienceHistory = 32;             // recent experiences kept (and saved) per store
constexpr int kStratRecoveryKinds = 10;                 // StratRecovery values
constexpr uint32_t kStratLearningVersion = 1;           // persisted model version; a different version is never loaded

// ---- short-term memory ----
enum class StratMemoryKind : uint8_t { Observation, Instruction, Damage, FailedAction, BlockedRoute, Target, Pursuit, Visited, Encounter, Sound, Hazard, Count };
struct StratMemoryEntry {
    StratMemoryKind kind = StratMemoryKind::Observation;
    int id = -1;                                        // entity / objective / place id (remembering the same kind + id refreshes the entry)
    float x = 0, y = 0, z = 0;
    float value = 0;                                    // kind specific (damage amount, failure category, threat score ...)
    float confidence = 1, relevance = 1;                // 0..1; strength = confidence * relevance * exp(-age / lifetime of the kind)
    float time = 0;                                     // when it was (last) remembered, on the strategy clock
    // Observation details (StratMemoryKind::Observation): what kind of entity, whether it is in view, and the game's event bits around it
    uint8_t classification = 0; bool visible = true; uint32_t events = 0;
};

// What the agent knows about the current session. Entries fade with age, relevance and confidence and are dropped when they
// are too weak, so obsolete information never accumulates. Not thread safe by itself (the manager serialises access).
class StratShortTermMemory {
public:
    StratShortTermMemory() { Clear(); }
    void Clear();
    void Remember(StratMemoryKind kind, int id, float x, float y, float z, float value, float confidence, float relevance, float now);
    void Update(float now);                                                     // drop faded entries (call about once a second)
    void RememberEntry(const StratMemoryEntry& e, float now) {                  // like Remember, but keeps the observation details and the observation's own timestamp
        Remember(e.kind, e.id, e.x, e.y, e.z, e.value, e.confidence, e.relevance, now);
        for (int i = 0; i < m_size; ++i) if (m_e[i].kind == e.kind && m_e[i].id == e.id) { m_e[i].classification = e.classification; m_e[i].visible = e.visible; m_e[i].events = e.events; if (e.time <= now) m_e[i].time = e.time; break; }
    }
    int Size() const { return m_size; }
    int Count(StratMemoryKind kind) const;
    int Recall(StratMemoryKind kind, float now, StratMemoryEntry* out, int capacity) const;   // strongest first
    bool Find(StratMemoryKind kind, int id, StratMemoryEntry& out) const;
    bool IsBlocked(float x, float z, float radius, float now) const;           // a still-remembered blocked route within radius
    bool WasVisited(float x, float z, float radius, float now) const;
    static float Strength(const StratMemoryEntry& entry, float now);
    static float Lifetime(StratMemoryKind kind);                                // seconds for the strength to fall to 37 %
private:
    StratMemoryEntry m_e[kStratMemoryCapacity];
    int m_size = 0;
};

// ---- learning ----
// Learned data belongs to exactly one scope; a store never loads or shares data of another scope.
struct StratScope {
    StratGame game = StratGame::Generic; uint32_t profile = 0, map = 0; int difficulty = 0; uint32_t modelVersion = kStratLearningVersion;
    bool operator==(const StratScope& o) const { return game == o.game && profile == o.profile && map == o.map && difficulty == o.difficulty && modelVersion == o.modelVersion; }
    bool operator!=(const StratScope& o) const { return !(*this == o); }
};
// Rewards per game (positive reinforces, negative discourages). The scoring layer bounds how much they can matter.
struct StratRewardConfig {
    float objectiveComplete = 1.0f, stepComplete = 0.25f, stepFail = -0.4f;
    float timeBonus = 0.3f;                             // extra for finishing faster than estimated
    float resourcePenalty = 0.2f;                       // subtracted per unit of resources consumed (0..1)
    float survivalBonus = 0.1f;                         // finishing while healthy
    float failure = -0.8f, expired = -0.5f, retryLimit = -1.0f, unrecoverable = -1.0f, incapacitated = -1.5f;
};
struct StratLearningConfig {
    bool enabled = true;
    float alpha = 0.10f, gamma = 0.90f;                 // Q(s,a) += alpha * (R + gamma * max Q(s',a') - Q(s,a))
    float qLimit = 5.0f;                                // |Q| is clamped to this
    float influence = 1.0f;                             // Q -> score factor
    float maxInfluence = 0.15f;                         // hard cap on the learned score bias; below one priority band, so learning can never override priorities
    float confidenceVisits = 5.0f;                      // a value is trusted as visits / (visits + this)
    float exploreBonus = 0.04f;                         // deterministic bounded exploration for rarely tried objectives (never for Critical work)
    StratRewardConfig reward;
};
struct StratActionStats {
    int kind = -1; uint32_t attempts = 0, successes = 0, failures = 0;
    float totalTime = 0, totalResource = 0;
    uint16_t failureByCategory[kStratFailureKinds] = {};
};
// One significant decision and its outcome: the learning event of the directive.
struct StratExperience {
    uint32_t objectiveId = 0; int state = 0, action = -1, taskKind = -1;
    float expectedSuccess = 0, expectedTime = 0;        // what the plan promised
    bool started = false, success = false;              // actual outcome
    StratEnd end = StratEnd::None; StratFailure failure = StratFailure::None; StratRecovery recovery = StratRecovery::None;
    float actualTime = 0, resourcesUsed = 0, reward = 0, time = 0;
    uint32_t profile = 0;
};
// The learned values of one abstract state, copied out once per evaluation so scoring needs no lock.
struct StratQRow {
    bool valid = false;
    int kinds[kStratQActions] = {};
    float q[kStratQActions] = {};
    uint16_t visits[kStratQActions] = {};
    float influence = 0, maxInfluence = 0, confidenceVisits = 5.0f, exploreBonus = 0;
    // Phase 6: the track record of each objective kind, used by the prediction
    uint32_t attempts[kStratQActions] = {};
    float successRate[kStratQActions] = {}, avgTime[kStratQActions] = {}, avgResource[kStratQActions] = {};
};
struct StratLearningSummary {
    bool enabled = true, dirty = false; StratScope scope;
    uint32_t updates = 0, completed = 0, failed = 0, cancelled = 0; int actionsKnown = 0, experiences = 0; float qMin = 0, qMax = 0;
};
enum class StratLoadResult : uint8_t { Ok, FileMissing, ParseError, BadMagic, VersionMismatch, ScopeMismatch, ChecksumMismatch, Invalid };

// Long-term memory and learning model of one scope (game + AI profile + map + difficulty + model version). Several managers may
// share one store (the usual case: one per NPC profile); all methods are thread safe. Lock order: manager first, then store.
//   - Update():        bounded tabular Q-learning over abstract states and objective kinds
//   - RecordOutcome(): strategy statistics, recovery performance, resource efficiency and the experience history
//   - Export / Import / Save / Load: versioned, checksummed JSON; a bad or foreign file is rejected and nothing changes
class StratLearningStore {
public:
    explicit StratLearningStore(const StratScope& scope = StratScope());
    ~StratLearningStore();
    StratLearningStore(const StratLearningStore&) = delete;
    StratLearningStore& operator=(const StratLearningStore&) = delete;

    static StratLearningConfig DefaultConfig(StratGame game);
    static int StateIndex(const StratContext& context);                         // abstract state 0..kStratQStates-1
    static const wchar_t* LoadResultName(StratLoadResult result);

    void SetScope(const StratScope& scope);                                     // a new scope starts empty with that game's default configuration
    StratScope GetScope() const;
    void Configure(const StratLearningConfig& config);                          // values are clamped
    StratLearningConfig GetConfig() const;
    void SetEnabled(bool enabled);                                              // disabled: no learning, no bias, nothing recorded (data is kept)
    bool Enabled() const;

    void Update(int state, int actionKind, float reward, int nextState, bool terminal);
    bool SnapshotRow(int state, StratQRow& out) const;
    float GetQ(int state, int actionKind) const;
    int GetVisits(int state, int actionKind) const;
    void RecordOutcome(const StratExperience& experience);
    bool GetActionStats(int actionKind, StratActionStats& out) const;
    bool GetRecoveryStats(StratRecovery recovery, uint32_t& tries, uint32_t& successes) const;
    int GetHistory(StratExperience* out, int capacity) const;                   // newest first
    StratLearningSummary Summary() const;                                       // inspection
    std::wstring Describe() const;
    void Reset();                                                               // forget everything learned in this scope

    std::string ExportJson() const;
    StratLoadResult ImportJson(const std::string& text);
    bool Save(const std::string& path) const;                                   // atomic (temporary file + rename)
    StratLoadResult Load(const std::string& path);
    bool SaveAsync(const std::string& path);                                    // exports now, writes on a worker thread; false if a save is already running
    bool AutosaveIfDue(const std::string& path, float nowSeconds, float intervalSeconds);   // periodic asynchronous save when something changed
    bool IsDirty() const { return m_dirty.load(); }
    std::string DefaultFilename() const;

private:
    struct Data {
        int kinds[kStratQActions];
        float q[kStratQStates][kStratQActions];
        uint16_t visits[kStratQStates][kStratQActions];
        uint32_t actionVisits[kStratQActions];
        StratActionStats stats[kStratQActions];
        uint32_t recTries[kStratRecoveryKinds], recWins[kStratRecoveryKinds];
        StratExperience hist[kStratExperienceHistory];
        int histHead, histCount;
        uint32_t updates, completed, failed, cancelled;
        Data() { Clear(); }
        void Clear();
    };
    mutable std::mutex m_mutex;
    StratScope m_scope;
    StratLearningConfig m_cfg;
    Data m_d;
    mutable std::atomic<bool> m_dirty{ false };
    std::atomic<bool> m_saving{ false };
    std::mutex m_saveMutex;                             // serialises SaveAsync / AutosaveIfDue and guards m_saver / m_lastSave
    std::thread m_saver;
    float m_lastSave = 0;
    int ActionSlot(int kind, bool create);              // caller holds m_mutex
    int FindSlot(int kind) const;                       // caller holds m_mutex
};

//------------------------------------------------------------------------------
// SIALS Phase 6 - predictive intelligence and team coordination
//------------------------------------------------------------------------------
// Bounded look-ahead for one objective: what is expected if the agent commits to its current task now. Computed from the plan,
// the situation, what the agent has learned about this kind of objective and what it remembers (blocked routes). No recursion,
// no simulation: a fixed amount of arithmetic per live objective (at most 8 per evaluation).
struct StratPrediction {
    bool valid = false;
    uint32_t objectiveId = 0; int objectiveKind = -1;
    float successProb = 0;                              // 0..1 chance the task succeeds (plan x situation x learned track record x route feasibility)
    float expectedReward = 0;                           // objective reward x successProb
    float expectedResource = 0;                         // 0..1 resources the rest of the objective will use
    float stepTime = 0;                                 // seconds left in the current task
    float completionTime = 0;                           // seconds left in the whole objective (learned average blended in)
    float interruptProb = 0;                            // 0..1 chance something interrupts it (threat, recent interruptions, pending higher priorities)
    float navFeasibility = 1;                           // 0..1 how reachable the target is judged to be
    float expectedDamage = 0;                           // 0..1 damage the agent can expect to take
    float impactOnOthers = 0;                           // 0..1 how much other waiting objectives suffer while this one runs
    float withinHorizon = 1;                            // fraction of the completion that fits in the planning horizon
    float value = 0;                                    // net expected value per planning horizon (reward - damage - resources) x horizon fraction
};

// ---- team coordination (section 19) ----
constexpr int kTeamMaxMembers = 16, kTeamMaxMessages = 64, kTeamMaxClaims = 32, kTeamMaxObservations = 32, kTeamMaxAssignments = 16;
enum class TeamMessageKind : uint8_t { Observation, Assistance, Navigation, Completion, Threat, Resource, Objective };
// Everything shared between agents carries its source, a timestamp and a confidence that fades with age.
struct TeamMessage {
    TeamMessageKind kind = TeamMessageKind::Observation;
    uint32_t source = 0; float time = 0, confidence = 1;
    int id = -1; float x = 0, y = 0, z = 0, value = 0;  // id / value are kind specific (entity id + threat score, objective id, urgency, resources left ...)
};
// A task the coordinator hands to the best-placed member. The member turns it into an instruction (AIStrategyManager::ApplyTeamAssignments).
struct TeamTask {
    uint32_t key = 0;                                   // identifies the work: only one member may hold a claim on a key
    int objectiveKind = 0, taskKind = 0; StratPriority priority = StratPriority::Medium;
    bool hasTarget = false; float x = 0, z = 0; float lifetime = 0, importance = 0.6f;
};

// Shared blackboard of a group of cooperating agents. The coordinator assigns work and prevents duplicated tasks, while every
// agent keeps reacting to what it sees (assignments are ordinary instructions that compete on priority). Thread safe.
class AITeamCoordinator {
public:
    AITeamCoordinator();
    bool AddMember(uint32_t id);
    void RemoveMember(uint32_t id);
    int MemberCount() const;
    void UpdateMember(uint32_t id, float x, float z, float health01, float load01, float now);
    // sharing
    void Share(const TeamMessage& message);
    int Poll(uint32_t member, float now, float minConfidence, TeamMessage* out, int capacity);        // messages of OTHER members this member has not read yet (confidence faded by age)
    int KnownObservations(float now, float minConfidence, TeamMessage* out, int capacity) const;      // the team's merged picture of hostiles (one entry per entity id, best confidence)
    static float Lifetime(TeamMessageKind kind);
    // duplicate prevention
    bool Claim(uint32_t key, uint32_t member, float now, float ttl = 60.0f);                           // false when another member holds an unexpired claim
    void Release(uint32_t key, uint32_t member);
    uint32_t Claimant(uint32_t key, float now) const;
    // assignment: the best placed member (near, healthy, not overloaded) gets the task and its claim; 0 when nobody can take it
    uint32_t Assign(const TeamTask& task, float now);
    int PollAssignments(uint32_t member, TeamTask* out, int capacity);
    void Tick(float now);                                                                              // drop expired claims and old messages
private:
    struct MemberRec { bool used = false; uint32_t id = 0; float x = 0, z = 0, health = 1, load = 0, seen = 0; uint32_t cursor = 0; bool hasPos = false; };
    struct ClaimRec { bool used = false; uint32_t key = 0, member = 0; float until = 0; };
    struct AssignRec { bool used = false; uint32_t member = 0; TeamTask task; };
    mutable std::mutex m_mutex;
    MemberRec m_member[kTeamMaxMembers];
    TeamMessage m_msg[kTeamMaxMessages]; uint32_t m_msgSeq[kTeamMaxMessages] = {}; uint32_t m_seq = 0; int m_msgCount = 0;
    TeamMessage m_obs[kTeamMaxObservations]; bool m_obsUsed[kTeamMaxObservations] = {};
    ClaimRec m_claim[kTeamMaxClaims];
    AssignRec m_assign[kTeamMaxAssignments];
};

//------------------------------------------------------------------------------
// SIALS Phase 7 - hybrid planning (GOAP + HTN + behaviour trees), optimisation, observations, external instruction validation
//------------------------------------------------------------------------------
// ---- GOAP / HTN planner ----
// A primitive action of a game's library: what it needs, what it changes (over the StratFlag bits), and what it looks like as a task.
struct StratAction {
    int id = 0;                                         // unique within the library
    int taskKind = 0;                                   // the task the game executes
    StratCondition pre;                                 // preconditions over the world flags
    uint32_t effectSet = 0, effectClear = 0;            // flags the action turns on / off
    float cost = 1.0f;                                  // planner cost (lower = preferred)
    float estTime = 10.0f, exposure = 0.3f, successProb = 0.8f, resourceCost = 0;   // become the task's figures
};
// An HTN method: one way to decompose a compound task. sub >= 0 is a primitive action id, sub < 0 a compound task (-sub).
struct StratMethod {
    int compound = 1;                                   // the compound task this method decomposes (>= 1)
    StratCondition when;                                // applicable only when this holds
    int sub[kPlanMaxSubtasks] = { 0, 0, 0, 0, 0, 0 }; int subCount = 0;
    float preference = 1.0f;                            // higher is tried first
};
struct StratPlan {
    bool found = false, budgetHit = false;
    int count = 0; int actionIdx[kPlanMaxDepth] = {}; int actionId[kPlanMaxDepth] = {};
    float cost = 0; int nodes = 0;
};
// Bounded, deterministic planning over a fixed library: GOAP (uniform cost search over flag states) finds the cheapest action sequence
// to a goal; HTN decomposition expands a compound task through ordered alternative methods (with backtracking). Both respect a depth and
// a node budget, allocate nothing, and can exclude actions (the ones that just failed) to find an ALTERNATIVE plan.
class AIStrategicPlanner {
public:
    bool SetActions(const StratAction* actions, int count);
    bool SetMethods(const StratMethod* methods, int count);
    int ActionCount() const { return m_nActions; }
    StratPlan PlanGoap(uint32_t flags, const StratCondition& goal, uint32_t bannedMask, int maxDepth, int nodeBudget) const;
    StratPlan Decompose(int compound, uint32_t flags, uint32_t bannedMask, int maxDepth) const;
    int BuildSteps(const StratPlan& plan, StratTaskSpec* out, int capacity) const;
    int IndexOfId(int actionId) const;
    const StratAction& Action(int index) const { return m_action[index]; }
private:
    StratAction m_action[kPlanMaxActions]; int m_nActions = 0;
    StratMethod m_method[kPlanMaxMethods]; int m_nMethods = 0;
    bool Expand(int task, uint32_t& flags, uint32_t banned, int depth, int maxDepth, StratPlan& out) const;
};

// ---- behaviour trees ----
// "Succeeded", not "Success": X11 (Linux) defines Success as a macro.
enum class StratBtStatus : uint8_t { Succeeded, Failure, Running };
enum class StratBtType : uint8_t { Sequence, Selector, Inverter, Condition, Action };
constexpr int kBtMaxNodes = 32, kBtMaxChildren = 6;
struct StratBtNode {
    StratBtType type = StratBtType::Sequence;
    int child[kBtMaxChildren] = { 0, 0, 0, 0, 0, 0 }; int childCount = 0;
    StratCondition cond;                                // Condition nodes: succeeds while it holds
    int actionId = 0;                                   // Action nodes: handed to the game's callback
};
using StratBtAction = StratBtStatus (*)(void* user, int actionId, const StratContext& context, const StratDecision& decision);
// A small reactive behaviour tree (re-evaluated from the root every tick: no hidden state, deterministic). The strategy manager can use
// one to MONITOR the objective that is executing: a Failure result is treated as a failed attempt and goes through the normal recovery.
class StratBehaviourTree {
public:
    int AddNode(const StratBtNode& node);               // returns the node index (0 is the root), -1 when full
    StratBtStatus Tick(const StratContext& context, const StratDecision& decision, StratBtAction action, void* user) const;
    int NodeCount() const { return m_n; }
private:
    StratBtNode m_node[kBtMaxNodes]; int m_n = 0;
    StratBtStatus Eval(int index, const StratContext& c, const StratDecision& d, StratBtAction a, void* user, int depth) const;
};

// ---- optimisation ----
// AI level of detail: distant or inactive agents are evaluated less often (events still evaluate at once).
enum class StratLod : uint8_t { Full, Reduced, Minimal, Dormant };
// A per-frame evaluation budget shared by many managers (microseconds). Scheduled evaluations that do not fit are deferred to a later frame;
// event driven ones (a pursuit starts, a life is lost) are always allowed. Lock free.
class StratEvalBudget {
public:
    void BeginFrame(float micros) { m_remaining.store(static_cast<int>(micros)); }
    bool TryAcquire(float micros, bool urgent) {
        const int cost = static_cast<int>(micros) + 1;
        if (urgent) { m_remaining.fetch_sub(cost); return true; }
        int cur = m_remaining.load();
        while (cur >= cost) if (m_remaining.compare_exchange_weak(cur, cur - cost)) return true;
        m_denied.fetch_add(1); return false;
    }
    int Remaining() const { return m_remaining.load(); }
    uint32_t Denied() const { return m_denied.load(); }
private:
    std::atomic<int> m_remaining{ 0 }; std::atomic<uint32_t> m_denied{ 0 };
};

// Spreads full-rate work over frames for a class of agents: Due() is true about every `interval` seconds of accumulated time.
struct StratLodGate {
    float acc = 0;
    static float Scale(StratLod lod) { switch (lod) { case StratLod::Reduced: return 2.0f; case StratLod::Minimal: return 4.0f; case StratLod::Dormant: return 8.0f; default: return 1.0f; } }
    bool Due(float dt, StratLod lod, float baseInterval) {
        acc += dt; const float need = baseInterval * Scale(lod);
        if (lod == StratLod::Full || acc >= need) { acc = 0; return true; }
        return false;
    }
};
inline StratLod StratLodForDistance(float distance, float nearDist = 60.0f, float midDist = 150.0f, float farDist = 400.0f) {
    return distance < nearDist ? StratLod::Full : (distance < midDist ? StratLod::Reduced : (distance < farDist ? StratLod::Minimal : StratLod::Dormant));
}

// ---- observations (environmental intelligence) ----
// One perceived entity or event: what is known, where, how sure, whether it is in view, and what happened around it.
struct StratObservation {
    int id = -1; StratEntityClass cls = StratEntityClass::Hostile;
    float x = 0, y = 0, z = 0; float confidence = 1.0f; bool visible = true;
    uint32_t events = 0;                                // game defined bit mask of associated events (shot at us, carrying a weapon, ...)
    float time = -1.0f;                                 // < 0: now
};

// ---- external (for example language model) instructions: strict schema + permitted action registry ----
// Nothing external ever reaches the strategy engine without passing this validator; dispatch additionally requires DEFINE_EXT_CMD_SEQUENCE
// (Includes.h) and writes an audit record first. Frame-by-frame decisions never depend on an external service.
struct StratActionRegistry {
    uint32_t objectiveKinds = 0;                        // bit (kind & 31) per objective kind an external instruction may use
    uint32_t taskKinds = 0;                             // bit (kind & 31) per task kind
    StratPriority maxPriority = StratPriority::High;    // external instructions can never be Critical (or above this)
    int maxSteps = 4;
    float maxLifetime = 600.0f;
};
enum class StratExtResult : uint8_t { Ok, Disabled, ParseError, SchemaError, NotPermitted, RangeError };
struct StratAuditRecord { float time = 0; uint32_t hash = 0; StratExtResult result = StratExtResult::Ok; uint32_t objectiveId = 0; };

class AIStrategyManager {
public:
    explicit AIStrategyManager(StratGame game = StratGame::Generic);

    static StratConfig DefaultConfig(StratGame game);
    void Configure(const StratConfig& config);              // values are clamped to sane ranges
    StratConfig GetConfig() const;
    void Reset();                                           // forget every objective and statistic (keeps configuration)

    // Instruction processing. Validation happens here; the verdict is Accepted (will compete
    // for control now), Deferred (queued behind the active objective) or Rejected (with a reason).
    StratVerdict SubmitInstruction(const StratInstruction& instruction, const StratTaskSpec* steps, int stepCount);
    bool CancelInstruction(uint32_t id);
    bool SuspendInstruction(uint32_t id);                   // external hold; the objective keeps all resume data
    bool ResumeInstruction(uint32_t id);                    // releases an external hold (re-validated on the next evaluation)
    bool ReportProgress(uint32_t id, float progress01);     // progress of the current step
    bool ReportTaskResult(uint32_t id, bool success);       // the current step ended: success advances, failure retries / fails
    void RequestReplan();                                   // event driven interrupt: evaluate on the next Update()

    // Advance the strategy clock and (when due or when an event happened) re-evaluate.
    // Call once per game tick; cheap when no evaluation is due.
    StratDecision Update(const StratContext& context, float dt);
    StratDecision GetDecision() const;
    StratStats GetStats() const;
    // State of one objective (live or recently ended). Returns false when the id is unknown.
    bool GetObjectiveInfo(uint32_t id, StratTaskState& state, StratEnd& end, int& step, float& progress, int* retries = nullptr) const;
    std::wstring Explain() const;                           // human readable reason for the current decision (allocates; debug use only)
    void SetLogging(bool enabled);

    // ---- Phase 2: personality, threat assessment, failure analysis ----
    void SetPersonality(const StratPersonality& personality);   // traits are clamped; they bias scoring and responses, they never disable them
    StratPersonality GetPersonality() const;
    // Assess what the agent perceives: scores each entity, keeps a committed target and recommends a response. A rising
    // threat level re-evaluates the strategy immediately. The report also feeds Update() (threat + combat flag) for 2 s.
    StratThreatReport AssessThreats(const StratThreatEntity* entities, int count, bool alliesNearby);
    StratThreatReport GetThreatReport() const;
    int GetThreatRecords(StratThreatRecord* out, int capacity) const;
    // Telemetry of the active task (navigation requests, collisions, action results, invalid targets, state changes).
    void ReportEvent(StratEventKind kind, int param = 0);
    int GetFailureHistory(StratFailureRecord* out, int capacity) const;   // newest first
    float GetStrategyPenalty(int objectiveKind, int taskKind) const;      // current temporary score penalty (0 = none)

    // ---- Phase 3: short-term memory and learning ----
    // Memory is filled automatically (instructions, failures, blocked routes, encounters, damage, targets, pursuit changes,
    // visited places) and the game may add its own entries. Entries fade; see StratShortTermMemory.
    void Remember(StratMemoryKind kind, int id, float x, float y, float z, float value, float confidence, float relevance);
    int RecallMemory(StratMemoryKind kind, StratMemoryEntry* out, int capacity) const;   // strongest first
    int MemoryCount(StratMemoryKind kind) const;
    bool IsRouteBlocked(float x, float z, float radius) const;
    bool WasVisited(float x, float z, float radius) const;
    // Every manager has its own learning store; attach a shared one (per game + AI profile + map + difficulty) so a whole crowd
    // learns together. The store must outlive the manager; nullptr returns to the manager's own store.
    void AttachLearning(StratLearningStore* store);
    StratLearningStore* GetLearning() const;
    void SetLearningScope(uint32_t profile, uint32_t map, int difficulty);               // starts a fresh, isolated learning scope on the current store

    // ---- Phase 6: predictive intelligence and team coordination ----
    // Bounded look-ahead for a live objective's current task (success, reward, resources, time, interruption, reachability, damage, impact on others).
    // The success estimate feeds the score; the rest is available for diagnostics and game logic.
    bool PredictObjective(uint32_t id, StratPrediction& out) const;
    int PredictAll(StratPrediction* out, int capacity) const;
    // Join a team: sightings, blocked routes, assistance requests, completions and low resources are shared; the team's picture of hostiles
    // joins this agent's threat assessment (trusted less than own perception); an instruction with a teamKey is refused when a team mate
    // already holds that key. ApplyTeamAssignments turns the tasks the coordinator assigned to this member into instructions.
    void AttachTeam(AITeamCoordinator* team, uint32_t memberId);       // the team must outlive the manager; nullptr leaves the team
    AITeamCoordinator* GetTeam() const;
    int ApplyTeamAssignments();

    // ---- Phase 7: hybrid planning, optimisation, observations, configuration, external instructions, diagnostics ----
    // GOAP / HTN: SubmitGoal plans a goal (compound == 0) or decomposes a compound task and submits the resulting steps; when such an objective's
    // task keeps failing it excludes the failed action and takes an ALTERNATIVE plan (up to maxReplans) before it fails. The planner must outlive the manager.
    void SetPlanner(const AIStrategicPlanner* planner);
    StratVerdict SubmitGoal(const StratInstruction& instruction, const StratCondition& goal, int compound = 0, int maxDepth = 0);
    // A behaviour tree monitors the executing objective every evaluation; Failure counts as a failed attempt. The callback runs under the manager's lock:
    // it must not call back into the manager.
    void SetBehaviourTree(const StratBehaviourTree* tree, StratBtAction action, void* user);
    // Level of detail (evaluation interval x1 / x2 / x4 / x8, threat assessment reused) and a frame budget shared by many managers.
    void SetLod(StratLod lod);
    StratLod GetLod() const;
    void SetBudget(StratEvalBudget* budget);
    size_t MemoryBytes() const;
    // Environmental intelligence and diagnostics
    void Observe(const StratObservation& observation);
    std::wstring DebugReport() const;                                   // objective, task, queue, scores, plan, threat, personality, resources, learning, failures, timing, memory
    void LogReport() const;
    // The whole profile as JSON (every value is clamped on import)
    std::string ExportConfigJson() const;
    bool ImportConfigJson(const std::string& json);
    // External (for example language model) instructions. ValidateExternalInstruction is a pure check (strict schema, registry, priority cap, forced
    // low-authority source); SubmitExternalInstruction additionally needs DEFINE_EXT_CMD_SEQUENCE and writes an audit record before dispatch.
    static StratExtResult ValidateExternalInstruction(const std::string& json, const StratActionRegistry& registry, StratInstruction& out, StratTaskSpec* steps, int capacity, int& stepCount);
    StratExtResult SubmitExternalInstruction(const std::string& json, const StratActionRegistry& registry, StratVerdict* verdict = nullptr);
    int GetAudit(StratAuditRecord* out, int capacity) const;           // newest first
    static const wchar_t* FailureName(StratFailure failure);
    static const wchar_t* RecoveryName(StratRecovery recovery);
    static const wchar_t* ResponseName(StratResponse response);

    static const wchar_t* StateName(StratTaskState state);
    static const wchar_t* ReasonName(StratReason reason);
    static const wchar_t* HoldName(StratHold hold);
    static const wchar_t* EndName(StratEnd end);

private:
    mutable std::mutex m_mutex;
    StratConfig m_cfg;
    StratGame m_game;
    StratObjective m_obj[kStratMaxObjectives];
    struct Ended { uint32_t id = 0; bool ok = false; } m_ended[kStratEndedRing];
    int m_endedHead = 0;
    float m_time = 0, m_sinceEval = 0, m_activeFor = 0, m_lastSwitch = -1000.0f;
    uint32_t m_nextId = 1, m_lastFlags = 0, m_revision = 0;
    int m_active = -1;
    bool m_first = true;
    std::atomic<bool> m_replan;
    StratReason m_pendingReason = StratReason::Idle;
    StratDecision m_decision;
    StratStats m_stats;
    // Phase 2 state
    StratMods m_mod;                                    // personality derived scoring modifiers
    StratPersonality m_personality;
    StratThreatAssessment m_threat;
    StratThreatReport m_threatReport;
    float m_threatTime = -1000.0f;
    StratContext m_ctx;                                 // last effective context (raw context merged with the threat report)
    struct FailMon {                                    // evidence about the active task's current step
        uint32_t objectiveId = 0; int step = -1;
        bool haveAnchor = false; float ax = 0, az = 0, still = 0;
        float nav = 0, collide = 0;
        int actKind[3] = { 0, 0, 0 }; float actCount[3] = { 0, 0, 0 };
        int stateRing[6] = { 0, 0, 0, 0, 0, 0 }; int stateCount = 0;
        bool invalidTarget = false, noResource = false, unreachable = false;
    } m_fm;
    struct Penalty { int objectiveKind = -1, taskKind = -1; float value = 0; } m_pen[kStratPenalties];
    StratFailureRecord m_failHist[kStratFailureHistory];
    int m_failHead = 0, m_failCount = 0;
    float m_catCooldown[kStratFailureKinds] = {};
    float m_conflict = 0, m_commitBoostUntil = 0, m_failureUntil = -1.0f;
    StratFailure m_lastFailure = StratFailure::None; StratRecovery m_lastRecovery = StratRecovery::None;
    uint32_t m_lastFailObj = 0; bool m_lastEscalated = false;
    // Phase 3 state
    StratLearningStore m_ownStore;                      // used until a shared store is attached
    StratLearningStore* m_store = nullptr;
    StratShortTermMemory m_mem;
    StratQRow m_row;                                    // learned values of the current abstract state (refreshed once per evaluation)
    int m_stateIdx = 0, m_visitId = 0;
    float m_memT = 0, m_visitT = 0;
    uint32_t m_prevFlags = 0;
    // Phase 6 state
    AITeamCoordinator* m_team = nullptr; uint32_t m_memberId = 0;
    float m_teamT = 0, m_resShareT = 0;
    // Phase 7 state
    const AIStrategicPlanner* m_planner = nullptr;
    const StratBehaviourTree* m_bt = nullptr; StratBtAction m_btAction = nullptr; void* m_btUser = nullptr;
    StratLod m_lod = StratLod::Full; float m_throttle = 1.0f; StratEvalBudget* m_budget = nullptr;
    StratAuditRecord m_audit[16]; int m_auditHead = 0, m_auditCount = 0;

    static bool IsTerminal(StratTaskState s) { return s == StratTaskState::Completed || s == StratTaskState::Failed || s == StratTaskState::Cancelled; }
    static bool IsCandidateState(StratTaskState s) { return s == StratTaskState::Ready || s == StratTaskState::Executing || s == StratTaskState::Suspended || s == StratTaskState::Interrupted; }
    int FindSlot(uint32_t id) const;
    int AllocSlot() const;
    int DependencyState(uint32_t id) const;                 // 0 unmet, 1 satisfied, 2 failed, 3 unknown
    StratPriority EffectivePriority(const StratObjective& o) const;
    float ScoreObjective(const StratObjective& o, const StratContext& ctx) const;
    void EndObjective(int index, StratTaskState terminal, StratEnd why);
    void AdvanceStep(int index);
    void TaskFailed(int index);
    void Deactivate(int index, StratReason nextReason);
    void Evaluate(const StratContext& ctx);
    void Log(const wchar_t* tag, const std::wstring& message) const;
    void SyncMonitor();
    void DetectFailures(const StratContext& ctx);
    void HandleFailure(int index, StratFailure failure);
    void AddPenalty(int objectiveKind, int taskKind);
    float PenaltyFor(int objectiveKind, int taskKind) const;
    float LearnedBias(const StratObjective& o, const StratContext& ctx) const;
    void LearnEvent(int index, float reward);
    void LearnFromEnd(int index, StratTaskState terminal, StratEnd why);
    StratPrediction Predict(const StratObjective& o, const StratContext& ctx) const;
    void ShareToTeam(TeamMessageKind kind, int id, float x, float y, float z, float value, float confidence);
    void SyncTeam();
    bool TryReplan(int index);
};

//------------------------------------------------------------------------------
// SIALS Phase 4 - Street Thug strategic profile. Game independent: the game (StreetThugBot.inl) only reports facts and executes
// the returned goal with its existing movement, driving and combat code.
//------------------------------------------------------------------------------
// The pursuit behaviour states of the directive. Only the objective that is actually executing changes what the thug does;
// the state is also useful for the HUD, diagnostics and future profiles.
enum class StreetPursuitState : uint8_t { Normal, Alert, PursuitDetected, EscapeObjectiveActive, SearchState, Recovery, ResumeJob, Surrendered, Captured };

namespace StreetThugStrat {
    // Objective kinds (the learning model's actions) and task kinds of this profile.
    constexpr int kObjJob = 1, kObjPursuit = 2, kObjMildPursuit = 3, kObjSafehouse = 4, kObjHeal = 5, kObjShopping = 6, kObjWander = 7;
    constexpr int kTaskTravel = 1, kTaskWork = 2, kTaskLeave = 3, kTaskEscape = 4, kTaskSafehouse = 5, kTaskShop = 6, kTaskWander = 7;
    // Game condition bits of this profile.
    constexpr uint32_t kFlagNeedsHeal = StratFlag::GameBase << 0, kFlagWantsShop = StratFlag::GameBase << 1, kFlagJobActionable = StratFlag::GameBase << 2;
    constexpr uint32_t kFlagJobDone = StratFlag::GameBase << 3, kFlagJobFailed = StratFlag::GameBase << 4, kFlagMildPursuit = StratFlag::GameBase << 5, kFlagNearDeath = StratFlag::GameBase << 6;
}

// What the game knows this frame. Everything is abstract (0..1 fractions, counts, flags); nothing here is engine specific.
struct StreetThugFacts {
    float x = 0, z = 0;
    float hp01 = 1, armor01 = 0, ammo01 = 1; int cash = 0;
    int wanted = 0; float policeSeeT = 99.0f, bustProgress01 = 0, nearestCopDist = 999.0f;
    bool hunted = false;                                // police actively after him (the game's own definition: wanted and seen recently and serious)
    bool inVehicle = false, inBuilding = false, captured = false, interacting = false, fighting = false, alarm = false;
    // the current job
    bool hasJob = false; uint32_t jobKey = 0;           // jobKey changes whenever it is a different job (new level / city / job)
    int jobReward = 0; float jobTimeLeft = 0;           // time limit in seconds (0 = none)
    bool jobActionable = false, jobDone = false, jobFailed = false;
    int jobPhase = 0;                                   // 0 travelling to the building, 1 working inside, 2 leaving / escaping
    int jobsCompleted = 0;                              // running count of finished jobs: a job that vanishes because this went up was completed
    // needs
    bool needsHeal = false, wantsShop = false; float safehouseDist = 1.0e9f;
    // perception: the hostile entities the thug can legitimately see
    const StratThreatEntity* hostiles = nullptr; int hostileCount = 0; bool alliesNearby = false;
};

struct StreetThugOrder {
    bool valid = false;
    AIStreetGoal goal = AIStreetGoal::Wander;           // what the existing goal code should work on (same enum PlanStreetPriority returns)
    StreetPursuitState pursuit = StreetPursuitState::Normal;
    bool jobSuspended = false;                          // the job is on hold (a pursuit or a more urgent need) and will be resumed
    bool replan = false;                                // a failure was recognised: forget the current route (the game's replan hook)
    StratFailure failure = StratFailure::None; StratRecovery recovery = StratRecovery::None;
    int threatLevel = 0; StratResponse response = StratResponse::Monitor;
    StratDecision decision;
};

// The Street Thug Master AI profile: turns jobs, pursuits, needs and perceived hostiles into strategic objectives, runs them through
// AIStrategyManager (priorities, suspend / resume, retries, failure recovery, learning) and answers with a goal. It owns one
// manager; learning is scoped by thug class + game mode + difficulty and saved under the storage folder (when one is set).
class AIStreetThugBrain {
public:
    AIStreetThugBrain();
    ~AIStreetThugBrain();
    void Configure(int thugClass, int difficulty, int mode);     // personality + isolated learning scope; saves / loads the learning file on a change
    void SetStorageFolder(const std::string& folder);            // empty (default) disables persistence
    void OnNewRun();                                             // new life / level / seed: objectives are forgotten, learning is kept
    StreetThugOrder Step(const StreetThugFacts& facts, float dt);        // honours the level of detail (see SetLod)
    void SetLod(StratLod lod);                                           // far agents step less often and return their last order in between
    AIStrategyManager& Strategy() { return m_brain; }
    void Flush();                                                // synchronous save of unsaved learning
    static StratPersonality PersonalityFor(int thugClass, int difficulty);
    static const wchar_t* PursuitName(StreetPursuitState state);
private:
    AIStrategyManager m_brain;
    std::string m_dir, m_path;
    int m_class = -1, m_diff = -1, m_mode = -1;
    float m_clock = 0, m_stateT = 0;
    uint32_t m_ids[7] = { 0, 0, 0, 0, 0, 0, 0 };                 // one live objective per kind (indexed by objective kind - 1)
    float m_resubmitAt[7] = { 0, 0, 0, 0, 0, 0, 0 };
    uint32_t m_jobKey = 0; bool m_hadJobKey = false, m_jobFinished = false; float m_jobRetryAt = 0;
    int m_lastTask = 0;
    int m_jobsDone = -1;
    StratLod m_lod = StratLod::Full; StratLodGate m_gate; StreetThugOrder m_cached; bool m_hasCached = false; float m_lodDt = 0;
    StreetThugOrder StepFull(const StreetThugFacts& facts, float dt);
    StreetPursuitState m_pursuit = StreetPursuitState::Normal;
    bool m_jobWasSuspended = false;
    StratFailure m_seenFailure = StratFailure::None; uint32_t m_seenFailObj = 0;      // the failure already reported as a replan request
    bool Live(int kind);                                         // is the objective of this kind still live
    void Ensure(int kind, const StratInstruction& instruction, const StratTaskSpec* steps, int stepCount);
};

//------------------------------------------------------------------------------
// SIALS Phase 5 - Soldier On strategic profile. Game independent: the game (SoldierOnUI.inl, BotSoldierOn) reports facts and
// applies the returned focus to its own goal candidates; walking, shooting and healing stay with its existing code.
//------------------------------------------------------------------------------
// What the demo soldier should concentrate on. Free leaves the game's own goal planner (PlanDemoGoal) unrestricted;
// the others restrict it to that kind of goal while one exists.
enum class SoldierFocus : uint8_t { Free, Heal, Resupply, Collect, Retreat };
enum class SoldierCombatState : uint8_t { Calm, Engaged, Defending, Retreating, Extracting };
enum class SoldierOrderKind : uint8_t { Assault, Collect, Extract, Defend };

namespace SoldierOnStrat {
    // Objective kinds (the learning model's actions) and task kinds of this profile.
    constexpr int kObjMission = 1, kObjRetreat = 2, kObjHealCritical = 3, kObjHeal = 4, kObjResupply = 5, kObjCollect = 6, kObjExplore = 7, kObjOrder = 8, kObjResupplyDry = 9;
    constexpr int kTaskAssault = 1, kTaskAdvance = 2, kTaskRetreat = 3, kTaskHeal = 4, kTaskResupply = 5, kTaskCollect = 6, kTaskExplore = 7, kTaskDefend = 8;
    constexpr uint32_t kFlagHealWanted = StratFlag::GameBase << 0, kFlagHealCritical = StratFlag::GameBase << 1, kFlagResupplyWanted = StratFlag::GameBase << 2;
    constexpr uint32_t kFlagDry = StratFlag::GameBase << 3, kFlagCollectWanted = StratFlag::GameBase << 4, kFlagMissionDone = StratFlag::GameBase << 5;
}

struct SoldierFacts {
    float x = 0, z = 0;
    float hp01 = 1, armor01 = 0, ammo01 = 1; int medkits = 0; bool dry = false;       // dry: every weapon is out of ammunition
    int wave = 1, lives = 3, mode = 0;                                                // the wave is the mission; a new wave number means the last mission was finished
    bool extracting = false;                                                          // the objective is met and the way out (stairs, exit) is the task
    bool missionDone = false;                                                         // the game declares the mission complete
    bool holding = false;                                                             // standing still on purpose (firing, healing): not a stall
    bool healAvailable = false, resupplyAvailable = false, collectAvailable = false;  // a goal of that kind exists right now
    int visibleEnemies = 0; float nearestEnemyDist = 999.0f;
    const StratThreatEntity* hostiles = nullptr; int hostileCount = 0; bool alliesNearby = false;
};

// A mission order from a script, a squad commander, the player or another agent (the same path serves any source).
struct SoldierMissionOrder {
    SoldierOrderKind kind = SoldierOrderKind::Assault;
    StratSource source = StratSource::Mission; StratPriority priority = StratPriority::High;
    bool hasTarget = false; float x = 0, z = 0;
    float lifetime = 0;                                                               // seconds until the order expires (0 = never)
    float importance = 0.7f;
};

struct SoldierOrder {
    bool valid = false;
    SoldierFocus focus = SoldierFocus::Free;
    SoldierCombatState combat = SoldierCombatState::Calm;
    bool missionActive = false;
    bool replan = false;                                                              // a failure was recognised: drop the current goal
    StratFailure failure = StratFailure::None; StratRecovery recovery = StratRecovery::None;
    int threatLevel = 0; StratResponse response = StratResponse::Monitor;
    StratDecision decision;
};

// The Soldier On Master AI profile: waves are missions with steps (assault, advance to the way out); survival needs (heal,
// resupply), collecting, retreating, and mission orders are objectives with their own priorities. Learning is scoped by soldier
// class + game mode + wave band and saved under the storage folder (when one is set).
class AISoldierBrain {
public:
    AISoldierBrain();
    ~AISoldierBrain();
    void Configure(int soldierClass, int mode, int waveBand);
    void SetStorageFolder(const std::string& folder);                                 // empty (default) disables persistence
    void OnNewRun();                                                                  // game reset: objectives are forgotten, learning is kept
    SoldierOrder Step(const SoldierFacts& facts, float dt);              // honours the level of detail (see SetLod)
    void SetLod(StratLod lod);
    uint32_t IssueOrder(const SoldierMissionOrder& order);                            // 0 when rejected (duplicate, invalid, no room)
    bool CancelOrder(uint32_t id);
    bool CompleteOrder(uint32_t id, bool success);
    AIStrategyManager& Strategy() { return m_brain; }
    void Flush();
    static StratPersonality PersonalityFor(int soldierClass);
    static const wchar_t* CombatName(SoldierCombatState state);
private:
    AIStrategyManager m_brain;
    std::string m_dir, m_path;
    int m_class = -1, m_mode = -1, m_band = -1;
    float m_clock = 0;
    uint32_t m_ids[9] = { 0, 0, 0, 0, 0, 0, 0, 0, 0 };                                // one live objective per kind (indexed by kind - 1; kind 8 = orders is not used)
    float m_resubmitAt[9] = { 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    int m_wave = -1, m_lives = -1, m_lastTask = 0;
    StratLod m_lod = StratLod::Full; StratLodGate m_gate; SoldierOrder m_cached; bool m_hasCached = false; float m_lodDt = 0;
    SoldierOrder StepFull(const SoldierFacts& facts, float dt);
    StratFailure m_seenFailure = StratFailure::None; uint32_t m_seenFailObj = 0;
    bool Live(int kind);
    void Ensure(int kind, const StratInstruction& instruction, const StratTaskSpec* steps, int stepCount);
};

//------------------------------------------------------------------------------
// SIALS Phase 6 - Space Explorer and Neon Arena strategic profiles. Game independent: the games report facts and apply the result to
// their own planners (PlanSpaceMission for the pilot, the steering bot for the arena ship); the policy and learning live here.
//------------------------------------------------------------------------------
// ---- Space Explorer ----
// What the pilot should concentrate on. The adapter turns it into goal value scales for PlanSpaceMission (which still chooses the
// goal, the engagement and the evasion itself).
enum class SpaceFocus : uint8_t { Free, Job, SeekWork, Explore, Repair, Retreat };

namespace SpaceStrat {
    constexpr int kObjJob = 1, kObjSeekWork = 2, kObjExplore = 3, kObjRepair = 4, kObjRetreat = 5, kObjPatrol = 6;
    constexpr int kTaskJob = 1, kTaskSeekWork = 2, kTaskExplore = 3, kTaskRepair = 4, kTaskRetreat = 5, kTaskPatrol = 6;
    constexpr uint32_t kFlagHasJob = StratFlag::GameBase << 0, kFlagWantsWork = StratFlag::GameBase << 1, kFlagCanExplore = StratFlag::GameBase << 2, kFlagNeedsRepair = StratFlag::GameBase << 3;
}
struct SpaceFacts {
    float x = 0, z = 0;
    float hull01 = 1, shield01 = 1, energy01 = 1; int missiles = 0;
    bool hasJob = false, jobWorkHere = false;           // an accepted job; its work is in this system
    bool wantsWork = false, canExplore = false;         // the pilot may take a job at a station; unexplored places are within reach
    bool haveHaven = false; float havenDist = 1.0e9f; bool inSafeZone = false, missileInbound = false;
    bool holding = false;                               // dogfighting or evading: standing still is not a stall
    int jobsCompleted = 0;                              // running count of finished jobs
    const StratThreatEntity* hostiles = nullptr; int hostileCount = 0;
};
struct SpaceOrder {
    bool valid = false;
    SpaceFocus focus = SpaceFocus::Free;
    float jobScale = 1, workScale = 1, exploreScale = 1, havenScale = 1;   // multipliers for the goal values the game hands to its planner
    bool replan = false;                                // a failure was recognised: drop the current goal
    StratFailure failure = StratFailure::None; StratRecovery recovery = StratRecovery::None;
    int threatLevel = 0; StratResponse response = StratResponse::Monitor;
    StratDecision decision;
};
class AISpaceBrain {
public:
    AISpaceBrain();
    ~AISpaceBrain();
    void Configure(int shipProfile, int faction, int band);
    void SetStorageFolder(const std::string& folder);
    void OnNewRun();
    SpaceOrder Step(const SpaceFacts& facts, float dt);                  // honours the level of detail (see SetLod)
    void SetLod(StratLod lod);
    AIStrategyManager& Strategy() { return m_brain; }
    void Flush();
    static StratPersonality PersonalityFor(int shipProfile);
private:
    AIStrategyManager m_brain;
    std::string m_dir, m_path;
    int m_profile = -1, m_faction = -1, m_band = -1;
    float m_clock = 0;
    uint32_t m_ids[6] = { 0, 0, 0, 0, 0, 0 }; float m_resubmitAt[6] = { 0, 0, 0, 0, 0, 0 };
    int m_jobsDone = -1, m_lastTask = 0;
    StratLod m_lod = StratLod::Full; StratLodGate m_gate; SpaceOrder m_cached; bool m_hasCached = false; float m_lodDt = 0;
    SpaceOrder StepFull(const SpaceFacts& facts, float dt);
    StratFailure m_seenFailure = StratFailure::None; uint32_t m_seenFailObj = 0;
    bool Live(int kind);
    void Ensure(int kind, const StratInstruction& instruction, const StratTaskSpec* steps, int stepCount);
};

// ---- Neon Arena ----
// How the arena ship should steer: hunt the objective's targets, collect geoms, hold out (survive) or break away from pressure.
enum class ArenaFocus : uint8_t { Hunt, Collect, Survive, Evade };
namespace ArenaStrat {
    constexpr int kObjHunt = 1, kObjCollect = 2, kObjSurvive = 3, kObjGeoms = 4, kObjEvade = 5, kObjRetreat = 6;
    constexpr int kTaskHunt = 1, kTaskCollect = 2, kTaskSurvive = 3, kTaskGeoms = 4, kTaskEvade = 5;
    constexpr uint32_t kFlagGeomNear = StratFlag::GameBase << 0, kFlagPressure = StratFlag::GameBase << 1, kFlagObjDone = StratFlag::GameBase << 2;
}
struct ArenaFacts {
    float x = 0, z = 0;
    int lives = 3, bombs = 0, wave = 1;
    int objectiveClass = 0;                             // 0 hunt (kills, kill type, hives, score, mines ...), 1 collect geoms, 2 survive
    float objectiveProgress01 = 0; bool objectiveDone = false;
    bool geomNear = false;                              // a geom within pull range
    float closestFoe = 999.0f; int crowd = 0; bool sniperCharging = false;
    const StratThreatEntity* hostiles = nullptr; int hostileCount = 0;
};
struct ArenaOrder {
    bool valid = false;
    ArenaFocus focus = ArenaFocus::Hunt;
    bool bomb = false;                                  // fire a bomb now (crowded in, or in a survival emergency)
    bool replan = false;
    StratFailure failure = StratFailure::None; StratRecovery recovery = StratRecovery::None;
    int threatLevel = 0; StratResponse response = StratResponse::Monitor;
    StratDecision decision;
};
class AIArenaBrain {
public:
    AIArenaBrain();
    ~AIArenaBrain();
    void Configure(int waveBand);
    void SetStorageFolder(const std::string& folder);
    void OnNewRun();
    ArenaOrder Step(const ArenaFacts& facts, float dt);                  // honours the level of detail (see SetLod)
    void SetLod(StratLod lod);
    AIStrategyManager& Strategy() { return m_brain; }
    void Flush();
    static StratPersonality Personality();
private:
    AIStrategyManager m_brain;
    std::string m_dir, m_path;
    int m_band = -1;
    float m_clock = 0, m_bombCool = 0;
    uint32_t m_ids[6] = { 0, 0, 0, 0, 0, 0 }; float m_resubmitAt[6] = { 0, 0, 0, 0, 0, 0 };
    uint32_t m_waveId = 0; int m_wave = -1, m_class = -1, m_lives = -1, m_lastTask = 0;
    StratLod m_lod = StratLod::Full; StratLodGate m_gate; ArenaOrder m_cached; bool m_hasCached = false; float m_lodDt = 0;
    ArenaOrder StepFull(const ArenaFacts& facts, float dt);
    StratFailure m_seenFailure = StratFailure::None; uint32_t m_seenFailObj = 0;
    bool Live(int kind);
    void Ensure(int kind, const StratInstruction& instruction, const StratTaskSpec* steps, int stepCount);
};

//------------------------------------------------------------------------------
// SIALS Phase 7 - worker thread, level-of-detail gate and benchmarks
//------------------------------------------------------------------------------
// Optional worker for strategic evaluation. The game submits an IMMUTABLE snapshot of an agent's context (a copy); the worker thread runs
// AIStrategyManager::Update on it and the game reads the result with GetDecision(). One pending job per manager (a newer snapshot replaces
// an older one and their time steps add up), a bounded queue, and a deterministic mode that runs the job inline for repeatable tests.
// The managers are already thread safe (one mutex, microsecond critical sections), so this is purely a scheduling choice.
class AIStrategyWorker {
public:
    explicit AIStrategyWorker(bool deterministic = false) : m_deterministic(deterministic) {}
    ~AIStrategyWorker() { Stop(); }
    AIStrategyWorker(const AIStrategyWorker&) = delete;
    AIStrategyWorker& operator=(const AIStrategyWorker&) = delete;
    void Start();
    void Stop();
    bool Submit(AIStrategyManager* manager, const StratContext& snapshot, float dt);   // false when the queue is full (the job is dropped, counted)
    void Flush();                                                                       // waits until every submitted job has been processed
    uint32_t Processed() const { return m_processed.load(); }
    uint32_t Coalesced() const { return m_coalesced.load(); }
    uint32_t Dropped() const { return m_dropped.load(); }
private:
    struct Job { AIStrategyManager* manager = nullptr; StratContext context; float dt = 0; };
    static constexpr int kCapacity = 64;
    std::mutex m_mutex; std::condition_variable m_wake, m_idle;
    Job m_job[kCapacity]; int m_count = 0; bool m_busy = false, m_stop = false;
    std::thread m_thread; bool m_deterministic;
    std::atomic<uint32_t> m_processed{ 0 }, m_coalesced{ 0 }, m_dropped{ 0 };
    void Run();
};

struct AIStrategyBenchmarkResult {
    int agents = 0; float simSeconds = 0;
    float avgUpdateMicros = 0, maxUpdateMicros = 0;     // cost of one manager Update (almost always the cheap path)
    uint32_t evaluationsFull = 0, evaluationsLod = 0;   // the same population with every agent at full detail, and with level of detail applied
    size_t bytesPerAgent = 0;
    float learnedSuccessRate = 0, plainSuccessRate = 0; // identical agents, learning on / off, same hidden environment
    bool passed = false;
};

// ---- FIVE HUNDRED (Alt+F9, scene 53).  A partnership bidding / trick-taking card game (4 players in two teams on a 43-card pack, or 3 players alone on a 33-card pack) with a Joker.  The
// game owns the rules (deal, legal plays, who wins a trick, scoring); GamingAI owns the POLICY: which bid a computer player makes (ChooseFiveHundredBid), which three cards the declarer discards from
// the kitty (ChooseFiveHundredKitty) and which legal card it plays (ChooseFiveHundredCard).  Cards are the Hearts ids 0..51 = suit * 13 + rank (suits 0 clubs, 1 diamonds, 2 spades, 3 hearts;
// rank 0 = two .. 12 = ace) and 52 = the JOKER.  BIDS are numbered 0 .. 26 from the lowest (6 spades, 40) to the highest (10 no-trumps, 520), with MISERE (250) and OPEN MISERE (500) in
// their places; kFhPass (27) = pass. ----
constexpr int kFiveHundredScene = 53;                   // the scene id of Five Hundred
constexpr int kFhJoker = 52, kFhBidCount = 27, kFhPass = 27;
struct AIFhBid { int tricks; int suit; int value; bool misere; bool open; };         // suit 0 clubs, 1 diamonds, 2 spades, 3 hearts, 4 no-trumps (misere bids have suit 4 and tricks 0)
struct AIFhBidFacts {
    int hand[11] = {}; int handN = 0;                   // the ten cards held
    int highBid = -1;                                   // the highest bid so far (-1 = none yet)
    int players = 4;                                    // 3 or 4
    int partnerBid = -1;                                // 4 players: the partner's own bid (-1 = passed or not yet)
    int difficulty = 1; float noise = 0.0f;             // 0 EASY .. 3 EXPERT; a random 0..1 from the caller
};
struct AIFhKittyFacts {
    int hand[13] = {}; int handN = 0;                   // the ten cards plus the three of the kitty
    int trumpSuit = 4; bool misere = false;             // the contract (4 = no-trumps)
    int difficulty = 1; float noise = 0.0f;
};
struct AIFhPlayFacts {
    int hand[10] = {}; int handN = 0; uint32_t legalMask = 0;     // the cards held and which may be played now
    int eff[10] = {};                                   // each card's EFFECTIVE suit (the left bower and the Joker belong to the trump suit); the Joker in no-trumps is 4
    int power[10] = {};                                 // its strength in THIS trick: 0 = cannot win it; the higher, the stronger (the game's own ordering)
    int rank[10] = {};                                  // its natural rank 0 = two .. 12 = ace (13 = Joker), for ordering inside a suit
    bool trump[10] = {};                                // it counts as a trump (the Joker always does)
    int  trickN = 0, curBest = 0;                       // cards already in the trick and the power of the one winning it (0 = none yet)
    bool leading = false, partnerWinning = false, lastToPlay = false;
    int  role = 0;                                      // 0 attacker (the declaring side), 1 defender, 2 misere declarer (avoid every trick), 3 misere defender (hand the declarer a trick)
    int  tricksWonAttack = 0, tricksWonDefence = 0, tricksNeeded = 6, tricksLeft = 10;
    int  trumpsOut = 0;                                 // trump cards not yet played and not in this hand
    uint64_t seenMask = 0;                              // bit c = card c was played or is in this hand
    int  difficulty = 1; float noise = 0.0f;
};
// ---- CRIBBAGE (Alt+F10, scene 54).  Two players, 121 up.  The game owns the deal, the pegging and the show; GamingAI owns the POLICY (which two cards to throw to the crib, which card to peg) and
// the COUNTING RULES the policy and the game must agree on (CribbageScoreShow for hands and the crib, CribbagePegPoints for the play).  Cards are Hearts ids (rank 0 = two .. 12 = ace, ace LOW here). ----
constexpr int kCribbageScene = 54;                      // the scene id of Cribbage
struct AICribShow { int fifteens = 0, pairs = 0, runs = 0, flush = 0, nobs = 0, total = 0; };       // points from each source; fifteens counts the POINTS (2 each)
struct AICribDiscardFacts {
    int hand[6] = {}; int handN = 6;
    bool dealer = false;                                // the crib is mine
    int myScore = 0, oppScore = 0, difficulty = 1; float noise = 0.0f;
};
struct AICribPegFacts {
    int hand[6] = {}; int handN = 0;                    // the cards still in hand
    int pile[8] = {}; int pileN = 0;                    // the cards played since the count last reset
    int count = 0;                                      // the running count (0..31)
    bool dealer = false;
    int myScore = 0, oppScore = 0, difficulty = 1; float noise = 0.0f;
};
// ---- POOL (Alt+F11, scene 55).  Pool and snooker on a table with real physics.  The game owns the physics, the rules and the referee; GamingAI owns the POLICY: which shot the computer player plays
// (PlanPoolShot: the target, the pocket, the line, the speed and the spin, or a safety) and where it puts the cue ball when it has the ball in hand (PlanPoolPlacement).  Pure functions of
// their facts.  Coordinates are metres on the playing surface: x along the table, z across it, the centre of the table is (0, 0). ----
constexpr int kPoolScene = 55;                          // the scene id of Pool
constexpr int kAiPoolBalls = 24;
struct AIPoolBall { float x = 0, z = 0; int state = 2; };       // state 0 = on the table (anything else is ignored)
struct AIPoolFacts {
    int n = 0; AIPoolBall ball[kAiPoolBalls]; int cue = 0;
    float hx = 1.27f, hz = 0.635f, R = 0.028575f;
    int pocketN = 6; float pocketX[6] = {}, pocketZ[6] = {}, pocketCap[6] = {}, pocketDirX[6] = {}, pocketDirZ[6] = {}, pocketMouth[6] = {};     // the capture circle, the unit direction INTO the pocket and the mouth width
    uint32_t mustHitMask = 0;                           // balls the cue ball must touch first (a shot that touches another first is a foul)
    uint32_t potMask = 0;                               // balls whose potting counts for the shooter
    uint32_t pocketMask = 0x3F;                         // the pockets that count (one-pocket: two of them)
    float    value[kAiPoolBalls] = {};                  // what potting each ball is worth (snooker points; 1 otherwise) - the planner prefers the more valuable
    bool bank = false, breakShot = false, ballInHand = false, kitchenOnly = false;
    float kitchenX = -0.6f;                             // with kitchenOnly the cue ball may be placed only at x <= kitchenX
    bool safetyOnly = false;                            // the game wants a safety (nothing legal is pottable)
    int  difficulty = 1, clothClass = 1; float noise[4] = {};
};
struct AIPoolShot {
    bool valid = false, safety = false;
    float dirX = 1, dirZ = 0, speed = 3.0f, offA = 0, offB = 0, quality = 0;
    float elev = 0.07f;                                 // the cue's butt angle (rad): 0.07 = the ordinary low cue, more = masse (curve round a ball) or a jump shot
    int target = -1, pocket = -1;
};
// The game's test bench for the computer's shots: score(ctx, shot) plays the shot out on a COPY of the table with the game's own physics and returns how good it was (1 = the target went in
// the planned pocket, lower = worse, negative = a foul or a scratch).  RefinePoolShot uses it to find how HARD to hit, and the exact line, so the shot really drops on this table's cloth.
struct AIPoolSim { float (*score)(void* ctx, const AIPoolShot& shot) = nullptr; void* ctx = nullptr; };
// ---- TEXAS HOLD'EM (Alt+F12, scene 56).  No-limit hold'em for 2-6 players.  The game owns the deck, the chips, the betting rounds, the side pots and the showdown; GamingAI owns the POLICY: the
// strength of a hand (HoldemHandRank, shared with the showdown so both always agree) and what the computer players do when it is their turn (ChooseHoldemAction: fold, check / call or raise
// to a total, from a sampled estimate of the chance of winning against the pot odds).  Pure functions of their facts: no state, no allocation.  Cards: Hearts ids (suit * 13 + rank, rank
// 0 = two .. 12 = ace), 0 .. 51.  Chip amounts are whole chips. ----
constexpr int kHoldemScene = 56;                        // the scene id of Texas Hold'em
struct AIHoldemFacts {
    int hole[2] = { 0, 1 };                             // the player's two cards
    int board[5] = { -1, -1, -1, -1, -1 }; int boardN = 0;          // the community cards dealt so far (0, 3, 4 or 5)
    int opponents = 1;                                  // players still in the hand besides this one
    int pot = 0;                                        // chips in the middle now (including every bet of this round)
    int toCall = 0;                                     // chips needed to call (already limited to the stack)
    int stack = 0;                                      // this player's chips behind
    int myBet = 0;                                      // what this player has already put in this round
    int minRaiseTo = 0, maxRaiseTo = 0;                 // the legal raise-to totals (maxRaiseTo = all-in); minRaiseTo > maxRaiseTo = no raise possible
    int bigBlind = 50;
    int position = 1;                                   // 0 = early, 1 = middle, 2 = late (the button and the seat before it)
    int difficulty = 1; float noise[4] = {};            // 0 easy .. 3 expert; four uniform random numbers (the style and the dice)
};
struct AIHoldemAction {
    int kind = 1;                                       // 0 = fold, 1 = check / call, 2 = raise (or bet)
    int amount = 0;                                     // for a raise: the total bet to raise TO this round
    float equity = 0.0f;                                // the estimated chance of winning (0 .. 1), for the game's thinking indicator
};
// ---- CONTRACT BRIDGE (Alt+Shift+F2) and UNI-BASH (Alt+Shift+F3).  All computer-player policy for both card games; the game files only report facts.  Pure functions of their facts: no
// state, no allocation.  Bridge cards are Hearts ids (suit * 13 + rank; suits 0 clubs, 1 diamonds, 2 spades, 3 hearts; rank 0 = two .. 12 = ace).  A bridge CALL is 0 pass, 1 double,
// 2 redouble, or 3 + (level - 1) * 5 + denomination (0 clubs, 1 diamonds, 2 hearts, 3 spades, 4 no trumps).  UNI-BASH cards are colour * 16 + kind (colour 0..3, 4 = wild; kind 0..9 digits,
// 10 skip, 11 reverse, 12 draw two, 13 wild, 14 wild draw four). ----
constexpr int kBridgeScene = 58;                        // the scene id of Contract Bridge
constexpr int kUnoScene = 59;                           // the scene id of UNI-BASH
constexpr int kBlackjackScene = 60;                     // the scene id of Black Jack
constexpr int kSlotScene = 61;                          // the scene id of the CPGE Slot Machine
constexpr int kSurroundScene = 62;                      // the scene id of SURROUNDED (Alt+Shift+F4)
constexpr int kBossLeaderScene = 63;                    // the scene id of BOSS LEADER (the 5 key)
constexpr int kDeadlyDiscScene = 64;                    // the scene id of DEADLY DISC (the 4 key)
// ---- SUMMIT WATCH (key 3).  The game reports what its attract-mode climber can see; GamingAI chooses the move.  A pure function of the facts: no state, no allocation. ----
constexpr int kSummitScene = 65;                        // the scene id of SUMMIT WATCH (the 3 key)
// ---- DEADLY DRIVING (key 2).  The game reports the road ahead to its attract-mode driver; GamingAI steers.  A pure function of the facts: no state, no allocation. ----
constexpr int kDeadlyDrivingScene = 66;                 // the scene id of DEADLY DRIVING (the 2 key)
constexpr int kAiDrivingCars = 80;                      // the most vehicles the game reports (all of them)
constexpr int kAiDrivingPlans = 3;                      // crash styles the planner can try: 0 biggest haul, 1 hunt the heavies, 2 fly in off the ramp
struct AIDrivingCar
{
    float dx = 0.0f, dz = 0.0f, vx = 0.0f, vz = 0.0f;   // offset from the player (dz ahead) and its velocity (m/s)
    int   value = 0, id = -1;
    float blast = 9.0f;                                 // reach of its own explosion, metres
    bool  heavy = false, burst = false;
};
struct AIDrivingFacts
{
    float x = 0.0f, z = 0.0f, yaw = 0.0f, speed = 0.0f, roadHalf = 8.0f, junctionZ = 0.0f, rampX = 0.0f, rampZ = 0.0f;
    bool  crashed = false, shockReady = false, hasRamp = false;
    int   plan = 0, lastTarget = -1;                    // the crash style in use, and last frame's choice (so it does not dither)
    float stageT = 0.0f;
    int   count = 0;
    AIDrivingCar car[kAiDrivingCars];
};
struct AIDrivingMove { float steer = 0.0f, push = 0.0f; bool boost = false, brake = false, detonate = false; int target = -1, expected = 0; };
constexpr int kAiSummitHusks = 6, kAiSummitOpen = 12, kAiSummitTake = 8;           // the shortlists the game may fill
struct AISummitSpot {
    int   tile = -1, rocks = 0, energy = 0;
    float height = 0.0f, distance = 0.0f;                // height of the top of its boulders, and tiles from the climber
    float safe = 99.0f;                                 // seconds before a watcher's gaze reaches it (0 = watched now)
    bool  watcher = false, summit = false;              // it holds a watcher that may be taken / it is on the highest ground
};
struct AISummitFacts {
    int   energy = 0, watchersLeft = 0;
    bool  watched = false, warpReady = false, noAbsorb = false;
    float standHeight = 0.0f, standSafe = 99.0f;        // the climber's own ground
    float goalHeight = 0.0f, summitHeight = 0.0f;       // the ground to get above next, and the highest ground
    int   huskCount = 0, openCount = 0, takeCount = 0;
    AISummitSpot husk[kAiSummitHusks], open[kAiSummitOpen], take[kAiSummitTake];
    int   stairTile = -1;                                // the highest step of the level's stair in sight above the climber (-1: none)
    bool  stairHusk = false, stairOpen = false;          // a vessel stands on it / one may be built there
    float stairSafe = 0.0f;                              // seconds before a gaze reaches it
};
enum class AISummitAct { Wait, Absorb, Boulder, Vessel, Transfer, Jump, Warp };
struct AISummitMove { AISummitAct act = AISummitAct::Wait; int tile = -1; };
// ---- DEADLY DISC (key 4).  The game owns the grid, physics and drawing; GamingAI owns the policy (the attract-mode pilot's move) and what the enemy LEARNS about
// the player during the session: which way they tend to run, and which firing tactics actually land (fixed memory, no allocation).
constexpr int kAiDiscTactics = 10;                      // marksman, hunter, fanner, corona, stutter, ricochet, hound, lobber, sower, lancer
constexpr int kAiDiscMoves = 9;                         // (the player's habit histogram: stay, then eight headings)
constexpr int kAiDiscMaxCells = 160 * 112;              // the largest grid the route planner takes
enum : uint8_t { kAiDiscBlocked = 1, kAiDiscGoal = 2, kAiDiscCut = 4, kAiDiscDanger = 8 };  // flags of one cell handed to the planner
struct AIDiscSteer {                                    // the facts for one steering decision.  Headings: 0 +x, 1 +z, 2 -x, 3 -z; option 4 = stand still
    float risk[5] = {};                                 // how much each option runs into shots, marked spots or bodies
    float space[4] = {};                                // room that way, 0 = cannot go
    int   route = -1;                                   // the first step of the planned route (-1: none)
    float x = 0.0f, z = 0.0f;                           // where the pilot is (to notice being stuck)
};
struct AILaneLink { int a, b; float x; };                // a switch of the skiff's beam network: the two beam runs it joins and where it stands
struct AIDiscPilot {                                    // what the attract-mode pilot remembers between frames
    int   heading = -1, route = -1, cell = -1;
    int   quarry = -1;                                  // the prize the skiff pilot is after
    float hold = 0.0f, think = 0.0f, stuck = 0.0f, lastX = 0.0f, lastZ = 0.0f;
};
struct AIDiscLearner {
    float moveUse[kAiDiscMoves] = {};                   // seconds the player has spent on each heading, slowly forgetting
    float fired[kAiDiscTactics] = {};                   // attacks made with each tactic
    float hit[kAiDiscTactics] = {};                     // ...and how many struck the player
    void NoteMove(int move, float dt) {
        if (move < 0 || move >= kAiDiscMoves) return;
        const float keep = 1.0f - (dt < 0.1f ? dt : 0.1f) * 0.15f;
        for (float& m : moveUse) m *= keep;
        moveUse[move] += dt;
    }
    void NoteShot(int tactic) { if (tactic >= 0 && tactic < kAiDiscTactics) fired[tactic] += 1.0f; }
    void NoteHit(int tactic) { if (tactic >= 0 && tactic < kAiDiscTactics) hit[tactic] += 1.0f; }
    int PredictMove() const { int best = 0; for (int i = 1; i < kAiDiscMoves; ++i) if (moveUse[i] > moveUse[best]) best = i; return best; }
    // true once leading the player (hunter / lancer) has proved better than shooting straight at them: marksmen then lead as well
    bool PreferLead() const { return (hit[1] + hit[9] + 1.0f) / (fired[1] + fired[9] + 8.0f) > (hit[0] + 1.0f) / (fired[0] + 8.0f); }
};
// ---- BOSS LEADER (key 5).  The game owns terrain, physics and drawing; GamingAI owns the policy (which job the attract-mode leader hands out, which weapon it
// takes, whom the enemy gunners pick) and what the enemy LEARNS about the player during the session (fixed memory, no allocation).
enum { kAiBossJobBlock = 0, kAiBossJobBuild, kAiBossJobBash, kAiBossJobMine, kAiBossJobDig, kAiBossJobClimb, kAiBossJobFloat, kAiBossJobBomb, kAiBossJobs };
constexpr int kAiBossTactics = 10;                      // the ten ways a shot can be fired (shell, bolt, scatter, cluster, bouncer, drill, airstrike, seeker, fire, mine)
enum class AIBossRescue { None, LeaveRide, TurnBack, Abandon };
struct AIBossCrewFacts {                                // what lies ahead of one walking crew member
    int  wallHeight = 0;                                // 0 = no wall within reach, else its height in cells
    bool wallRock = false;                              // rock cannot be tunnelled
    int  dropDepth = 0;                                 // 0 = floor ahead, else how far down the next floor is (999 = none: death)
    int  count[kAiBossJobs] = {};                       // uses left of each job
    bool climber = false, floater = false;
    bool stuck = false;                                 // no headway for a long while: only now may the crew tunnel or dig a way out
};
struct AIBossTargetFacts { float dist = 0.0f; float hp = 60.0f; int job = -1; };      // one crew member as an enemy gunner sees it (job: what it is busy doing, -1 = walking)
struct AIBossLearner {                                  // the enemy's session memory of how the player plays and which of its own shots work
    float jobUse[kAiBossJobs] = {};                     // how often the player has handed out each job (the gunners go after the favourites)
    float value[kAiBossTactics] = {};                   // running average damage of each tactic
    float aimBias[kAiBossTactics] = {};                 // running average of the sideways miss (cells), taken off the next aim
    void NoteJob(int job) { if (job >= 0 && job < kAiBossJobs) jobUse[job] += 1.0f; }
    void NoteShot(int tactic, float damage, float missX) {
        if (tactic < 0 || tactic >= kAiBossTactics) return;
        value[tactic] += (damage - value[tactic]) * 0.25f;
        if (missX > -30.0f && missX < 30.0f) aimBias[tactic] += (missX - aimBias[tactic]) * 0.30f;      // (a wild miss teaches nothing)
    }
};
// ---- BLACK JACK facts: the computer seats' policy.  Card values: 1 = ace, 2..10. ----
struct AIBlackjackFacts {
    int  total = 0;                                     // the hand's best total
    bool soft = false;                                  // an ace is counting 11
    int  pairValue = 0;                                 // 0 = not a pair, else the value of the paired cards
    int  dealerUp = 10;                                 // the dealer's face-up card
    bool canDouble = false, canSplit = false, canSurrender = false, h17 = false;
    int  difficulty = 2;                                // 0..3: how closely basic strategy is followed
    float noise = 0.0f;                                 // 0..1 from the game's random stream
};
struct AIBlackjackBetFacts { int chips = 0, minBet = 50, maxBet = 500, difficulty = 2; float noise = 0.0f; };
struct AIBridgeCallFacts {
    int hand[13] = {};                                  // the thirteen cards of the seat to call
    const int* calls = nullptr; int nCalls = 0;         // the auction so far; call i was made by seat (dealer + i) & 3
    int dealer = 0, seat = 0, difficulty = 1; float noise[2] = {};
};
struct AIBridgePlayFacts {
    int hand[13] = {}; int n = 0;                       // the hand being played from
    bool legal[13] = {};                                // which of them follow the rules
    int other[13] = {}; int otherN = 0;                 // the other hand this side may look at: the partner (declaring side) or the dummy (defenders)
    bool otherIsPartner = false;
    int trick[4] = {}, trickSeat[4] = {}, trickN = 0;
    int seat = 0, trump = -1, declarer = 0;             // trump is a card suit (0..3) or -1 for no trumps
    uint64_t played = 0;                                // bit per card already played (the cards on the table included)
    int difficulty = 1; float noise[2] = {};
};
struct AIUnoFacts {
    const int* hand = nullptr; int n = 0;
    const bool* legal = nullptr;                        // which cards may be played now
    int colour = 0;                                     // the colour in force
    int nextCount = 7;                                  // cards held by the player who would be next
    int difficulty = 1; float noise[2] = {};
};

// ---- SPACE INVADERS 2026 (Ctrl+Alt+F9).  The game owns the field, the formations and the collisions; GamingAI owns the POLICY: how fast and how fiercely a wave attacks
// (PlanInvaderPace) and how the attract-mode pilot flies (PilotInvader).  Both are pure functions of their facts: no state, no allocation. ----
constexpr int kInvadersScene = 42;                      // the scene id of Space Invaders 2026
constexpr int kVictoriaScene = 67;                     // the scene id of VICTORIA RACING (Shift+F1)
constexpr int kTowersScene = 68;                        // the scene id of CHAOTIC TOWERS (Shift+F2)
// CHAOTIC TOWERS: the game reports what lies ahead of its attract-mode climber; GamingAI chooses the move.  A pure function of the facts.
struct AITowerFacts {
    float toGoal = 0.0f, foeDist = 99.0f;                 // sectors to this floor's way up (signed) and to the nearest creature
    int   up = 0, ride = 0, foeSide = 1;                  // up: 0 open ramp 2 rope break ahead 3 great rope ahead; ride: 0 none 1 lift 2 rope 3 floor 4 crossing
    bool  grounded = true, liftHere = false, liftArrived = false, gapAhead = false, moverGap = false, moverReady = false, ropeReady = false, release = false;   // release: the ride has reached the far side
    bool  jumpNow = false, duckNow = false, waitNow = false, foeLow = false;
};
struct AITowerMove { float x = 0.0f; bool jump = false, duck = false, up = false, fire = false; };
constexpr int kAiLastArcadeScene = 68;                  // the highest arcade scene id: raise it (and add the history id in GamingAI.cpp) with every new game (65 = Summit Watch, 63 = Boss Leader, 62 = Surrounded, 61 = Slot Machine, 60 = Black Jack, 59 = UNI-BASH, 58 = Contract Bridge, 57 = Classic Pinball, 56 = Texas Hold'em, 55 = Pool, 54 = Cribbage, 53 = Five Hundred, 52 = Music Master 2027)
struct AIInvaderPace {
    float speedMul = 1.0f;                              // formation and diver speed multiplier
    float fireInterval = 1.2f;                          // mean seconds between enemy shots
    float shotSpeed = 6.5f;                             // field units a second
    float diveInterval = 6.0f;                          // mean seconds between dives
    int   maxShots = 5;                                 // enemy shots allowed in the air
    float armour = 0.0f;                                // extra hit points per invader: the whole part for all, the fraction as the share carrying one more (ArmourShare)
    float edgeStep = 1.0f;                              // multiplier on the drop a formation takes each time it hits a side
    int   maxDivers = 1;                                // divers allowed at once (a dive-storm wave adds two)
};
struct AIInvaderThreat { float x, y, vx, vy; };
// WAVE TWISTS (bit mask): extra hazards laid over a formation as the game goes on.
enum AIInvaderMod : int { kAiIvBlitz = 1, kAiIvArmoured = 2, kAiIvFrenzy = 4, kAiIvDiveStorm = 8, kAiIvHotShots = 16, kAiIvReinforce = 32, kAiIvSaucerRaid = 64, kAiIvFreeFall = 128 };
constexpr int kAiIvModCount = 8;
struct AIInvaderFacts {
    static constexpr int kMaxThreats = 48;
    AIInvaderThreat threats[kMaxThreats] = {};
    int   threatCount = 0, bombs = 0;
    float shipX = 0.0f, shipY = 0.0f, halfWidth = 15.0f, shipSpeed = 15.0f, targetX = 0.0f;
    bool  haveTarget = false, shieldReady = false;
};
struct AIInvaderOrder { float move = 0.0f; bool fire = false, bomb = false, shield = false; };

// ---- INERTIAL ARENA SHOOTER (Scoptiliptic).  The game reports what is on the field; GamingAI::PilotArenaShip decides what to shoot, when to stay and fight and where to fly to evade.
// Every position is RELATIVE TO THE SHIP in the field's flat logic plane (x, z; the short way round on a wrapping field).  Headings are degrees, 0 = +z, 90 = +x. ----
struct AIArenaShipBody {
    float x = 0, z = 0, x2 = 0, z2 = 0;                 // centre; (x2, z2) is the far end when `segment` (a bolt or a sniper's line)
    float vx = 0, vz = 0;
    float killRadius = 0.9f;                            // the ship dies when its centre is this close (for a ring: its radius now; for a blast: its reach now)
    float hitRadius = 0.6f;                             // how near a shot must pass
    float homing = 0.0f;                                // how fast (per second) its velocity swings toward the ship
    float armTime = 0.0f;                               // seconds during which it is still arriving: harmless, motionless and cannot be hit
    float strikeTime = -1.0f;                           // >= 0: it only hurts around this moment (an announced beam)
    float ringSpeed = 0.0f;                             // > 0: its radius grows at this speed
    float blastRadius = 0.0f;                           // > 0 with ringSpeed: a solid blast disc growing to this size; 0: a thin expanding ring
    float pull = 0.0f;                                  // > 0: drags the ship toward it (gravity well), within pullRange
    float pullRange = 0.0f;
    float value = 0.0f;                                 // worth as a target
    int   id = -1;                                      // stable per object, for target persistence
    bool  segment = false;
    bool  shootable = false;                            // a shot would count now
    bool  objective = false;                            // the wave's objective wants it destroyed
    bool  volatileShot = false;                         // shooting it from here would catch the ship in its blast
};
struct AIArenaShipBlock { float x0, x1, z0, z1; };      // a solid rubber lane, relative to the ship
struct AIArenaShipFacts {
    static constexpr int kMaxBodies = 224, kMaxBlocks = 16;
    AIArenaShipBody bodies[kMaxBodies];
    AIArenaShipBlock blocks[kMaxBlocks] = {};
    int   bodyCount = 0, blockCount = 0;
    float heading = 0, vx = 0, vz = 0;
    float wallLeft = -1.0e6f, wallRight = 1.0e6f, wallBottom = -1.0e6f, wallTop = 1.0e6f;     // where the ship's centre bounces (relative)
    float invulnerable = 0;                             // seconds left
    float turnRate = 230.0f, thrust = 12.0f, drag = 0.12f, maxSpeed = 10.0f, shipRadius = 0.5f;
    float shotSpeed = 15.0f, shotCarry = 0.3f, shotLife = 1.6f, muzzle = 0.9f;
    float caution = 0.5f;                               // 0 bold .. 1 careful
    float dt = 0.016f;
};
struct AIArenaShipMemory { int target = -1; float heading = 0, evadeHold = 0; bool evading = false, thrust = false; };
struct AIArenaShipOrder { float turn = 0.0f; bool thrust = false, fire = false, evading = false; int target = -1; };

// ---- GALAXIAN 2026 / GALAGA 2026 (Ctrl+Alt+F10 / F11): how hard a stage attacks.  The pilot is PilotInvader (the same fixed-screen shooter policy). ----
struct AIGalaxyPace {
    float speedMul = 1.0f;                              // diver and entry speed multiplier
    float diveInterval = 2.6f;                          // mean seconds between attacks
    int   maxDivers = 3;                                // attackers allowed in flight (a leader's escorts may exceed it)
    float fireInterval = 0.9f;                          // mean seconds between a diver's volleys
    float shotSpeed = 7.0f;                             // field units a second
    int   maxShots = 6;                                 // enemy shots allowed in the air
    float beamChance = 0.45f;                           // Galaga: how often an attacking command ship tries a capture
    float armour = 0.0f;                                // extra hit points (modern rules): guards and leaders take all of it, drones and wingmen half
};

// ---- TOADSTER 2026 (Ctrl+Alt+F12): the road-and-river crossing game.  The game owns the lanes, traffic and collisions; GamingAI owns the
// POLICY: how fast and crowded a level is (PlanToadPace) and which way the attract-mode toad hops (PilotToad).  Both are pure functions. ----
constexpr int kAiToadMoves = 5;                         // 0 wait, 1 forward, 2 back, 3 left, 4 right
struct AIToadPace {
    float speedMul = 1.0f;                              // multiplies every lane's speed
    float crowding = 0.0f;                              // 0 .. 1: shorter gaps between vehicles, wider gaps between platforms
    float timeLimit = 45.0f;                            // seconds for one crossing
    float diveShare = 0.0f;                             // share of turtle groups that dive
    int   crocodiles = 0;                               // river lanes that carry a crocodile
    bool  snake = false;                                // a snake patrols the middle bank
    bool  homeCroc = false;                             // a crocodile head appears in the home bays
};
// Everything the attract-mode planner needs about one crossing.  The game answers "would a toad die there then?" through `deadly`
// (x, row, seconds from now, safety margin, airborne = only things that can clip a toad mid-hop); the planner owns the search.
constexpr int kAiToadRows = 17, kAiToadBays = 5;        // largest board and number of home bays
struct AIToadWorld {
    const void* ctx = nullptr;                          // the game's board, passed back to `deadly`
    bool  (*deadly)(const void* ctx, float x, int row, float t, float margin, bool air) = nullptr;
    float drift[kAiToadRows] = {};                      // sideways speed that carries a sitting toad in each row (0 on dry land)
    float bayX[kAiToadBays] = {};
    bool  bayOpen[kAiToadBays] = {};
    int   row = 0, goalRow = 12;
    float x = 0.0f, half = 7.0f, hopSecs = 0.14f;
    int   flyBay = -1;                                  // bonus fly: its bay and the seconds it stays
    float flyLeft = 0.0f;
    int   friendRow = -1;                               // the friend waiting on a log (-1 none): lane and x now
    float friendX = 0.0f;
};

// ---- SQUADRON FIGHTER (Alt+F1): the vertical-scrolling, part-docking shooter.  The game owns the terrain, enemies, collisions and drawing; GamingAI owns
// the POLICY: how hard a level is (PlanCrestaPace) and how the attract-mode ship flies (PilotCresta).  Both are pure functions of plain values. ----
constexpr int kAiCrestaAirKinds = 36;                 // attacker kinds the pace can unlock (the game's TcAirKind order: earliest = simplest)
constexpr int kAiCrestaThreats = 24;                    // nearest dangers the adapter reports to the pilot
struct AICrestaPace {
    float scrollSpeed = 2.2f;                           // world units a second the ground moves under the ship
    float enemySpeed = 1.0f;                            // multiplies every attacker's flight speed
    float fireInterval = 1.9f;                          // mean seconds between one shooter's shots
    float shotSpeed = 5.4f;                             // enemy shot speed, field units a second
    int   maxShots = 24;                                // enemy shots allowed in the air at once
    float waveGap = 2.7f;                               // seconds between air waves
    int   waveSize = 4;                                 // attackers in a typical wave
    int   variety = 4;                                  // attacker kinds in play (1 .. kAiCrestaAirKinds)
    float armour = 0.0f;                                // extra hit points for every attacker and installation
    float groundDensity = 0.4f;                         // 0 .. 1: ground installations per stretch of land / sea
    float bossArmour = 1.0f;                            // multiplies the end-of-area fortress's hit points
    float aimedShare = 0.4f;                            // share of enemy shots aimed at the ship (the rest fly straight down or in patterns)
    float levelLength = 150.0f;                         // scroll distance before the fortress appears
    float waveRush = 0.0f;                              // within an area: extra attacker speed per wave after the 10th (0.04 = +4 % a wave)
    float waveRushCap = 0.0f;                           // ... up to this much extra (1.0 = double speed)
    float bossFire = 1.0f;                              // the fortress's pause between attacks and the gaps inside a burst are multiplied by this (smaller = faster fire)
    float bossShot = 1.0f;                              // the fortress's shots and the warning before its lasers: shot speed multiplier (bigger = faster bullets)
};
struct AICrestaFacts {
    float px = 0.0f, py = 3.0f;                         // the ship, in field units (x across, y up the screen from the bottom edge)
    float halfW = 8.0f, minY = 1.0f, maxY = 11.0f;      // where the ship may fly
    float speed = 7.0f;                                 // the ship's top speed (units a second)
    int   threats = 0;                                  // filled entries below: shots and bodies that kill on contact
    float tx[kAiCrestaThreats] = {}, ty[kAiCrestaThreats] = {}, tvx[kAiCrestaThreats] = {}, tvy[kAiCrestaThreats] = {}, tr[kAiCrestaThreats] = {};
    bool  hasTarget = false; float targetX = 0.0f, targetY = 0.0f;       // what to line up under and shoot
    bool  hasPod = false;    float podX = 0.0f, podY = 0.0f;              // a ship part waiting to be collected
    int   parts = 0;                                    // parts docked (0 .. 4)
    bool  formationReady = false, bossActive = false, phoenix = false;
    float beamX = 0.0f, beamW = 0.0f;                   // a warning / live laser column to keep out of (beamW 0 = none)
};
struct AICrestaOrder { float mx = 0.0f, my = 0.0f; bool fire = true, formation = false; };

// ---- SURROUNDED (Alt+Shift+F4): an open-space survival shooter.  The game owns the ship, the enemies, the collisions and the drawing; GamingAI owns the POLICY: how hard
// the circle is at a given second (PlanSurroundPace), how the attract-mode ship flies out of it (PilotSurround) and which level-up card it takes (ChooseSurroundCard).
// All three are pure functions of plain values: no state, no allocation. ----
constexpr int kAiSurroundKinds = 14;                    // the game's SuKind count (enemy kinds the pace can unlock, simplest first)
constexpr int kAiSurroundThreats = 32;                  // nearest dangers the adapter reports to the pilot
struct AISurroundPace {
    float spawnPerSec = 1.0f;                           // enemies queued per second
    int   maxAlive = 60;                                // the most enemies alive at once (performance cap)
    float hpScale = 1.0f, speedScale = 1.0f, damageScale = 1.0f;   // enemies grow tougher, quicker and harder-hitting as the run goes on ("progressive" enemies)
    float eliteChance = 0.0f;                           // chance a spawn is an elite (double health, bigger cell drop)
    float surgeEvery = 55.0f;                           // seconds between SURGES (a ring, pincer or column of enemies closing in together)
    int   surgeSize = 12;                               // enemies in a surge
    float beaconEvery = 28.0f;                          // seconds between relay beacons
    int   variety = 1;                                  // enemy kinds in play (1 .. kAiSurroundKinds)
};
struct AISurroundFacts {
    float px = 0.0f, pz = 0.0f, speed = 7.4f, hullRatio = 1.0f;
    int   threats = 0;                                  // dangers listed below (enemies and their shots), nearest first
    float tx[kAiSurroundThreats] = {}, tz[kAiSurroundThreats] = {}, tvx[kAiSurroundThreats] = {}, tvz[kAiSurroundThreats] = {}, tr[kAiSurroundThreats] = {};
    bool  hasGlobe = false; float gx = 0.0f, gz = 0.0f; // the nearest energy cell
    bool  hasPick = false;  float pkx = 0.0f, pkz = 0.0f;   // the nearest power-up
    bool  hasBeacon = false; float bx = 0.0f, bz = 0.0f;    // the nearest relay beacon (shot open for a timed power-up)
    bool  hasFoe = false;    float fx = 0.0f, fz = 0.0f;    // the nearest enemy or boss ANYWHERE on the field: the attract ship hunts it constantly so its weapons always have a target
    bool  hopReady = false, burnReady = false;         // Phase Hop / Thruster Burn owned and charged
    int   crowd = 0;                                    // enemies within 4 units
};
struct AISurroundOrder { float mx = 0.0f, mz = 0.0f; bool hop = false, burn = false; };
struct AISurroundCardFacts {
    int   n = 3;
    int   cat[3] = {};                                  // 0 active, 1 passive, 2 enhancement, 3 one-off system
    int   owned[3] = {};                                // the level already owned (0 = a new system)
    bool  allowed[3] = { true, true, true };            // false = no free slot for it
    bool  heal[3] = {}, offence[3] = {}, defence[3] = {};
    float hullRatio = 1.0f; int rerolls = 0; unsigned seed = 1u;
};

// ---- TIME AGENT (Alt+F2): the all-directions dogfight through the eras.  The game owns the planes, collisions and drawing; GamingAI owns the
// POLICY: how hard a level is (PlanTimePace) and how the attract-mode plane flies (PilotTimeAgent).  Both are pure functions of plain values. ----
constexpr int kAiTimeThreats = 24;                      // nearest dangers the adapter reports to the pilot
constexpr int kAiTimeTargets = 12;                      // nearest enemies it may chase
struct AITimePace {
    float foeSpeed = 5.6f;                              // an ordinary fighter's speed (the player cruises at 7.5)
    float turnRate = 70.0f;                             // how fast an enemy can turn, degrees a second (aces 1.5 x, heavies 0.5 x)
    float fireInterval = 2.4f;                          // mean seconds between one enemy's shots
    float shotSpeed = 9.5f;                             // enemy bullet speed
    float lead = 0.2f;                                  // 0 .. 1: how much of the player's motion enemy gunners allow for
    int   maxFoes = 10;                                 // enemies in the sky at once
    int   maxShots = 40;                                // enemy shots in the air at once
    float spawnGap = 1.1f;                              // seconds between new arrivals
    int   killQuota = 48;                               // kills that bring the boss
    int   armour = 0;                                   // extra hits every enemy takes
    float aceShare = 0.1f, heavyShare = 0.07f;          // of new arrivals: share of aces and heavies (the rest are fighters)
    float formationChance = 0.3f;                       // chance a new arrival is a whole V formation of fighters
    float missileShare = 0.3f;                          // from the jet age on: chance an ace or heavy fires a homing missile instead of guns
    float bossArmour = 1.0f;                            // multiplies a boss's hit points
    float bossFire = 1.0f;                              // a boss's pause between attacks and the gaps inside a burst (smaller = faster fire)
    float bossShot = 1.0f;                              // a boss's shot speed multiplier (bigger = faster bullets)
    float bossSpeed = 4.6f;                             // a boss's flying speed
};
struct AITimeFacts {
    float px = 0.0f, pz = 0.0f, heading = 0.0f, speed = 7.5f, turnRate = 220.0f;   // the plane (heading in degrees: 0 = north (+z), 90 = east (+x))
    int   threats = 0;                                  // dangers (shots, enemies, missiles, boss bodies): position, velocity, radius
    float tx[kAiTimeThreats] = {}, tz[kAiTimeThreats] = {}, tvx[kAiTimeThreats] = {}, tvz[kAiTimeThreats] = {}, tr[kAiTimeThreats] = {};
    int   targets = 0;                                  // enemies worth chasing (nearest first)
    float gx[kAiTimeTargets] = {}, gz[kAiTimeTargets] = {};
    bool  hasBoss = false; float bossX = 0.0f, bossZ = 0.0f;
    bool  hasChute = false; float chuteX = 0.0f, chuteZ = 0.0f;
    bool  chuteUrgent = false;                          // the boss waits until every parachutist is rescued: go for the nearest at any range
    int   bombs = 0;                                    // time bombs left
    float boostGauge = 1.0f;                            // the afterburner gauge (0 .. 1)
};
struct AITimeOrder { float heading = 0.0f; bool fire = true, bomb = false, boost = false; };

// ---- HIGH RISE AGENT 2027 (Alt+F3): a side-on spy shooter through a cut-away tower block.  The game owns the building, the elevators, the bullets
// and the drawing; GamingAI owns the POLICY: how hard a building is (PlanRisePace), how a security agent hunts the player (ChooseRiseFoe) and how the
// attract-mode agent plays (PilotRise: hunt, duck, shoot, collect every secret file, reach the getaway car).  All pure functions of plain values. ----
constexpr int kRiseScene = 48;                          // the scene id of High Rise Agent 2027
constexpr int kAiRiseFoes = 8;                          // nearest enemies on the agent's floor the adapter reports
constexpr int kAiRiseShots = 8;                         // nearest enemy bullets on the agent's floor
constexpr int kAiRiseCars = 4;                          // elevators the agent may ride
struct AIRisePace {
    float foeSpeed = 2.2f;                              // an enemy's walking speed (units a second; the agent walks at 4.2)
    float fireGap = 1.9f;                               // mean seconds between one enemy's shots
    float aimTime = 0.60f;                              // seconds an enemy takes to raise his gun before the first shot of a sighting
    float shotSpeed = 9.0f;                             // enemy bullet speed
    float duckShare = 0.25f;                            // share of enemy shots fired from a crouch (low: jump them)
    float dodge = 0.25f;                                // chance an enemy ducks / jumps the agent's bullet when he sees it coming
    int   maxFoes = 4;                                  // enemies inside the building at once
    float spawnGap = 3.4f;                              // seconds between enemies stepping out of doors
    int   armour = 0;                                   // extra hits every enemy takes
    int   kinds = 1;                                    // enemy kinds unlocked (1 .. 6)
    float alarmSecs = 120.0f;                           // seconds in a building before the alarm goes off (enemies then come twice as fast)
    float squatTime = 0.3f;                             // an enemy must have been squatting this long before he may fire a LOW shot (the agent's cue to jump)
};
struct AIRiseFoeFacts {
    int   floor = 0; float x = 0.0f; int kind = 0;      // the enemy (kind 0 .. 6)
    int   face = 1;                                     // the way he faces (+1 right, -1 left)
    int   playerFloor = 0; float playerX = 0.0f;        // the agent
    bool  playerDucking = false, playerAirborne = false, playerHidden = false;     // hidden: inside a door / car, or out of sight
    float light = 1.0f;                                 // 0 .. 1: light where the enemy stands (in the dark he sees less and aims slower)
    float stairDownX = 1.0e9f, stairUpX = 1.0e9f;      // on his floor: where the stair down starts / where the stair up starts (1e9 = none)
    float gunReady = 0.0f;                              // seconds until his gun may fire again
    float aimed = 0.0f;                                 // seconds he has held the agent in his sights
    bool  incomingHigh = false, incomingLow = false;    // one of the agent's bullets will reach him within 0.4 s at head / knee height
    float time = 0.0f; int id = 0;                      // game clock and a per-enemy number (varies the behaviour)
    float range = 7.0f;                                 // the distance he likes to fight at
    float walkSpeed = 2.0f;                             // his walking speed (units a second): weighs the stairs against the lifts
    bool  onScreen = true;                              // he is in the player's view: an enemy may only aim and fire while he can be seen on screen
    float crouchedFor = 0.0f;                           // seconds he has been squatting (0 standing): a low shot needs pace.squatTime of it first
    // THE ELEVATORS: riding one (inCar: the car's floor, fractional, and its span), or those serving his floor that he may board (not the agent's,
    // not full): x, where the car is, its span, and whether it stands open and level with his floor now.
    bool  inCar = false; float carFloor = 0.0f; int carLo0 = 0, carHi0 = 0;
    int   cars = 0;
    float carX[kAiRiseCars] = {}, carPos[kAiRiseCars] = {}; int carLo[kAiRiseCars] = {}, carHi[kAiRiseCars] = {}; bool carHere[kAiRiseCars] = {};
};
// car: board car `car` (an index into the facts' list) now; rideTo: the floor the car he rides (or boards) should take him to; exitCar: step out now.
struct AIRiseFoeOrder { int move = 0; int climb = 0; int face = 1; bool duck = false, jump = false, fire = false, fireLow = false, aiming = false; int car = -1, rideTo = -1; bool exitCar = false; };
struct AIRiseFacts {
    int   floor = 0, floors = 1; float x = 0.0f; int face = 1;      // the agent: floor (0 = the garage), position, facing
    bool  ducking = false, airborne = false, inCar = false, busy = false;   // busy: on stairs / inside a door / on the rope - no orders wanted
    float carFloor = 0.0f;                              // the floor (fractional) of the car he rides
    int   foes = 0;                                     // enemies on his floor (dx = enemy x - agent x)
    float foeDx[kAiRiseFoes] = {}; bool foeAiming[kAiRiseFoes] = {}, foeDucking[kAiRiseFoes] = {}, foeUnderLamp[kAiRiseFoes] = {};
    int   shots = 0;                                    // enemy bullets on his floor coming his way: dx, speed toward him, height above the floor
    float shotDx[kAiRiseShots] = {}, shotV[kAiRiseShots] = {}, shotY[kAiRiseShots] = {};
    int   goalFloor = 0; float goalX = 0.0f;           // the next objective (a secret door, or the getaway car), chosen by the adapter
    float stairDownX = 1.0e9f, stairUpX = 1.0e9f;      // on his floor (1e9 = none)
    int   cars = 0;                                     // elevators serving his floor: x, lowest / highest floor, where the car is now, doors open and level with his floor
    float carX[kAiRiseCars] = {}, carPos[kAiRiseCars] = {}; int carLo[kAiRiseCars] = {}, carHi[kAiRiseCars] = {}; bool carHere[kAiRiseCars] = {};
    float walkSpeed = 4.2f, time = 0.0f;
};
struct AIRiseOrder { float mx = 0.0f; bool up = false, down = false, jump = false, fire = false; };

// ---- VAULT RUNNER 2026 (Alt+F5): a dig-and-trap platform game on a 28 x 16 grid of bricks, ladders and hand bars.  The game owns the grid, the holes,
// the gold and the drawing; GamingAI owns the POLICY: how hard vault 1 .. 2000 is (PlanVaultPace), how one warden chases the runner through the grid
// (ChooseVaultGuard: a breadth-first route search with falls, skill-weighted against a greedy chase) and how the attract-mode runner plays
// (PilotVault: gold first, digs a hole in front of a warden closing in, avoids the cells round the wardens, then the escape ladder).
// The grid is passed as a NAVIGATION MAP: one byte of kAiVault* flags per cell, row 0 at the top, owned by the caller (no copy, no allocation). ----
constexpr int kVaultScene = 49;                         // the scene id of Vault Runner 2026
constexpr int kAiVaultCols = 28, kAiVaultRows = 48;     // the grid's MOST: a vault uses all 28 columns and its own bottom AIVaultPace::rows rows (16 at vault 1 .. 48 at 2000);
                                                        // the rows above its top (AIVaultFacts::topRow) are solid rock
constexpr int kAiVaultGold = 40, kAiVaultGuards = 16;   // most gold cells / wardens the pilot's facts carry
enum AIVaultCell : uint8_t {
    kAiVaultSolid = 1,                                  // a brick or stone (blocks every move)
    kAiVaultLadder = 2,                                 // a ladder (climb up / down; supports)
    kAiVaultBar = 4,                                    // a hand bar (hang and move sideways; supports)
    kAiVaultHole = 8,                                   // a dug hole (open: a warden who falls in is trapped; the runner falls through)
    kAiVaultTrap = 16,                                  // a false brick (looks solid, falls away under foot)
    kAiVaultHead = 32,                                  // a warden trapped in this cell: his head can be stood on
    kAiVaultGuard = 64,                                 // a free warden stands in (or moves into) this cell
    kAiVaultBrick = 128                                 // diggable brick (with Solid while intact)
};
struct AIVaultPace {
    int   rows = 16;                                    // the vault's HEIGHT in rows (16 .. 48): taller vaults hold more storeys - a bigger, more complex field
    float speedRatio = 0.55f;                           // a warden's speed as a share of the runner's (rises every vault, never reaches 1)
    int   guards = 2;                                   // wardens in the vault
    float trapSecs = 2.6f;                              // seconds a warden stays in a hole before he climbs out
    float holeSecs = 7.0f;                              // seconds a dug hole stays open before it fills back in
    float respawnSecs = 2.5f;                           // seconds before a buried warden reappears at the top
    float pickupChance = 0.3f;                          // chance a warden picks up gold he walks over
    int   carryCells = 8;                               // cells he carries it before he may drop it
    float skill = 0.6f;                                 // 0 .. 1: share of decisions taken by the full route search (the rest chase greedily)
    float barkGap = 6.0f;                               // seconds between a warden's shouts
    int   kinds = 1;                                    // the first five kinds' unlock count (informative: Vault Runner's own 24-kind table decides - VrKindsUnlocked)
};
struct AIVaultGuardFacts {
    const uint8_t* nav = nullptr;                       // kAiVaultCols x kAiVaultRows flag bytes, row 0 at the top
    int   col = 0, row = 0;                             // the warden's cell
    int   playerCol = 0, playerRow = 0;                 // the runner's cell (where he will land, if he is falling)
    int   id = 0; float time = 0.0f;                    // a per-warden number and the game clock (vary the choices)
    float skill = 0.6f;                                 // the pace's skill (kinds shift it a little)
};
struct AIVaultGuardOrder { int dx = 0, dy = 0; };       // one cell step: dx -1 / +1, dy -1 up / +1 down; (0, 0) = wait
struct AIVaultFacts {
    const uint8_t* nav = nullptr;
    int   col = 0, row = 0, face = 1;                   // the runner's cell and facing
    int   golds = 0; int goldCol[kAiVaultGold] = {}, goldRow[kAiVaultGold] = {};          // gold still lying in the vault
    int   guards = 0; int guardCol[kAiVaultGuards] = {}, guardRow[kAiVaultGuards] = {};   // the wardens
    bool  guardTrapped[kAiVaultGuards] = {}, guardCarry[kAiVaultGuards] = {};
    bool  escapeOpen = false;                           // every bar is taken: the escape ladder stands; row topRow is the exit
    int   topRow = 0;                                   // the vault's top row (kAiVaultRows - pace rows): the rows above it are rock
    float time = 0.0f;
};
struct AIVaultOrder { int dx = 0, dy = 0, dig = 0; };   // a step (as AIVaultGuardOrder) and a dig: -1 left, +1 right, 0 none

// ---- THE RUNNER'S LEARNING (Vault Runner attract mode).  The adapter keeps ONE AIVaultMemory for the session and reports what happens
// (BeginVaultRun at every vault, LearnVault on events); every rule of how it learns and adapts lives in GamingAI.cpp.
//  * STYLES - a four-armed bandit (UCB1 plus a seeded exploration roll, re-chosen every vault): GREEDY takes the nearest gold; CAUTIOUS keeps two
//    cells from the wardens and weighs the danger map hardest; TRAPPER digs early and from further off and baits wardens along its storey;
//    SWEEPER clears the highest storey first.  Gold, traps and burials score the style in use up; being CAUGHT or STUCK scores it down hard and
//    swaps it at once; clearing a vault scores it up strongly.  Fast learning rate (0.3), so a few vaults are enough to show a preference.
//  * DANGER MAP - where the runner was caught in this vault (spread to the neighbouring cells): routes and targets avoid those cells after a death.
//  * VISIT MAP - recent visits, decaying: a hot cell means a loop; a loop or 14 s without gold swaps the style and commits to a random target.
//  * SEED - a fresh seed every vault breaks ties among targets and flight steps, so no two runs follow the same path.
constexpr int kAiVaultStyles = 4;
enum AIVaultStyle : uint8_t { kAiVaultGreedy = 0, kAiVaultCautious, kAiVaultTrapper, kAiVaultSweeper };
enum AIVaultEvent : uint8_t { kAiVaultEvGold = 0, kAiVaultEvTrap, kAiVaultEvBury, kAiVaultEvCaught, kAiVaultEvCleared };
struct AIVaultMemory {
    float    value[kAiVaultStyles] = { 0.60f, 0.55f, 0.55f, 0.50f };          // the learned worth of each style (0.05 .. 1.5)
    int      tries[kAiVaultStyles] = {};                                       // times each style was chosen
    int      style = kAiVaultGreedy, runs = 0;                                 // the style in use; vaults begun this session
    uint32_t seed = 1u;                                                        // this vault's seed (tie-breaks, exploration rolls)
    float    danger[kAiVaultCols * kAiVaultRows] = {};                         // caught here in this vault (1 per capture, half on the neighbours)
    float    visit[kAiVaultCols * kAiVaultRows] = {};                          // recent visits (decay about 12 % a second)
    int      lastCell = -1, target = -1;                                       // the cell last seen; the committed target cell (-1 none)
    float    lastTime = 0.0f, sinceGain = 0.0f, targetT = 0.0f, wander = 0.0f; // clock; seconds since gold; target commitment left; random-target time left
};

// ---- SPEED RAIDER 2026 (Alt+F6): a horizontally scrolling hover-racer shoot-'em-up down 2000 ever longer, ever faster armoured tracks.  The game
// owns the track, the walls, the guns, collisions and drawing; GamingAI owns the POLICY: how hard track 1 .. 2000 is (PlanSpeedPace), how a
// RIVAL RAIDER steers and fires (SteerSpeedRival) and how the attract-mode raider drives (PilotSpeed).  The driving decision is shared: both
// rate kAiSpeedLanes lanes across the track ahead (walls, solid guns, the rails, incoming shots, the target to line up on) and steer to the
// cheapest, which keeps the demo and the rivals honest - they see only the facts the adapter reports, never the game's own state. ----
constexpr int kSpeedScene = 51;                         // the scene id of Speed Raider 2026
constexpr int kAiSpeedKinds = 28;                       // track hazard kinds the pace unlocks (the game's ZrKind order: earliest = simplest)
constexpr int kAiSpeedBlocks = 24;                      // solid things ahead the adapter reports (walls, guns, mines, crushers ...)
constexpr int kAiSpeedThreats = 24;                     // enemy shots near the raider the adapter reports
constexpr int kAiSpeedLanes = 15;                       // lanes rated across the track
constexpr int kAiSpeedLook = 4;                         // track samples ahead (centre line and half width at dx = 0, 5, 10, 15)
struct AISpeedPace {
    float scroll = 9.0f;                                // cruising speed of the track, units a second
    float trackLength = 260.0f;                         // start line to finish line, units
    float density = 0.35f;                              // 0 .. 1: chance that a stretch of track holds a feature
    float gapWidth = 3.2f;                              // the narrowest opening a wall row leaves
    float narrow = 0.0f;                                // 0 .. 1: how hard the track pinches in
    float curve = 0.0f;                                 // sideways swing of the centre line (units)
    float fireInterval = 2.4f;                          // mean seconds between one gun's shots
    float shotSpeed = 9.0f;                             // enemy shot speed (units a second, relative to the track)
    float armour = 0.0f;                                // extra hit points for every gun, drone and rival
    int   variety = 3;                                  // hazard kinds in play (1 .. kAiSpeedKinds)
    float rivalSkill = 0.4f;                            // 0 .. 1: how well rivals dodge and how often they fire
    float laserCycle = 4.0f;                            // seconds between laser-gate discharges
    float scrollRise = 0.15f;                           // how much faster the track runs at the finish line than at the start (0.15 = +15 %)
    // ENEMY FLEETS (interceptor V's, gunships, bombers) run on their own schedule from track 1, separate from 'variety':
    int   fleetKinds = 1;                               // 1 .. 3 fleet types in play: interceptors, + gunships, + bombers
    float fleetChance = 0.08f;                          // 0 .. 1: chance that a 12-unit stretch of track brings a fleet in
    float fleetSize = 1.0f;                             // x the ships in a fleet (interceptor V of 3-5 at 1.0, up to 12)
    float fleetSpeed = 1.0f;                            // x the fleet ships' flying speed and weave
    float fleetFire = 1.0f;                             // x the fleet ships' time between shots (smaller = more shooting)
    float reverseChance = 0.03f;                        // 0 .. 1: chance a 12-unit stretch holds a REVERSE pad (throws the raider backwards)
    int   capitalKinds = 0;                             // 0 .. 2 CAPITAL SHIPS in play: drone carrier, + dreadnought (one at a time, on their own schedule)
    float capitalChance = 0.0f;                         // 0 .. 1: chance a 12-unit stretch brings a capital ship in (when none is up)
};
struct AISpeedFacts {
    float z = 0.0f;                                     // the raider's position across the track (+ = the far side, up the screen)
    float speed = 9.0f;                                 // its speed along the track (units a second)
    float strafe = 7.0f;                                // its top sideways speed
    float centre[kAiSpeedLook] = {}, halfW[kAiSpeedLook] = { 6.0f, 6.0f, 6.0f, 6.0f };   // the track ahead at dx = 0, 5, 10, 15
    int   blocks = 0;                                   // filled entries: solid things ahead (dx = how far ahead, z0 .. z1 = the span they block)
    float bx[kAiSpeedBlocks] = {}, bz0[kAiSpeedBlocks] = {}, bz1[kAiSpeedBlocks] = {};
    bool  bhop[kAiSpeedBlocks] = {};                    // low enough to hop over (or shoot through)
    bool  blethal[kAiSpeedBlocks] = {};                 // a hard wall: touching it is the end of the raider
    int   threats = 0;                                  // enemy shots: position relative to the raider (dx along, dz across) and velocity relative to it
    float tx[kAiSpeedThreats] = {}, tz[kAiSpeedThreats] = {}, tvx[kAiSpeedThreats] = {}, tvz[kAiSpeedThreats] = {};
    bool  hasTarget = false; float targetZ = 0.0f;     // something to line up on and shoot
    bool  hasPickup = false; float pickupZ = 0.0f, pickupDx = 0.0f;
    float chaseZ = 0.0f, aggression = 0.0f;             // a rival: the player's lane and how keenly it rides into it (0 = never)
    float energy = 1.0f;                                // 0 .. 1
    bool  hopReady = true, abilityReady = false, laserLive = false;
    float laserDx = 99.0f;                              // a laser gate ahead (live or charging): how far ahead
};
struct AISpeedOrder { float mz = 0.0f, throttle = 0.0f; bool fire = true, hop = false, ability = false; };

// ---- MUSIC MASTER 2027 (Alt+F8): a rhythm game played on a real MIDI instrument (guitar, bass, e-drums, keytar or piano keyboard) to the radio's
// mp3 songs.  The game owns the song analysis (the song split into drum / bass / guitar / keys parts, each event with a detail tier, plus a
// chord track), the note highway, the MIDI input, scoring and drawing; GamingAI owns the POLICY: which detail tiers, how many chord tones, how
// dense and how strict a chart is for an instrument at a difficulty (PlanMusicChart) and how the attract-mode musician plays it
// (PilotMusic).  Both are pure functions of their facts: no state, no allocation.  The pilot's timing error and its rare misses are a HASH of each
// note's id, so the same note is always played the same way and the demo never jitters from frame to frame. ----
constexpr int kMusicScene = 52;                         // the scene id of Music Master 2027
constexpr int kAiMusicLanes = 88;                       // lanes one frame of facts can carry: 3 - 5 on the highway instruments, up to 88 piano keys
struct AIMusicChart {
    int   lanes = 5;                                    // highway lanes in use (piano: 25 keys)
    float minGap = 0.25f;                               // seconds between two chart notes at least (a chord's notes share one time)
    int   tierMax = 3;                                  // the part's DETAIL TIERS charted: 0 EASY (its bones: strong notes on the beat) .. 3 EXPERT (the whole part)
    int   chordMax = 1;                                 // notes struck together at most (1 = single notes; a detected chord gives up to this many of its tones)
    float sustainMin = 0.6f;                            // a note whose tone rings at least this long (s) becomes a sustained note
    float window = 0.13f;                               // the hit window either side of a note (s): the harder the difficulty, the stricter
    float drain = 0.05f;                                // ROCK METER lost per missed note (PLAY mode fails the song when it is empty)
    float gain = 0.02f;                                 // rock meter won back per hit
    bool  whiteKeysOnly = false;                        // piano EASY: only the white keys
    int   multMax = 4;                                  // the highest score multiplier (the bass reaches 6)
};
struct AIMusicFacts {
    int      lanes = 5;
    float    skill = 0.85f;                             // 0 sloppy .. 1 flawless
    float    dueIn[kAiMusicLanes] = {};                 // seconds until the next pending note of each lane (large = none)
    float    holdFor[kAiMusicLanes] = {};               // that note's sustain length (0 = a tap)
    uint32_t noteId[kAiMusicLanes] = {};                // a stable id of that note (the timing error is a hash of it)
    float    holdLeft[kAiMusicLanes] = {};              // seconds still to go of the sustain being held in the lane (0 = none)
    float    surge = 0.0f;                              // the SURGE meter 0 - 1
    bool     surgeActive = false;
    int      denseAhead = 0;                            // notes due in the next two seconds (when spending surge pays most)
};
struct AIMusicOrder { bool press[kAiMusicLanes] = {}; bool hold[kAiMusicLanes] = {}; bool surge = false; };

// ---- TERROR LIGHT (Alt+F7): an isometric action role-playing dungeon crawler through 5000 fogged, lit floors.  The game owns the floors, the
// rules, the items and the drawing; GamingAI owns the POLICY: how hard floor 1 .. 5000 is (PlanTerrorFloor), how one demon fights this moment
// (ChooseTerrorFoe: chase along the flow field, strafe, kite, retreat, attack, use its second attack), the shared grid pathing (BuildTerrorFlow /
// TerrorFlowStep: a breadth-first FLOW FIELD over the floor's navigation map - one search serves every demon) and how the attract-mode hero plays
// (PilotTerror: drink, fight with the best skill in reach, loot, solve the floor's puzzle, explore the fog, take the stairs).
// The floor is passed as a NAVIGATION MAP: one byte of kAiTerror* flags per tile, row-major (z * w + x) for the
// floor's own width and height (the floors grow with depth, up to kAiTerrorMaxSide a side), owned by the caller. ----
constexpr int kTerrorScene = 50;                        // the scene id of Terror Light
constexpr int kAiTerrorMaxSide = 2048;                 // the largest floor grid a side (the facts carry the floor's own w x h)
// A FLOW FIELD: steps from every reached tile to one goal (0xFFFF = not reached).  Sized to the floor on first use (Fit inside BuildTerrorFlow).
// A search may be bounded by REACH (steps): only the tiles it touched are listed, and only they are reset by the next search, so a bounded
// search on a 2048 x 2048 floor costs what it reaches, not the floor's 4 million tiles.
struct AITerrorField
{
    std::vector<uint16_t> dist;                         // per tile, row-major; 0xFFFF everywhere the last search did not reach
    std::vector<int>      touched;                      // the tiles the last search reached, in breadth-first order (also its queue)
    int w = 0, h = 0;
    uint16_t At(int i) const { return (i >= 0 && i < static_cast<int>(dist.size())) ? dist[i] : static_cast<uint16_t>(0xFFFFu); }
};
constexpr int kAiTerrorFoes = 16, kAiTerrorTargets = 12, kAiTerrorSkills = 6, kAiTerrorAvoids = 8, kAiTerrorDangers = 12;
enum AITerrorCell : uint8_t {
    kAiTerrorWalk = 1,                                  // open floor (demons and the hero)
    kAiTerrorExplored = 2,                              // the hero has seen this tile (the fog has lifted)
    kAiTerrorHazard = 4,                                // a trap or an elemental pool: passable, but avoid it
    kAiTerrorDoor = 8,                                  // a closed door: the hero opens it by walking in; demons wait behind it
    kAiTerrorGate = 16,                                 // the floor puzzle's shut iron gate (nobody passes)
    kAiTerrorStairs = 32,                               // the stairs down
    kAiTerrorGoal = 64,                                 // something worth walking to (loot, a lever, the next rune plate, a chest, a shrine)
    kAiTerrorVisible = 128                              // in the hero's sight now
};
// A floor's pressure.  The game scales every demon by the floor's monster level (1 + (floor - 1) / 20); the pace adds the difficulty and a gentle
// climb on top: more demons, more champions, more traps and pools, and smarter, more aggressive fighting the deeper the hero goes.
struct AITerrorPace {
    float hpMul = 1.0f, dmgMul = 1.0f, speedMul = 1.0f;  // demon life / damage / speed multipliers
    float aggression = 0.5f;                            // 0 .. 1: how readily demons close in rather than kite or flee
    float champShare = 0.04f;                           // chance a pack is led by a CHAMPION (an elite with an affix)
    float castRate = 1.0f;                              // demons' attack-rate multiplier
    float xpMul = 1.0f, lootMul = 1.0f;                 // experience and treasure multipliers
    float trapDmg = 1.0f;                               // trap damage multiplier
    int   monsters = 30, packMax = 4, traps = 4, hazards = 1;   // demons on the floor, the largest pack, traps, elemental pools
    float monsterLevel = 1.0f;                          // the floor's monster level (informative: the game's own formula)
};
// One demon's view of the fight this frame.  dx / dz: from the demon to the hero (world units); flowX / flowZ: the next step along the flow field
// toward the hero (unit vector, 0 when there is none); sight: a clear line to the hero; range / range2: the reach of its first / second attack
// (range2 0 = none); ready / ready2: those attacks are off cooldown.
struct AITerrorFoeFacts {
    float dx = 0, dz = 0, dist = 0, flowX = 0, flowZ = 0;
    bool  sight = false, ranged = false, ready = false, ready2 = false, enraged = false;
    float range = 1.5f, range2 = 0.0f, hp = 1.0f, heroHp = 1.0f, aggression = 0.5f, time = 0.0f;
    int   boss = 0, allies = 0, id = 0;
};
enum AITerrorAct : uint8_t { kAiTerrorIdle = 0, kAiTerrorChase, kAiTerrorStrafe, kAiTerrorRetreat, kAiTerrorAttack, kAiTerrorSpecial };
struct AITerrorFoeOrder { int act = kAiTerrorIdle; float mx = 0, mz = 0; };            // what to do, and which way to walk (unit vector, world x / z)
// The attract-mode hero's view.  foes: the demons in sight (position, life share, boss rank); targets: tiles worth walking to, already in the
// order the game wants them taken (the next rune plate only), with their kind (0 loot, 1 lever, 2 rune plate, 3 chest, 4 shrine, 5 urn);
// stairs: the stairs' tile when explored and open (-1 otherwise); skill*: which skills are usable now and how far each reaches.
struct AITerrorFacts {
    const uint8_t* nav = nullptr;
    int   w = 64, h = 64;                                // the floor's grid (nav is w x h)
    float x = 0, z = 0, tile = 2.0f, hp = 1, mp = 1, time = 0, dt = 0.016f;
    int   hpPotions = 0, mpPotions = 0, stairs = -1;
    bool  ranged = false;
    bool  skillReady[kAiTerrorSkills] = {}; float skillRange[kAiTerrorSkills] = {}; bool skillArea[kAiTerrorSkills] = {};
    int   foes = 0; float foeX[kAiTerrorFoes] = {}, foeZ[kAiTerrorFoes] = {}, foeHp[kAiTerrorFoes] = {}; int foeBoss[kAiTerrorFoes] = {};
    int   targets = 0; int targetTile[kAiTerrorTargets] = {}, targetKind[kAiTerrorTargets] = {};
    // tiles never to step on (the rune plates out of turn: a wrong step resets the puzzle and shocks the hero) - routes and lanes go round them
    int   avoids = 0; int avoidTile[kAiTerrorAvoids] = {};
    // DANGER ZONES on the ground now (the demons' fire, frost, poison and lightning pools, novas about to burst): circles to get out of
    int   dangers = 0; float dangerX[kAiTerrorDangers] = {}, dangerZ[kAiTerrorDangers] = {}, dangerR[kAiTerrorDangers] = {};
};
// mx / mz: the walk (world x / z, unit or 0); foe: the demon to attack (index into the facts' foes, -1 none) with skill (0 .. 5) aimed at aimX / aimZ;
// potion: 1 drink healing, 2 drink mana, 0 none.
struct AITerrorOrder { float mx = 0, mz = 0, aimX = 0, aimZ = 0; int foe = -1, skill = 0, potion = 0; };
// The attract-mode hero's memory (one per session, held by the game): its walking goal, how long it has been committed to it, the stuck watch and
// the route search's scratch (steps from the hero to every tile).
struct AITerrorMemory {
    int      goal = -1, lastTile = -1, goalKind = -1;
    float    goalT = 0.0f, stuckT = 0.0f, lastTime = -1.0f, potionT = 0.0f;
    uint32_t seed = 1u;
    // the PUSH WATCH: the hero asked to walk but did not move (a corner, a pillar, a demon's body).  pushT counts it up; past 0.35 s the hero
    // follows the route (not the straight line) for routeT seconds and squares up on its tile first.
    float    lastX = 0.0f, lastZ = 0.0f, pushT = 0.0f, routeT = 0.0f;
    bool     lastMove = false;
    float    visit[4096] = {};                          // recent visits, hashed by tile (any floor size): routes prefer fresh ground
    AITerrorField field;                                // scratch: steps from the hero (bounded search)
    // THE GOAL'S SOURCE: the target tile itself.  goal is the tile to stand on - the target's own tile, or for a solid target (the iron gate)
    // its nearest reachable neighbour, from which the hero pushes into it.
    int      goalSrc = -1;
    // THE BAN LIST: goals given up for a while - reached but still there (loot the pack will not take, a corner that looked like fog), not
    // getting nearer for 4 s, or stuck on one tile for 2 s.  Without it the hero ping-pongs between two such goals for ever.
    int      ban[8] = { -1, -1, -1, -1, -1, -1, -1, -1 };
    float    banT[8] = {};
    // THE PROGRESS WATCH: the fewest steps to the goal seen since it was chosen, and the seconds since that last improved
    uint16_t bestSteps = 0xFFFFu;
    float    progT = 0.0f;
    // THE FAR SEARCH: when nothing lies within the bounded search (a big floor, explored all round), the whole floor is searched (at most
    // every 1.5 s, wideT) and the far goal gets its own field (farField, built from the goal, farFor = its tile) for the hero to walk down.
    AITerrorField farField;
    int      farFor = -1;
    float    wideT = 0.0f;
    // THE RETREAT: low on life with no potion to drink and demons close - fall back (flee) until life is back over 60% or nothing is near
    bool     flee = false;
    // the current goal needed the hazard tiles (no route round them): the walking search then allows them
    bool     hazOk = false;
    // THE ROUTED RETREAT: where the hero falls back to (fleeGoal: the reachable tile, within 24 steps, that keeps farthest from the demons for
    // the walk), re-chosen every 0.75 s (fleeT), and that tile's own field (fleeField) to walk down - a retreat that follows corridors instead
    // of backing into a corner
    int      fleeGoal = -1;
    float    fleeT = 0.0f;
    AITerrorField fleeField;
    // THE REST: no demon in sight and life (or a caster's mana) low - the hero stands still to recover (regeneration runs four times faster
    // 5 s after the last hit) before walking into the next pack; restT caps it
    bool     rest = false;
    float    restT = 0.0f;
};

// ================================================================================================
//  STEADY AIM and WARP POLICY (any pilot that flies to a goal in 3D: a player's autopilot, a demo pilot, an NPC trader).  World space, value-only.
// ================================================================================================
// STEADY AIM: a ship's velocity chases its nose with a lag, so aiming the nose straight at the goal makes it DRIFT sideways at speed, and an obstacle-avoidance waypoint can flip from one side of a body to the
// other between frames.  SteadyAim subtracts the sideways part of the velocity from the aim (velocity compensation: the VELOCITY, not the nose, closes on the goal) and low-passes the result (about 0.14 s);
// a gap of more than 0.25 s between calls (a new trip) restarts the smoothing.  Keep one AISteadyAim per pilot.
struct AISteadyAim { float wx = 0, wy = 0, wz = 1, lastTime = -1.0e9f; };
struct AISteadyAimFacts
{
    float gx = 0, gy = 0, gz = 1;           // direction to the goal or to the avoidance waypoint (any length), world space
    float vx = 0, vy = 0, vz = 0;           // the pilot's velocity, world space
    float dist = 0, arrive = 100;           // metres to the goal; inside 2 x arrive no compensation is applied (the final approach is flown on the nose)
    float time = 0, dt = 0.016f;            // game clock and the frame's dt
};
// WARP POLICY: one steady rule for a drive that takes seconds to spin up.  A trip longer than engageDist uses the drive once the pilot is roughly lined up (steerDemand < 0.25); the drive is dropped only
// on arrival (inside dropDist), when it is no longer allowed (a fight), or when an obstacle is really close - and an obstacle drop locks the drive out for lockSeconds so it cannot flicker on and off.
struct AIWarpMemory { float lockUntil = 0; };
struct AIWarpFacts
{
    float time = 0, dist = 0, steerDemand = 0;          // game clock, metres to the goal, how hard the pilot is still turning (0..1, the |yaw| order)
    float engageDist = 4500.0f, dropDist = 3000.0f, lockSeconds = 10.0f;
    bool cruising = false, charging = false, allowed = true, obstacleClose = false;
};
// ---- CLASSIC PINBALL (scene 57).  The game owns the rules (600 Hz ball, flippers, plunger, tilt, missions); GamingAI owns the POLICY for the
// attract-mode player: which flipper to fire and when, and how long to hold the plunger.  Facts are what PinballPlay.inl's PnAiDrive reports
// (up to four live balls, the flipper pivots, the hold timers it already keeps); the answer is the three buttons plus the updated timers, so the
// policy stays pure and allocation-free and the game stays in charge of the physics.  Table space: x across (0 = left rail), y DOWN (0 = top).
// The AI nudges only to free a ball that has been stuck in one spot, and never when the push could tilt the table. ----
constexpr int kPinballScene = 57;                        // the scene id of Classic Pinball (Alt+Shift+F1)
struct AIPinballFacts {
    float x[4] = {}, y[4] = {}, vx[4] = {}, vy[4] = {};     // live balls (ramp < 0, not held in the saucer), table space
    bool  inLane[4] = {};                                  // the ball is still in the plunger lane
    int   ballN = 0;                                       // balls reported (0..4)
    float pivotX[3] = {}, pivotY[3] = {};                  // each flipper's hinge, and its tip when RESTING
    float tipX[3] = {}, tipY[3] = {};
    bool  flipRight[3] = {};                               // which button drives it
    int   flipN = 0;                                       // flippers reported (0..3)
    float sweep[3] = {};                                   // each flipper's travel from rest to fully raised (degrees)
    float sweepRate = 0;                                   // flipper up-stroke speed (degrees / second)
    float reach = 0;                                       // centre-to-bat distance at which the ball touches (ball + bat radius)
    float holdLeft = 0, holdRight = 0, plungeTime = 0;      // the hold timers the game kept from the last answer (seconds)
    float dt = 0, noise = 0;                               // this frame's dt; a random number 0..1 from the caller (keeps the policy deterministic)
    // ---- the stuck ball (nudge / tilt policy) ----
    float stuckTime = 0;                                   // longest time a free ball has stayed in one spot (seconds)
    float stuckX = 0, midX = 0;                            // where that ball is, and the playfield's middle
    float openY = -1;                                      // shove direction along the table for that ball's level (+1 = down)
    float tiltMeter = 0, nudgeCost = 0, tiltLevel = 1;     // the table's tilt meter, what one nudge adds, and where it tilts
    float nudgeWait = 0;                                   // the timer the game kept from the last answer (seconds)
    int   nudgeTries = 0;                                  // nudges already spent on this trap (alternates the side)
};
struct AIPinballAction {
    bool  left = false, right = false, plunge = false;     // the three buttons, this frame
    float holdLeft = 0, holdRight = 0, plungeTime = 0;      // the timers to keep for the next frame (seconds)
    bool  nudge = false;                                    // shove the table this frame, in direction (nudgeX, nudgeY)
    float nudgeX = 0, nudgeY = 0, nudgeWait = 0;
    int   nudgeTries = 0;
};

class GamingAI {
public:
    // Constructor and destructor
    GamingAI();
    ~GamingAI();

    //==========================================================================
    // Initialization and Cleanup Methods
    //==========================================================================
    // Initialize the AI system with configuration
    // Shared vector-game lifecycle. Only the game thread calls frame/lifecycle methods.
    // Disk IO, pruning and rolling-session analysis run on the existing AI worker.
    void ConfigureGameLearning(bool record, bool recall, bool adapt, bool restart);
    uint64_t CurrentGameSession() const;
    void RecordPlayback(uint64_t session, uint64_t playback, const AIGameFrame& result, float seconds);
    static AIInventoryDecision PlanInventory(AIInventoryMemory& memory, const AIInventoryState& state, const AIInventoryItem* items, int count, float dt);
    // One step at a merchant: Equip a better bag item, Drop (= sell) a spare, or Use (= buy) an offer; None when done.
    // The direction to use now: `wanted`, unless it turns straight back within `hold` seconds of the last turn-back (then the old heading is kept; `urgent` overrides).
    static int CommitDirection(AITurnCommit& memory, int wanted, float now, float hold, bool urgent);
    // Hysteresis: starts when the threat is within `enter`, ends only when it is beyond `leave`.
    static bool ThreatLatch(bool& fleeing, float distance, float enter, float leave);
    static AIInventoryDecision PlanMerchantTrade(const AIInventoryItem* bag, int bagCount, const AIInventoryItem* offers, const int* prices, int offerCount, int gold);
    uint64_t RecordInventoryDirective(int scene, AIInventoryOperation operation, int item, bool automatic);
    void RecordInventoryResult(uint64_t sequence, bool applied, float mass, float health);
    AIGameFlow AdvanceGameLifecycle(int scene, bool demo, bool reset, float dt,
        bool confirm, bool cancel, bool allowCountdown, int player = 1);
    void RecordGameUpdate(const AIGameFrame& frame);
    void NotifyGameReset();
    void EndGameSession(AIGameEnd reason);
    void DiscardGameSession();            // abandon the run in progress as incomplete (shutdown, game switch): nothing of it is saved
    AIListenerReply RequestGameStrategy(int scene, int player = 1, bool demo = false);
    AITacticalAdvice GetTacticalAdvice() const;
    uint64_t RequestGameRecovery(int scene, uint64_t revision, float x, float y,
        float goalX, float goalY, const AINavigationCandidate* candidates, int count);
    bool PollGameRecovery(int scene, uint64_t revision, AIRecoveryPlan& plan);
    bool SubmitExternalGameCommand(int scene, AIGameCommand command, float value,
        uint64_t sequence, int player = 1);
    bool PollGameCommand(int scene, AIGameCommand& command, float& value, uint64_t& sequence);
    void RecordGameCommandResult(uint64_t sequence, bool applied);
    bool GameHistoryHealthy() const;
    void ResetGameEncounters();
    bool EncounterDefeated(uint64_t area, int kind) const;
    void RecordEncounterDefeat(uint64_t area, int kind);
    static bool FullBoardStrength(int iq);
    static int  BoardSlot(int scene);                                                   // index into the per-scene advisor cache: 0..2 = Chess / 3D Chess / Xiangqi, 3 = Go, -1 = not a board game
    static int  ScoreGoMove(const AIBoardPlan& plan, const AIGoMoveFacts& facts, const AIGoStyle& style);   // Go: priority of one candidate (higher = look at it first)
    static bool ShouldPassGo(const AIBoardPlan& plan, bool opponentPassed, float winRate, int bestPrior, int moveNumber, int boardSize);   // Go: end the game now?
    // ---- Five Hundred / Cribbage / Pool (Alt+F9 / F10 / F11) ----
    static const AIFhBid& FiveHundredBidInfo(int index);                                 // Five Hundred: the contract of bid 0 .. 26 (value, tricks, suit, misere)
    static int  ChooseFiveHundredBid(const AIFhBidFacts& facts);                         // Five Hundred: a bid index 0 .. 26 above facts.highBid, or kFhPass
    static void ChooseFiveHundredKitty(const AIFhKittyFacts& facts, int outIndex[3]);    // Five Hundred: the three hand indices the declarer throws away
    static int  ChooseFiveHundredCard(const AIFhPlayFacts& facts);                       // Five Hundred: the index (into facts.hand) of the legal card to play
    static AICribShow CribbageScoreShow(const int* hand4, int starter, bool isCrib);     // Cribbage: the points of a four-card hand (or crib) with the starter - shared by the game's show and the policy
    static int  CribbagePegPoints(const int* pile, int n);                               // Cribbage: the points the LAST card of the pile just scored in the play (15, 31, pairs, runs)
    static void ChooseCribbageDiscard(const AICribDiscardFacts& facts, int outIndex[2]); // Cribbage: the two hand indices thrown to the crib
    static int  ChooseCribbagePeg(const AICribPegFacts& facts);                          // Cribbage: the hand index to peg, or -1 for "go"
    static AIPoolShot PlanPoolShot(const AIPoolFacts& facts);                            // Pool: the shot the computer player plays
    static void PlanPoolPlacement(const AIPoolFacts& facts, float& x, float& z);        // Pool: where the computer player puts the cue ball with the ball in hand
    static float PoolMinCueElevation(const AIPoolFacts& facts, float dirX, float dirZ);       // Pool: the lowest cue angle (rad) that clears the cushion / rail and any ball behind the cue ball for a shot along dir
    static AIPoolShot RefinePoolShot(const AIPoolFacts& facts, const AIPoolShot& planned, const AIPoolSim& sim);   // Pool: tries speeds / fine aim changes on the game's physics and keeps the one that sinks the ball
    static uint32_t HoldemHandRank(const int* cards, int n);                             // Texas Hold'em: the strength of the best five of n (5-7) cards: category << 20 | five kickers, higher wins
    static const wchar_t* HoldemHandName(uint32_t rank);                                 // Texas Hold'em: "FLUSH", "TWO PAIR" ... for a rank
    static AIHoldemAction ChooseHoldemAction(const AIHoldemFacts& facts);                // Texas Hold'em: fold, check / call or raise
    static int  ChooseBridgeCall(const AIBridgeCallFacts& facts);                       // Bridge: the call to make in the auction (always legal)
    static int  ChooseBridgeCard(const AIBridgePlayFacts& facts);                       // Bridge: the index (into facts.hand) of the legal card to play
    static int  ChooseUnoPlay(const AIUnoFacts& facts);                                 // UNI-BASH: the index of the card to play, or -1 to draw
    static int  ChooseUnoColour(const int* hand, int n, float noise);                   // UNI-BASH: the colour named after a wild card
    static bool ChooseUnoChallenge(int accusedCards, int difficulty, float noise);      // UNI-BASH: challenge a Wild Draw Four?
    static bool UnoRemembersCall(int difficulty, float noise);                          // UNI-BASH: does the computer player remember to shout UNI-BASH?
    static bool UnoSpotsMissedCall(int difficulty, float noise);                        // UNI-BASH: does it notice somebody else forgot?
    static int  ChooseBlackjackAction(const AIBlackjackFacts& facts);                   // Black Jack: 0 hit, 1 stand, 2 double, 3 split, 4 surrender
    static int  ChooseBlackjackBet(const AIBlackjackBetFacts& facts);                   // Black Jack: the stake (a multiple of 50 inside the table limits)
    static bool ChooseBlackjackInsurance(int difficulty, float noise);                  // Black Jack: take insurance / even money?
    static int  ChooseHeartsCard(const AIHeartsFacts& facts);                           // Hearts: the index (into facts.hand) of the legal card to play
    static void ChooseHeartsPass(const AIHeartsPassFacts& facts, int outIndex[3]);      // Hearts: the three hand indices to pass
    static AIRtsPlan PlanRtsStrategy(const AIRtsFacts& facts);                          // Dominion (RTS): what the enemy commander builds next (city / arsenal / defences) and when it attacks
    static AIRtsNukePlan PlanRtsNuke(const AIRtsNukeFacts& facts);                      // Dominion: whether to fire a ready warhead now, and where
    static float RtsNukeHoldSeconds(int level, int difficulty);                         // Dominion: the earliest time into a level at which the AI may use a warhead
    static int PickRtsScoutSector(const AIRtsScoutFacts& facts);                        // Dominion: the sector (0..63, row-major) a scout should search next; -1 = all searched
    static float RtsIntelSeconds(int level, int difficulty);                            // Dominion: after this long the commander's spies report the player's position even if every scout died
    static int PlanRtsProduction(const AIRtsProductionFacts& facts);                    // Dominion: which unit a completed production building should train (-1 = hold)
    static int  ChooseBackgammonTurn(const AIBackgammonFacts& facts);                   // Backgammon: the index (into facts.cand) of the resulting position to play for
    static AIInvaderPace PlanInvaderPace(int wave, int difficulty, int mods = 0);      // Space Invaders 2026: how hard wave `wave` attacks at difficulty 0 EASY .. 3 INSANE, with its twists
    static int PlanInvaderMods(int round, int difficulty);                             // Space Invaders 2026: the AIInvaderMod bits for the round-th formation wave (0 = none)
    static AIInvaderOrder PilotInvader(const AIInvaderFacts& facts);                    // Space Invaders 2026: the attract-mode pilot's move, fire and bomb
    static AIArenaShipOrder PilotArenaShip(AIArenaShipMemory& memory, const AIArenaShipFacts& facts);      // Scoptiliptic: threat-first targeting, opportunity fire and simulated evasion (fixed memory, no allocation)
    static float PlanEnemyArmour(int level, int difficulty);                         // Space Invaders / Galaxian / Galaga 2026: extra hit points at a level, rising with every level
    static int  ArmourShare(float armour, int slot);                                 // the whole extra hit points that the enemy in pool slot `slot` receives from `armour`
    static float LevelPressure(int level);                                             // 0 at level 1 rising without pause to 1 at level 1000: how far through the campaign a level is
    static int  ChooseBossAttack(int boss, int turn);                                  // Space Invaders / Galaxian / Galaga 2026: which of the 8 mothership attacks boss number `boss` (1 = first) uses on turn `turn`
    static AIToadPace PlanToadPace(int level, int difficulty);                        // Toadster 2026: how hard level 1 .. 2000 is at difficulty 0 EASY .. 3 EXPERT
    static int  PilotToad(const AIToadWorld& world);                                  // Toadster 2026: the attract-mode toad's next move (0 .. kAiToadMoves - 1)
    static int  ChooseBossPattern(int seed, int turn, int slots);                     // Squadron Fighter / Time Agent: which of a boss's `slots` firing patterns turn `turn` uses (every pattern once per cycle; the order varies by seed)
    static AICrestaPace PlanCrestaPace(int level, int difficulty);                    // Squadron Fighter: how hard area 1 .. 2000 is at difficulty 0 EASY .. 3 INSANE
    static AICrestaOrder PilotCresta(const AICrestaFacts& facts);                     // Squadron Fighter: the attract-mode ship's stick, fire and formation choice
    static AISurroundPace PlanSurroundPace(float seconds, int difficulty, int densityPct);   // Surrounded: how hard the circle is at this second (difficulty 0 EASY .. 3 INSANE)
    static AISurroundOrder PilotSurround(const AISurroundFacts& facts);               // Surrounded: the attract-mode ship's stick, Phase Hop and Thruster Burn choice
    static int ChooseSurroundCard(const AISurroundCardFacts& facts);                  // Surrounded: which level-up card to take (0..2), or -1 to spend a reroll
    AIDiscLearner discLearner;                                                        // Deadly Disc: what the enemy has learnt this session
    AIDiscPilot discPilot;                                                            // Deadly Disc: the attract-mode pilot's committed course
    // Beam Skiff: the switch to ride next from beam run `from` toward run `to` (-1: already there or no way).  Of the useful ones, the handiest wins.
    static int RouteLanes(const AILaneLink* links, int count, int from, int to, float x, float goalX);
    static int RouteDisc(const uint8_t* flags, int w, int h, int sx, int sz);          // Deadly Disc: first heading of the shortest way to any goal cell, or -1
    static int DiscSpace(const uint8_t* flags, int w, int h, int sx, int sz, int limit);      // Deadly Disc: open cells reachable from one cell (up to limit)
    int SteerDisc(const AIDiscSteer& steer, float dt);                                 // Deadly Disc: the heading to travel now (4 = stand still)
    static AIDrivingMove PlanDeadlyDriving(const AIDrivingFacts& facts);              // Deadly Driving: plans the deadliest crash it can
    static int PickDrivingPlan(int scenario);                                          // the crash style to try on this scenario
    static void LearnDrivingPlan(int scenario, int plan, int damage);                 // what that style earned (session memory)
    static AITowerMove PlanTowerMove(const AITowerFacts& facts);                      // Chaotic Towers: the attract-mode climber's next move
    static AISummitMove PlanSummitWatch(const AISummitFacts& facts);                  // Summit Watch: the attract-mode climber's next move
    AIBossLearner bossLearner;                                                        // Boss Leader: what the enemy has learnt this session
    // Boss Leader: the way round a problem for a squad member who has made no headway for `stuck` seconds.
    static AIBossRescue RescueBossCrew(float stuck, bool quotaMet, bool riding);
    static int PilotBossCrew(const AIBossCrewFacts& facts);                           // Boss Leader: the job the attract-mode leader gives a walker (kAiBossJob*), or -1
    static int ChooseBossWeapon(const int* ammo, int count, int foesNear, float dist, bool buried);      // Boss Leader: the attract-mode gunner's weapon (ammo < 0 = unlimited)
    int ChooseBossTarget(const AIBossTargetFacts* crew, int count, float noise) const;      // Boss Leader: which crew member an enemy gunner shoots at (uses bossLearner)
    static AITimePace  PlanTimePace(int level, int difficulty);                       // Time Agent: how hard level 1 .. 2000 is at difficulty 0 EASY .. 3 INSANE
    static AITimeOrder PilotTimeAgent(const AITimeFacts& facts);                      // Time Agent: the attract-mode plane's heading, fire and time-bomb choice
    static AIRisePace     PlanRisePace(int level, int difficulty);                    // High Rise Agent 2027: how hard building 1 .. 2000 is at difficulty 0 EASY .. 3 INSANE
    static AIRiseFoeOrder ChooseRiseFoe(const AIRiseFoeFacts& facts, const AIRisePace& pace);   // High Rise Agent 2027: how one security agent hunts the player this frame
    static AIRiseOrder    PilotRise(const AIRiseFacts& facts);                        // High Rise Agent 2027: the attract-mode agent (hunt, duck, shoot, collect the files, leave)
    static AIVaultPace       PlanVaultPace(int level, int difficulty);                // Vault Runner 2026: how hard vault 1 .. 2000 is at difficulty 0 EASY .. 3 INSANE
    static AIVaultGuardOrder ChooseVaultGuard(const AIVaultGuardFacts& facts);        // Vault Runner 2026: one warden's next cell step toward the runner
    static AIVaultOrder      PilotVault(const AIVaultFacts& facts, AIVaultMemory& memory);   // Vault Runner 2026: the attract-mode runner (gold, traps, escape), adapting through memory
    static void              BeginVaultRun(AIVaultMemory& memory, uint32_t seed, bool newVault);   // a vault begins: new seed, a style chosen by what it has learned
    static void              LearnVault(AIVaultMemory& memory, AIVaultEvent ev, int col, int row);  // something happened to the runner (gold, a trap, a burial, caught, cleared)
    static AISpeedPace       PlanSpeedPace(int level, int difficulty);                // Speed Raider 2026: how hard track 1 .. 2000 is at difficulty 0 EASY .. 3 INSANE
    static AISpeedOrder      PilotSpeed(const AISpeedFacts& facts);                    // Speed Raider 2026: the attract-mode raider (lanes, hops, fire, special)
    static AISpeedOrder      SteerSpeedRival(const AISpeedFacts& facts, float skill);  // Speed Raider 2026: one rival raider's steering and throttle
    static AIMusicChart      PlanMusicChart(int instrument, int difficulty);          // Music Master 2027: chart density / strictness (instrument 0 guitar 1 bass 2 drums 3 keytar 4 piano 5 microphone, difficulty 0 EASY .. 3 EXPERT)
    static AIMusicOrder      PilotMusic(const AIMusicFacts& facts);                    // Music Master 2027: the attract-mode musician (presses, holds, surge)
    static AITerrorPace      PlanTerrorFloor(int floor, int difficulty);              // Terror Light: how hard floor 1 .. 5000 is at difficulty 0 EASY .. 4 INFERNO
    static AITerrorFoeOrder  ChooseTerrorFoe(const AITerrorFoeFacts& facts);          // Terror Light: one demon's move and attack choice this frame
    static AITerrorOrder     PilotTerror(const AITerrorFacts& facts, AITerrorMemory& memory);   // Terror Light: the attract-mode hero (drink, fight, loot, solve, explore, descend)
    static AIPinballAction ChoosePinballAction(const AIPinballFacts& facts);              // Classic Pinball: the attract-mode player's flipper / plunger choice (never nudges)
    static void              BuildTerrorFlow(const uint8_t* nav, int w, int h, int goal, uint8_t passMask, AITerrorField& field, int reach = 0,
                                             uint8_t avoidMask = 0, const int* block = nullptr, int blocks = 0);   // steps from every tile within `reach` steps (0 = all) to `goal` (8-way, no corner cutting); tiles with an avoidMask flag, and the `block` tiles, are not entered
    static int               TerrorFlowStep(const uint8_t* nav, int w, int h, const AITerrorField& field, int from, uint8_t passMask);  // the neighbour of `from` one step nearer the goal (-1 none)
    static AIGalaxyPace PlanGalaxyPace(bool galaga, int stage, int difficulty);       // Galaxian / Galaga 2026: how hard stage `stage` attacks at difficulty 0 EASY .. 3 INSANE
    static int  EvaluateBackgammon(const AIBgPosition& position, int side, int difficulty);   // Backgammon: how good a position is for `side` (higher = better; roughly pips)
    AIBoardPlan RequestBoardStrategy(int scene, uint64_t position, int iq, int moveNumber, int pieces, int purpose, bool demo);
    static void OrderBoardMoves(const AIBoardPlan& plan, const AIBoardCandidate* moves, int count, int* order);
    bool AcknowledgeBoardSuggestion(const AIBoardPlan& plan, const AIBoardCandidate& move, int score, int depth, bool valid);
    void RecordBoardMove(int scene, uint64_t before, uint64_t after, uint64_t request, const AIBoardCandidate& move, bool human, bool demo, bool applied = true);
    AIBoardStatus GetBoardStatus(int scene) const;
    void ResetBoardAdvisor(int scene);
    static float InitialBossStrength(int wave);
    static bool NavigationStepAllowed(float fromX, float fromY, float toX, float toY, float width, float height, float margin = 4.0f);
    static uint64_t SelectThreatBudget(int count, float pressure, uint32_t seed);
    static int PlanNavigationStep(AINavigationMemory& memory, float x, float y,
        float goalX, float goalY, float dt, const AINavigationCandidate* candidates,
        int count, const AIGameStrategy& strategy, bool safetyFirst = false, bool exploreIfIdle = false);
    static bool ValidateGameRecording(const std::filesystem::path& path, int expectedScene = -1);
    static float CombatMoveDanger(const AICombatThreat* threats, int count,
        float x, float y, float vx, float vy, float horizon);
    static float BossCombatRange(float weaponRange, float bodyRadius, float healthFraction);
    static bool ShouldUseCombatMedkit(float healthFraction, int medkits);
    // Demo stall policy.  The adapter calls ObserveDemoStall once per demo frame with facts it already has; the core decides when the demo is stuck and what to do:
    //   Refresh - retrieve current persisted advice after a short lack of progress, Probe - hold a learned heading and then scan alternate headings around it.
    // Progress is a score / lives / wave change or travelling more than two units from the anchor; games without a position are never flagged (board games decide their own moves).
    static AIDemoUnstick ObserveDemoStall(AIDemoWatchdog& state, float dt, bool playing, bool hasPosition, float x, float y,
        int score, int lives, int wave, float preferredX, float preferredY, float& dirX, float& dirY);
    // NEW DIRECTIVE.  Returns 0 normally; 1 when the actor has stayed within `radius` units of one spot for `window` seconds with no score / lives / wave change (the adapter must drop every
    // remembered goal, ban and route and take a fresh directive); 2 when that happened again right after a directive (the adapter must reposition the actor even if enemies are in sight).
    static int ObserveDemoLoiter(AIDemoLoiter& state, float dt, bool playing, float x, float y, int score, int lives, int wave, float radius = 14.0f, float window = 20.0f);
    // ALWAYS AN ACTION.  The planners (goal choice, local navigation, recovery advice) can all come back empty - every goal rejected, every candidate step blocked.  A demo must never answer
    // that with "do nothing", so the adapter hands the engine the collision-checked candidate steps it has (position, clear flag, danger) and gets back a unit heading toward an OPEN one:
    // the clear candidate with the least danger, starting the search at a rotating cursor so repeated calls try a different way out each time instead of the same dead end.  False only when
    // every candidate is blocked (the stall watchdog's Reposition then takes over).
    static bool ChooseOpenHeading(const AINavigationCandidate* candidates, int count, float x, float y, uint32_t& cursor, float& dirX, float& dirY);
    // Longest a board-game search may run before the adapter plays a legal fallback: the configured limit plus slack, and a much shorter bound for the attract demo.
    static float BoardSearchDeadline(int timeLimitSeconds, bool demo, float unlimitedSeconds);
    // Newest presentation context journalled for a scene and source (this run's live copy first, then the persisted file loaded by the worker).  False when nothing was recorded.
    bool GetReplayContext(int scene, bool demo, AIReplayContext& out) const;
    static float DemoPlanningInterval(const AIGameStrategy& strategy, bool heavyThreat);
    static float DemoPredictionHorizon(const AIGameStrategy& strategy);
    static float GroundVehicleSpeed(float baseSpeed, int level);
    static bool AllowCanyonStep(bool canyon, bool bridge, bool fallback);
    static int FindTerrainRoute(int width, int height, int start, int goal, uint64_t revision,
        AITerrainReader reader, const void* context, int* path, int capacity, bool& reached, bool& usedCanyon, float border = 4.0f);
    // Plan -> execute in the adapter -> observe next call. Fixed memory and bounded
    // candidate counts keep decisions independent of disk IO and worker latency.
    static int PlanDemoGoal(AIDemoPlan& plan, const AIDemoGoal* goals, int count,
        float x, float y, float health, bool needsAmmo, float dt, const AIGameStrategy& strategy);
    static float ScoreDemoEnemy(const AIDemoEnemyFact& fact);
    static AIDemoCombatDecision DecideDemoCombat(float healthFraction, bool enemyVisible,
        bool objectiveCritical, float danger, bool hasUsableItem, bool lowAmmo);
    static void RejectDemoGoal(AIDemoPlan& plan);
    static bool CanFireFacing(float angularError);
    static int DemoViewMode(float elapsed, const AIGameStrategy& strategy);
    static void ObserveDemoPerformance(AIDemoPerformance& state, int score, int wave, int lives, float elapsed);
    static float DemoTimeLimit(int configuredMinutes);                 // seconds one demo run may last (the Demo Play Length setting)
    static int PlanDemoSeparation(AIDemoEscapeMemory& memory, const AIDemoContact* contacts,
        int count, const AIDemoEscapeCandidate* candidates, int candidateCount, float dt);
    static float GunnerPositionScore(float targetDistance, int coverFaces, int firingLanes);
    static bool GunnerShouldAdvance(bool visible, float distance, float weaponRange, float contactAge);
    // SOLDIER ON infantry: they move in on the soldier when he is near, and men hiding indoors come out for him.  Pure functions of the facts.
    static bool  SoldierShouldClose(float distance, float aggression);       // is the soldier near enough to go after (same map, or a building's door)
    static float SoldierStandOff(float weaponRange);                         // how close a shooter presses once closing (never point blank)
    static float SoldierLeaveDelay(int floorsAway, float distance, float aggression);   // seconds before a man indoors has made his way out to the soldier
    static void BuildReachability(int width, int height, int start, AITerrainReader reader,
        const void* context, uint8_t* reachable, int capacity);
    static void PlanGroundVehicle(AIGroundVehicleMemory& memory, const AIGroundVehicleState& state,
        const AINavigationCandidate* candidates, int count, const AICombatThreat* threats, int threatCount);
    // Vehicle intelligence (see AIVehicleFacts): pure functions of their arguments, fixed memory, no allocation.  Racing rivals / traffic and Street Thug traffic report facts and execute the orders.
    static AIDriverProfile VehicleDriverProfile(AIDriverType type, float difficulty01);
    static AIVehicleOrder PlanVehicle(AIVehicleMemory& memory, const AIVehicleFacts& facts, const AIDriverProfile& profile);
    static AIRaceLaneOrder PlanRaceLane(const AIRaceLaneFacts& facts);
    static int ResolveVehicleDeadlock(const AIVehicleDeadlockEntry* entries, int count);                    // index of the vehicle granted movement priority
    static void SetVehicleDebug(bool enabled);                                                              // state-change logging through debug.logLevelMessage (off by default)
    static bool VehicleDebugEnabled();
    static int RunVehicleScenarios(AIVehicleScenarioResult* results, int capacity, bool log);               // repeatable test scenarios; returns how many ran
    static int RunStrategyScenarios(AIStrategyScenarioResult* results, int capacity, bool log);          // SIALS phase 1: repeatable strategy scenarios (instructions, suspend / resume, retry, hysteresis, aging); returns how many ran
    static bool RunStrategyBenchmark(AIStrategyBenchmarkResult& result, int agents = 128, float simSeconds = 8.0f, bool log = false);   // SIALS: crowd cost with / without level of detail, memory per agent, learning on vs off
    static int RunStrategySelfTest(bool log = true);                                                                                   // SIALS: every scenario + the benchmark; returns the number of failures (0 = healthy); DEFINE_SIALS_SELFTEST runs it at start-up
    // Street Thug police policy (plain functions of facts: no allocation, no external commands).
    static float PoliceHeatFor(AICrime crime, bool witnessed, int wanted);
    static int   PoliceWantedFromHeat(float heat);
    static int   PoliceSquadSize(int wanted, int level, float aggression);
    static float PoliceLoseTime(int wanted, float aggression);
    static void  ObservePolice(AIPoliceMemory& memory, const AIPoliceFacts& facts, float dt);
    static void  PoliceThiefEscaped(AIPoliceMemory& memory);
    static AIGoalFix SolveGoalStall(AIGoalMemory& memory, AIGoalWatch& watch, long signature, float dt, float rollA, float rollB, bool canVehicle, bool canFight, bool canRecover);   // the goal solver (see AIGoalFix); watch.fresh is true on the frame a strategy starts
    static long ObserveMissionProgress(AIMissionProgress& progress, int completed, float distance, float work);
    static AIStreetVehicleOrder PlanStreetVehicleTask(AIStreetVehicleMemory& memory, const AIStreetVehicleTask& facts);
    static AIStreetRampOrder PlanStreetRampRoute(AIStreetRampMemory& memory, const AIStreetRampFacts& facts,
        const AIStreetRampCandidate* candidates, int count);
    static AIStreetEdgeOrder PlanStreetEdgeRecovery(AIStreetEdgeMemory& memory, const AIStreetEdgeFacts& facts);
    // Street Thug attract mode: playing styles that learn (see AIStreetStyleMemory)
    static void  BeginStreetRun(AIStreetStyleMemory& memory, uint32_t seed, float citySize, bool newCity);
    static void  LearnStreet(AIStreetStyleMemory& memory, AIStreetEvent ev, float x, float z, float amount);
    static AIStreetStyleKnobs StreetStyleKnobs(const AIStreetStyleMemory& memory);
    static float StreetMovePenalty(const AIStreetStyleMemory& memory, float x, float z, int salt);
    static const wchar_t* StreetStyleName(int style);
    static float StreetLaneSteering(float lateral, float forward, float speed, float yawRate, float wheelbase, float maxSteer, float current, float dt);
    static float StreetObstacleSteering(AIStreetAvoidanceMemory& memory, float ahead, float left, float right, float reach, float dt);
    static AIStreetSafehouseOrder PlanStreetSafehouse(const AIStreetSafehouseFacts& facts);
    // The loop-proof wrapper: `styleHeal` is the playing style's own wish to heal (the PREPARED style heals sooner); it is honoured only when affordable and not locked out.
    static AIStreetCarEgressOrder PlanStreetCarEgress(AIStreetCarEgressMemory& memory, const AIStreetCarEgressFacts& facts);
    static AIStreetSafehouseVisitOrder PlanStreetSafehouseVisit(AIStreetSafehouseMemory& memory, const AIStreetSafehouseFacts& facts, bool styleHeal, bool atHouse, float dt);
    static AIStreetGangOrder PlanStreetGangEvade(const AIStreetGangFacts& facts);
    // Stage 1: weigh the fight and name the mode / target (wantSpots tells the game which candidate ring to build around `center`); stage 2: choose the spot from the game's candidates.
    static AIStreetTacticOrder DecideStreetTactics(AIStreetTacticMemory& memory, const AIStreetTacticFacts& facts, const AIStreetTacticThreat* threats, int count);
    static void SelectStreetTacticSpot(AIStreetTacticMemory& memory, AIStreetTacticOrder& order, const AIStreetTacticFacts& facts, const AIStreetTacticThreat* threats, int count,
        const AIStreetTacticSpot* spots, int spotCount);
    static AIStreetGoal PlanStreetPriority(const AIStreetPriorityFacts& facts);
    static int SelectStreetHideSpot(const float* px, const float* pz, const bool* covered, int count, float fromX, float fromZ);   // the nearest candidate that is out of the cop's sight (-1 = none)
    static bool PoliceChaseGang(float gangDist, float thugDist, int wanted);
    static AIStreetSupplyOrder PlanStreetSupply(AIStreetSupplyMemory& memory, const AIStreetSupplyFacts& facts, const AIStreetShop* shops, int count);
    static int SelectStreetAmmo(int unlockedModes, bool armoured, int nearbyHostiles);
    static float StreetHelicopterMissileCooldown(int wanted, bool playerInCar, float distance);
    static int SelectStreetRoadExit(float x, float z, float goalX, float goalZ, const float* exitX, const float* exitZ, int count);
    static int SelectStreetSafehouse(float x, float z, const float* houseX, const float* houseZ, int count);
    // Candidates carry swept collision facts; the core owns urgency, repeat avoidance
    // and learned movement outcomes. At most 16 candidates and 32 recent positions.
    static int PlanMissionMove(AIMissionNavigation& memory, float x, float y, float goalX, float goalY,
        float dt, const AINavigationCandidate* candidates, int count, bool committed);
    // Path following: the farthest of the next route points that can be walked to in a straight line (-1: no route).  `cursor` only moves forward.
    static int SelectStreetPathPoint(float x, float z, const float* pathX, const float* pathZ, int count,
        AIStreetSegmentTest clear, const void* context, int& cursor);
    // A cell REACHABLE from `start` that is minDistance .. maxDistance cells away, preferring the given direction (else the farthest reachable one).  -1: nowhere to go.  Width / height up to 192.
    static int FindStreetBreakoutCell(int width, int height, int start, AITerrainReader reader, const void* context,
        float preferX, float preferY, float minDistance, float maxDistance);
    static AIStreetLoopOrder GuardStreetLoop(AIStreetLoopMemory& memory, const AIStreetLoopFacts& facts);
    static AIStreetWorkOrder CommitStreetWork(AIStreetWorkMemory& memory, const AIStreetWorkFacts& facts);
    // Shortest drive over the junction grid for a car arriving at (ix, iz) heading `heading`: the exit to take (-1: no route) and, in `junctions`, how many more it passes.  No U-turns
    // except at a dead end.  Grids up to 64 x 64.
    static int SelectStreetRouteExit(int size, int ix, int iz, int heading, int goalX, int goalZ, AIStreetExitTest test, const void* context, int& junctions);
    // 0: carry on.  1, 2, ...: the car has not come closer to the garage for 40 s (the count of rescues so far).
    static int ObserveStreetDelivery(AIStreetDeliveryMemory& memory, float distance, float dt);
    // One step of the space dogfight state machine (see AIDogfightMemory).  Also used by the attract-mode autopilot of System Explorer.
    static AIDogfightOrders StepDogfighter(AIDogfightMemory& memory, const AIDogfightFacts& facts);
    // Steering toward a local-frame point without shooting: yaw / pitch proportional to the bearing, throttle eased down on arrival (a waypoint flight).
    static AIDogfightOrders FlyToward(float lx, float ly, float lz, float dist, float arriveDist, float cruiseThrottle);
    // One step of the landing approach (see AILandingMemory): planets through their entry portals, stations through their bays.
    static AILandingOrders StepLanding(AILandingMemory& memory, const AILandingFacts& facts);
    // Master AI space command (see AISpaceMemory): threat assessment, task priorities, stall solving.  Called a few times a second by the System Explorer demo adapter; contacts / goals are caller arrays.
    static AISpaceOrders PlanSpaceMission(AISpaceMemory& memory, const AISpaceFacts& facts, const AISpaceContact* contacts, int contactCount, const AISpaceGoal* goals, int goalCount);
    static void ResetSpaceMemory(AISpaceMemory& memory);                                    // a new system or a new game: forget goals and rejections (decision counters survive)
    // Steer round the spheres that lie across the path to the goal (see AIObstacle).
    // Market: a quote from the facts, the supply change of a trade of `units`, and the drift back toward the baseline over `seconds`.
    // Reputation and law (System Explorer): the price factor a faction's standing earns (+100 = 15 % off, -100 = 15 % extra), whether its police attack the player on sight (they do when the player is wanted
    // or the standing is below -40) and the bounty a private mission pays (base per unit x units, more for distance and threat, a little random).
    static float ReputationPriceMul(int reputation);
    static bool  PoliceHostileToPlayer(int reputation, float wanted);
    static int   MissionBounty(float basePerUnit, int units, int hops, float threat, float roll);
    // Faction politics (see AIFactionWorld).  Init: kinds per faction 0 friendly power, 1 always-hostile rim power, 2 conditional, 3 lawless; Step: the periodic update (counts = systems per faction, border = lanes
    // between territories, count x count row-major); FactionsFight: ships of a and b shoot each other; Incident: a ship of `attacker` hurt one of `victim` (relations worsen, allies take sides);
    // TerritoryDelta: the change to a border system's influence for one pass (negative = the owner is losing it); TerritoryChanged: a system changed hands.
    static void FactionWorldInit(AIFactionWorld& world, int count, const int* kinds, uint32_t seed);
    static void FactionOpeningStances(AIFactionWorld& world, const bool* active, const int* kinds);   // 25 % of the active factions start Friendly, 25 % Curious, the rest Neutral (kept through the opening calm)
    static void FactionWorldStep(AIFactionWorld& world, const int* counts, const uint16_t* border, float dt);
    static bool FactionAggressive(AIFactionStance stance);                                  // Anarchy, Hostile and War: the states whose ships attack other factions
    static bool FactionsFight(const AIFactionWorld& world, int a, int b);
    static void FactionIncident(AIFactionWorld& world, int attacker, int victim, float severity);
    static float TerritoryDelta(const AIFactionWorld& world, const AITerritoryFacts& facts, float roll);
    static void FactionTerritoryChanged(AIFactionWorld& world, int loser, int winner);
    static bool FactionHostileToPlayer(const AIFactionWorld& world, int faction, int standing);     // its patrols attack the player: aggressive and the standing is below neutral, deceiving and well below it, or hated outright
    static int  FactionPatrolCount(AIFactionStance stance, int baseCount, int danger);        // patrol ships a system keeps: the aggressive states fill the sky with them
    static const wchar_t* FactionStanceName(AIFactionStance stance);
    static float BountyJobStanding(AIFactionStance stance, int hops);                        // the standing a completed bounty job earns (more in the troubled states)
    static AIMarketQuote QuoteMarket(const AIMarketFacts& facts);
    static float MarketTrade(float delta, int units, bool bought);
    static int PlanShopPick(const int* price, const float* weight, int count, int credits);   // the docked Master AI's shopping: which affordable upgrade to buy next (-1 = stop)
    static float MarketRecover(float delta, float seconds);
    static AIAvoidOrders AvoidObstacles(const AIObstacle* obstacles, int count, float goalX, float goalY, float goalZ, float speed);
    // Steady aim and the warp rule (see AISteadyAim / AIWarpMemory).  SteadyAim writes the unit aim direction (world space); StepWarp returns true when the pilot should press the cruise key this frame.
    static void SteadyAim(AISteadyAim& state, const AISteadyAimFacts& facts, float& outX, float& outY, float& outZ);
    static bool StepWarp(AIWarpMemory& memory, const AIWarpFacts& facts);
    static AIMoveAdvice SolveMovementStall(AIProblemMemory& memory, AIStall& stall, float x, float y, float cmdX, float cmdY, float dt, float rollA, float rollB);     // the problem solver (see AIFix)
    static int   UnstickChoose(const AIUnstickMemory& memory, float roll);                 // epsilon-greedy pick of a recovery manoeuvre (roll: a random 0 - 1)
    static void  UnstickReport(AIUnstickMemory& memory, int action, bool success);         // learn from one attempt
    static AIPoliceOrder PlanPoliceUnit(const AIPoliceMemory& memory, const AIPoliceFacts& facts, const AIPoliceUnit& unit);

    bool Initialize(const AIModelConfiguration& config = AIModelConfiguration());

    // Clean up all AI resources and save current model
    void Cleanup();

    // Check if AI system is properly initialized
    bool IsInitialized() const { return m_isInitialized.load(); }

    //==========================================================================
    // Monitoring Control Methods
    //==========================================================================
    // Start monitoring player behavior for analysis
    bool StartMonitoring();

    // Stop monitoring and finalize current session data
    bool EndMonitoring();

    // Check if currently monitoring player behavior
    bool IsMonitoring() const { return m_isMonitoring.load(); }

    //==========================================================================
    // AI Command Queue Methods
    //==========================================================================
    // Inject a command into the AI processing queue with priority
    bool InjectAICommand(AICommandType commandType, AICommandPriority priority = AICommandPriority::PRIORITY_NORMAL,
        uint32_t playerID = 0, const std::string& commandData = "");

    // Get current command queue size for monitoring
    size_t GetCommandQueueSize() const;

    // Clear all pending commands from queue
    void ClearCommandQueue();

    //==========================================================================
    // Analysis Result Methods
    //==========================================================================
    // Return comprehensive AI analysis results (thread-safe)
    AIAnalysisResult ReturnAIAnalysis();

    // Get current analysis status
    bool IsAnalysisReady() const { return m_analysisReady.load(); }

    // Force immediate analysis update
    bool ForceAnalysisUpdate();

    //==========================================================================
    // Real-time data collection methods (called during monitoring)
    //==========================================================================
    void CollectPlayerPositionData(uint32_t playerID, const Vector2& position);
    void CollectInputEventData(uint32_t inputType, uint32_t inputValue);

    //==========================================================================
    // Configuration Management Methods
    //==========================================================================
    // Update AI configuration settings
    bool UpdateConfiguration(const AIModelConfiguration& config);

    // Get current AI configuration
    AIModelConfiguration GetConfiguration() const;

    // Set maximum AI model size
    void SetMaxModelSize(size_t sizeInBytes);

    // Set analysis interval
    void SetAnalysisInterval(uint32_t seconds);

    //==========================================================================
    // Advanced configuration management methods
    //==========================================================================
    bool UpdateConfigurationParameter(const std::string& parameterName, const std::string& parameterValue);
    std::string ExportConfiguration() const;
    bool ImportConfiguration(const std::string& configString);

    //==========================================================================
    // Model Persistence Methods
    //==========================================================================
    // Save current AI model to disk
    bool SaveAIModel(const std::string& filename = "");

    // Load AI model from disk
    bool LoadAIModel(const std::string& filename = "");

    // Check if AI model file exists
    bool ModelFileExists(const std::string& filename = "") const;

    // Clear all learned AI data and reset to defaults
    void ResetAIModel();

    //==========================================================================
    // Performance Monitoring Methods
    //==========================================================================
    // Get AI system performance statistics
    size_t GetCurrentModelSize() const { return m_currentModelSize.load(); }

    // Get total analysis operations performed
    uint64_t GetTotalAnalysisCount() const { return m_totalAnalysisCount.load(); }

    // Get average analysis processing time
    std::chrono::milliseconds GetAverageAnalysisTime() const;

    // Get AI thread performance metrics
    bool GetThreadPerformanceMetrics(float& cpuUsage, uint64_t& memoryUsage) const;

private:
    //==========================================================================
    // Private Threading Methods
    //==========================================================================
    // Main AI thread processing function
    class GameHistory;
    std::unique_ptr<GameHistory> m_gameHistory;
    void AIThreadTasking();

    // Process individual AI commands from queue
    void ProcessAICommand(const AICommand& command);

    // Perform periodic analysis operations
    void PerformPeriodicAnalysis();

    //==========================================================================
    // Private Analysis Methods
    //==========================================================================
    // Analyze player movement patterns for specific player
    void AnalyzePlayerMovement(uint32_t playerID);

    // Analyze player combat behavior patterns
    void AnalyzePlayerCombat(uint32_t playerID);

    // Analyze player input patterns and timing
    void AnalyzePlayerInput(uint32_t playerID);

    // Generate strategic recommendations based on analysis
    void GenerateEnemyStrategy();

    // Update overall difficulty recommendations
    void UpdateDifficultyRecommendations();

    // Clean up outdated analysis data
    void ClearOutdatedData();

    //==========================================================================
    // Private Data Management Methods
    //==========================================================================
    // Load AI model from disk storage
    bool LoadModelFromDisk(const std::string& filename);

    // Save AI model to disk storage
    bool SaveModelToDisk(const std::string& filename);

    // Validate AI model data integrity
    bool ValidateModelData() const;

    // Compress model data for storage efficiency
    bool CompressModelData();

    // Decompress model data after loading
    bool DecompressModelData();

    //==========================================================================
    // Private Utility Methods
    //==========================================================================
    // Get default AI model filename for current platform
    std::string GetDefaultModelFilename() const;

    // Calculate player skill level based on performance metrics
    uint32_t CalculatePlayerSkillLevel(const PlayerAnalysisData& playerData) const;

    // Predict next player action based on historical patterns
    Vector2 PredictPlayerNextAction(uint32_t playerID) const;

    // Calculate adaptive difficulty adjustment
    float CalculateAdaptiveDifficulty(const PlayerAnalysisData& playerData) const;

    // Validate player analysis data quality
    bool ValidateAnalysisData(const PlayerAnalysisData& data) const;

    //==========================================================================
    // Model serialization and deserialization methods
    //==========================================================================
    bool SerializeModelData();
    bool DeserializeModelData();

    //==========================================================================
    // High-Performance Optimized Methods (Assembly when beneficial)
    //==========================================================================
    // Optimized vector distance calculation using SIMD
    float FastVectorDistance(const Vector2& pos1, const Vector2& pos2) const;

    // Optimized pattern matching algorithm
    float FastPatternMatch(const std::vector<Vector2>& pattern1, const std::vector<Vector2>& pattern2) const;

    // Optimized data correlation analysis
    float FastCorrelationAnalysis(const float* data1, const float* data2, size_t dataCount) const;

private:
    //==========================================================================
    // System State Variables
    //==========================================================================
    std::atomic<bool> m_isInitialized;                                  // AI system initialization status
    std::atomic<bool> m_isMonitoring;                                   // Current monitoring status
    std::atomic<bool> m_analysisReady;                                  // Whether analysis results are ready
    std::atomic<bool> m_shouldShutdown;                                 // Signal for thread shutdown
    std::atomic<bool> m_hasCleanedUp;                                   // Whether cleanup has been performed

    //==========================================================================
    // Threading Management
    //==========================================================================
    mutable std::mutex m_commandQueueMutex;                            // Mutex for command queue access
    mutable std::mutex m_analysisDataMutex;                            // Mutex for analysis data access
    mutable std::mutex m_modelDataMutex;                               // Mutex for AI model data access
    mutable std::mutex m_strategyMutex;                                // Protects the live worker-published tactical snapshot
    std::condition_variable m_commandAvailableCV;                      // Condition variable for command processing

    //==========================================================================
    // AI Command Processing
    //==========================================================================
    std::priority_queue<AICommand> m_commandQueue;                     // Priority queue for AI commands
    std::atomic<size_t> m_commandsProcessed;                           // Total commands processed counter
    std::chrono::steady_clock::time_point m_lastAnalysisTime;          // Last analysis execution time

    //==========================================================================
    // Player Analysis Data Storage
    //==========================================================================
    std::unordered_map<uint32_t, PlayerAnalysisData> m_playerAnalysisData; // Per-player analysis data
    AIAnalysisResult m_currentAnalysisResult;                          // Current analysis results
    EnemyAIStrategy m_currentStrategy;                                  // Current enemy AI strategy
    std::atomic<uint64_t> m_strategyVersion;                            // Monotonic version for adapter-side refresh decisions

    //==========================================================================
    // AI Model Configuration and Data
    //==========================================================================
    AIModelConfiguration m_configuration;                              // Current AI configuration
    std::atomic<size_t> m_currentModelSize;                            // Current AI model size in bytes
    std::vector<uint8_t> m_aiModelData;                                // Serialized AI model data
    std::string m_modelFilename;                                        // Current model filename

    //==========================================================================
    // Performance Monitoring
    //==========================================================================
    std::atomic<uint64_t> m_totalAnalysisCount;                        // Total analysis operations performed
    std::chrono::steady_clock::time_point m_performanceStartTime;      // Performance monitoring start time
    std::vector<std::chrono::milliseconds> m_analysisTimings;          // Recent analysis timing data

    //==========================================================================
    // Session Monitoring Data
    //==========================================================================
    std::chrono::steady_clock::time_point m_sessionStartTime;          // Current session start time
    std::atomic<uint32_t> m_currentSessionID;                          // Current monitoring session ID
    std::vector<Vector2> m_sessionPlayerPositions;                     // Player positions during current session
    std::vector<uint32_t> m_sessionInputEvents;                        // Input events during current session

    //==========================================================================
    // High-performance optimized methods and assembly implementations
    //==========================================================================
    void FastMemoryCopy(void* dest, const void* src, size_t size) const;
    uint32_t FastDataChecksum(const uint8_t* data, size_t size) const;
    float CalculatePerformanceTrend() const;
    size_t CalculateCurrentModelSize() const;

    //==========================================================================
    // Platform-Specific Performance Optimization
    //==========================================================================
#if defined(PLATFORM_WINDOWS)
    HANDLE m_performanceTimer;                                         // Windows high-resolution timer
#elif defined(PLATFORM_LINUX) || defined(PLATFORM_MACOS) || defined(PLATFORM_ANDROID) || defined(PLATFORM_IOS)
    struct timespec m_performanceTimer;                                // POSIX high-resolution timer  
#endif
};

// X11's None macro was suspended above (before the enum declarations
// that use None as an enumerator). Restore it here, at the end of this
// header, so X11 code after the includes (e.g. glXMakeCurrent(...,
// None, ...)) keeps working. The restore must be at end-of-header,
// not right after each enum: enumerator uses later in this header
// (default member initialisers such as TunnelSpinCycle::None) are
// parsed while the macro is suspended.
#ifdef CPGE_NONE_SUSPENDED
#pragma pop_macro("None")
#undef CPGE_NONE_SUSPENDED
#endif
