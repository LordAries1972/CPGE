# GamePlayer Example Usage Guide

## Overview

This comprehensive example demonstrates how to properly initialize, configure, and use the GamePlayer system including network integration, collision detection, map loading, and player management. The examples show best practices for game development using the GamePlayer framework.

## Table of Contents

1. [Basic Setup](#basic-setup)
2. [Player Creation Examples](#player-creation-examples)
3. [Timer System Usage](#timer-system-usage)
4. [Collision Detection](#collision-detection)
5. [Network Synchronization](#network-synchronization)
6. [Complete Usage Demonstration](#complete-usage-demonstration)
7. [Game Application Integration](#game-application-integration)
8. [Integration with main.cpp](#integration-with-maincpp)

## Basic Setup

### Required Headers and Debugging

```cpp
// -------------------------------------------------------------------------------------------------------------
// GamePlayerExample.cpp - Comprehensive example demonstrating GamePlayer class usage
// 
// This example shows how to properly initialize, configure, and use the GamePlayer system
// including network integration, collision detection, map loading, and player management.
// Demonstrates best practices for game development using the GamePlayer framework.
// -------------------------------------------------------------------------------------------------------------

#include "Includes.h"
#include "GamePlayer.h"
#include "Debug.h"
#include "NetworkManager.h"
#include "PUNPack.h"
#include "Renderer.h"

#if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
// Debug flag for GamePlayer examples - this should be in Debug.h
#endif

// External references required for the example
extern Debug debug;
extern GamePlayer gamePlayer;
extern NetworkManager networkManager;
extern PUNPack punpack;
extern std::shared_ptr<Renderer> renderer;
```

### Debug Flag Setup

Add this to your `Debug.h` file if it doesn't exist:

```cpp
#define _DEBUG_GAMEPLAYER_    // Define this line to show all debug output for GamePlayer examples
```

## Player Creation Examples

### Creating a Shoot-Em-Up Player

```cpp
//==============================================================================
// Example Helper Functions
//==============================================================================

// Example function to create a basic shoot-em-up player configuration
PlayerInfo CreateShootEmUpPlayer(int playerID, const std::string& playerName, const Vector2& startPosition) {
    #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_INFO, L"Creating shoot-em-up player %d: %S at position (%.2f, %.2f)", 
            playerID, std::wstring(playerName.begin(), playerName.end()).c_str(), startPosition.x, startPosition.y);
    #endif
    
    PlayerInfo player;                                                  // Create new player information structure
    
    // Basic player identification
    player.playerID = playerID;                                         // Set unique player identifier
    player.playerName = playerName;                                     // Set player display name
    player.playerTag = "PILOT";                                         // Set player tag for shoot-em-up theme
    player.playerColor = MyColor(0, 255, 0, 255);                      // Green color for player ship
    
    // Visual representation for 2D shoot-em-up
    player.portraitImageIndex = BlitObj2DIndexType::IMG_COMPANYLOGO;    // Use logo as portrait placeholder
    player.frameImageIndex = BlitObj2DIndexType::IMG_WINFRAME1;         // Use window frame for UI
    
    // Position and movement setup
    player.position2D = startPosition;                                  // Set starting 2D position
    player.position3D = Vector3(startPosition.x, startPosition.y, 0.0f); // Convert to 3D position
    player.velocity2D = Vector2(0.0f, 0.0f);                           // No initial velocity
    player.velocity3D = Vector3(0.0f, 0.0f, 0.0f);                     // No initial 3D velocity
    player.mapPosition = startPosition;                                 // Set map position same as world position
    player.rotation = 0.0f;                                             // No initial rotation
    
    // Player state configuration
    player.currentState = PlayerState::ACTIVE;                         // Set player as active
    player.isDead = false;                                              // Player starts alive
    player.isActive = true;                                             // Player participates in game
    player.deathAnimation = DeathAnimationState::NONE;                  // No death animation initially
    
    // Health and combat statistics for shoot-em-up
    player.health = 100;                                                // Standard health amount
    player.maxHealth = 100;                                             // Maximum health capacity
    player.armour = 50;                                                 // Ship armour protection
    player.maxArmour = 100;                                             // Maximum armour capacity
    player.shield = 75;                                                 // Energy shield strength
    player.maxShield = 100;                                             // Maximum shield capacity
    
    // Scoring and progression
    player.score = 0;                                                   // Start with no score
    player.highScore = 0;                                               // No high score initially
    player.lives = 3;                                                   // Standard 3 lives for shoot-em-up
    player.level = 1;                                                   // Start at level 1
    player.experience = 0;                                              // No initial experience
    player.experienceToNext = 1000;                                     // 1000 XP needed for next level
    
    // Combat attributes for shoot-em-up gameplay
    player.attackPower = 25;                                            // Ship weapon damage
    player.defenseRating = 15;                                          // Ship defensive rating
    player.criticalChance = 10;                                         // 10% critical hit chance
    player.criticalMultiplier = 2;                                      // 2x critical damage
    player.attackSpeed = 2.5f;                                          // 2.5 attacks per second
    player.movementSpeed = 200.0f;                                      // 200 pixels per second movement
    
    // Resource management
    player.ammunition = 100;                                            // Starting ammunition count
    player.maxAmmunition = 150;                                         // Maximum ammunition capacity
    player.energy = 100;                                                // Energy for special weapons
    player.maxEnergy = 100;                                             // Maximum energy capacity
    
    // Timer system setup (useful for power-up durations, invincibility, etc.)
    player.timerActive = false;                                         // Timer not active initially
    player.timerStart = std::chrono::steady_clock::now();               // Initialize timer start
    player.timerCurrent = player.timerStart;                            // Initialize current time
    player.totalTimeElapsed = std::chrono::milliseconds(0);             // No elapsed time initially
    
    // Network player settings
    player.isNetworkPlayer = false;                                     // Local player by default
    player.networkSessionID = "";                                       // No network session initially
    player.networkLatency = 0;                                          // No network latency for local player
    
    #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_INFO, L"Shoot-em-up player %d created successfully", playerID);
    #endif
    
    return player;                                                      // Return configured player
}
```

### Creating an RPG Character

```cpp
// Example function to create an RPG character configuration
PlayerInfo CreateRPGCharacter(int playerID, const std::string& characterName, const Vector2& startPosition) {
    #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_INFO, L"Creating RPG character %d: %S at position (%.2f, %.2f)", 
            playerID, std::wstring(characterName.begin(), characterName.end()).c_str(), startPosition.x, startPosition.y);
    #endif
    
    PlayerInfo character;                                               // Create new character information structure
    
    // Basic character identification
    character.playerID = playerID;                                      // Set unique character identifier
    character.playerName = characterName;                               // Set character display name
    character.playerTag = "HERO";                                       // Set character tag for RPG theme
    character.playerColor = MyColor(255, 255, 0, 255);                  // Gold color for hero character
    
    // Visual representation for RPG character
    character.portraitImageIndex = BlitObj2DIndexType::IMG_COMPANYLOGO; // Use logo as portrait placeholder
    character.frameImageIndex = BlitObj2DIndexType::IMG_WINFRAME1;      // Use window frame for character UI
    
    // Position and movement setup
    character.position2D = startPosition;                              // Set starting 2D position
    character.position3D = Vector3(startPosition.x, startPosition.y, 0.0f); // Convert to 3D position
    character.velocity2D = Vector2(0.0f, 0.0f);                        // No initial velocity
    character.velocity3D = Vector3(0.0f, 0.0f, 0.0f);                  // No initial 3D velocity
    character.mapPosition = startPosition;                              // Set map position
    character.rotation = 0.0f;                                          // No initial rotation
    
    // Character state configuration
    character.currentState = PlayerState::ACTIVE;                      // Set character as active
    character.isDead = false;                                           // Character starts alive
    character.isActive = true;                                          // Character participates in game
    character.deathAnimation = DeathAnimationState::NONE;               // No death animation initially
    
    // Health and combat statistics for RPG
    character.health = 150;                                             // Higher health for RPG character
    character.maxHealth = 150;                                          // Maximum health capacity
    character.armour = 25;                                              // Starting armour protection
    character.maxArmour = 100;                                          // Maximum armour capacity
    character.shield = 0;                                               // No shield initially (magic barrier)
    character.maxShield = 50;                                           // Maximum shield capacity
    
    // RPG-specific attributes (classic D&D style)
    character.strength = 16;                                            // High physical power
    character.intelligence = 14;                                        // Good mental power
    character.dexterity = 12;                                           // Average agility
    character.constitution = 15;                                        // Good health and endurance
    character.charisma = 13;                                            // Decent social skills
    character.wisdom = 11;                                              // Average perception
    character.luck = 10;                                                // Average luck
    
    // Combat attributes derived from RPG stats
    character.attackPower = character.strength + 5;                     // Attack based on strength
    character.defenseRating = character.constitution / 2;               // Defense based on constitution
    character.criticalChance = character.dexterity / 2;                 // Critical chance based on dexterity
    character.criticalMultiplier = 3;                                   // Higher critical multiplier for RPG
    character.attackSpeed = 1.0f + (character.dexterity * 0.05f);      // Attack speed based on dexterity
    character.movementSpeed = 100.0f + (character.dexterity * 2.0f);   // Movement speed based on dexterity
    
    // RPG resource management
    character.mana = character.intelligence * 5;                       // Mana based on intelligence
    character.maxMana = character.intelligence * 5;                    // Maximum mana capacity
    character.energy = 100;                                             // Energy for special abilities
    character.maxEnergy = 100;                                          // Maximum energy capacity
    
    // Experience and leveling system
    character.score = 0;                                                // Start with no score
    character.highScore = 0;                                            // No high score initially
    character.level = 1;                                                // Start at level 1
    character.experience = 0;                                           // No initial experience
    character.experienceToNext = character.level * 1000;               // XP needed scales with level
    
    // Equipment and inventory initialization
    character.equippedWeapon = -1;                                      // No weapon equipped initially
    character.equippedArmour = -1;                                      // No armour equipped initially
    character.equippedAccessory = -1;                                   // No accessory equipped initially
    character.inventory.clear();                                        // Empty inventory
    character.inventory.reserve(50);                                    // Reserve space for 50 items
    
    // Achievement and quest tracking
    character.unlockedAchievements.clear();                             // No achievements initially
    character.completedQuests.clear();                                  // No completed quests
    character.discoveredAreas.clear();                                  // No discovered areas
    
    // Timer system setup (useful for buff durations, cooldowns, etc.)
    character.timerActive = false;                                      // Timer not active initially
    character.timerStart = std::chrono::steady_clock::now();            // Initialize timer start
    character.timerCurrent = character.timerStart;                      // Initialize current time
    character.totalTimeElapsed = std::chrono::milliseconds(0);          // No elapsed time initially
    
    #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_INFO, L"RPG character %d created successfully with stats: STR:%d INT:%d DEX:%d", 
            playerID, character.strength, character.intelligence, character.dexterity);
    #endif
    
    return character;                                                   // Return configured character
}
```

## Timer System Usage

### Demonstrating Player Timer Functionality

```cpp
// Example function to demonstrate player timer usage
void DemonstratePlayerTimer(int playerID, const std::string& timerPurpose) {
    #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_INFO, L"Demonstrating timer usage for player %d: %S", 
            playerID, std::wstring(timerPurpose.begin(), timerPurpose.end()).c_str());
    #endif
    
    // Validate player before using timer
    if (!gamePlayer.IsPlayerValid(playerID)) {
        #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_ERROR, L"Cannot demonstrate timer for invalid player %d", playerID);
        #endif
        return;                                                         // Exit if player is invalid
    }
    
    // Start the player timer for demonstration
    gamePlayer.StartPlayerTimer(playerID);                              // Begin timing event
    
    #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_INFO, L"Timer started for player %d - purpose: %S", 
            playerID, std::wstring(timerPurpose.begin(), timerPurpose.end()).c_str());
    #endif
    
    // Simulate some game activity (in real game, this would be actual gameplay)
    std::this_thread::sleep_for(std::chrono::milliseconds(500));        // Simulate 500ms of activity
    
    // Update timer to calculate elapsed time
    gamePlayer.UpdatePlayerTimer(playerID);                             // Update timer calculations
    
    // Get player information to check timer results
    const PlayerInfo* player = gamePlayer.GetPlayerInfo(playerID);      // Get player information
    if (player && player->timerActive) {
        #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_INFO, L"Player %d timer update - elapsed: %lld ms", 
                playerID, player->totalTimeElapsed.count());
        #endif
    }
    
    // Stop the timer after demonstration
    gamePlayer.StopPlayerTimer(playerID);                               // End timing event
    
    #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_INFO, L"Timer demonstration completed for player %d", playerID);
    #endif
}
```

## Collision Detection

### Setting Up and Testing Collision Detection

```cpp
// Example function to demonstrate collision detection system
void DemonstrateCollisionDetection(int playerID) {
    #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_INFO, L"Demonstrating collision detection for player %d", playerID);
    #endif
    
    // Validate player before setting up collision
    if (!gamePlayer.IsPlayerValid(playerID)) {
        #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_ERROR, L"Cannot demonstrate collision for invalid player %d", playerID);
        #endif
        return;                                                         // Exit if player is invalid
    }
    
    // Initialize collision bitmap with example dimensions
    int bitmapWidth = 800;                                              // Example bitmap width
    int bitmapHeight = 600;                                             // Example bitmap height
    
    if (!gamePlayer.InitializeCollisionBitmap(playerID, bitmapWidth, bitmapHeight)) {
        #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_ERROR, L"Failed to initialize collision bitmap for player %d", playerID);
        #endif
        return;                                                         // Exit if bitmap initialization failed
    }
    
    #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_INFO, L"Collision bitmap initialized for player %d (%dx%d)", 
            playerID, bitmapWidth, bitmapHeight);
    #endif
    
    // Set some collision pixels for demonstration
    Vector2 solidPixel1(100.0f, 150.0f);                               // First solid collision point
    Vector2 solidPixel2(200.0f, 250.0f);                               // Second solid collision point
    Vector2 emptyPixel(300.0f, 350.0f);                                // Empty collision point
    
    // Set collision pixels
    gamePlayer.SetCollisionPixel(playerID, solidPixel1, true);          // Set first pixel as solid
    gamePlayer.SetCollisionPixel(playerID, solidPixel2, true);          // Set second pixel as solid
    gamePlayer.SetCollisionPixel(playerID, emptyPixel, false);          // Set third pixel as empty
    
    #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
        debug.logLevelMessage(LogLevel::LOG_INFO, L"Collision pixels set for demonstration");
    #endif
    
    // Test collision detection at various points
    bool collision1 = gamePlayer.CheckCollisionAtPoint(playerID, solidPixel1); // Check first solid pixel
    bool collision2 = gamePlayer.CheckCollisionAtPoint(playerID, solidPixel2); // Check second solid pixel
    bool collision3 = gamePlayer.CheckCollisionAtPoint(playerID, emptyPixel);  // Check empty pixel
    bool collision4 = gamePlayer.CheckCollisionAtPoint(playerID, Vector2(50.0f, 75.0f)); // Check unset pixel
    
    #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_INFO, L"Collision test results for player %d:", playerID);
        debug.logDebugMessage(LogLevel::LOG_INFO, L"  Point (%.0f,%.0f): %s", solidPixel1.x, solidPixel1.y, 
            collision1 ? L"COLLISION" : L"NO COLLISION");
        debug.logDebugMessage(LogLevel::LOG_INFO, L"  Point (%.0f,%.0f): %s", solidPixel2.x, solidPixel2.y, 
            collision2 ? L"COLLISION" : L"NO COLLISION");
        debug.logDebugMessage(LogLevel::LOG_INFO, L"  Point (%.0f,%.0f): %s", emptyPixel.x, emptyPixel.y, 
            collision3 ? L"COLLISION" : L"NO COLLISION");
        debug.logDebugMessage(LogLevel::LOG_INFO, L"  Point (50,75): %s", 
            collision4 ? L"COLLISION" : L"NO COLLISION");
    #endif
    
    // Clear collision bitmap after demonstration
    gamePlayer.ClearCollisionBitmap(playerID);                          // Clear all collision data
    
    #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
        debug.logLevelMessage(LogLevel::LOG_INFO, L"Collision detection demonstration completed for player %d", playerID);
    #endif
}
```

## Network Synchronization

### Demonstrating Network Player Synchronization

```cpp
#if defined(_DEBUG_NETWORKMANAGER_) && defined(_DEBUG)
// Example function to demonstrate network player synchronization
void DemonstrateNetworkSync(int localPlayerID, int remotePlayerID) {
    debug.logDebugMessage(LogLevel::LOG_INFO, L"Demonstrating network synchronization between players %d and %d", 
        localPlayerID, remotePlayerID);
    
    // Check if network functionality is available
    if (!networkManager.IsInitialized()) {
        debug.logLevelMessage(LogLevel::LOG_ERROR, L"Network manager not initialized - cannot demonstrate network sync");
        return;                                             // Exit if network not available
    }
    
    // Validate both players
    if (!gamePlayer.IsPlayerValid(localPlayerID) || !gamePlayer.IsPlayerValid(remotePlayerID)) {
        debug.logLevelMessage(LogLevel::LOG_ERROR, L"Invalid player IDs for network sync demonstration");
        return;                                             // Exit if players are invalid
    }
    
    // Get local player information
    PlayerInfo* localPlayer = gamePlayer.GetPlayerInfo(localPlayerID); // Get local player data
    if (!localPlayer) {
        debug.logLevelMessage(LogLevel::LOG_ERROR, L"Failed to get local player information");
        return;                                             // Exit if cannot get player data
    }
    
    // Modify local player data to simulate game changes
    localPlayer->position2D.x += 10.0f;                    // Move player 10 pixels right
    localPlayer->position2D.y += 5.0f;                     // Move player 5 pixels down
    localPlayer->score += 100;                             // Add 100 points to score
    localPlayer->health -= 10;                             // Reduce health by 10 points
    
    debug.logDebugMessage(LogLevel::LOG_INFO, L"Local player %d data modified - new position: (%.2f, %.2f), score: %llu", 
        localPlayerID, localPlayer->position2D.x, localPlayer->position2D.y, localPlayer->score);
    
    // Send local player information over network
    if (gamePlayer.SendPlayerInfo(localPlayerID)) {
        debug.logLevelMessage(LogLevel::LOG_INFO, L"Local player info sent successfully over network");
    } else {
        debug.logLevelMessage(LogLevel::LOG_ERROR, L"Failed to send local player info over network");
        return;                                             // Exit if send failed
    }
    
    // Simulate receiving remote player information
    if (gamePlayer.ReceivePlayerInfo(remotePlayerID)) {
        debug.logLevelMessage(LogLevel::LOG_INFO, L"Remote player info received successfully from network");
        
        // Get updated remote player information
        const PlayerInfo* remotePlayer = gamePlayer.GetPlayerInfo(remotePlayerID); // Get remote player data
        if (remotePlayer) {
            debug.logDebugMessage(LogLevel::LOG_INFO, L"Remote player %d data - position: (%.2f, %.2f), score: %llu", 
                remotePlayerID, remotePlayer->position2D.x, remotePlayer->position2D.y, remotePlayer->score);
        }
    } else {
        debug.logLevelMessage(LogLevel::LOG_WARNING, L"No remote player info available to receive");
    }
    
    // Broadcast local player update to all connected clients
    if (gamePlayer.BroadcastPlayerUpdate(localPlayerID)) {
        debug.logLevelMessage(LogLevel::LOG_INFO, L"Player update broadcast successfully");
    } else {
        debug.logLevelMessage(LogLevel::LOG_WARNING, L"Failed to broadcast player update");
    }
    
    debug.logLevelMessage(LogLevel::LOG_INFO, L"Network synchronization demonstration completed");
}
#endif
```

## Complete Usage Demonstration

### Comprehensive GamePlayer Usage Example

```cpp
//==============================================================================
// Main Example Function - Demonstrates Complete GamePlayer Usage
//==============================================================================

// Comprehensive example demonstrating all GamePlayer features
bool DemonstrateGamePlayerUsage() {
    #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
        debug.logLevelMessage(LogLevel::LOG_INFO, L"Starting comprehensive GamePlayer usage demonstration");
    #endif
    
    try {
        // Step 1: Initialize the GamePlayer system
        #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"Step 1: Initializing GamePlayer system");
        #endif
        
        if (!gamePlayer.Initialize()) {
            #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
                debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"Failed to initialize GamePlayer system");
            #endif
            return false;                                   // Exit if initialization failed
        }
        
        #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"GamePlayer system initialized successfully");
        #endif
        
        // Step 2: Configure game status and account
        #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"Step 2: Configuring game status and account");
        #endif
        
        // Set up game status for a multi-game type session
        GameStatus& gameStatus = gamePlayer.GetGameStatus();   // Get game status manager
        gameStatus.SetCurrentGameType(GameType::GT_SHOOTEMUP | GameType::GT_ACTION | GameType::GT_ARCADE); // Combined game types
        gameStatus.SetActivePlayerCount(2);                    // Set for 2 players
        gameStatus.SetDifficultyLevel(3);                      // Medium difficulty
        gameStatus.SetNetworkGame(false);                      // Local game
        gameStatus.InitializeGame();                           // Initialize game systems
        
        // Set up game account
        GameAccount& gameAccount = gamePlayer.GetGameAccount(); // Get game account manager
        gameAccount.LoadAccountData("DEMO_PLAYER_001");         // Load demo account
        gameAccount.AddDLCAccess("EXPANSION_PACK_1");           // Grant access to expansion pack
        gameAccount.AddDLCAccess("BONUS_LEVELS");               // Grant access to bonus levels
        
        #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_INFO, L"Game configured - Type: 0x%X, Players: %d, Difficulty: %d", 
                static_cast<uint32_t>(gameStatus.GetCurrentGameType()), 
                gameStatus.GetActivePlayerCount(), gameStatus.GetDifficultyLevel());
        #endif
        
        // Step 3: Create and initialize players
        #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"Step 3: Creating and initializing players");
        #endif
        
        // Create Player 1 - Shoot-em-up style
        PlayerInfo player1 = CreateShootEmUpPlayer(0, "AceWing", Vector2(100.0f, 300.0f)); // Create shoot-em-up player
        if (!gamePlayer.InitPlayer(0, player1)) {
            #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
                debug.logLevelMessage(LogLevel::LOG_ERROR, L"Failed to initialize Player 1");
            #endif
            return false;                                   // Exit if player initialization failed
        }
        
        // Create Player 2 - RPG character style
        PlayerInfo player2 = CreateRPGCharacter(1, "Eldara", Vector2(200.0f, 300.0f)); // Create RPG character
        if (!gamePlayer.InitPlayer(1, player2)) {
            #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
                debug.logLevelMessage(LogLevel::LOG_ERROR, L"Failed to initialize Player 2");
            #endif
            return false;                                   // Exit if player initialization failed
        }
        
        #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_INFO, L"Players initialized - Active count: %d", 
                gamePlayer.GetActivePlayerCount());
        #endif
        
        // Step 4: Load tiled map data
        #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"Step 4: Loading tiled map data");
        #endif
        
        // Note: In a real implementation, you would have actual map files
        // For this example, we'll create dummy files or skip if files don't exist
        std::string mapFilename = "Assets/level1_map.dat";      // Example map file
        std::string overlayFilename = "Assets/level1_overlay.dat"; // Example overlay file
        
        // Attempt to load tiled map (this may fail if files don't exist - that's okay for demo)
        if (gamePlayer.LoadTiledMap(mapFilename)) {
            #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
                debug.logLevelMessage(LogLevel::LOG_INFO, L"Tiled map loaded successfully");
            #endif
        } else {
            #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
                debug.logLevelMessage(LogLevel::LOG_WARNING, L"Tiled map loading failed - continuing without map");
            #endif
        }
        
        if (gamePlayer.LoadTiledMapOverlay(overlayFilename)) {
            #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
                debug.logLevelMessage(LogLevel::LOG_INFO, L"Tiled map overlay loaded successfully");
            #endif
        } else {
            #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
                debug.logLevelMessage(LogLevel::LOG_WARNING, L"Tiled map overlay loading failed - continuing without overlay");
            #endif
        }
        
        // Step 5: Start the game session
        #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"Step 5: Starting game session");
        #endif
        
        gameStatus.StartGame();                                 // Begin active gameplay
        
        #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_INFO, L"Game session started - Active: %s, Paused: %s", 
                gameStatus.IsGameActive() ? L"Yes" : L"No", gameStatus.IsGamePaused() ? L"Yes" : L"No");
        #endif
        
        // Step 6: Demonstrate player timer functionality
        #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"Step 6: Demonstrating player timer functionality");
        #endif
        
        DemonstratePlayerTimer(0, "Power-up duration tracking");    // Demo timer for player 1
        DemonstratePlayerTimer(1, "Spell cooldown timing");         // Demo timer for player 2
        
        // Step 7: Demonstrate collision detection
        #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"Step 7: Demonstrating collision detection");
        #endif
        
        DemonstrateCollisionDetection(0);                          // Demo collision for player 1
        DemonstrateCollisionDetection(1);                          // Demo collision for player 2
        
        // Step 8: Simulate game loop with player updates
        #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"Step 8: Simulating game loop with player updates");
        #endif
        
        // Simulate several game frames
        for (int frame = 0; frame < 5; ++frame) {
            float deltaTime = 0.016f;                              // 60 FPS = 16.67ms per frame
            
            // Update all players
            gamePlayer.UpdateAllPlayers(deltaTime);                // Update all active players
            
            // Check player status
            bool player1Status = gamePlayer.CheckPlayerStatus(0);  // Check player 1 status
            bool player2Status = gamePlayer.CheckPlayerStatus(1);  // Check player 2 status
            
            #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
                debug.logDebugMessage(LogLevel::LOG_DEBUG, L"Frame %d - Player 1 status: %s, Player 2 status: %s", 
                    frame, player1Status ? L"OK" : L"Not OK", player2Status ? L"OK" : L"Not OK");
            #endif
            
            // Simulate some game events
            PlayerInfo* p1 = gamePlayer.GetPlayerInfo(0);           // Get player 1 data
            PlayerInfo* p2 = gamePlayer.GetPlayerInfo(1);           // Get player 2 data
            
            if (p1) {
                p1->velocity2D.x = 50.0f;                           // Move player 1 right
                p1->score += 10 * (frame + 1);                     // Increase score
            }
            
            if (p2) {
                p2->velocity2D.y = -30.0f;                          // Move player 2 up
                p2->experience += 25 * (frame + 1);                // Gain experience
            }
            
            // Small delay to simulate frame timing
            std::this_thread::sleep_for(std::chrono::milliseconds(16)); // 60 FPS timing
        }
        
        #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"Game loop simulation completed");
        #endif
        
        // Step 9: Demonstrate network functionality (if available)
        #if defined(_DEBUG_NETWORKMANAGER_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"Step 9: Demonstrating network functionality");
            
            // Check if network manager is available and initialized
            if (networkManager.IsInitialized()) {
                DemonstrateNetworkSync(0, 1);                      // Demo network sync between players
            } else {
                debug.logLevelMessage(LogLevel::LOG_INFO, L"Network manager not available - skipping network demonstration");
            }
        #endif
        
        // Step 10: Demonstrate game state management
        #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"Step 10: Demonstrating game state management");
        #endif
        
        // Pause the game
        gameStatus.PauseGame();                                     // Pause active gameplay
        
        #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_INFO, L"Game paused - Active: %s, Paused: %s", 
                gameStatus.IsGameActive() ? L"Yes" : L"No", gameStatus.IsGamePaused() ? L"Yes" : L"No");
        #endif
        
        // Simulate pause duration
        std::this_thread::sleep_for(std::chrono::milliseconds(1000)); // Pause for 1 second
        
        // Resume the game
        gameStatus.ResumeGame();                                    // Resume gameplay
        
        #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_INFO, L"Game resumed - Session time: %lld ms, Play time: %lld ms", 
                gameStatus.GetGameSessionTime().count(), gameStatus.GetGamePlayTime().count());
        #endif
        
        // Step 11: Display final statistics
        #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"Step 11: Displaying final statistics");
        #endif
        
        // Get combined score
        uint64_t totalScore = gamePlayer.GetCombinedScore();        // Get total score of all players
        
        // Get highest scoring player
        PlayerInfo* topPlayer = gamePlayer.GetHighestScoringPlayer(); // Get player with highest score
        
        // Display player statistics
        const PlayerInfo* finalP1 = gamePlayer.GetPlayerInfo(0);   // Get final player 1 data
        const PlayerInfo* finalP2 = gamePlayer.GetPlayerInfo(1);   // Get final player 2 data
        
        if (finalP1) {
            #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
                debug.logDebugMessage(LogLevel::LOG_INFO, L"Player 1 (%S) final stats:", 
                    std::wstring(finalP1->playerName.begin(), finalP1->playerName.end()).c_str());
                debug.logDebugMessage(LogLevel::LOG_INFO, L"  Position: (%.2f, %.2f)", 
                    finalP1->position2D.x, finalP1->position2D.y);
                debug.logDebugMessage(LogLevel::LOG_INFO, L"  Score: %llu, Health: %d, Lives: %d", 
                    finalP1->score, finalP1->health, finalP1->lives);
            #endif
        }
        
        if (finalP2) {
            #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
                debug.logDebugMessage(LogLevel::LOG_INFO, L"Player 2 (%S) final stats:", 
                    std::wstring(finalP2->playerName.begin(), finalP2->playerName.end()).c_str());
                debug.logDebugMessage(LogLevel::LOG_INFO, L"  Position: (%.2f, %.2f)", 
                    finalP2->position2D.x, finalP2->position2D.y);
                debug.logDebugMessage(LogLevel::LOG_INFO, L"  Score: %llu, Health: %d, Experience: %llu", 
                    finalP2->score, finalP2->health, finalP2->experience);
            #endif
        }
        
        #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_INFO, L"Combined score: %llu", totalScore);
            if (topPlayer) {
                debug.logDebugMessage(LogLevel::LOG_INFO, L"Highest scoring player: %d (%S) with %llu points", 
                    topPlayer->playerID, 
                    std::wstring(topPlayer->playerName.begin(), topPlayer->playerName.end()).c_str(), 
                    topPlayer->score);
            }
        #endif
        
        // Step 12: Cleanup and shutdown
        #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"Step 12: Cleanup and shutdown");
        #endif
        
        // End the game session
        gameStatus.TerminateGame();                                 // Terminate game by user request
        
        // Remove players
        gamePlayer.RemovePlayer(0);                                 // Remove player 1
        gamePlayer.RemovePlayer(1);                                 // Remove player 2
        
        // Unload map data
        gamePlayer.UnloadTiledMap();                                // Unload tiled map
        gamePlayer.UnloadTiledMapOverlay();                         // Unload tiled map overlay
        
        // Cleanup the GamePlayer system
        gamePlayer.Cleanup();                                       // Clean up all resources
        
        #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"GamePlayer usage demonstration completed successfully");
        #endif
        
        return true;                                                // Demonstration completed successfully
        
    }
    catch (const std::exception& e) {
        #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_TERMINATION, L"Exception during GamePlayer demonstration: %S", e.what());
        #endif
        
        // Ensure cleanup even if exception occurred
        gamePlayer.Cleanup();                                       // Force cleanup on exception
        return false;                                               // Demonstration failed
    }
}
```

## Game Application Integration

### Complete Game Application Class Example

```cpp
//==============================================================================
// Integration Example - How to Use GamePlayer in Your Main Game Loop
//==============================================================================

// Example of how to integrate GamePlayer into your main game application
class GameApplication {
private:
    bool m_isRunning;                                               // Application running flag
    std::chrono::steady_clock::time_point m_lastFrameTime;         // Last frame timestamp
    
public:
    // Constructor
    GameApplication() : m_isRunning(false), m_lastFrameTime(std::chrono::steady_clock::now()) {
        #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"GameApplication constructor called");
        #endif
    }
    
    // Destructor
    ~GameApplication() {
        #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"GameApplication destructor called");
        #endif
        
        // Ensure cleanup
        Shutdown();                                                 // Clean shutdown
    }
    
    // Initialize the game application
    bool Initialize() {
        #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"Initializing GameApplication");
        #endif
        
        try {
            // Initialize GamePlayer system
            if (!gamePlayer.Initialize()) {
                #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
                    debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"Failed to initialize GamePlayer system");
                #endif
                return false;                                       // Exit if GamePlayer init failed
            }
            
            // Set up game configuration
            GameStatus& gameStatus = gamePlayer.GetGameStatus();   // Get game status manager
            gameStatus.SetCurrentGameType(GameType::GT_SHOOTEMUP | GameType::GT_ARCADE); // Set game type
            gameStatus.SetDifficultyLevel(2);                      // Normal difficulty
            gameStatus.InitializeGame();                           // Initialize game systems
            
            // Initialize network if available
            #if defined(_DEBUG_NETWORKMANAGER_) && defined(_DEBUG)
                if (networkManager.IsInitialized()) {
                    gameStatus.SetNetworkGame(true);               // Enable network features
                    debug.logLevelMessage(LogLevel::LOG_INFO, L"Network game features enabled");
                }
            #endif
            
            m_isRunning = true;                                     // Set running flag
            m_lastFrameTime = std::chrono::steady_clock::now();     // Initialize frame timing
            
            #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
                debug.logLevelMessage(LogLevel::LOG_INFO, L"GameApplication initialized successfully");
            #endif
            
            return true;                                            // Initialization successful
        }
        catch (const std::exception& e) {
            #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
                debug.logDebugMessage(LogLevel::LOG_TERMINATION, L"Exception during GameApplication initialization: %S", e.what());
            #endif
            return false;                                           // Initialization failed
        }
    }
    
    // Main game loop
    void Run() {
        #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"Starting GameApplication main loop");
        #endif
        
        // Main application loop
        while (m_isRunning) {
            try {
                // Calculate delta time
                auto currentTime = std::chrono::steady_clock::now(); // Get current timestamp
                float deltaTime = std::chrono::duration<float>(currentTime - m_lastFrameTime).count(); // Calculate delta
                m_lastFrameTime = currentTime;                      // Update last frame time
                
                // Clamp delta time to prevent large jumps
                deltaTime = std::min(deltaTime, 0.033f);            // Maximum 33ms (30 FPS minimum)
                
                // Update game logic
                Update(deltaTime);                                  // Update game state
                
                // Render frame
                Render();                                           // Render current frame
                
                // Check for exit conditions
                GameStatus& gameStatus = gamePlayer.GetGameStatus(); // Get game status
                if (gameStatus.IsGameTerminated()) {
                    m_isRunning = false;                            // Exit if game terminated
                }
                
                // Small delay to prevent excessive CPU usage
                std::this_thread::sleep_for(std::chrono::milliseconds(1)); // 1ms delay
            }
            catch (const std::exception& e) {
                #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
                    debug.logDebugMessage(LogLevel::LOG_TERMINATION, L"Exception in main game loop: %S", e.what());
                #endif
                m_isRunning = false;                                // Exit on exception
            }
        }
        
        #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"GameApplication main loop ended");
        #endif
    }
    
    // Update game logic
    void Update(float deltaTime) {
        // Update all active players
        gamePlayer.UpdateAllPlayers(deltaTime);                    // Update player positions and states
        
        // Check player status
        std::vector<int> activePlayerIDs = gamePlayer.GetActivePlayerIDs(); // Get list of active players
        for (int playerID : activePlayerIDs) {
            if (!gamePlayer.CheckPlayerStatus(playerID)) {
                #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
                    debug.logDebugMessage(LogLevel::LOG_WARNING, L"Player %d status check failed", playerID);
                #endif
            }
        }
        
        // Handle network updates if enabled
        #if defined(_DEBUG_NETWORKMANAGER_) && defined(_DEBUG)
            GameStatus& gameStatus = gamePlayer.GetGameStatus();   // Get game status
            if (gameStatus.IsNetworkGame() && networkManager.IsConnected()) {
                // Process network packets
                networkManager.ReceivePackets();                   // Receive incoming packets
                
                // Broadcast player updates
                for (int playerID : activePlayerIDs) {
                    if (gamePlayer.IsPlayerValid(playerID)) {
                        gamePlayer.BroadcastPlayerUpdate(playerID); // Broadcast player state
                    }
                }
            }
        #endif
        
        // Additional game logic would go here (AI, physics, collision detection, etc.)
    }
    
    // Render current frame
    void Render() {
        // This would integrate with your renderer to draw players, UI, etc.
        if (renderer) {
            // Example: Render player positions, health bars, scores, etc.
            std::vector<int> activePlayerIDs = gamePlayer.GetActivePlayerIDs(); // Get active players
            
            for (int playerID : activePlayerIDs) {
                const PlayerInfo* player = gamePlayer.GetPlayerInfo(playerID); // Get player data
                if (player) {
                    // Example rendering calls (pseudo-code)
                    // renderer->DrawSprite(player->portraitImageIndex, player->position2D);
                    // renderer->DrawHealthBar(player->position2D + Vector2(0, -20), player->health, player->maxHealth);
                    // renderer->DrawScore(Vector2(10 + playerID * 200, 10), player->score);
                }
            }
        }
    }
    
    // Shutdown the application
    void Shutdown() {
        #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"Shutting down GameApplication");
        #endif
        
        try {
            m_isRunning = false;                                    // Stop main loop
            
            // Shutdown GamePlayer system
            gamePlayer.Cleanup();                                   // Clean up GamePlayer resources
            
            #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
                debug.logLevelMessage(LogLevel::LOG_INFO, L"GameApplication shutdown completed");
            #endif
        }
        catch (const std::exception& e) {
            #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
                debug.logDebugMessage(LogLevel::LOG_TERMINATION, L"Exception during GameApplication shutdown: %S", e.what());
            #endif
        }
    }
    
    // Add a player to the game
    bool AddPlayer(const std::string& playerName, const Vector2& startPosition, GameType playerGameType) {
        #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_INFO, L"Adding player: %S at position (%.2f, %.2f)", 
                std::wstring(playerName.begin(), playerName.end()).c_str(), startPosition.x, startPosition.y);
        #endif
        
        // Find available player slot
        int availableSlot = -1;                                     // Initialize slot as unavailable
        for (int i = 0; i < 8; ++i) {                               // Check all 8 possible slots
            if (!gamePlayer.IsPlayerValid(i)) {
                availableSlot = i;                                  // Found available slot
                break;                                              // Exit search loop
            }
        }
        
        if (availableSlot == -1) {
            #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
                debug.logLevelMessage(LogLevel::LOG_ERROR, L"No available player slots");
            #endif
            return false;                                           // No slots available
        }
        
        // Create player based on game type
        PlayerInfo newPlayer;                                       // Create new player structure
        if ((playerGameType & GameType::GT_RPG) != GameType::GT_NONE) {
            newPlayer = CreateRPGCharacter(availableSlot, playerName, startPosition); // Create RPG character
        } else {
            newPlayer = CreateShootEmUpPlayer(availableSlot, playerName, startPosition); // Create shoot-em-up player
        }
        
        // Initialize player in GamePlayer system
        if (!gamePlayer.InitPlayer(availableSlot, newPlayer)) {
            #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
                debug.logDebugMessage(LogLevel::LOG_ERROR, L"Failed to initialize player in slot %d", availableSlot);
            #endif
            return false;                                           // Failed to initialize player
        }
        
        // Update active player count
        GameStatus& gameStatus = gamePlayer.GetGameStatus();       // Get game status
        gameStatus.SetActivePlayerCount(gamePlayer.GetActivePlayerCount()); // Update player count
        
        #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_INFO, L"Player %S successfully added to slot %d", 
                std::wstring(playerName.begin(), playerName.end()).c_str(), availableSlot);
        #endif
        
        return true;                                                // Player added successfully
    }
    
    // Remove a player from the game
    bool RemovePlayer(int playerID) {
        #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_INFO, L"Removing player %d", playerID);
        #endif
        
        // Remove player from GamePlayer system
        if (!gamePlayer.RemovePlayer(playerID)) {
            #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
                debug.logDebugMessage(LogLevel::LOG_ERROR, L"Failed to remove player %d", playerID);
            #endif
            return false;                                           // Failed to remove player
        }
        
        // Update active player count
        GameStatus& gameStatus = gamePlayer.GetGameStatus();       // Get game status
        gameStatus.SetActivePlayerCount(gamePlayer.GetActivePlayerCount()); // Update player count
        
        #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_INFO, L"Player %d successfully removed", playerID);
        #endif
        
        return true;                                                // Player removed successfully
    }
};

//==============================================================================
// Example Usage in main.cpp
//==============================================================================

// Function to be called from main.cpp to demonstrate GamePlayer usage
int ExampleGamePlayerMain() {
    #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
        debug.logLevelMessage(LogLevel::LOG_INFO, L"Starting GamePlayer example application");
    #endif
    
    try {
        // Run the comprehensive demonstration
        if (!DemonstrateGamePlayerUsage()) {
            #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
                debug.logLevelMessage(LogLevel::LOG_ERROR, L"GamePlayer demonstration failed");
            #endif
            return -1;                                              // Return error code
        }
        
        // Example of integrated game application
        GameApplication gameApp;                                    // Create game application
        
        if (!gameApp.Initialize()) {
            #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
                debug.logLevelMessage(LogLevel::LOG_ERROR, L"GameApplication initialization failed");
            #endif
            return -2;                                              // Return error code
        }
        
        // Add some players to the game
        gameApp.AddPlayer("Player1", Vector2(100.0f, 200.0f), GameType::GT_SHOOTEMUP); // Add shoot-em-up player
        gameApp.AddPlayer("Player2", Vector2(300.0f, 200.0f), GameType::GT_RPG);       // Add RPG player
        
        // Run the game for a short demonstration (in real game, this would run until user quits)
        auto startTime = std::chrono::steady_clock::now();          // Record start time
        while (std::chrono::steady_clock::now() - startTime < std::chrono::seconds(3)) { // Run for 3 seconds
            gameApp.Update(0.016f);                                 // Update at 60 FPS
            gameApp.Render();                                       // Render frame
            std::this_thread::sleep_for(std::chrono::milliseconds(16)); // 60 FPS timing
        }
        
        // Shutdown the application
        gameApp.Shutdown();                                         // Clean shutdown
        
        #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"GamePlayer example application completed successfully");
        #endif
        
        return 0;                                                   // Success
    }
    catch (const std::exception& e) {
        #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_TERMINATION, L"Exception in GamePlayer example: %S", e.what());
        #endif
        return -3;                                                  // Return error code
    }
}
```

## Integration with main.cpp

### Adding GamePlayer Testing to Your Main Application

**File: main.cpp**  
**Line: After initializing your renderer and other systems**

```cpp
// Example usage of GamePlayer system - add this to your main.cpp
void TestGamePlayerSystem() {
    // Initialize debug output for this test
    #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
        debug.logLevelMessage(LogLevel::LOG_INFO, L"Testing GamePlayer system functionality");
    #endif
    
    // Run the comprehensive GamePlayer example
    int result = ExampleGamePlayerMain();                          // Execute GamePlayer demonstration
    
    if (result == 0) {
        #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"GamePlayer system test completed successfully");
        #endif
    } else {
        #if defined(_DEBUG_GAMEPLAYER_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_ERROR, L"GamePlayer system test failed with code: %d", result);
        #endif
    }
}
```

## Important Notes

### Debug Setup Requirements

1. **Add to Debug.h** (if not already present):
   ```cpp
   #define _DEBUG_GAMEPLAYER_          // Define this line to show debug output for GamePlayer examples
   ```

2. **Network Manager Debug** (if using network features):
   ```cpp
   #define _DEBUG_NETWORKMANAGER_      // Define this line for network debugging
   ```

### Key Features Demonstrated

- **Player Creation**: Both shoot-em-up and RPG character types
- **Timer System**: Power-up durations, cooldowns, elapsed time tracking
- **Collision Detection**: Bitmap-based collision with pixel-level accuracy
- **Network Synchronization**: Multi-player data exchange and broadcasting
- **Game State Management**: Pause/resume, game sessions, player statistics
- **Map Loading**: Tiled map support with overlay functionality
- **Resource Management**: Proper initialization and cleanup procedures

### Error Handling

All examples include comprehensive error handling and debug output to help with integration and troubleshooting. Each major operation is validated before proceeding to ensure system stability.

### Performance Considerations

- Timer updates are performed efficiently using high-resolution clocks
- Collision detection uses optimized bitmap operations
- Network operations include latency and connection validation
- Game loop timing is clamped to prevent performance issues

This example provides a complete foundation for integrating the GamePlayer system into your game engine with proper error handling, debugging, and performance optimization.

## Live game progress (the arcade games)

The arcade games keep the player record current through one call, made by the shared game HUD:

```cpp
gamePlayer.UpdatePlayerProgress(playerID, score, bestScore, lives, level, PlayerState::ACTIVE);   // once per frame
gamePlayer.SuspendPlayer(playerID);                                                                // attract mode / replay
const PlayerInfo* me = gamePlayer.GetPlayerInfo(playerID);
```

`playerName` is updated when a high-score name is entered. Games that draw no score HUD (Chess, 3D Chess, Xiangqi, Go) do not report yet.
For multi-player, give each local or network player its own ID (0 - 7) and report each separately; each game still holds a single set of score / lives today.
