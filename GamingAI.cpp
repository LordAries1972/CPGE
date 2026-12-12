// -------------------------------------------------------------------------------------------------------------
// GamingAI.cpp - Comprehensive Gaming AI Intelligence System Implementation
// Section 1: Basic Structure, Constructor, Destructor and Core Initialization
// -------------------------------------------------------------------------------------------------------------

#include "Includes.h"
#include "MyRandomizer.h"             // the engine's random streams
#include "GamingAI.h"
#include "ThreadLockHelper.h"
#include "MathPrecalculation.h"
#include "BuildInfo.h"

#if defined(_MSC_VER)
    #include <intrin.h>
#endif
#include <nlohmann/json.hpp>
#include <cmath>
#include <cstring>
#include <algorithm>
#include <stdexcept>
#include <type_traits>

// External references required by the GamingAI system
extern Debug debug;
extern ThreadManager threadManager;
extern GamePlayer gamePlayer;

#if defined(__USING_JOYSTICKS__)
    extern Joystick js;
#endif

// Suppress specific warnings for optimized assembly-equivalent code
#pragma warning(push)
#pragma warning(disable: 4996)  // Suppress deprecated function warnings for intrinsics
#pragma warning(disable: 4127)  // Suppress conditional expression is constant for template optimizations
#pragma warning(disable: 4101)  // Suppress warning C4101: 'e': unreferenced local variable

//==============================================================================
// Constructor and Destructor Implementation
//==============================================================================

// Constructor - Initialize GamingAI system with default values
// Shared session recorder and CPGE-AI-LISTENER implementation. The render thread
// submits fixed-size events; only the existing AI worker touches files or learns.
// A full queue reports a recording fault; commands are rejected unless their
// acceptance can be journalled. No disk IO or model traversal is on a game path.
class GamingAI::GameHistory {
public:
    enum Kind : uint8_t { EngineStart, Begin, Update, End, Reset, Request, Command, Result, EngineStop, BossDefeat, Decision, BoardRequest, BoardSuggestion, BoardMove, Playback, InventoryDirective, InventoryResult, RecoveryRequest, RecoveryResult };
    struct Event {
        Kind kind = Update;
        AIGameEnd reason = AIGameEnd::Reset;
        AIGameFrame frame;
        uint64_t session = 0, sequence = 0, area = 0, order = 0;
        char playerName[96] = {};
        AIBoardStatus board;
        int64_t utc = 0;
        AIGameCommand command = AIGameCommand::None;
        float value = 0;
        bool accepted = false, direct = false;
        std::array<float, 4> policy{};
        uint32_t learnedSessions = 0;
        uint64_t drops = 0;
    };
    struct Session {
        uint64_t id = 0;
        int scene = -1, player = 1, score = 0, wave = 1;
        int64_t start = 0, end = 0;
        double seconds = 0, moving = 0, firing = 0, mx = 0, my = 0, turns = 0;
        uint64_t frames = 0;
        float previousX = 0, previousY = 0;
        bool demo = false, havePosition = false;
        double stuckSeconds = 0; float px = 0, py = 0;
        uint32_t boardMoves = 0, boardCaptures = 0, boardCentres = 0;
        uint32_t bossDefeats = 0, livesLost = 0; int previousLives = -1;
        std::string playerName;
        uint64_t observations = 0, playback = 0, firstOrder = 0, lastOrder = 0, startDrops = 0, writer = 0;
        double idleSeconds = 0, healthLost = 0;
        float previousHealth = -1;
        double dangerSeconds = 0, evasionSeconds = 0;
        std::array<int,3> build {CURRENT_BUILD_VERSION,CURRENT_BUILD_SUBVERSION,CURRENT_BUILD};
        float cursorX=0,cursorY=0,carryMass=-1;
        AIReplayContext replay;               // newest presentation context seen in this session (worker-owned)
        int inventoryCount=-1; bool haveCursor=false,inventoryOpen=false;
        bool traceComplete = true, finished = false;
        // Worker-owned starting facts survive checkpoint/reload for quick review.
        nlohmann::json initialState;
    };
    struct Pending { int scene = -1, player = 1; AIGameCommand command = AIGameCommand::None; float value = 0; uint64_t sequence = 0; };
    static constexpr int64_t Retention = 21LL * 24 * 60 * 60 * 1000;
    static constexpr size_t Capacity = 16384;
    std::array<Event, Capacity> queue;
    size_t head = 0, size = 0;
    std::mutex queueMutex, cacheMutex, lifecycleMutex;
    std::array<Event,256> retryBatch; size_t retryCount = 0, retryOffset = 0;
    uint64_t lastForwarded = 0, lastAppliedEvent = 0;
    std::array<Pending, 64> commands{};
    size_t commandHead = 0, commandSize = 0, awaitingAudit = 0;
    std::atomic<bool> healthy{ true }, ready{ false }, adapt{ true };
    std::atomic<uint64_t> dropped{ 0 }, nextSequence{ 1 }, nextEvent{ 1 };
    std::atomic<uint64_t> discarded{ 0 };                 // id of a session abandoned as INCOMPLETE (shutdown / game switch): the worker builds no session summary and no checkpoint for it
    const int64_t bootUtc = Now();
    const uint64_t writer = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now().time_since_epoch()).count());
    uint64_t unverifiedRecordings = 0;
    uint64_t lastExternal = 0;
    bool record = true, recall = true, restartEnabled = true, active = false, wasOver = false;
    bool skipRecall = false, currentDemo = true, resetExpected = false, confirmArmed = false;
    int scene = -1, player = 1, stage = 0;
    float countdown = 0;
    uint64_t session = 0;
    AIGameFrame last;
    std::filesystem::path directory = AssetsDir / "AIHistory";
    std::ofstream journal;
    int64_t journalHour = -1, lastPrune = 0, lastCheckpoint = 0;
    Session working;
    std::vector<Session> sessions;
    std::unordered_map<uint64_t, AIGameStrategy> strategies, demoStrategies;
    // Low-cost live profiles are updated from value-only frames and consumed
    // by strategy lookup without file IO or model traversal on the game path.
    std::array<AIGameStrategy, 64> liveHumanStrategies{}, liveDemoStrategies{};
    // One outstanding recovery job bounds both work and memory. The render
    // thread uses try-locks; it keeps its safe local planner while waiting.
    std::mutex recoveryMutex;
    AIRecoveryJob recoveryJob;
    AIRecoveryPlan recoveryReply;
    bool recoveryBusy = false, recoveryQueued = false, recoveryReady = false;

    static AIRecoveryPlan SolveRecovery(const AIRecoveryJob& job) {
        AIRecoveryPlan result=job.plan;
        float minimum=1.0e30f;
        for (int i=0;i<job.count;++i) {
            const auto& c=job.candidates[i];
            if (c.clear) minimum=(std::min)(minimum,c.danger);
        }
        float best=-1.0e30f;
        for (int i=0;i<job.count;++i) {
            const auto& c=job.candidates[i];
            if (!c.clear || c.danger>minimum+0.001f) continue;
            const float distance=std::hypot(c.x-result.startX,c.y-result.startY);
            if (distance<0.25f) continue;
            // Escape available space first; a failed direct goal must not keep
            // winning over a clear detour. Danger has already been minimized.
            const float score=distance-.15f*std::hypot(job.goalX-c.x,job.goalY-c.y);
            if (score>best) { best=score; result.x=c.x; result.y=c.y; result.found=true; }
        }
        return result;
    }
    void ProcessRecovery() {
        AIRecoveryJob job;
        {
            std::lock_guard<std::mutex> lock(recoveryMutex);
            if (!recoveryQueued) return;
            job=recoveryJob; recoveryQueued=false;
        }
        const auto plan=SolveRecovery(job);
        Event event; event.kind=RecoveryResult; event.sequence=plan.request; event.session=plan.session;
        event.frame.scene=plan.scene; event.frame.player=plan.player; event.frame.demo=true; event.area=plan.revision;
        event.policy={plan.startX,plan.startY,plan.x,plan.y}; event.accepted=plan.found;
        if (!Push(event)) {
            std::lock_guard<std::mutex> lock(recoveryMutex);
            if (recoveryJob.plan.request==plan.request) recoveryBusy=false;
            return;
        }
        std::lock_guard<std::mutex> lock(recoveryMutex);
        if (recoveryBusy && recoveryJob.plan.request==plan.request) { recoveryReply=plan; recoveryReady=true; }
    }
    std::array<AIBoardStatus,4> boardStatus;           // Chess, 3D Chess, Xiangqi, Go (see GamingAI::BoardSlot)
    // 2048 fixed slots exceed the 800 boss encounters possible in a 1000-wave run.
    // Open addressing avoids a heap allocation on every boss death.
    std::array<uint64_t,2048> defeated{};
    bool encounterOverflow = false;
    void ClearDefeats() { defeated.fill(0); encounterOverflow=false; }
    int FindDefeat(uint64_t key, bool insert)
    {
        const uint64_t encoded=key+1; if (!encoded) return -1;
        size_t slot=static_cast<size_t>((key^(key>>29))*0x9E3779B97F4A7C15ull)&(defeated.size()-1);
        for (size_t n=0;n<defeated.size();++n)
        {
            if (defeated[slot]==encoded) return 1;
            if (!defeated[slot]) { if (insert) defeated[slot]=encoded; return insert ? 2 : 0; }
            slot=(slot+1)&(defeated.size()-1);
        }
        if (insert) { encounterOverflow=true; healthy.store(false); }
        return -1;
    }

    static int64_t Now() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count(); }
    static uint64_t Key(int s, int p) { return (static_cast<uint64_t>(static_cast<uint32_t>(p)) << 32) | static_cast<uint32_t>(s); }
    static bool Valid(int s, int p) { return s >= 0 && s < 64 && p >= 0 && p < 256; }
    static std::string Name(const Session& s) { return "game-" + std::to_string(s.scene) + "-player-" + std::to_string(s.player) + "-" + std::to_string(s.id); }

    static const char* GameId(int scene) {
        static constexpr const char* ids[] = {"asteroids","guardian","scoptiliptic","scramble","chomper","planet-assault",
            "neon-arena","trench-run","voxel-guard","chomper-3d","marble-madness","jumpman","gyrospace","dungeon",
            "spiral-tunnel","morpheous","dominion","project-x","space-spartans","incoming","stix","tempest","battle-zone",
            "tutankham","decention","burger-master","dungeon-crawl","racing","chess","chess-3d","xiangqi","soldier-on","street-thug","system-explorer",
            "go","hearts","backgammon","space-invaders-2026","galaxian-2026","galaga-2026","toadster-2026","terra-cresta-2026","time-agent-2026","high-rise-agent-2027","vault-runner-2026","terror-light","speed-raider-2026","music-master-2027","five-hundred","cribbage","pool","texas-holdem","classic-pinball"};
        static_assert(sizeof(ids)/sizeof(ids[0]) == kAiLastArcadeScene-4, "every arcade scene needs a history id");
        return scene >= 5 && scene <= kAiLastArcadeScene ? ids[scene-5] : "engine";
    }
    // Scenes added after System Explorer (39 onward) were once recorded under the placeholder id "engine": those files must stay readable.
    static bool KnownGameId(const nlohmann::json& id, int scene) { return id == GameId(scene) || (scene > 38 && scene <= kAiLastArcadeScene && id == "engine"); }
    static nlohmann::json FrameLayout() {
        return {"dt","score","lives","wave","mode","x","y","moveX","moveY","aimX","aimY","buttons","playing",
            "hasPosition","over","complete","floor","area","height","health","armour","weapon","ammo","hostiles","cursorX","cursorY","actions","playback",
            "danger","carryMass","carryCapacity","inventoryCount","inventoryOpen"};
    }
    static nlohmann::json Identity(const char* type, int scene, int player, bool demo) {
        return {{"schema",2},{"format","CPGE.GamingAI"},{"systemId","CPGE2026-Vectors"},{"recordType",type},
            {"gameId",GameId(scene)},{"scene",scene},{"player",player},{"demo",demo},{"source",demo?"demo":"human"},
            {"build",{CURRENT_BUILD_VERSION,CURRENT_BUILD_SUBVERSION,CURRENT_BUILD}},{"coordinateSystem","game-adapter"}};
    }
    static uint64_t Checksum(nlohmann::json value) {
        value.erase("checksum");
        const std::string canonical = value.dump(); uint64_t hash = 14695981039346656037ull;
        for (unsigned char ch : canonical) { hash ^= ch; hash *= 1099511628211ull; }
        return hash; // Corruption detection, not a cryptographic authenticity claim.
    }
    static void Seal(nlohmann::json& value) { value["checksum"] = Checksum(value); }
    static bool Compatible(const nlohmann::json& value, int expectedScene = -1) {
        try {
            const int scene = value.at("scene").get<int>(), player = value.at("player").get<int>();
            if (value.at("schema") != 2 || value.at("format") != "CPGE.GamingAI" || value.at("systemId") != "CPGE2026-Vectors"
                || (expectedScene >= 0 && scene != expectedScene) || !KnownGameId(value.at("gameId"), scene)
                || value.at("source") != (value.at("demo").get<bool>() ? "demo" : "human")
                || !value.at("build").is_array() || value.at("build").size() != 3) return false;
            const std::string type = value.at("recordType").get<std::string>();
            const bool engineEvent = type == "event" && scene == -1 && (value.at("kind") == EngineStart || value.at("kind") == EngineStop);
            if (type != "journal-header" && !engineEvent && !Valid(scene,player)) return false;
            if (!value.at("writerId").get<uint64_t>()) return false;
            if ((type == "session" || type == "journal-header") && value.at("frameLayout") != FrameLayout()) return false;
            if (type == "session") {
                const double seconds = value.at("seconds").get<double>();
                if (scene < 5 || scene > kAiLastArcadeScene ||!value.at("id").get<uint64_t>() || value.at("endUtcMs").get<int64_t>() < value.at("startUtcMs").get<int64_t>()
                    || !std::isfinite(seconds) || seconds < 0) return false;
            } else if (type == "event") {
                if (!value.at("eventOrder").get<uint64_t>()) return false;
                if (value.contains("frame") && (!value.at("frame").is_array() || value.at("frame").size() != FrameLayout().size())) return false;
                if (value.contains("frame")) for (const auto& field : value.at("frame"))
                    if ((!field.is_number() && !field.is_boolean()) || (field.is_number_float() && !std::isfinite(field.get<double>()))) return false;
            } else if (type != "journal-header" && type != "playback-manifest") return false;
            return value.at("checksum").get<uint64_t>() == Checksum(value);
        } catch (...) { return false; }
    }

    bool Push(Event event) {
        event.utc = Now();
        event.drops = dropped.load();
        std::lock_guard<std::mutex> lock(queueMutex);
        if (size == Capacity) { healthy.store(false); dropped.fetch_add(1); return false; }
        event.order = nextEvent.fetch_add(1);
        if (!event.sequence) event.sequence = nextSequence.fetch_add(1);
        queue[(head + size) % Capacity] = event; ++size;
        return true;
    }
    Event Make(Kind kind) const { Event e; e.kind = kind; e.session = session; e.frame = last; return e; }
    void Finish(AIGameEnd reason) {
        if (active) { Event e = Make(End); e.reason = reason; Push(e); active = false; }
    }
    void Start(int s, int p, bool demo) {
        Finish(AIGameEnd::Reset);
        scene = s; player = p; currentDemo = demo; wasOver = false;
        { std::lock_guard<std::mutex> lock(recoveryMutex); recoveryBusy=recoveryQueued=recoveryReady=false; }
        last = AIGameFrame(); last.scene = s; last.player = p; last.demo = demo;
        // UTC microseconds plus monotonic local sequence gives named sessions across
        // process restarts without using the platform's locale/time-zone formatting.
        session = (std::max)(session + 1, static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::system_clock::now().time_since_epoch()).count()));
        ClearDefeats();
        confirmArmed = false; active = record; stage = !demo && recall && !skipRecall ? 1 : 0; countdown = 15.0f; skipRecall = false;
        if (active) {
            Event e=Make(Begin);
            const PlayerInfo* info=gamePlayer.GetPlayerInfo(p);
            if (info) {
                size_t bytes=(std::min)(info->playerName.size(),sizeof(e.playerName)-1);
                if (bytes<info->playerName.size()) while (bytes && (static_cast<unsigned char>(info->playerName[bytes])&0xC0)==0x80) --bytes;
                std::memcpy(e.playerName,info->playerName.data(),bytes);
            }
            Push(e);
        }
    }
    AIGameStrategy Strategy(int s, int p, bool demo) {
        AIGameStrategy result; result.ready = ready.load();
        std::lock_guard<std::mutex> lock(cacheMutex);
        const auto& table = demo ? demoStrategies : strategies;
        const auto it = table.find(Key(s,p));
        if (it != table.end()) result = it->second;
        if (s >= 0 && s < 64) {
            const AIGameStrategy& live = (demo ? liveDemoStrategies : liveHumanStrategies)[s];
            if (live.ready) {
                result.aggression = (std::clamp)(result.aggression * 0.65f + live.aggression * 0.35f, 0.0f, 1.0f);
                result.avoidance = (std::clamp)(result.avoidance * 0.65f + live.avoidance * 0.35f, 0.0f, 1.0f);
                result.predictionSeconds = (std::max)(result.predictionSeconds, live.predictionSeconds);
                result.preferredRange = (std::clamp)(result.preferredRange * 0.65f + live.preferredRange * 0.35f, 4.0f, 40.0f);
                result.ready = true;
            }
        }
        // Autonomous demos always consume core advice. The adaptation setting
        // controls human challenge adjustment, not the selected demo controller.
        if (!demo && !adapt.load()) {
            AIGameStrategy neutral; neutral.ready=result.ready; neutral.sessions=result.sessions;
            neutral.recentSessions=result.recentSessions; neutral.recentScore=result.recentScore; result=neutral;
        }
        return result;
    }
    AIGameFlow Advance(int s, bool demo, bool reset, float dt, bool confirm, bool cancel, bool allow, int p) {
        if (!Valid(s,p)) { Finish(AIGameEnd::SceneChange); stage = 0; scene = -1; return {}; }
        if (s != scene) Finish(AIGameEnd::SceneChange);
        resetExpected = s != scene || demo != currentDemo || reset;
        if (resetExpected) Start(s,p,demo);
        AIGameFlow out; out.stage = stage; out.seconds = countdown; out.hold = stage != 0;
        if (!stage) return out;
        if (!allow) { confirmArmed=false; return out; }
        if (!confirm) confirmArmed=true;
        countdown = (std::max)(0.0f, countdown - (std::clamp)(dt,0.0f,0.25f));
        if (cancel || (confirm && confirmArmed) || countdown <= 0) {
            Event decision=Make(Decision); decision.value=static_cast<float>(stage); decision.accepted=!cancel;
            decision.reason=cancel ? AIGameEnd::Abort : AIGameEnd::Reset; Push(decision);
        }
        if (cancel && stage == 2) { Finish(AIGameEnd::Abort); stage = 0; out.cancel = true; out.hold = false; }
        else if (cancel || (confirm && confirmArmed) || countdown <= 0) {
            const int previous = stage; stage = 0; out.hold = false;
            if (previous == 2) { out.restart = true; skipRecall = true; }
        }
        out.seconds = countdown; return out;
    }
    // Newest presentation context per scene (index 0 human, 1 demo). `live` is touched on the game thread under lifecycleMutex; `persisted` is filled by the worker from the
    // replay-context.json file (cacheMutex) so a context survives a restart.
    std::array<std::array<AIReplayContext,2>,64> live{}, persisted{};
    nlohmann::json replayFile = nlohmann::json::object();
    static bool SameReplay(const AIReplayContext& a, const AIReplayContext& b) {
        return a.valid==b.valid && a.mode==b.mode && a.view==b.view && a.weather==b.weather && a.seed==b.seed && std::strncmp(a.track,b.track,sizeof(a.track))==0
            && std::fabs(a.yaw-b.yaw)<5.0f && std::fabs(a.pitch-b.pitch)<5.0f && std::fabs(a.distance-b.distance)<1.0f && std::fabs(a.timeOfDay-b.timeOfDay)<0.05f
            && std::fabs(a.musicSeconds-b.musicSeconds)<10.0f;
    }
    static nlohmann::json ReplayJson(const AIReplayContext& c) {
        char track[sizeof(c.track)+1]={}; std::memcpy(track,c.track,sizeof(c.track));
        return {{"mode",c.mode},{"view",c.view},{"weather",c.weather},{"yaw",c.yaw},{"pitch",c.pitch},{"distance",c.distance},{"timeOfDay",c.timeOfDay},
            {"musicSeconds",c.musicSeconds},{"seed",c.seed},{"track",std::string(track)}};
    }
    static AIReplayContext ReplayFromJson(const nlohmann::json& j) {
        AIReplayContext c; if (!j.is_object()) return c;
        c.mode=j.value("mode",0); c.view=j.value("view",0); c.weather=j.value("weather",0); c.yaw=j.value("yaw",0.0f); c.pitch=j.value("pitch",0.0f); c.distance=j.value("distance",0.0f);
        c.timeOfDay=j.value("timeOfDay",0.0f); c.musicSeconds=j.value("musicSeconds",0.0f); c.seed=j.value("seed",0u);
        const std::string t=j.value("track",std::string()); const size_t n=(std::min)(t.size(),sizeof(c.track)-1); std::memcpy(c.track,t.c_str(),n); c.track[n]=0; c.valid=true; return c;
    }
    void Observe(AIGameFrame frame) {
        last = frame;
        if (frame.scene >= 0 && frame.scene < 64) {
            std::lock_guard<std::mutex> lock(cacheMutex);
            AIGameStrategy& live = (frame.demo ? liveDemoStrategies : liveHumanStrategies)[frame.scene];
            const float dt = (std::clamp)(frame.dt, 0.0f, 0.25f);
            const float movement = (std::clamp)(std::sqrt(frame.moveX * frame.moveX + frame.moveY * frame.moveY), 0.0f, 1.0f);
            const float firing = (frame.buttons & 1u) ? 1.0f : 0.0f;
            const float danger = (std::clamp)(frame.danger, 0.0f, 1.0f);
            const float weight = (std::clamp)(0.02f + dt * 0.08f, 0.02f, 0.08f);
            if (!live.ready) { live = AIGameStrategy(); live.ready = true; }
            live.aggression += (0.30f + movement * 0.20f + firing * 0.35f - live.aggression) * weight;
            live.avoidance += (0.35f + danger * 0.55f + (1.0f - movement) * 0.10f - live.avoidance) * weight;
            live.predictionSeconds += ((std::clamp)(0.08f + movement * 0.18f, 0.0f, 0.30f) - live.predictionSeconds) * weight;
            if (frame.hostiles > 0) live.preferredRange += (14.0f + danger * 8.0f - live.preferredRange) * weight;
        }
        if (frame.replay.valid && frame.scene>=0 && frame.scene<64) live[frame.scene][frame.demo?1:0]=frame.replay;
        if (record && session && active) { Event e = Make(Update); Push(e); }
        if (frame.complete) Finish(AIGameEnd::Complete);
        if (frame.over && !wasOver) {
            Finish(AIGameEnd::GameOver);
            if (!frame.demo && restartEnabled) { stage = 2; countdown = 15.0f; confirmArmed=false; }
        }
        wasOver = frame.over;
    }
    bool Submit(int s, AIGameCommand command, float value, uint64_t sequence, int p) {
        Event e; e.kind = Command; e.frame.scene = s; e.frame.player = p; e.command = command; e.value = value; e.sequence = sequence; e.direct = true;
        const bool valid = Valid(s,p) && std::isfinite(value) && command >= AIGameCommand::Pause && command <= AIGameCommand::Aggression;
        std::lock_guard<std::mutex> lock(queueMutex);
        #if defined(DEFINE_EXT_CMD_SEQUENCE)
            e.accepted = ready.load() && valid && sequence > lastExternal && commandSize + awaitingAudit < commands.size();
        #else
            (void)valid;
            e.accepted = false;
        #endif
        e.utc = Now(); e.order = nextEvent.fetch_add(1);
        if (size == Capacity) { healthy.store(false); dropped.fetch_add(1); return false; }
        queue[(head+size)%Capacity] = e; ++size;
        if (e.accepted) {
            lastExternal = sequence;
            ++awaitingAudit;
        }
        return e.accepted;
    }
    static nlohmann::json Summary(const Session& s, bool completed, int reason) {
        nlohmann::json value = { {"schema",2},{"analysis","unique-analysis"},{"playerName",s.playerName},{"name",Name(s)},{"id",s.id},{"scene",s.scene},{"player",s.player},{"startUtcMs",s.start},{"endUtcMs",s.end},
            {"demo",s.demo},{"finished",completed},{"reason",reason},{"score",s.score},{"wave",s.wave},{"seconds",s.seconds},{"frames",s.frames},
            {"movingSeconds",s.moving},{"firingSeconds",s.firing},{"moveX",s.mx},{"moveY",s.my},{"turns",s.turns},{"bossDefeats",s.bossDefeats},{"stuckSeconds",s.stuckSeconds},{"livesLost",s.livesLost},{"boardMoves",s.boardMoves},{"boardCaptures",s.boardCaptures},{"boardCentres",s.boardCentres} };
        value.update(Identity("session",s.scene,s.player,s.demo));
        value["frameLayout"]=FrameLayout(); value["observations"]=s.observations; value["playback"]=s.playback;
        value["writerId"]=s.writer;
        value["build"]=s.build; value["dangerSeconds"]=s.dangerSeconds; value["evasionSeconds"]=s.evasionSeconds;
        value["firstEventOrder"]=s.firstOrder; value["lastEventOrder"]=s.lastOrder;
        value["idleSeconds"]=s.idleSeconds; value["healthLost"]=s.healthLost;
        value["traceComplete"]=s.traceComplete; value["eligibleForLearning"]=completed && s.traceComplete && s.frames>0;
        value["initialState"]=s.initialState;
        if (s.replay.valid) value["replayContext"]=ReplayJson(s.replay);          // how the session was being presented (mode, camera, world, music + time index)
        Seal(value); return value;
    }
    static Session Decode(const nlohmann::json& j) {
        if (!Compatible(j) || j.at("recordType")!="session") throw std::runtime_error("Incompatible AI recording");
        Session s; s.playerName=j.value("playerName",std::string()); s.id=j.at("id").get<uint64_t>(); s.scene=j.at("scene").get<int>(); s.player=j.value("player",1);
        s.start=j.at("startUtcMs").get<int64_t>(); s.end=j.value("endUtcMs",s.start); s.demo=j.value("demo",false);
        s.score=j.value("score",0); s.wave=j.value("wave",1); s.seconds=j.value("seconds",0.0); s.frames=j.value("frames",uint64_t(0));
        s.moving=j.value("movingSeconds",0.0); s.firing=j.value("firingSeconds",0.0); s.mx=j.value("moveX",0.0); s.my=j.value("moveY",0.0); s.turns=j.value("turns",0.0); s.bossDefeats=j.value("bossDefeats",0u); s.stuckSeconds=j.value("stuckSeconds",0.0); s.livesLost=j.value("livesLost",0u); s.boardMoves=j.value("boardMoves",0u); s.boardCaptures=j.value("boardCaptures",0u); s.boardCentres=j.value("boardCentres",0u);
        s.observations=j.value("observations",uint64_t(0)); s.playback=j.value("playback",uint64_t(0));
        s.firstOrder=j.value("firstEventOrder",uint64_t(0)); s.lastOrder=j.value("lastEventOrder",uint64_t(0));
        s.idleSeconds=j.value("idleSeconds",0.0); s.healthLost=j.value("healthLost",0.0); s.traceComplete=j.value("traceComplete",false); s.writer=j.at("writerId").get<uint64_t>();
        s.build=j.at("build").get<std::array<int,3>>(); s.dangerSeconds=j.value("dangerSeconds",0.0); s.evasionSeconds=j.value("evasionSeconds",0.0);
        s.finished=j.value("finished",false);
        s.initialState=j.value("initialState",nlohmann::json());
        if (j.contains("replayContext")) s.replay=ReplayFromJson(j["replayContext"]);
        return s;
    }
    void WriteJson(const std::filesystem::path& path, const nlohmann::json& value) {
        // Write a sibling first; preserve the previous snapshot until it is complete.
        auto temp = path; temp += ".tmp";
        { std::ofstream out(temp,std::ios::binary|std::ios::trunc); out << value.dump(2); out.flush(); if (!out) throw std::runtime_error("AI history write failed"); }
        // Replacing the snapshot can fail for a moment on Windows when something else has the file open (a virus scanner, a script reading the history).  That used to THROW out of the worker and
        // the whole game closed with "History IO failed".  Now every filesystem step uses error codes, the replacement is retried a few times, a half-done swap is put back, and if the file
        // stays locked the previous snapshot is simply kept (the temp file is replaced by the next write): a locked history file is never a reason to stop the game.
        std::error_code ec; auto old=path; old += ".previous";
        for (int attempt=0; attempt<4; ++attempt)
        {
            ec.clear();
            if (std::filesystem::exists(path,ec)) {
                std::filesystem::remove(old,ec); ec.clear(); std::filesystem::rename(path,old,ec);
                if (ec) { std::this_thread::sleep_for(std::chrono::milliseconds(15)); continue; }
            }
            ec.clear(); std::filesystem::rename(temp,path,ec);
            if (!ec) { std::filesystem::remove(old,ec); return; }
            std::error_code back; if (!std::filesystem::exists(path,back) && std::filesystem::exists(old,back)) std::filesystem::rename(old,path,back);       // put the previous snapshot back
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
    }
    void Rebuild() {
        const int64_t now=Now();
        std::unordered_map<uint64_t,AIGameStrategy> result, demoResult;
        // Newest fifteen human games per scene/player; demos cannot train the
        // player's challenge profile. Three-day recall is calculated independently.
        std::sort(sessions.begin(),sessions.end(),[](const Session& a,const Session& b){return a.end>b.end;});
        for (const Session& s:sessions) {
            if (!Valid(s.scene,s.player) || s.end < now-Retention || s.frames == 0 || !s.traceComplete || !s.finished) continue;
            auto& r=(s.demo ? demoResult : result)[Key(s.scene,s.player)]; r.ready=true;
            if (s.end >= now-3LL*24*60*60*1000) { ++r.recentSessions; r.recentScore=(std::max)(r.recentScore,s.score); }
            if (r.sessions >= 15 || s.seconds < 1.0) continue;
            const float n=static_cast<float>(r.sessions), inv=1.0f/(n+1.0f);
            const float stuck=(std::clamp)(static_cast<float>(s.stuckSeconds/s.seconds),0.0f,1.0f);
            const float moving=static_cast<float>(s.moving/s.seconds), firing=static_cast<float>(s.firing/s.seconds);
            const float consistency=(std::clamp)(1.0f-static_cast<float>(s.turns/(s.frames+1)),0.0f,1.0f);
            const float startingHealth=s.initialState.is_object() ? s.initialState.value("health",-1.0f) : -1.0f;
            // Health pools differ across games. Starting facts put losses on a
            // percentage basis before they influence avoidance and aggression.
            const float healthScale=startingHealth>0.0f ? 100.0f/startingHealth : 1.0f;
            const float hurtRate=(std::min)(.25f,static_cast<float>(s.healthLost/(s.seconds+1.0))*healthScale*.02f);
            const float lossPressure=(std::min)(.12f,static_cast<float>(60.0*s.livesLost/(s.seconds+1.0))*.04f);
            const float target=(std::clamp)(0.35f+moving*.12f+firing*.18f+(std::min)(.04f,s.bossDefeats*.01f)-lossPressure-hurtRate*.2f,0.3f,0.7f);
            r.aggression=(r.aggression*n+target)*inv;
            r.movementX=(r.movementX*n+static_cast<float>(s.mx/s.seconds))*inv;
            r.movementY=(r.movementY*n+static_cast<float>(s.my/s.seconds))*inv;
            r.predictionSeconds=(r.predictionSeconds*n+consistency*.20f)*inv;
            r.preferredRange=(r.preferredRange*n+12.0f+firing*6.0f+stuck*4.0f)*inv;
            if (s.boardMoves) { r.boardCaptureRate=(r.boardCaptureRate*n+static_cast<float>(s.boardCaptures)/s.boardMoves)*inv; r.boardCentreRate=(r.boardCentreRate*n+static_cast<float>(s.boardCentres)/s.boardMoves)*inv; }
            r.avoidance=(std::clamp)((r.avoidance*n+.45f+moving*.3f+stuck*.2f+hurtRate)*inv,.3f,.98f); ++r.sessions;
        }
        nlohmann::json lookup={{"schema",1},{"listener","CPGE-AI-LISTENER"},{"retentionHours",504},{"recallHours",72},{"lastGames",15},{"bossStartStrength",0.15},{"bossFullStrengthWave",175},{"jumpmanDefaultThreatPressure",0.15},
            {"routes",{{"strategy","RequestGameStrategy(scene,player)"},{"recovery","RequestGameRecovery / PollGameRecovery"},{"initialReview","initial-state.json / lookup.json quickReview"},{"direct","SubmitExternalGameCommand(scene,command,value,sequence,player)"},
                       {"result","RecordGameCommandResult(sequence,applied)"},{"reset","NotifyGameReset()"},{"boardStrategy","RequestBoardStrategy"},{"boardOrder","OrderBoardMoves"},
                       {"boardSuggestion","AcknowledgeBoardSuggestion"},{"boardCommit","RecordBoardMove"},{"boardStatus","GetBoardStatus"},
                       {"planning","PlanNavigationStep"},{"demoGoal","PlanDemoGoal"},{"demoSeparation","PlanDemoSeparation"},{"demoView","DemoViewMode"},{"demoPerformance","ObserveDemoPerformance"},{"demoTimeLimit","DemoTimeLimit"},{"boundary","NavigationStepAllowed"},{"encounter","RecordEncounterDefeat"},{"threatBudget","SelectThreatBudget"}}},
            {"commands",{"pause","resume","restart","aggression"}},{"capabilities",{"session-history","startup-recall","restart-countdown","movement-planning","demo-contact-separation","demo-goal-outcome-feedback","demo-camera-choice","bounded-prediction","blast-falloff","boss-area-no-respawn","1000-floor-campaigns","jumpman-threat-budget","slow-tracked-tanks","supply-map-markers","outdoor-border-keepaway","lava-shore-avoidance","input-and-pointer-telemetry","chess-strategy-exchange","board-suggestion-acknowledgement","legal-move-commit-trace","dominion-defense-aware-commander"}},
            {"recordingSchema",2},{"requiredHumanAndDemoRecording",true},{"skippedUnverifiedRecordings",unverifiedRecordings},{"profiles",nlohmann::json::array()},{"demoProfiles",nlohmann::json::array()}};
        for (const auto& entry:result) { const auto& r=entry.second; lookup["profiles"].push_back({{"scene",static_cast<uint32_t>(entry.first)},{"player",entry.first>>32},{"games",r.sessions},{"last72hGames",r.recentSessions},
            {"bestRecentScore",r.recentScore},{"aggression",r.aggression},{"leadSeconds",r.predictionSeconds},{"preferredRange",r.preferredRange},{"avoidance",r.avoidance},{"boardCaptureRate",r.boardCaptureRate},{"boardCentreRate",r.boardCentreRate}}); }
        for (const auto& entry:demoResult) { const auto& r=entry.second; lookup["demoProfiles"].push_back({{"scene",static_cast<uint32_t>(entry.first)},{"player",entry.first>>32},{"practiceGames",r.sessions},{"avoidance",r.avoidance},{"preferredRange",r.preferredRange}}); }
        // The most recent verified run per game/player/source supplies context
        // without making the game thread read journals or traverse old sessions.
        lookup["quickReview"]=nlohmann::json::array();
        std::unordered_set<uint64_t> reviewedHuman, reviewedDemo;
        for (const Session& s:sessions) {
            if (!Valid(s.scene,s.player) || s.end<now-Retention || !s.finished || !s.traceComplete || s.frames==0) continue;
            auto& seen=s.demo ? reviewedDemo : reviewedHuman;
            if (!seen.insert(Key(s.scene,s.player)).second) continue;
            const double duration=(std::max)(s.seconds,0.001);
            lookup["quickReview"].push_back({{"scene",s.scene},{"gameId",GameId(s.scene)},{"player",s.player},{"source",s.demo?"demo":"human"},
                {"session",s.id},{"initialState",s.initialState},{"score",s.score},{"seconds",s.seconds},
                {"movingFraction",s.moving/duration},{"firingFraction",s.firing/duration},{"idleFraction",s.idleSeconds/duration},
                {"healthLost",s.healthLost},{"evasionFraction",s.dangerSeconds>0?s.evasionSeconds/s.dangerSeconds:0.0}});
        }
        lookup["initialStateReview"]=true;
        lookup["demoCoreStrategyRequired"]=true;
        WriteJson(directory/"lookup.json",lookup);
        { std::lock_guard<std::mutex> lock(cacheMutex); strategies.swap(result); demoStrategies.swap(demoResult); }
        ready.store(true);
    }
    void Load() {
        std::filesystem::create_directories(directory/"sessions");
        auto recover = [](const std::filesystem::path& folder) {
            for (const auto& f:std::filesystem::directory_iterator(folder))
            {
                std::string name=f.path().filename().string();
                if (f.path().extension()!=".previous") continue;
                if (name.rfind("game-",0)!=0 && name.rfind("updates-",0)!=0 && name.rfind("active.json",0)!=0
                    && name.rfind("listener-state.json",0)!=0 && name.rfind("lookup.json",0)!=0 && name.rfind("acknowledgement.json",0)!=0 && name.rfind("board-advice.json",0)!=0 && name.rfind("replay-context.json",0)!=0) continue;
                auto target=f.path(); target.replace_extension(); std::error_code ec;
                if (std::filesystem::exists(target)) std::filesystem::remove(f.path(),ec);
                else std::filesystem::rename(f.path(),target,ec);
            }
        };
        recover(directory); recover(directory/"sessions");

        for (const auto& file:std::filesystem::directory_iterator(directory/"sessions")) {
            if (file.path().extension()!=".json" || file.path().filename().string().rfind("game-",0)!=0) continue;
            try { std::ifstream in(file.path()); nlohmann::json j; in>>j; if (!Compatible(j)) { ++unverifiedRecordings; continue; } Session s=Decode(j); if (s.end >= Now()-Retention) sessions.push_back(s); }
            catch (...) { healthy.store(false); }
        }
        // An interrupted process has no end event. Recover its last checkpoint as
        // an aborted session instead of silently treating it as a successful run.
        auto checkpoint=directory/"active.json";
        if (std::filesystem::exists(checkpoint)) {
            try { std::ifstream in(checkpoint); nlohmann::json j; in>>j; auto s=Decode(j); s.traceComplete=false; s.end=(std::max)(s.start,s.end);
                if (s.end>=Now()-Retention) { WriteJson(directory/"sessions"/(Name(s)+".json"),Summary(s,true,static_cast<int>(AIGameEnd::Abort))); sessions.push_back(s); } }
            catch (...) { healthy.store(false); }
            std::error_code ec; std::filesystem::remove(checkpoint,ec);
        }
        // The newest presentation context per scene/source from earlier runs. Read here on the worker; the game thread only ever copies it out under cacheMutex.
        try {
            std::ifstream in(directory/"replay-context.json"); nlohmann::json j; if (in) in>>j;
            if (Compatible(j) && j.contains("contexts") && j["contexts"].is_object()) {
                replayFile=j["contexts"]; std::lock_guard<std::mutex> lock(cacheMutex);
                for (int sc=0; sc<64; ++sc) for (int src=0; src<2; ++src) {
                    const std::string key=std::to_string(sc)+(src?"-demo":"-human");
                    if (replayFile.contains(key)) persisted[sc][src]=ReplayFromJson(replayFile[key]);
                }
            }
        } catch (...) { replayFile=nlohmann::json::object(); }
        auto state=directory/"listener-state.json";
        if (std::filesystem::exists(state)) { try { std::ifstream in(state); nlohmann::json j; in>>j; lastExternal=j.value("lastSequence",uint64_t(0)); } catch (...) { healthy.store(false); } }
        Rebuild(); Event e; e.kind=EngineStart; Push(e);
    }
    void Prune() {
        const int64_t cutoff=Now()-Retention;
        std::error_code ec;
        for (const auto& file:std::filesystem::directory_iterator(directory)) {
            const std::string name=file.path().filename().string();
            if (name.rfind("updates-",0)!=0 || file.path().extension()!=".jsonl") continue;
            int64_t hour=0; try { hour=std::stoll(name.substr(8)); } catch (...) { continue; }
            if ((hour+1)*3600000LL <= cutoff) std::filesystem::remove(file.path(),ec);
            else if (hour*3600000LL < cutoff) {
                // Trim the boundary hour to the exact rolling 21 x 24-hour cutoff.
                auto temp=file.path(); temp += ".tmp"; std::ifstream in(file.path()); std::ofstream out(temp); std::string line;
                while (std::getline(in,line)) { try { auto j=nlohmann::json::parse(line); if (j.at("utcMs").get<int64_t>() >= cutoff) out<<line<<'\n'; } catch (...) { healthy.store(false); } }
                in.close(); out.close(); if (!out) throw std::runtime_error("AI retention write failed");
                auto old=file.path(); old += ".previous"; std::filesystem::rename(file.path(),old); std::filesystem::rename(temp,file.path()); std::filesystem::remove(old,ec);
            }
        }
        sessions.erase(std::remove_if(sessions.begin(),sessions.end(),[&](const Session& s){
            if (s.end >= cutoff) return false; std::filesystem::remove(directory/"sessions"/(Name(s)+".json"),ec); return true;
        }),sessions.end());
        // Also remove expired summaries that were excluded during startup loading.
        for (const auto& file:std::filesystem::directory_iterator(directory/"sessions")) {
            if (file.path().extension()!=".json" || file.path().filename().string().rfind("game-",0)!=0) continue;
            try { std::ifstream in(file.path()); nlohmann::json j; in>>j; in.close(); if (j.at("endUtcMs").get<int64_t>() < cutoff) std::filesystem::remove(file.path(),ec); } catch (...) { healthy.store(false); }
        }
        Rebuild(); lastPrune=Now();
    }
    void Process(const Event& e) {
        const int64_t hour=e.utc/3600000LL;
        if (hour != journalHour) {
            journal.close(); journal.open(directory/("updates-"+std::to_string(hour)+"-v2.jsonl"),std::ios::app|std::ios::binary); journalHour=hour;
            auto header=Identity("journal-header",-1,0,false);
            header["bootUtcMs"]=bootUtc; header["utcMs"]=e.utc; header["writerId"]=writer; header["frameLayout"]=FrameLayout();
            header["buttonBits"]={{"fire",1},{"alternate",2},{"start",4},{"next",8},{"previous",16},{"padConnected",32},{"X",64},{"Y",128}};
            header["actionKeys"]={"R","G","V","B","I","H","Z","X","M","TAB","UP","DOWN","LEFT","RIGHT","W","A","S","D","SHIFT","CONTROL","1","2","3","4","5","6","7","8","9","0","Q","E","U","N","L","F","T","K","P","HOME","END","PAGE_UP","PAGE_DOWN","BACKSPACE","[","]"};
            Seal(header); journal<<header.dump()<<'\n';
        }
        const auto& f=e.frame;
        auto row=Identity("event",f.scene,f.player,f.demo);
        row["writerId"]=writer;
        row.update({{"bootUtcMs",bootUtc},{"eventOrder",e.order},{"recordingDrops",e.drops},{"utcMs",e.utc},{"sequence",e.sequence},{"session",e.session},{"kind",static_cast<int>(e.kind)}});
        if (e.kind==Update) row["frame"]={f.dt,f.score,f.lives,f.wave,f.mode,f.x,f.y,f.moveX,f.moveY,f.aimX,f.aimY,f.buttons,f.playing,f.hasPosition,f.over,f.complete,f.floor,f.area,f.height,f.health,f.armour,f.weapon,f.ammo,f.hostiles,f.cursorX,f.cursorY,f.actions,f.playback,f.danger,f.carryMass,f.carryCapacity,f.inventoryCount,f.inventoryOpen};
        // Presentation context is journalled only when it changed (camera/music drift is thresholded), so ordinary ticks stay compact. The newest copy per scene/source is also
        // kept in replay-context.json for the next run.
        bool replayChanged=false;
        if (e.kind==Update && f.replay.valid && working.id==e.session && !SameReplay(working.replay,f.replay)) {
            replayChanged=true; working.replay=f.replay; row["replay"]=ReplayJson(f.replay);
        }
        if (e.kind==Update) row["idleInput"]=f.moveX*f.moveX+f.moveY*f.moveY<0.0001f && f.aimX*f.aimX+f.aimY*f.aimY<0.0001f && (f.buttons&~32u)==0 && f.actions==0;
        if (e.kind==Request) row["strategy"]={{"aggression",e.policy[0]},{"avoidance",e.policy[1]},{"predictionSeconds",e.policy[2]},{"preferredRange",e.policy[3]},{"learnedSessions",e.learnedSessions}};
        if (e.kind==Update && working.id==e.session) {
            if (working.haveCursor && std::abs(f.cursorX-working.cursorX)+std::abs(f.cursorY-working.cursorY)>0.0001f) row["idleInput"]=false;
            if (working.inventoryCount>=0 && f.inventoryCount>=0 && (working.inventoryCount!=f.inventoryCount
                || std::abs(working.carryMass-f.carryMass)>0.001f || working.inventoryOpen!=f.inventoryOpen))
                row["inventoryChange"]={{"beforeCount",working.inventoryCount},{"count",f.inventoryCount},{"beforeMass",working.carryMass},{"mass",f.carryMass},{"capacity",f.carryCapacity},{"open",f.inventoryOpen},{"playback",f.playback}};
        }
        if (e.kind==BossDefeat) { row["area"]=e.area; row["enemyKind"]=static_cast<int>(e.value); row["noRespawnThisRun"]=true; }
        if (e.kind==Decision) { row["stage"]=e.value; row["continue"]=e.accepted; }
        if (e.kind==End || e.kind==Decision) row["reason"]=static_cast<int>(e.reason);
        if (e.kind==Request && e.area) row["nativeCommand"]=e.area;
        if (e.kind==Request || e.kind==Command || e.kind==Result) { row["command"]=static_cast<int>(e.command); row["value"]=e.value; row["accepted"]=e.accepted; row["direct"]=e.direct; }
        if (e.kind==BoardRequest || e.kind==BoardSuggestion || e.kind==BoardMove)
        {
            const auto& b=e.board;
            row["board"]={{"request",b.plan.request},{"position",b.plan.position},{"observedPosition",b.observedPosition},{"resultingPosition",b.resultingPosition},{"iq",b.plan.iq},
                {"moveNumber",b.plan.moveNumber},{"purpose",b.plan.purpose},{"goal",static_cast<int>(b.plan.goal)},{"acknowledged",b.plan.acknowledged},
                {"from",b.move.from},{"to",b.move.to},{"promotion",b.move.promotion},{"piece",b.move.piece},{"flags",b.move.flags},
                {"score",b.score},{"completedDepth",b.depth},{"suggestionReady",b.ready},{"accepted",b.accepted},{"applied",b.applied},{"human",b.human}};
        }
        if (e.kind==Playback) row["playback"]={{"id",e.area},{"seconds",e.value}};
        if (e.kind==InventoryDirective) row["directive"]={{"operation",static_cast<int>(e.value)},{"item",static_cast<int64_t>(e.area)-1},{"automatic",e.direct}};
        if (e.kind==InventoryResult) row["inventoryResult"]={{"applied",e.accepted},{"mass",e.policy[0]},{"health",e.policy[1]}};
        if (e.kind==RecoveryRequest || e.kind==RecoveryResult)
            row["recovery"]={{"revision",e.area},{"startX",e.policy[0]},{"startY",e.policy[1]},{"x",e.policy[2]},{"y",e.policy[3]},{"found",e.accepted}};
        Seal(row);
        journal<<row.dump()<<'\n'; if (!journal) throw std::runtime_error("AI journal write failed");
        // A failed batch flush is rewritten with the same event identity. Apply
        // counters and command side effects once, even if its journal row repeats.
        if (e.order<=lastAppliedEvent) return;
        if (e.session && e.session==discarded.load()) { lastAppliedEvent=e.order; return; }      // an abandoned run: its events stay in the audit journal only; nothing is built from them
        if (e.kind==InventoryDirective) WriteJson(directory/"action-directive.json",row);
        if (e.kind==InventoryResult) WriteJson(directory/"action-result.json",row);
        if (e.kind==RecoveryRequest || e.kind==RecoveryResult) WriteJson(directory/"recovery-state.json",row);
        if (replayChanged && Valid(f.scene,f.player)) {
            auto entry=ReplayJson(f.replay); entry["scene"]=f.scene; entry["source"]=f.demo?"demo":"human"; entry["session"]=e.session; entry["utcMs"]=e.utc;
            replayFile[std::to_string(f.scene)+(f.demo?"-demo":"-human")]=entry;
            auto doc=Identity("replay-context",f.scene,f.player,f.demo); doc["writerId"]=writer; doc["contexts"]=replayFile; Seal(doc);
            WriteJson(directory/"replay-context.json",doc);
        }
        if (row.contains("inventoryChange")) WriteJson(directory/"inventory-state.json",row);
        if (e.kind==BoardRequest || e.kind==BoardSuggestion || e.kind==BoardMove) WriteJson(directory/"board-advice.json",row);
        if (e.kind==BoardMove && working.id==e.session && e.board.applied && e.board.move.from>=0 && (e.board.human || e.frame.demo))
        { ++working.boardMoves; if (e.board.move.flags&1u) ++working.boardCaptures; if (e.board.move.centre>.6f) ++working.boardCentres; }
        if (e.kind==BossDefeat && working.id==e.session) ++working.bossDefeats;
        if (e.kind==Begin) { working=Session(); working.id=e.session; working.scene=f.scene; working.player=f.player; working.demo=f.demo; working.start=e.utc; working.playerName=e.playerName; working.firstOrder=working.lastOrder=e.order; working.startDrops=e.drops; working.writer=writer; }
        if (e.kind==Update && working.id==e.session) {
            working.score=f.score; working.wave=f.wave; working.end=e.utc; ++working.observations; working.lastOrder=e.order;
            if (f.playback) working.playback=f.playback;
            working.traceComplete=working.traceComplete && e.drops==working.startDrops;
            working.cursorX=f.cursorX; working.cursorY=f.cursorY; working.haveCursor=true;
            working.inventoryCount=f.inventoryCount; working.carryMass=f.carryMass; working.inventoryOpen=f.inventoryOpen;
            if (f.health>=0) { if (working.previousHealth>=0) working.healthLost+=(std::max)(0.0f,working.previousHealth-f.health); working.previousHealth=f.health; }
            if (working.previousLives >= 0 && f.lives < working.previousLives) working.livesLost+=static_cast<uint32_t>(working.previousLives-f.lives);
            working.previousLives=f.lives;
            if (f.playing && f.dt>0 && !f.over && !f.complete) {
                if (working.initialState.is_null()) {
                    // Capture actual starting gameplay facts, not Begin's empty
                    // placeholder. File work stays on the existing AI worker.
                    working.initialState={{"eventOrder",e.order},{"utcMs",e.utc},{"mode",f.mode},{"wave",f.wave},{"floor",f.floor},{"area",f.area},
                        {"hasPosition",f.hasPosition},{"x",f.x},{"y",f.y},{"height",f.height},{"score",f.score},{"lives",f.lives},
                        {"health",f.health},{"armour",f.armour},{"weapon",f.weapon},{"ammo",f.ammo},{"hostiles",f.hostiles},
                        {"carryMass",f.carryMass},{"carryCapacity",f.carryCapacity},{"inventoryCount",f.inventoryCount}};
                    auto initial=Identity("initial-state",f.scene,f.player,f.demo);
                    initial["session"]=e.session; initial["writerId"]=writer; initial["state"]=working.initialState;
                    Seal(initial); WriteJson(directory/"initial-state.json",initial);
                }
                const double dt=(std::clamp)(f.dt,0.0f,0.25f); ++working.frames; working.seconds+=dt;
                if (row["idleInput"].get<bool>()) working.idleSeconds+=dt;
                const float observedX=f.x-working.px, observedY=f.y-working.py;
                const bool moving=f.moveX*f.moveX+f.moveY*f.moveY>.04f || (f.hasPosition && working.havePosition && observedX*observedX+observedY*observedY>.0001f);
                if (moving) working.moving+=dt;
                if (f.danger>0.0f) { working.dangerSeconds+=dt; if (moving) working.evasionSeconds+=dt; }
                if (f.buttons&1u) working.firing+=dt;
                working.mx+=f.moveX*dt; working.my+=f.moveY*dt;
                if (f.hasPosition)
                {
                    const float dx=f.x-working.px,dy=f.y-working.py;
                    if (working.havePosition && f.moveX*f.moveX+f.moveY*f.moveY>.04f && dx*dx+dy*dy<.0001f) working.stuckSeconds+=dt;
                    working.px=f.x; working.py=f.y; working.havePosition=true;
                }

                if (working.previousX*f.moveX+working.previousY*f.moveY < -.1f) ++working.turns;
                working.previousX=f.moveX; working.previousY=f.moveY;
            }
        }
        if (e.kind==End && working.id==e.session) {
            working.finished=true;
            working.end=e.utc; working.lastOrder=e.order; working.traceComplete=working.traceComplete && dropped.load()==working.startDrops; WriteJson(directory/"sessions"/(Name(working)+".json"),Summary(working,true,static_cast<int>(e.reason)));
            sessions.push_back(working); working=Session(); std::error_code ec; std::filesystem::remove(directory/"active.json",ec); Rebuild();
        }
        if (e.kind==Playback && e.area && e.session) {
            const auto video=directory.parent_path()/"Playbacks"/(std::to_string(e.area)+".mp4");
            std::error_code error;
            const auto bytes=std::filesystem::file_size(video,error);
            // A result may have been evicted before this worker batch. Never
            // recreate a sidecar for a discarded or failed video capture.
            if (!error && bytes>0) {
                auto manifest=Identity("playback-manifest",f.scene,f.player,f.demo);
                manifest["writerId"]=writer; manifest["session"]=e.session; manifest["id"]=e.area;
                manifest["video"]=video.filename().string(); manifest["videoBytes"]=bytes;
                manifest["seconds"]=e.value; manifest["score"]=f.score; manifest["wave"]=f.wave; manifest["fps"]=30;
                Seal(manifest); auto sidecar=video; sidecar.replace_extension(".json"); WriteJson(sidecar,manifest);
                if (!std::filesystem::exists(video,error)) std::filesystem::remove(sidecar,error);
            }
        }
        if (e.kind==Command && e.accepted && e.sequence>lastForwarded)
        {
            // Do not expose a direct command to the engine before its acceptance
            // has actually reached the journal. The render thread never waits for IO.
            journal.flush(); if (!journal) throw std::runtime_error("AI command audit failed");
            WriteJson(directory/"listener-state.json",{{"lastSequence",e.sequence}});
            std::lock_guard<std::mutex> lock(queueMutex);
            commands[(commandHead+commandSize)%commands.size()] = {f.scene,f.player,e.command,(std::clamp)(e.value,0.0f,1.0f),e.sequence};
            ++commandSize; lastForwarded=e.sequence; if (awaitingAudit) --awaitingAudit;
        }
        if (e.kind==Command || e.kind==Result) WriteJson(directory/"acknowledgement.json",row);
        lastAppliedEvent=e.order;
    }
    void Pump() {
        // One bounded batch, then return to the pre-existing model/command worker.
        if (!retryCount)
        {
            std::lock_guard<std::mutex> lock(queueMutex);
            retryCount=(std::min)(size,retryBatch.size()); retryOffset=0;
            for(size_t i=0;i<retryCount;++i) retryBatch[i]=queue[(head+i)%Capacity];
            head=(head+retryCount)%Capacity; size-=retryCount;
        }
        for (;retryOffset<retryCount;++retryOffset) Process(retryBatch[retryOffset]);
        if (journal.is_open()) {
            journal.flush();
            if (!journal) { retryOffset=0; throw std::runtime_error("AI journal flush failed"); }
        }
        retryCount=retryOffset=0;
        ProcessRecovery();
        if (working.id && working.id==discarded.load()) { working=Session(); std::error_code ec; std::filesystem::remove(directory/"active.json",ec); }       // abandoned: drop the half-built session and its checkpoint
        if (working.id && Now()-lastCheckpoint>=1000) { working.traceComplete=working.traceComplete && dropped.load()==working.startDrops; WriteJson(directory/"active.json",Summary(working,false,0)); lastCheckpoint=Now(); }
        if (Now()-lastPrune>=60000) Prune();
        #if defined(DEFINE_EXT_CMD_SEQUENCE)
            const auto inbox=directory/"command.json";
            if (std::filesystem::exists(inbox)) {
                try { std::ifstream in(inbox); nlohmann::json j; in>>j;
                    const int command=j.at("command").get<int>();
                    const int64_t expiry=j.at("expiresUtcMs").get<int64_t>();
                    const auto type=expiry>=Now() && expiry<=Now()+60000 ? (command>=1 && command<=4 ? static_cast<AIGameCommand>(command) : AIGameCommand::None) : AIGameCommand::None;
                    Submit(j.at("scene").get<int>(),type,j.value("value",0.0f),j.at("sequence").get<uint64_t>(),j.value("player",1));
                } catch (...) { Event e; e.kind=Command; Push(e); }
                std::error_code ec; std::filesystem::remove(inbox,ec);
            }
        #endif
    }
};

uint64_t GamingAI::RecordInventoryDirective(int scene,AIInventoryOperation operation,int item,bool automatic) {
    if (!m_isInitialized.load() || m_shouldShutdown.load() || operation==AIInventoryOperation::None) return 0;
    auto& history=*m_gameHistory; std::lock_guard<std::mutex> lock(history.lifecycleMutex);
    auto event=history.Make(GameHistory::InventoryDirective); event.frame.scene=scene;
    event.sequence=history.nextSequence.fetch_add(1); event.value=static_cast<float>(operation);
    event.area=static_cast<uint64_t>(static_cast<int64_t>(item)+1); event.direct=automatic;
    return history.Push(event) ? event.sequence : 0;
}
void GamingAI::RecordInventoryResult(uint64_t sequence,bool applied,float mass,float health) {
    if (!sequence || !m_isInitialized.load() || m_shouldShutdown.load()) return;
    auto& history=*m_gameHistory; std::lock_guard<std::mutex> lock(history.lifecycleMutex);
    auto event=history.Make(GameHistory::InventoryResult); event.sequence=sequence;
    event.accepted=applied; event.policy={mass,health,0,0}; history.Push(event);
}
AIInventoryDecision GamingAI::PlanInventory(AIInventoryMemory& memory,const AIInventoryState& state,const AIInventoryItem* items,int count,float dt) {
    AIInventoryDecision result;
    memory.wait=(std::max)(0.0f,memory.wait-(std::clamp)(dt,0.0f,0.25f));
    if (!state.safe) {
        // Instant recovery in games without an inventory window can save a
        // critically hurt actor while movement continues. Never discard here.
        if(state.autonomous && !state.hasWindow && memory.wait<=0) for(int i=0;i<count && i<64;++i)
            if(items[i].kind==AIInventoryKind::Recovery && items[i].usable && items[i].count>0 && items[i].need>=0.5f) {
                result.operation=AIInventoryOperation::Use; result.item=items[i].id; memory.wait=0.55f; return result;
            }
        if (state.open && state.autonomous) result.operation=AIInventoryOperation::Close; return result;
    }
    if (memory.wait>0) return result;
    const bool pressure=state.full || (state.capacity>0 && state.mass+state.requiredSpace>state.capacity);
    if (!pressure) memory.prompted=false;
    if (!state.autonomous) {
        if (pressure && !state.open && state.hasWindow && !memory.prompted) {
            result.operation=AIInventoryOperation::Open; memory.prompted=true; memory.wait=1.0f;
        }
        return result;
    }
    if (pressure && !state.open && state.hasWindow) { memory.wait=0.8f; result.operation=AIInventoryOperation::Open; return result; }
    if (!pressure && !state.open && state.hasWindow) return result;
    float benefit=0; int best=-1;
    for (int i=0;i<count && i<64;++i) {
        const auto& item=items[i]; if (item.count<=0 || !item.usable) continue;
        float score=0;
        if (item.kind==AIInventoryKind::Equipment && item.quality>item.equippedQuality) score=10.0f+(item.quality-item.equippedQuality)*3.0f;
        if (item.kind==AIInventoryKind::Recovery && (item.need>=(state.hasWindow?0.2f:0.5f) || (pressure && item.need>0.01f))) score=item.need*30.0f;
        if (score>benefit) { benefit=score; best=i; }
    }
    if (best>=0) {
        result.operation=items[best].kind==AIInventoryKind::Equipment ? AIInventoryOperation::Equip : AIInventoryOperation::Use;
        result.item=items[best].id; memory.wait=0.55f; return result;
    }
    float discard=1.0e30f; best=-1;
    int weapons=0; for (int i=0;i<count && i<64;++i) if (items[i].kind==AIInventoryKind::Weapon && items[i].count>0) ++weapons;
    if (pressure) for (int i=0;i<count && i<64;++i) {
        const auto& item=items[i];
        if (item.count<=0 || item.weight<=0 || item.essential || item.kind==AIInventoryKind::Key) continue;
        if ((item.kind==AIInventoryKind::Recovery && item.count<=1) || (item.kind==AIInventoryKind::Resource && item.count<=2)
            || (item.kind==AIInventoryKind::Ammo && item.count<=10) || (item.kind==AIInventoryKind::Weapon && weapons<=2)) continue;
        const float value=(item.quality+1.0f)/item.weight;
        if (value<discard) { discard=value; best=i; }
    }
    if (best>=0) {
        const auto& item=items[best]; result.operation=AIInventoryOperation::Drop; result.item=item.id;
        const int keep=item.kind==AIInventoryKind::Ammo ? 10 : (item.kind==AIInventoryKind::Recovery ? 1 : (item.kind==AIInventoryKind::Resource ? 2 : 0));
        const float space=(std::max)(0.5f,state.mass+state.requiredSpace-state.capacity+0.25f);
        result.amount=(std::max)(1,(std::min)({128,item.count-keep,static_cast<int>(std::ceil(space/item.weight))}));
        memory.wait=0.55f; return result;
    }
    if (state.open) result.operation=AIInventoryOperation::Close;
    memory.wait=pressure ? 8.0f : 1.0f; return result;
}

bool GamingAI::ValidateGameRecording(const std::filesystem::path& path, int expectedScene) {
    try {
        std::ifstream in(path,std::ios::binary); if (!in) return false;
        if (path.extension()==".jsonl") {
            std::string line; bool header=false;
            while (std::getline(in,line)) {
                if (line.empty()) continue;
                auto row=nlohmann::json::parse(line);
                const bool isHeader=row.value("recordType",std::string())=="journal-header";
                if (!GameHistory::Compatible(row,isHeader ? -1 : expectedScene)) return false;
                if (isHeader) header=true; else if (!header) return false;
            }
            return header && !in.bad();
        }
        if (std::filesystem::file_size(path)>1024*1024) return false;
        nlohmann::json value; in>>value;
        if (!GameHistory::Compatible(value,expectedScene)) return false;
        if (value.at("recordType")=="playback-manifest") {
            const auto id=value.at("id").get<uint64_t>();
            if (!id || !value.at("session").get<uint64_t>() || value.at("video")!=std::to_string(id)+".mp4") return false;
            const auto video=path.parent_path()/(std::to_string(id)+".mp4");
            return value.at("videoBytes").get<uint64_t>()>0 && std::filesystem::file_size(video)==value.at("videoBytes").get<uint64_t>();
        }
        return value.at("recordType")=="session";
    } catch (...) { return false; }
}
uint64_t GamingAI::CurrentGameSession() const {
    std::lock_guard<std::mutex> lock(m_gameHistory->lifecycleMutex); return m_gameHistory->session;
}
void GamingAI::RecordPlayback(uint64_t session,uint64_t playback,const AIGameFrame& result,float seconds) {
    if (!session || !playback || !m_isInitialized.load() || m_shouldShutdown.load()) return;
    GameHistory::Event event; event.kind=GameHistory::Playback; event.session=session; event.area=playback;
    event.frame=result; event.frame.playback=playback; event.value=seconds; m_gameHistory->Push(event);
}

void GamingAI::ConfigureGameLearning(bool record, bool recall, bool adapt, bool restart) {
    // Recording human and autonomous play is a required engine service. The
    // legacy setting remains readable for configuration compatibility.
    (void)record; record = true;
    auto& h=*m_gameHistory; std::lock_guard<std::mutex> lifecycle(h.lifecycleMutex);
    const bool wasRecording=h.record;
    if (wasRecording && !record) h.Finish(AIGameEnd::Abort);
    h.record=record; h.recall=recall; h.adapt.store(adapt); h.restartEnabled=restart;
    if (!wasRecording && record && h.scene>=0) { const int keepStage=h.stage; h.Start(h.scene,h.player,h.currentDemo); h.stage=keepStage; }
    if (!restart && h.stage==2) h.stage=0;
}
AIGameFlow GamingAI::AdvanceGameLifecycle(int scene,bool demo,bool reset,float dt,bool confirm,bool cancel,bool allow,int player) {
    if (!m_isInitialized.load() || m_shouldShutdown.load()) return {};
    std::lock_guard<std::mutex> lifecycle(m_gameHistory->lifecycleMutex);
    return m_gameHistory->Advance(scene,demo,reset,dt,confirm,cancel,allow,player);
}
bool GamingAI::GetReplayContext(int scene, bool demo, AIReplayContext& out) const {
    if (scene<0 || scene>=64 || !m_gameHistory) return false;
    auto& h=*m_gameHistory; const int src=demo?1:0;
    { std::lock_guard<std::mutex> lock(h.lifecycleMutex); if (h.live[scene][src].valid) { out=h.live[scene][src]; return true; } }
    std::lock_guard<std::mutex> lock(h.cacheMutex);
    if (!h.persisted[scene][src].valid) return false;
    out=h.persisted[scene][src]; return true;
}
// The core's answer to "the demo has not progressed". Escalation is time based and bounded; the adapter only executes it (cache refresh, a short held input pulse). The probe directions
// walk round a 16-point circle with a stride that is coprime to 16, so successive pulses go to different headings instead of repeating one blocked move.
AIDemoUnstick GamingAI::ObserveDemoStall(AIDemoWatchdog& w, float dt, bool playing, bool hasPosition, float x, float y,
    int score, int lives, int wave, float preferredX, float preferredY, float& dirX, float& dirY) {
    dirX=dirY=0.0f;
    if (!playing || !hasPosition || !(dt>0.0f) || !std::isfinite(x) || !std::isfinite(y)) { w.idle=0.0f; w.hold=0.0f; return AIDemoUnstick::None; }
    dt=(std::min)(dt,0.25f);
    const bool scored=score!=w.score || lives!=w.lives || wave!=w.wave;
    const float moved=std::hypot(x-w.anchorX,y-w.anchorY);
    // Real progress is a score / lives / wave change or TRAVEL: more than two units from the anchor.  (It used to be 0.75, which a bot rocking back and forth against a wall or an
    // enemy cleared every second, so the watchdog never fired and the player sat there.)
    if (!w.anchored || scored || moved>2.0f) {             // real progress: a new anchor and a clean slate
        w.anchored=true; w.score=score; w.lives=lives; w.wave=wave; w.anchorX=x; w.anchorY=y; w.idle=0.0f; w.hold=0.0f; w.strikes=0;
        return AIDemoUnstick::None;
    }
    if (w.hold>0.0f) { w.hold-=dt; dirX=w.dirX; dirY=w.dirY; return AIDemoUnstick::Probe; }
    w.idle+=dt;
    if (w.strikes==0 && w.idle>=1.5f) { w.strikes=1; return AIDemoUnstick::Refresh; }
    if (w.strikes>=1 && w.idle>=(w.strikes==1 ? 3.0f : 2.0f)) {
        // The first probe reuses the successful movement trend recalled from old
        // demo sessions. Further probes scan a 16-heading ring around that base;
        // stride five visits every heading without repeating a blocked choice.
        const float preferredLength=std::hypot(preferredX,preferredY);
        const float base=preferredLength>0.05f ? std::atan2(preferredX,preferredY) : 0.0f;
        const uint32_t scan=w.strikes-1u;
        const int index=static_cast<int>((scan*5u)%16u); const float angle=base+static_cast<float>(index)*0.39269908f;       // 2*pi/16
        w.dirX=std::sin(angle); w.dirY=std::cos(angle); w.hold=0.65f; w.idle=0.0f;
        dirX=w.dirX; dirY=w.dirY;
        // After the stick pulses (strikes 1 = refresh, 2 and 3 = probes) a bot that is STILL stuck has nothing left to try by steering, so the verdict becomes Reposition: the adapter puts the
        // actor on a fresh free spot (a game without that move uses the returned heading as one more probe).  It repeats every 2 s for as long as the stall lasts: there is always a next step.
        const AIDemoUnstick verdict = (w.strikes>=3) ? AIDemoUnstick::Reposition : AIDemoUnstick::Probe;
        ++w.strikes;
        return verdict;
    }
    return AIDemoUnstick::None;
}
int GamingAI::ObserveDemoLoiter(AIDemoLoiter& s, float dt, bool playing, float x, float y, int score, int lives, int wave, float radius, float window) {
    if (!playing || !(dt > 0.0f) || !std::isfinite(x) || !std::isfinite(y)) { s.time = 0.0f; return 0; }
    dt = (std::min)(dt, 0.25f);
    const bool scored = score != s.score || lives != s.lives || wave != s.wave;
    // Real progress (score / lives / wave) or leaving the area re-anchors and forgives earlier directives; otherwise the clock runs.
    if (!s.anchored || scored || std::hypot(x - s.anchorX, y - s.anchorY) > radius) {
        s.anchored = true; s.score = score; s.lives = lives; s.wave = wave; s.anchorX = x; s.anchorY = y; s.time = 0.0f; if (scored) s.directives = 0;
        return 0;
    }
    s.time += dt;
    if (s.time < window) return 0;
    s.time = 0.0f;                                  // the next check is a full window away: the directive gets time to work
    return (++s.directives >= 2) ? 2 : 1;           // first a fresh directive, then (still loitering) a forced reposition, repeating
}
bool GamingAI::ChooseOpenHeading(const AINavigationCandidate* candidates, int count, float x, float y, uint32_t& cursor, float& dirX, float& dirY) {
    dirX=dirY=0.0f;
    if (!candidates || count<=0) return false;
    int best=-1; float bestDanger=0.0f;
    for (int k=0;k<count;++k) {
        const int i=static_cast<int>((cursor+static_cast<uint32_t>(k))%static_cast<uint32_t>(count));
        const AINavigationCandidate& c=candidates[i];
        if (!c.clear || !std::isfinite(c.x) || !std::isfinite(c.y) || !std::isfinite(c.danger)) continue;
        const float dx=c.x-x, dy=c.y-y; if (dx*dx+dy*dy<1.0e-6f) continue;               // the "stand still" candidate is not a way out
        if (best<0 || c.danger<bestDanger-0.0001f) { best=i; bestDanger=c.danger; }       // strict: ties keep the first in rotation order
    }
    if (best<0) return false;
    const float dx=candidates[best].x-x, dy=candidates[best].y-y, l=std::hypot(dx,dy);
    dirX=dx/l; dirY=dy/l;
    cursor=static_cast<uint32_t>((best+5)%count);                                         // the next call starts elsewhere: a different way out if this one fails
    return true;
}
float GamingAI::BoardSearchDeadline(int timeLimitSeconds, bool demo, float unlimitedSeconds) {
    // Configured searches keep their limit plus slack. The attract demo must never sit visibly undecided: unlimited searches end after at most 4 s and the adapter plays a legal fallback.
    const float configured=timeLimitSeconds>0 ? static_cast<float>(timeLimitSeconds)+3.0f : unlimitedSeconds;
    return (demo && timeLimitSeconds<=0) ? (std::min)(configured,4.0f) : configured;
}
void GamingAI::RecordGameUpdate(const AIGameFrame& frame) { if (!m_isInitialized.load() || m_shouldShutdown.load()) return; std::lock_guard<std::mutex> lock(m_gameHistory->lifecycleMutex); m_gameHistory->Observe(frame); }
void GamingAI::NotifyGameReset() { auto& h=*m_gameHistory; std::lock_guard<std::mutex> lock(h.lifecycleMutex); if (h.scene>=0) { if (!h.resetExpected) h.Start(h.scene,h.player,h.currentDemo); h.resetExpected=false; h.ClearDefeats(); h.Push(h.Make(GameHistory::Reset)); } }
// An INCOMPLETE run (the program is closing, or the player switched games mid-run) is not kept: no End event is written, so no session summary is saved, and the worker discards the half-built
// session and its checkpoint (it would otherwise be recovered at the next start as an aborted run and learned from).  Runs that finished normally are unaffected.
void GamingAI::DiscardGameSession() { std::lock_guard<std::mutex> lock(m_gameHistory->lifecycleMutex); auto& h=*m_gameHistory; if (!h.active) return; h.discarded.store(h.session); h.active=false; }
void GamingAI::EndGameSession(AIGameEnd reason) { std::lock_guard<std::mutex> lock(m_gameHistory->lifecycleMutex); m_gameHistory->Finish(reason); }
AIListenerReply GamingAI::RequestGameStrategy(int scene,int player,bool demo) {
    AIListenerReply reply; if (!m_isInitialized.load() || m_shouldShutdown.load()) return reply; reply.strategy=m_gameHistory->Strategy(scene,player,demo);
    // Blend the persisted profile with the newest bounded worker advice. The
    // game thread receives a value snapshot and never reads model/history IO.
    const AITacticalAdvice live = GetTacticalAdvice();
    if (live.ready) {
        reply.strategy.aggression = (std::clamp)(reply.strategy.aggression * 0.70f + live.aggression * 0.30f, 0.0f, 1.0f);
        reply.strategy.avoidance = (std::clamp)(reply.strategy.avoidance * 0.70f + live.avoidance * 0.30f, 0.0f, 1.0f);
        reply.strategy.predictionSeconds = (std::max)(reply.strategy.predictionSeconds, live.predictionSeconds);
        reply.strategy.preferredRange = (std::clamp)(reply.strategy.preferredRange * 0.70f + live.preferredRange * 0.30f, 4.0f, 40.0f);
        reply.strategy.ready = true;
    }
    GameHistory::Event e; e.kind=GameHistory::Request; e.frame.scene=scene; e.frame.player=player; e.frame.demo=demo;
    reply.sequence=m_gameHistory->nextSequence.fetch_add(1); e.sequence=reply.sequence; e.accepted=true; e.direct=reply.strategy.sessions==0;
    e.policy={reply.strategy.aggression,reply.strategy.avoidance,reply.strategy.predictionSeconds,reply.strategy.preferredRange}; e.learnedSessions=reply.strategy.sessions;
    reply.acknowledged=m_gameHistory->Push(e); reply.direct=reply.strategy.sessions==0;
    return reply;
}
AITacticalAdvice GamingAI::GetTacticalAdvice() const {
    AITacticalAdvice advice;
    std::lock_guard<std::mutex> lock(m_strategyMutex);
    advice.version = m_strategyVersion.load(std::memory_order_acquire);
    advice.aggression = (std::clamp)(m_currentStrategy.aggressionLevel, 0.0f, 1.0f);
    advice.avoidance = (std::clamp)(1.0f - m_currentStrategy.aggressionLevel * 0.45f
        + (1.0f - m_currentStrategy.tacticalIntelligence) * 0.25f, 0.0f, 1.0f);
    advice.predictionSeconds = (std::clamp)(m_currentStrategy.predictionAccuracy * 0.20f, 0.0f, 0.35f);
    advice.preferredRange = (std::clamp)(m_currentStrategy.engagementRange, 4.0f, 40.0f);
    advice.confidence = (std::clamp)(m_currentStrategy.predictionAccuracy, 0.0f, 1.0f);
    advice.ready = m_analysisReady.load(std::memory_order_acquire);
    return advice;
}
bool GamingAI::SubmitExternalGameCommand(int scene,AIGameCommand command,float value,uint64_t sequence,int player) { return m_gameHistory->Submit(scene,command,value,sequence,player); }
uint64_t GamingAI::RequestGameRecovery(int scene,uint64_t revision,float x,float y,float goalX,float goalY,const AINavigationCandidate* candidates,int count) {
    if (!m_isInitialized.load() || m_shouldShutdown.load() || !candidates || count<=0 || count>16
        || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(goalX) || !std::isfinite(goalY)) return 0;
    auto& h=*m_gameHistory;
    std::unique_lock<std::mutex> lifecycle(h.lifecycleMutex,std::try_to_lock);
    if (!lifecycle || !h.active || !h.currentDemo || h.scene!=scene) return 0;
    std::unique_lock<std::mutex> lock(h.recoveryMutex,std::try_to_lock);
    if (!lock || h.recoveryBusy) return 0;
    AIRecoveryJob job; job.plan.scene=scene; job.plan.player=h.player; job.plan.session=h.session; job.plan.revision=revision;
    job.plan.request=h.nextSequence.fetch_add(1); job.plan.startX=x; job.plan.startY=y;
    job.goalX=goalX; job.goalY=goalY; job.count=count;
    for (int i=0;i<count;++i) {
        const auto& c=candidates[i];
        if (!std::isfinite(c.x) || !std::isfinite(c.y) || !std::isfinite(c.danger) || c.danger<0) return 0;
        job.candidates[i]=c;
    }
    auto event=h.Make(GameHistory::RecoveryRequest); event.sequence=job.plan.request;
    event.area=revision; event.policy={x,y,goalX,goalY};
    if (!h.Push(event)) return 0;
    h.recoveryJob=job; h.recoveryBusy=h.recoveryQueued=true; h.recoveryReady=false;
    return job.plan.request;
}
bool GamingAI::PollGameRecovery(int scene,uint64_t revision,AIRecoveryPlan& plan) {
    auto& h=*m_gameHistory;
    std::unique_lock<std::mutex> lifecycle(h.lifecycleMutex,std::try_to_lock);
    if (!lifecycle) return false;
    std::unique_lock<std::mutex> lock(h.recoveryMutex,std::try_to_lock);
    if (!lock || !h.recoveryBusy) return false;
    if (!h.active || !h.currentDemo || h.scene!=scene || h.recoveryJob.plan.session!=h.session || h.recoveryJob.plan.revision!=revision) {
        h.recoveryBusy=h.recoveryQueued=h.recoveryReady=false; return false;
    }
    if (!h.recoveryReady) return false;
    plan=h.recoveryReply; h.recoveryBusy=h.recoveryReady=false; return true;
}
bool GamingAI::PollGameCommand(int scene,AIGameCommand& command,float& value,uint64_t& sequence) {
    auto& h=*m_gameHistory; std::lock_guard<std::mutex> lock(h.queueMutex);
    if (!h.commandSize) return false; auto p=h.commands[h.commandHead]; h.commandHead=(h.commandHead+1)%h.commands.size(); --h.commandSize;
    command=p.command; value=p.value; sequence=p.sequence;
    // A command for a different scene is acknowledged as unapplied, not forwarded.
    if (p.scene!=scene || p.player!=h.player) command=AIGameCommand::None;
    return true;
}
void GamingAI::RecordGameCommandResult(uint64_t sequence,bool applied) { GameHistory::Event e; e.kind=GameHistory::Result; e.sequence=sequence; e.accepted=applied; e.direct=true; m_gameHistory->Push(e); }
bool GamingAI::GameHistoryHealthy() const { return m_gameHistory->healthy.load(); }
float GamingAI::InitialBossStrength(int wave) { return (std::clamp)(0.15f+0.005f*static_cast<float>((std::max)(0,wave-5)),0.15f,1.0f); }
float GamingAI::BossCombatRange(float weaponRange, float bodyRadius, float healthFraction) {
    const float desired = bodyRadius + (healthFraction < 0.45f ? 26.0f : 20.0f);
    return (std::min)(weaponRange * 0.75f, desired);
}
float GamingAI::GroundVehicleSpeed(float baseSpeed, int level) {
    // Heavy hulls stay slow; progression never exceeds their configured speed.
    const float ramp = (std::clamp)(static_cast<float>(level - 1) / 39.0f, 0.0f, 1.0f);
    return (std::max)(0.0f, baseSpeed) * (0.35f + 0.65f * ramp);
}
bool GamingAI::AllowCanyonStep(bool canyon, bool bridge, bool fallback) { return !canyon || bridge || fallback; }
int GamingAI::FindTerrainRoute(int width, int height, int start, int goal, uint64_t revision,
    AITerrainReader reader, const void* context, int* path, int capacity, bool& reached, bool& usedCanyon, float border) {
    constexpr int MaxCells = 512 * 512;
    struct Scratch {
        std::array<int, MaxCells> parent{}, queue{};
        std::array<uint32_t, MaxCells> visited{};
        uint32_t stamp = 0; uint64_t revision = 0;
        int width = 0, height = 0, goal = -1, start = -1, routeN = 0, cursor = 0;
        bool reached = false, canyon = false;
        float border = 4.0f;
        AITerrainReader reader = nullptr;
    };
    // One bounded scratch block per calling thread, with no allocation in the search.
    // The BFS queue becomes the cached route after reconstruction.
    static thread_local Scratch scratch;
    reached = usedCanyon = false;
    if (width <= 0 || height <= 0 || width > 512 || height > 512 || !reader || !path || capacity <= 0
        || start < 0 || goal < 0 || start >= width * height || goal >= width * height) return 0;
    auto emit = [&](int cursor) {
        const int n = (std::min)(capacity, scratch.routeN - cursor);
        for (int i = 0; i < n; ++i) path[i] = scratch.queue[cursor + i];
        reached = scratch.reached; usedCanyon = scratch.canyon; return n;
    };
    if (scratch.revision == revision && scratch.width == width && scratch.height == height && scratch.goal == goal && scratch.border == border && scratch.reader == reader) {
        if (scratch.start == start) return emit(scratch.cursor);
        for (int i = scratch.cursor; i < (std::min)(scratch.routeN, scratch.cursor + 32); ++i)
            if (scratch.queue[i] == start) { scratch.start = start; scratch.cursor = i + 1; return emit(i + 1); }
    }
    int best = start; bool found = false; const bool exactGoal = reader(context, goal).clear;
    for (int pass = 0; pass < 2 && !found; ++pass) {
        if (++scratch.stamp == 0) { scratch.visited.fill(0); scratch.stamp = 1; }
        int head = 0, tail = 0, bestDistance = 0x7fffffff;
        scratch.queue[tail++] = start; scratch.parent[start] = -1; scratch.visited[start] = scratch.stamp;
        while (head < tail) {
            const int cell = scratch.queue[head++], x = cell % width, y = cell / width;
            const int dx = x - goal % width, dy = y - goal / width, distance = dx * dx + dy * dy;
            if (distance < bestDistance) { bestDistance = distance; best = cell; }
            if (distance == 0 || (!exactGoal && distance <= 1)) { found = true; break; }
            const auto from = reader(context, cell);
            const int nx[4] = { x - 1, x + 1, x, x }, ny[4] = { y, y, y - 1, y + 1 };
            for (int i = 0; i < 4; ++i) {
                if (nx[i] < 0 || ny[i] < 0 || nx[i] >= width || ny[i] >= height) continue;
                const int next = ny[i] * width + nx[i]; if (scratch.visited[next] == scratch.stamp) continue;
                if (!NavigationStepAllowed(x + 0.5f, y + 0.5f, nx[i] + 0.5f, ny[i] + 0.5f, static_cast<float>(width), static_cast<float>(height), border)) continue;
                const auto to = reader(context, next); const float rise = to.height - from.height;
                if (!to.clear || !AllowCanyonStep(to.canyon, to.bridge, pass != 0) || rise > 1.8f || rise < -4.0f) continue;
                scratch.visited[next] = scratch.stamp; scratch.parent[next] = cell; scratch.queue[tail++] = next;
            }
        }
        usedCanyon = pass != 0;
    }
    scratch.routeN = 0;
    for (int cell = best; cell != start && cell >= 0 && scratch.routeN < MaxCells; cell = scratch.parent[cell])
        scratch.queue[scratch.routeN++] = cell;
    std::reverse(scratch.queue.begin(), scratch.queue.begin() + scratch.routeN);
    scratch.revision = revision; scratch.width = width; scratch.height = height; scratch.goal = goal;
    scratch.start = start; scratch.cursor = 0; scratch.reached = found; scratch.canyon = usedCanyon;
    scratch.border = border; scratch.reader = reader;
    return emit(0);
}
void GamingAI::RejectDemoGoal(AIDemoPlan& plan) {
    if (!plan.goal) return;
    const int slot = plan.nextRejected;
    plan.rejected[slot] = plan.goal; plan.retryAt[slot] = plan.time + 8.0f;
    plan.nextRejected = (slot + 1) % static_cast<int>(plan.rejected.size());
    plan.goal = 0; plan.progressTime = 0; plan.bestDistance = 1.0e30f; ++plan.recoveries;
}
bool GamingAI::CanFireFacing(float error) { return std::isfinite(error) && std::fabs(error) <= 8.0f; }
void GamingAI::ObserveDemoPerformance(AIDemoPerformance& state, int score, int wave, int lives, float elapsed)
{
    if (score > state.score || wave > state.wave) state.lastProgress = elapsed;
    if (state.lives >= 0 && lives < state.lives) state.lastLoss = elapsed;
    state.score = score; state.wave = wave; state.lives = lives;
}

float GamingAI::DemoTimeLimit(int configuredMinutes)
{
    // The player's Demo Play Length decides how long a run lasts; a run still ends early when its game is over.
    // Stuck demo players are handled separately (ObserveDemoStall).  Bounded to the offered 3 - 60 minutes.
    return static_cast<float>((std::clamp)(configuredMinutes, 3, 60)) * 60.0f;
}

int GamingAI::DemoViewMode(float elapsed, const AIGameStrategy& strategy)
{
    // Give the viewer a sustained demonstration in each perspective. Strategy
    // changes dwell time modestly; camera choices never change control axes.
    const float dwell = 20.0f + (std::clamp)(strategy.avoidance, 0.0f, 1.0f) * 8.0f;
    return static_cast<int>((std::max)(0.0f, elapsed) / dwell) % 2;
}
int GamingAI::PlanDemoSeparation(AIDemoEscapeMemory& m, const AIDemoContact* contacts,
    int count, const AIDemoEscapeCandidate* candidates, int candidateCount, float dt)
{
    m.hold = (std::max)(0.0f, m.hold - (std::clamp)(dt, 0.0f, 0.1f));
    bool contactNear = false;
    for (int i = 0; contacts && i < count && i < 512; ++i) {
        const auto& c = contacts[i]; const float distance = std::sqrt(c.x*c.x + c.y*c.y + c.z*c.z);
        const float margin = (std::max)(0.35f, c.radius * 0.45f);
        if (distance < c.radius + margin * (m.active ? 1.6f : 1.0f)) { contactNear = true; break; }
    }
    if (!contactNear && (!m.active || m.hold <= 0)) { m.active = false; return -1; }
    if (contactNear && !m.active) m.hold = 0.35f;
    m.active = true;
    int selected = -1; float best = -1.0e30f;
    for (int i = 0; candidates && i < candidateCount && i < 16; ++i) {
        const auto& p = candidates[i]; if (!p.clear) continue;
        const float length2 = p.x*p.x + p.y*p.y + p.z*p.z; if (length2 < 0.0001f) continue;
        float clearance = 1.0e20f, improvement = 1.0e20f;
        for (int j = 0; contacts && j < count && j < 512; ++j) {
            const auto& c = contacts[j]; const float start = std::sqrt(c.x*c.x + c.y*c.y + c.z*c.z);
            const float t = (std::clamp)((c.x*p.x + c.y*p.y + c.z*p.z) / length2, 0.0f, 1.0f);
            const float dx = c.x - p.x*t, dy = c.y - p.y*t, dz = c.z - p.z*t;
            clearance = (std::min)(clearance, std::sqrt(dx*dx + dy*dy + dz*dz) - c.radius);
            if (start < c.radius * 2.5f + 1.0f) {
                const float ex = c.x-p.x, ey = c.y-p.y, ez = c.z-p.z;
                improvement = (std::min)(improvement, std::sqrt(ex*ex + ey*ey + ez*ez) - start);
            }
        }
        // Existing overlaps must shrink first. Do not cross a second enemy's
        // body merely because the chosen endpoint is farther from the first.
        const float score = (std::min)(improvement, 10.0f) * 8.0f + (std::min)(clearance, 10.0f) * 3.0f
            + (p.x*m.x + p.y*m.y + p.z*m.z) * 0.15f;
        if (score > best) { best = score; selected = i; }
    }
    if (selected >= 0) { const auto& p = candidates[selected]; m.x = p.x; m.y = p.y; m.z = p.z; }
    return selected;
}
float GamingAI::GunnerPositionScore(float distance, int cover, int lanes) {
    return lanes * 8.0f + (std::min)(cover, 2) * 4.0f - std::fabs(distance - 28.0f) * 0.2f - (distance < 10.0f ? 60.0f : 0.0f);
}
bool GamingAI::GunnerShouldAdvance(bool visible, float distance, float range, float contactAge) {
    return (visible && distance > range * 0.85f) || (!visible && contactAge > 1.5f);
}
void GamingAI::BuildReachability(int width, int height, int start, AITerrainReader reader,
    const void* context, uint8_t* reachable, int capacity) {
    // Bounded building-floor connectivity shared by placement adapters.
    if (!reachable || !reader || width <= 0 || height <= 0 || width > 64 || height > 64
        || capacity < width * height) return;
    const int cells = width * height; std::fill(reachable, reachable + cells, uint8_t(0));
    if (start < 0 || start >= cells || !reader(context, start).clear) return;
    std::array<int, 4096> queue; int head = 0, tail = 0; queue[tail++] = start; reachable[start] = 1;
    while (head < tail) {
        const int c = queue[head++], x = c % width, y = c / width;
        const int nx[4] = {x - 1, x + 1, x, x}, ny[4] = {y, y, y - 1, y + 1};
        for (int i = 0; i < 4; ++i) {
            if (nx[i] < 0 || ny[i] < 0 || nx[i] >= width || ny[i] >= height) continue;
            const int n = ny[i] * width + nx[i];
            if (!reachable[n] && reader(context, n).clear) { reachable[n] = 1; queue[tail++] = n; }
        }
    }
}
float GamingAI::ScoreDemoEnemy(const AIDemoEnemyFact& fact) {
    // A bounded, deterministic priority: immediate damage and attack
    // readiness dominate, then proximity/closing speed, boss/objective
    // importance, and finally the fact that the target is actually shootable.
    // Health is a small tie-breaker so a nearly dead high-risk enemy is not
    // ignored, while distance can never outweigh an imminent lethal threat.
    const float d = (std::max)(0.0f, fact.distance);
    const float range = (std::max)(1.0f, fact.weaponRange);
    const float proximity = (std::clamp)(1.0f - d / (range * 1.35f), 0.0f, 1.0f);
    const float closing = (std::clamp)(fact.closingSpeed / 18.0f, 0.0f, 1.0f);
    const float ready = (std::clamp)(1.0f - fact.attackCooldown / 2.5f, 0.0f, 1.0f);
    const float damage = (std::clamp)(fact.damage / 100.0f, 0.0f, 2.0f);
    const float health = (std::clamp)(1.0f - fact.healthFraction, 0.0f, 1.0f);
    float score = damage * 180.0f + proximity * 120.0f + closing * 90.0f + ready * 110.0f + health * 25.0f;
    if (fact.boss) score += 260.0f;
    if (fact.objective) score += 180.0f;
    if (fact.visible) score += 90.0f;
    else score -= 65.0f;
    if (!fact.sameArea) score -= 80.0f;
    return score;
}

int GamingAI::PlanDemoGoal(AIDemoPlan& plan, const AIDemoGoal* goals, int count,
    float x, float y, float health, bool needsAmmo, float dt, const AIGameStrategy& strategy) {
    dt = (std::max)(0.0f, (std::min)(dt, 0.25f)); plan.time += dt;
    // Measure the outcome of the preceding action, including lost health. This
    // short-lived pressure changes the next decision without inventing progress.
    plan.damagePressure = (std::max)(0.0f, plan.damagePressure - dt * 0.1f)
        + (std::max)(0.0f, plan.lastHealth - health);
    plan.lastHealth = health;
    for (int i = 0; goals && i < count && i < 2048; ++i) if (goals[i].id == plan.goal) {
        const float distance = std::hypot(goals[i].x - x, goals[i].y - y);
        if (distance < plan.bestDistance - 0.5f) { plan.bestDistance = distance; plan.progressTime = 0; }
        else if (!(goals[i].kind == AIDemoGoalKind::Enemy && goals[i].visible && goals[i].sameArea)
            && !(goals[i].kind == AIDemoGoalKind::Heal && distance < 2.5f)) plan.progressTime += dt;
        if (plan.progressTime >= 6.0f) RejectDemoGoal(plan);
        break;
    }
    int selected = -1; float best = -1.0e30f;
    for (int i = 0; goals && i < count && i < 2048; ++i) {
        const auto& g = goals[i]; if (!g.available || !g.id) continue;
        bool banned = false;
        for (size_t j = 0; j < plan.rejected.size(); ++j)
            if (plan.rejected[j] == g.id && plan.retryAt[j] > plan.time && !g.visible) { banned = true; break; }
        if (banned) continue;
        const float distance = std::hypot(g.x - x, g.y - y);
        float score = -distance * 0.6f;
        switch (g.kind) {
        case AIDemoGoalKind::Enemy:
            // Enemy value is an adapter-supplied urgency (for example, a
            // flamethrower).  It is deliberately ignored while dry: survival
            // must select ammunition or a retreat, never a melee approach.
            if (needsAmmo) score -= 320.0f;
            else score += (g.visible && g.sameArea ? 130.0f : 25.0f) + g.value * (g.visible && g.sameArea ? 180.0f : 90.0f) + g.danger;
            break;
        // SURVIVAL PICK-UPS.  A pick-up is weighed by how much the actor needs it (g.value, 0..1: a medkit when hurt, ammunition when low, armour when unarmoured, grenades when few).  A needed
        // one beats a visible enemy (130): value 1 is worth 40 + 160 = 200 before distance, and when health is low (below one half) the want grows - and below 42 % a really needed one (value over
        // 0.5) gets another 80 - so a hurt soldier goes for the medkit or the armour instead of trading shots to the end.  A dry weapon still puts ammunition first.
        case AIDemoGoalKind::Supply: score += needsAmmo ? 180.0f : 35.0f + 110.0f * g.value; break;
        case AIDemoGoalKind::Heal: score += health < 0.42f ? 220.0f + plan.damagePressure * 50.0f : -250.0f + 300.0f * g.value; break;
        case AIDemoGoalKind::Collect:
            if (needsAmmo) score += -200.0f + 220.0f * g.value;
            else { score += 40.0f + 160.0f * g.value; if (health < 0.5f) score += (0.5f - health) * 240.0f * g.value; if (health < 0.42f && g.value > 0.5f) score += 80.0f; }
            break;
        case AIDemoGoalKind::Explore: score -= 100.0f; if (distance < 3.0f) score -= 1000.0f; break;
        }
        if (!g.sameArea) score -= 15.0f;
        if (g.id == plan.goal) score += 12.0f + strategy.aggression * 5.0f;
        if (score > best) { best = score; selected = i; }
    }
    if (selected >= 0 && plan.goal != goals[selected].id) {
        plan.goal = goals[selected].id; plan.progressTime = 0;
        plan.bestDistance = std::hypot(goals[selected].x - x, goals[selected].y - y); ++plan.decisions;
    }
    return selected;
}

AIDemoCombatDecision GamingAI::DecideDemoCombat(float healthFraction, bool enemyVisible,
    bool objectiveCritical, float danger, bool hasUsableItem, bool lowAmmo) {
    AIDemoCombatDecision out;
    const float hp = (std::clamp)(healthFraction, 0.0f, 1.0f);
    out.threat = (std::max)(0.0f, danger);
    // Survival actions are deliberately decided in the core so Soldier On and
    // Street Thug cannot drift into different demo-mode priorities.
    out.useItem = hasUsableItem && (hp < 0.45f || (hp < 0.62f && out.threat > 0.55f));
    out.evade = out.threat > 0.45f || (hp < 0.32f && enemyVisible);
    // A critical kill/target objective may still be fought while evading; the
    // adapter decides the legal movement and weapon execution.
    out.engage = enemyVisible && !lowAmmo && (objectiveCritical || hp > 0.30f) && !out.useItem;
    return out;
}

void GamingAI::PlanGroundVehicle(AIGroundVehicleMemory& memory, const AIGroundVehicleState& state,
    const AINavigationCandidate* candidates, int count, const AICombatThreat* threats, int threatCount) {
    memory.replan = 0.2f; memory.speed = GroundVehicleSpeed(state.baseSpeed, state.level);
    float gx = state.targetX - state.x, gy = state.targetY - state.y;
    const float distance = std::hypot(gx, gy);
    if (distance > 0.001f) { gx /= distance; gy /= distance; }
    const float standOff = state.range * (state.artillery ? 0.65f : 0.40f);
    if (state.visible && distance < standOff * 0.55f) { gx = -gx; gy = -gy; }
    else if (state.visible && distance < standOff) { const float tmp = gx; gx = -gy; gy = tmp; }
    float best = -1.0e30f, leastDanger = 1.0e30f; int selected = -1;
    for (int i = 0; i < count && i < 16; ++i) {
        const auto& c = candidates[i]; if (!c.clear) continue;
        float dx = c.x - state.x, dy = c.y - state.y; const float length = std::hypot(dx, dy);
        if (length > 0.001f) { dx /= length; dy /= length; }
        const float risk = CombatMoveDanger(threats, threatCount, state.x, state.y,
            dx * memory.speed, dy * memory.speed, 1.4f);
        const float score = dx * gx + dy * gy;
        if (risk < leastDanger - 0.001f || (risk <= leastDanger + 0.001f && score > best)) {
            selected = i; leastDanger = risk; best = score;
        }
    }
    memory.targetX = selected >= 0 ? candidates[selected].x : state.x;
    memory.targetY = selected >= 0 ? candidates[selected].y : state.y;
    if (selected < 0) memory.speed = 0.0f;
    if (!state.visible && distance < 1.0f) memory.speed = 0.0f;  // hold the search point until fresh contact
    // Brace only when staying put is safe; avoiding fire outranks a firing stance.
    const float stationaryRisk = CombatMoveDanger(threats, threatCount, state.x, state.y, 0, 0, 1.4f);
    if (state.tracked && state.visible && distance < state.range && state.shotCooldown <= 0.35f
        && stationaryRisk <= 0.001f) memory.speed = 0.0f;
}
bool GamingAI::ShouldUseCombatMedkit(float healthFraction, int medkits) {
    return healthFraction < 0.45f && medkits > 0;
}
float GamingAI::DemoPlanningInterval(const AIGameStrategy& strategy, bool heavyThreat) {
    return (std::clamp)((heavyThreat ? 0.12f : 0.22f) - strategy.avoidance * 0.05f - strategy.predictionSeconds * 0.05f, 0.07f, 0.22f);
}
float GamingAI::DemoPredictionHorizon(const AIGameStrategy& strategy) {
    return (std::clamp)(0.6f + strategy.avoidance * 0.25f + strategy.predictionSeconds, 0.6f, 1.0f);
}
float GamingAI::CombatMoveDanger(const AICombatThreat* threats, int count, float x, float y, float vx, float vy, float horizon) {
    float danger = 0.0f;
    // Fixed actor pools bound this sweep. Relative motion catches crossing shots,
    // not just bullets near the destination; timed blasts use the arrival time.
    for (int i = 0; i < count; ++i) {
        const auto& t = threats[i];
        const float radius = t.radius + (t.boss ? 10.0f : (t.crushing ? 2.5f : 1.6f));
        float time = 0.0f;
        const float rx = t.x - x, ry = t.y - y, dx = t.vx - vx, dy = t.vy - vy;
        if (t.impactTime >= 0.0f) {
            if (t.impactTime > horizon) continue;
            time = t.impactTime;
        } else {
            const float speed2 = dx * dx + dy * dy;
            if (speed2 > 0.001f) time = (std::clamp)(-(rx * dx + ry * dy) / speed2, 0.0f, horizon);
        }
        const float cx = rx + dx * time, cy = ry + dy * time;
        const float overlap = radius * radius - cx * cx - cy * cy;
        if (overlap > 0.0f) danger += (t.boss ? 2.0f : 8.0f) * overlap / (radius * radius);
        // When already inside a danger circle, favour movement that exits it.
        const float ex = rx + dx * horizon, ey = ry + dy * horizon;
        const float endOverlap = radius * radius - ex * ex - ey * ey;
        if (endOverlap > 0.0f && t.impactTime < 0.0f) danger += endOverlap / (radius * radius);
    }
    return danger;
}
int GamingAI::PlanNavigationStep(AINavigationMemory& m,float x,float y,float gx,float gy,float dt,const AINavigationCandidate* candidates,int count,const AIGameStrategy& strategy,bool safetyFirst,bool exploreIfIdle) {
    m.sampleTime+=dt;
    if (m.sampleTime>=.4f) {
        const float dx=x-m.lastX,dy=y-m.lastY;
        if (dx*dx+dy*dy<.16f) { m.stalled+=m.sampleTime; ++m.failures; } else { m.stalled=0; m.failures=0; }
        m.visited[m.next]={x,y}; m.next=(m.next+1)%static_cast<int>(m.visited.size()); m.count=(std::min)(m.count+1,static_cast<int>(m.visited.size()));
        m.lastX=x; m.lastY=y; m.sampleTime=0;
    }
    float best=-1.0e30f; int selected=-1;
    float leastDanger = 1.0e30f;
    for (int i = 0; i < count && i < 32; ++i)
        if (candidates[i].clear && candidates[i].danger > 0.0f) safetyFirst = true;
    if (safetyFirst) for (int i = 0; i < count && i < 32; ++i)
        if (candidates[i].clear) leastDanger = (std::min)(leastDanger, candidates[i].danger);
    bool safeMovement = false;
    for (int i = 0; i < count && i < 32; ++i) {
        const auto& c = candidates[i];
        if (c.clear && (!safetyFirst || c.danger <= leastDanger + 0.001f)
            && std::hypot(c.x - x, c.y - y) > 0.1f) safeMovement = true;
    }
    const float distance=std::hypot(gx-x,gy-y);
    for (int i=0;i<count && i<32;++i) {
        const auto& c=candidates[i]; if (!c.clear) continue;
        // Survival outranks route progress, even when learning/adaptation is disabled.
        if (safetyFirst && c.danger > leastDanger + 0.001f) continue;
        if (exploreIfIdle && safeMovement && std::hypot(c.x-x,c.y-y) <= 0.1f) continue;
        float revisit=0;
        for (int j=0;j<m.count;++j) { const float dx=c.x-m.visited[j][0],dy=c.y-m.visited[j][1]; if(dx*dx+dy*dy<4.0f) revisit+=1.0f; }
        // A stalled route values unexplored, clear space more than a direct heading.
        const float progress=exploreIfIdle ? 0.0f : distance-std::hypot(gx-c.x,gy-c.y);
        const float score=progress*(m.stalled>.8f?.25f:1.0f)-revisit*(m.stalled>.8f?2.5f:.12f)-c.danger*(2.0f+strategy.avoidance*4.0f);
        if(score>best) {best=score;selected=i;}
    }
    return selected;
}

void GamingAI::ResetGameEncounters() { std::lock_guard<std::mutex> lock(m_gameHistory->lifecycleMutex); m_gameHistory->ClearDefeats(); }
bool GamingAI::EncounterDefeated(uint64_t area,int kind) const {
    std::lock_guard<std::mutex> lock(m_gameHistory->lifecycleMutex);
    return m_gameHistory->encounterOverflow || m_gameHistory->FindDefeat((area<<8)|static_cast<uint8_t>(kind),false)!=0;
}
void GamingAI::RecordEncounterDefeat(uint64_t area,int kind) {
    auto& h=*m_gameHistory; std::lock_guard<std::mutex> lock(h.lifecycleMutex); const uint64_t key=(area<<8)|static_cast<uint8_t>(kind);
    if (h.FindDefeat(key,true)==2) { auto e=h.Make(GameHistory::BossDefeat); e.area=area; e.value=static_cast<float>(kind); if (h.record) h.Push(e); }
}

GamingAI::GamingAI() :
    m_isInitialized(false),                                             // System not initialized by default
    m_isMonitoring(false),                                              // Not monitoring by default
    m_analysisReady(false),                                             // No analysis ready initially
    m_shouldShutdown(false),                                            // No shutdown requested initially
    m_hasCleanedUp(false),                                              // Cleanup not performed by default
    m_commandsProcessed(0),                                             // No commands processed initially
    m_lastAnalysisTime(std::chrono::steady_clock::now()),               // Set current time as last analysis
    m_currentModelSize(0),                                              // No model data initially
    m_totalAnalysisCount(0),                                            // No analysis operations performed
    m_strategyVersion(0),                                               // No worker advice published yet
    m_performanceStartTime(std::chrono::steady_clock::now()),           // Set performance monitoring start time
    m_sessionStartTime(std::chrono::steady_clock::now()),               // Set session start time
    m_currentSessionID(1),                                              // Start with session ID 1
    m_modelFilename("strategy.dat")                                     // Default model filename
{
    #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logLevelMessage(LogLevel::LOG_INFO, L"GamingAI constructor called - initializing AI intelligence system");
    #endif

    // Reserve memory for performance-critical containers to avoid reallocations
    m_sessionPlayerPositions.reserve(10000);                           // Reserve space for 10K position samples
    m_sessionInputEvents.reserve(5000);                                // Reserve space for 5K input events
    m_analysisTimings.reserve(1000);                                   // Reserve space for 1K timing samples

    m_gameHistory = std::make_unique<GameHistory>();
    // Initialize player analysis data container for maximum players
    m_playerAnalysisData.reserve(gamePlayer.GetActivePlayerCount());   // Reserve space based on active players

    // Initialize AI model data container
    m_aiModelData.reserve(1024 * 1024);                               // Reserve 1MB for initial model data

    #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logLevelMessage(LogLevel::LOG_INFO, L"GamingAI constructor completed - system ready for initialization");
    #endif
}

// Destructor - Clean up GamingAI system resources
GamingAI::~GamingAI() {
    #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logLevelMessage(LogLevel::LOG_INFO, L"GamingAI destructor called - cleaning up AI intelligence system");
    #endif

    // Perform cleanup if not already done
    if (!m_hasCleanedUp.load()) {
        Cleanup();                                                      // Ensure proper cleanup
    }

    #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logLevelMessage(LogLevel::LOG_INFO, L"GamingAI destructor completed - all resources cleaned up");
    #endif
}

//==============================================================================
// Core Initialization and Cleanup Methods
//==============================================================================

// Initialize the AI system with specified configuration
bool GamingAI::Initialize(const AIModelConfiguration& config) {
    #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logLevelMessage(LogLevel::LOG_INFO, L"GamingAI::Initialize() called - starting AI system initialization");
    #endif

    // Prevent double initialization
    if (m_isInitialized.load()) {
        debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"GamingAI already initialized - skipping");
        return true;                                                    // Already initialized
    }

    // Use ThreadLockHelper for thread-safe initialization
    ThreadLockHelper initLock(threadManager, "gamingai_init", 5000);
    if (!initLock.IsLocked()) {
        debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"Failed to acquire initialization lock - cannot initialize GamingAI");
        return false;                                                   // Failed to acquire lock
    }

    try {
        // Store configuration settings
        m_configuration = config;
        m_configuration.dataRetentionDays = (std::clamp)(m_configuration.dataRetentionDays, 1.0f, 21.0f);                                       // Save AI configuration

        // Validate configuration parameters
        if (m_configuration.maxModelSizeBytes < 1024 * 1024) {          // Minimum 1MB model size
            debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"Model size too small, setting to minimum 1MB");
            m_configuration.maxModelSizeBytes = 1024 * 1024;            // Set minimum size
        }

        if (m_configuration.analysisIntervalSeconds < 10) {             // Minimum 10 second analysis interval
            debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"Analysis interval too short, setting to minimum 10 seconds");
            m_configuration.analysisIntervalSeconds = 10;               // Set minimum interval
        }

        // Initialize platform-specific performance timers
        #if defined(PLATFORM_WINDOWS)
        m_performanceTimer = CreateWaitableTimer(NULL, TRUE, NULL);     // Create Windows waitable timer
        if (m_performanceTimer == NULL) {
            debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"Failed to create Windows performance timer");
            return false;                                               // Failed to create timer
        }
        #elif defined(PLATFORM_LINUX) || defined(PLATFORM_MACOS) || defined(PLATFORM_ANDROID) || defined(PLATFORM_IOS)
            clock_gettime(CLOCK_MONOTONIC, &m_performanceTimer);       // Initialize POSIX timer
        #endif

        // Initialize AI model data structures
        m_currentAnalysisResult = AIAnalysisResult();                   // Reset analysis results
        { std::lock_guard<std::mutex> lock(m_strategyMutex); m_currentStrategy = EnemyAIStrategy(); m_strategyVersion.fetch_add(1, std::memory_order_release); } // Reset strategy
        m_currentModelSize.store(0);                                    // Reset model size

        // Attempt to load existing AI model from disk
        std::string modelPath = GetDefaultModelFilename();              // Get platform-specific model path
        if (ModelFileExists(modelPath)) {
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_INFO, L"Existing AI model found at: %S", modelPath.c_str());
#endif

            if (!LoadAIModel(modelPath)) {
                debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"Failed to load existing AI model - creating new model");
                ResetAIModel();                                         // Create new model if loading fails
            }
        }
        else {
            #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
                debug.logLevelMessage(LogLevel::LOG_INFO, L"No existing AI model found - creating new model");
            #endif
            ResetAIModel();                                             // Create new AI model
        }

        m_shouldShutdown.store(false);
        // Create and start AI processing thread using ThreadManager
        threadManager.SetThread(THREAD_AI_PROCESSING, [this]() {
            AIThreadTasking();                                          // Main AI thread function
            }, true);                                                   // Enable debug mode for AI thread

        // Mark system as successfully initialized
        m_isInitialized.store(true);                                    // Set initialization flag
        m_hasCleanedUp.store(false);                                    // Clear cleanup flag

        #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_INFO,
                L"GamingAI initialization completed successfully - Model size: %zu bytes, Analysis interval: %u seconds",
                m_configuration.maxModelSizeBytes, m_configuration.analysisIntervalSeconds);
        #endif

        return true;                                                    // Initialization successful
    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_TERMINATION, L"Exception during GamingAI initialization: %S", e.what());
        return false;                                                   // Initialization failed
    }
}

// Clean up all AI resources and save current model
void GamingAI::Cleanup() {
    #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logLevelMessage(LogLevel::LOG_INFO, L"GamingAI::Cleanup() called - cleaning up AI intelligence system");
    #endif

    // Prevent double cleanup
    if (m_hasCleanedUp.load()) {
        return;                                                         // Already cleaned up
    }

    try {
        // Signal AI thread to shutdown
        EndGameSession(AIGameEnd::Quit);
        { std::lock_guard<std::mutex> lock(m_gameHistory->lifecycleMutex); m_gameHistory->Push(m_gameHistory->Make(GameHistory::EngineStop)); }
        m_shouldShutdown.store(true);                                   // Set shutdown flag

        // Clear command queue and notify waiting threads
        {
            ThreadLockHelper cleanupLock(threadManager, "gamingai_cleanup", 3000);
            if (cleanupLock.IsLocked()) {
                ClearCommandQueue();                                    // Clear all pending commands
                m_commandAvailableCV.notify_all();                     // Wake up waiting threads
            }
        }

        // Save current AI model to disk before shutdown
        // Stop AI processing thread using ThreadManager
        if (threadManager.DoesThreadExist(THREAD_AI_PROCESSING)) {
            threadManager.TerminateThread(THREAD_AI_PROCESSING);
            try {
                for (;;) { size_t pending; { std::lock_guard<std::mutex> lock(m_gameHistory->queueMutex); pending=m_gameHistory->size; }
                    if (!pending && !m_gameHistory->retryCount) break; m_gameHistory->Pump(); }
                m_gameHistory->journal.close();
            } catch (...) { m_gameHistory->healthy.store(false); }
             // Stop AI thread gracefully
        }

        // Finalize legacy monitoring only after the worker has joined. Session
        // containers must not be cleared while periodic analysis reads them.
        if (m_isMonitoring.load()) EndMonitoring();

        if (m_isInitialized.load() && m_currentModelSize.load() > 0) {
            std::string modelPath = GetDefaultModelFilename();         // Get model save path
            if (!SaveAIModel(modelPath)) {
                debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"Failed to save AI model during cleanup");
            }
        }

        // Clean up platform-specific resources
        #if defined(PLATFORM_WINDOWS)
            if (m_performanceTimer != NULL) {
                CloseHandle(m_performanceTimer);                       // Close Windows timer handle
                m_performanceTimer = NULL;
            }
        #endif

        // Clear all AI data structures
        {
            ThreadLockHelper dataLock(threadManager, "gamingai_data_cleanup", 2000);
            if (dataLock.IsLocked()) {
                m_playerAnalysisData.clear();                           // Clear player analysis data
                m_aiModelData.clear();                                  // Clear AI model data
                m_aiModelData.shrink_to_fit();                          // Free allocated memory
                m_sessionPlayerPositions.clear();                      // Clear session position data
                m_sessionPlayerPositions.shrink_to_fit();               // Free allocated memory
                m_sessionInputEvents.clear();                          // Clear session input data
                m_sessionInputEvents.shrink_to_fit();                   // Free allocated memory
                m_analysisTimings.clear();                              // Clear timing data
                m_analysisTimings.shrink_to_fit();                      // Free allocated memory
            }
        }

        // Mark system as cleaned up
        m_isInitialized.store(false);                                   // Clear initialization flag
        m_hasCleanedUp.store(true);                                     // Set cleanup flag

        #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"GamingAI cleanup completed successfully");
        #endif
    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_TERMINATION, L"Exception during GamingAI cleanup: %S", e.what());
    }
}

//==============================================================================
// Monitoring Control Methods Implementation
//==============================================================================

// Start monitoring player behavior for analysis
bool GamingAI::StartMonitoring() {
    #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logLevelMessage(LogLevel::LOG_INFO, L"GamingAI::StartMonitoring() called - starting player behavior monitoring");
    #endif

    // Check if system is initialized
    if (!m_isInitialized.load()) {
        debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"Cannot start monitoring - GamingAI system not initialized");
        return false;                                                   // System not initialized
    }

    // Check if already monitoring
    if (m_isMonitoring.load()) {
        debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"Already monitoring player behavior - ignoring start request");
        return true;                                                    // Already monitoring
    }

    // Use ThreadLockHelper for thread-safe monitoring state change
    ThreadLockHelper monitorLock(threadManager, "gamingai_monitor_start", 3000);
    if (!monitorLock.IsLocked()) {
        debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"Failed to acquire monitoring lock - cannot start monitoring");
        return false;                                                   // Failed to acquire lock
    }

    try {
        // Initialize session tracking variables
        m_sessionStartTime = std::chrono::steady_clock::now();          // Record session start time
        m_currentSessionID.fetch_add(1);                               // Increment session ID counter

        // Clear previous session data to start fresh
        {
            ThreadLockHelper dataLock(threadManager, "gamingai_session_data", 2000);
            if (dataLock.IsLocked()) {
                m_sessionPlayerPositions.clear();                      // Clear previous position data
                m_sessionInputEvents.clear();                          // Clear previous input event data

                // Reserve memory for new session data collection
                m_sessionPlayerPositions.reserve(10000);               // Reserve space for position tracking
                m_sessionInputEvents.reserve(5000);                    // Reserve space for input tracking
            }
        }

        // Get current active players for monitoring setup
        int activePlayerCount = gamePlayer.GetActivePlayerCount();
        std::vector<int> activePlayerIDs = gamePlayer.GetActivePlayerIDs();

        #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_INFO, L"Setting up monitoring for %d active players", activePlayerCount);
        #endif

        // Initialize analysis data structures for each active player
        for (int playerID : activePlayerIDs) {
            // Create or reset player analysis data entry
            PlayerAnalysisData& playerData = m_playerAnalysisData[playerID];

            // Get player information from GamePlayer system
            const PlayerInfo* playerInfo = gamePlayer.GetPlayerInfo(playerID);
            if (playerInfo != nullptr) {
                playerData.playerID = static_cast<uint32_t>(playerID);  // Set player ID
                playerData.playerName = playerInfo->playerName;         // Copy player name
                playerData.lastAnalysisTime = std::chrono::system_clock::now(); // Set analysis time
                playerData.isDataValid = true;                         // Mark data as valid for analysis

                // Reset movement pattern data for new session
                playerData.movementData = PlayerMovementPattern();
                playerData.combatData = PlayerCombatPattern();
                playerData.inputData = PlayerInputPattern();

                #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
                    debug.logDebugMessage(LogLevel::LOG_DEBUG, L"Initialized monitoring for player %d: %S",
                        playerID, std::wstring(playerInfo->playerName.begin(), playerInfo->playerName.end()).c_str());
                #endif
            }
        }

        // Inject initial monitoring commands into AI processing queue
        InjectAICommand(AICommandType::CMD_ANALYZE_PLAYER_MOVEMENT, AICommandPriority::PRIORITY_NORMAL);
        InjectAICommand(AICommandType::CMD_ANALYZE_INPUT_PATTERNS, AICommandPriority::PRIORITY_NORMAL);

        // Set monitoring flag to start data collection
        m_isMonitoring.store(true);                                     // Enable monitoring state

        // Update performance monitoring start time
        m_performanceStartTime = std::chrono::steady_clock::now();      // Reset performance tracking

        #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_INFO,
                L"Player behavior monitoring started successfully - Session ID: %u, Active players: %d",
                m_currentSessionID.load(), activePlayerCount);
        #endif

        return true;                                                    // Monitoring started successfully
    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_TERMINATION, L"Exception starting monitoring: %S", e.what());

        // Ensure monitoring flag is cleared on error
        m_isMonitoring.store(false);                                    // Clear monitoring state
        return false;                                                   // Failed to start monitoring
    }
}

// Stop monitoring and finalize current session data
bool GamingAI::EndMonitoring() {
    #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logLevelMessage(LogLevel::LOG_INFO, L"GamingAI::EndMonitoring() called - stopping player behavior monitoring");
    #endif

    // Check if currently monitoring
    if (!m_isMonitoring.load()) {
        debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"Not currently monitoring - ignoring end request");
        return true;                                                    // Not monitoring, nothing to stop
    }

    // Use ThreadLockHelper for thread-safe monitoring state change
    ThreadLockHelper monitorLock(threadManager, "gamingai_monitor_end", 3000);
    if (!monitorLock.IsLocked()) {
        debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"Failed to acquire monitoring lock - forcing monitoring stop");

        // Force stop monitoring even without lock in emergency situations
        m_isMonitoring.store(false);                                    // Force clear monitoring state
        return false;                                                   // Failed to acquire lock
    }

    try {
        // Calculate session duration for analysis
        auto sessionEndTime = std::chrono::steady_clock::now();
        auto sessionDuration = std::chrono::duration_cast<std::chrono::milliseconds>(
            sessionEndTime - m_sessionStartTime);

        #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
                debug.logDebugMessage(LogLevel::LOG_INFO, L"Ending monitoring session - Duration: %lld ms, Session ID: %u",
                    sessionDuration.count(), m_currentSessionID.load());
        #endif

        // Inject final analysis commands to process collected session data
        InjectAICommand(AICommandType::CMD_ANALYZE_PLAYER_MOVEMENT, AICommandPriority::PRIORITY_HIGH);
        InjectAICommand(AICommandType::CMD_ANALYZE_PLAYER_COMBAT, AICommandPriority::PRIORITY_HIGH);
        InjectAICommand(AICommandType::CMD_ANALYZE_PLAYER_STRATEGY, AICommandPriority::PRIORITY_HIGH);
        InjectAICommand(AICommandType::CMD_GENERATE_ENEMY_STRATEGY, AICommandPriority::PRIORITY_HIGH);
        InjectAICommand(AICommandType::CMD_CLEAR_OUTDATED_DATA, AICommandPriority::PRIORITY_NORMAL);

        // Update session data for all monitored players
        {
            ThreadLockHelper dataLock(threadManager, "gamingai_session_finalize", 2000);
            if (dataLock.IsLocked()) {
                // Finalize analysis data for each player
                for (auto& playerPair : m_playerAnalysisData) {
                    PlayerAnalysisData& playerData = playerPair.second;

                    // Update session statistics
                    playerData.sessionsAnalyzed++;                     // Increment session count
                    playerData.movementData.sessionDuration = sessionDuration; // Store session duration
                    playerData.lastAnalysisTime = std::chrono::system_clock::now(); // Update analysis time

                    #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
                        debug.logDebugMessage(LogLevel::LOG_DEBUG,
                            L"Finalized session data for player %u - Total sessions: %u",
                            playerData.playerID, playerData.sessionsAnalyzed);
                    #endif
                }

                // Calculate and store session performance metrics
                size_t positionSamples = m_sessionPlayerPositions.size();
                size_t inputSamples = m_sessionInputEvents.size();

                #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
                    debug.logDebugMessage(LogLevel::LOG_INFO,
                        L"Session data collected - Position samples: %zu, Input samples: %zu",
                        positionSamples, inputSamples);
                #endif
            }
        }

        // Save AI model with updated session data if auto-save is enabled
        if (m_configuration.enableCrossSessionLearning) {
            // Inject model save command with normal priority
            InjectAICommand(AICommandType::CMD_SAVE_AI_MODEL, AICommandPriority::PRIORITY_NORMAL);
        }

        // Clear monitoring flag to stop data collection
        m_isMonitoring.store(false);                                    // Disable monitoring state

        #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"Player behavior monitoring stopped successfully");
        #endif

        return true;                                                    // Monitoring stopped successfully
    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_TERMINATION, L"Exception stopping monitoring: %S", e.what());

        // Ensure monitoring flag is cleared even on error
        m_isMonitoring.store(false);                                    // Force clear monitoring state
        return false;                                                   // Failed to stop monitoring cleanly
    }
}

//==============================================================================
// Real-time Data Collection Methods (Called during monitoring)
//==============================================================================

// Collect player position data during active monitoring
void GamingAI::CollectPlayerPositionData(uint32_t playerID, const Vector2& position) {
    // Only collect data if currently monitoring
    if (!m_isMonitoring.load()) {
        return;                                                         // Not monitoring, skip data collection
    }

    try {
        // Use fast, non-blocking lock for real-time data collection
        ThreadLockHelper dataLock(threadManager, "gamingai_position_collect", 100, true); // Silent lock with short timeout
        if (dataLock.IsLocked()) {
            // Add position to session tracking with timestamp
            m_sessionPlayerPositions.push_back(position);              // Store position data

            // Prevent unlimited memory growth by maintaining reasonable buffer size
            if (m_sessionPlayerPositions.size() > 15000) {             // Limit to 15K position samples
                // Remove oldest 5000 entries to maintain performance
                m_sessionPlayerPositions.erase(m_sessionPlayerPositions.begin(),
                    m_sessionPlayerPositions.begin() + 5000);

                #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
                    debug.logLevelMessage(LogLevel::LOG_DEBUG, L"Position buffer trimmed to maintain performance");
                #endif
            }

            // Update player-specific movement data
            auto playerIt = m_playerAnalysisData.find(playerID);
            if (playerIt != m_playerAnalysisData.end()) {
                PlayerAnalysisData& playerData = playerIt->second;

                // Add position to player's recent position history
                playerData.movementData.recentPositions.push_back(position);

                // Maintain reasonable history size for analysis
                if (playerData.movementData.recentPositions.size() > 500) {
                    playerData.movementData.recentPositions.erase(
                        playerData.movementData.recentPositions.begin(),
                        playerData.movementData.recentPositions.begin() + 100);
                }

                // Update movement sample count
                playerData.movementData.totalMovementSamples++;
            }
        }
    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_ERROR, L"Exception collecting position data: %S", e.what());
    }
}

// Collect player input event data during active monitoring
void GamingAI::CollectInputEventData(uint32_t inputType, uint32_t inputValue) {
    // Only collect data if currently monitoring
    if (!m_isMonitoring.load()) {
        return;                                                         // Not monitoring, skip data collection
    }

    try {
        // Use fast, non-blocking lock for real-time data collection
        ThreadLockHelper dataLock(threadManager, "gamingai_input_collect", 50, true); // Very short timeout for input
        if (dataLock.IsLocked()) {
            // Encode input type and value into single uint32_t for efficient storage
            uint32_t encodedInput = (inputType << 16) | (inputValue & 0xFFFF);
            m_sessionInputEvents.push_back(encodedInput);              // Store encoded input event

            // Prevent unlimited memory growth for input events
            if (m_sessionInputEvents.size() > 10000) {                 // Limit to 10K input events
                // Remove oldest 2000 entries to maintain performance
                m_sessionInputEvents.erase(m_sessionInputEvents.begin(),
                    m_sessionInputEvents.begin() + 2000);

                #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
                    debug.logLevelMessage(LogLevel::LOG_DEBUG, L"Input buffer trimmed to maintain performance");
                #endif
            }
        }
    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_ERROR, L"Exception collecting input data: %S", e.what());
    }
}

//==============================================================================
// AI Command Queue Methods Implementation
//==============================================================================

// Inject a command into the AI processing queue with priority
bool GamingAI::InjectAICommand(AICommandType commandType, AICommandPriority priority, uint32_t playerID, const std::string& commandData) {
    #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_DEBUG,
            L"GamingAI::InjectAICommand() called - Type: 0x%08X, Priority: %d, PlayerID: %u",
            static_cast<uint32_t>(commandType), static_cast<int>(priority), playerID);
    #endif

    // Check if system is initialized
    if (!m_isInitialized.load()) {
    debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"Cannot inject AI command - system not initialized");
        return false;                                                   // System not initialized
    }

    // Check if shutdown is requested
    if (m_shouldShutdown.load()) {
        debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"Cannot inject AI command - system shutting down");
        return false;                                                   // System shutting down
    }

    // Use ThreadLockHelper for thread-safe command queue access
    ThreadLockHelper queueLock(threadManager, "gamingai_command_queue", 2000);
    if (!queueLock.IsLocked()) {
        debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"Failed to acquire command queue lock - command rejected");
        return false;                                                   // Failed to acquire lock
    }

    std::lock_guard<std::mutex> queueGuard(m_commandQueueMutex);
    try {
        // Create AI command structure with provided parameters
        AICommand newCommand(commandType, priority, playerID, commandData);

        // Validate command parameters
        if (playerID > 0) {
                // Check if specified player ID is valid and active
                if (!gamePlayer.IsPlayerValid(static_cast<int>(playerID))) {
                debug.logDiagMessage(LogLevel::LOG_WARNING,
                    L"Invalid player ID %u in AI command - using player 0", playerID);
                newCommand.playerID = 0;                                // Default to player 0
            }
        }

        // Check command queue size to prevent memory exhaustion
        if (m_commandQueue.size() >= 1000) return false;   // hard bound, including high-priority producers
        GameHistory::Event audit; audit.kind=GameHistory::Request; audit.area=static_cast<uint32_t>(commandType);
        audit.frame.player=static_cast<int>(playerID); audit.accepted=true;
        if (!m_gameHistory->Push(audit) && commandType!=AICommandType::CMD_EMERGENCY_SHUTDOWN) return false;
        m_commandQueue.push(newCommand);                                // Insert command with priority ordering

        // Handle emergency commands immediately
        if (priority >= AICommandPriority::PRIORITY_EMERGENCY) {
            debug.logDiagLevelMessage(LogLevel::LOG_CRITICAL, L"Emergency AI command injected - immediate processing required");

            // Wake up AI thread immediately for emergency processing
            m_commandAvailableCV.notify_all();                         // Notify AI thread immediately
        }
        else if (priority >= AICommandPriority::PRIORITY_CRITICAL) {
            // Notify AI thread for critical commands
            m_commandAvailableCV.notify_one();                         // Notify AI thread
        }

#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_DEBUG,
            L"AI command injected successfully - Queue size: %zu, Command type: 0x%08X",
            m_commandQueue.size(), static_cast<uint32_t>(commandType));
#endif

        return true;                                                    // Command injected successfully
    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_TERMINATION, L"Exception injecting AI command: %S", e.what());
        return false;                                                   // Failed to inject command
    }
}

// Get current command queue size for monitoring
size_t GamingAI::GetCommandQueueSize() const {
    std::lock_guard<std::mutex> queueGuard(m_commandQueueMutex);
    // Use ThreadLockHelper for thread-safe queue size access
    ThreadLockHelper queueLock(threadManager, "gamingai_queue_size", 500, true); // Silent with short timeout
    if (!queueLock.IsLocked()) {
        debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"Failed to acquire lock for queue size - returning approximate size");
        return 0;                                                       // Cannot determine size safely
    }

    try {
        size_t queueSize = m_commandQueue.size();                      // Get current queue size

#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_DEBUG, L"AI command queue size: %zu", queueSize);
#endif

        return queueSize;                                               // Return queue size
    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_ERROR, L"Exception getting queue size: %S", e.what());
        return 0;                                                       // Return 0 on error
    }
}

// Clear all pending commands from queue
void GamingAI::ClearCommandQueue() {
    std::lock_guard<std::mutex> queueGuard(m_commandQueueMutex);
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
    debug.logLevelMessage(LogLevel::LOG_INFO, L"GamingAI::ClearCommandQueue() called - clearing all pending commands");
#endif

    // Use ThreadLockHelper for thread-safe queue clearing
    ThreadLockHelper queueLock(threadManager, "gamingai_queue_clear", 3000);
    if (!queueLock.IsLocked()) {
        debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"Failed to acquire lock for queue clear - forcing clear");
        // Force clear even without lock in emergency situations
    }

    try {
        size_t clearedCommands = m_commandQueue.size();                // Count commands to be cleared

        // Clear the priority queue by creating new empty queue
        std::priority_queue<AICommand> emptyQueue;
        m_commandQueue = std::move(emptyQueue);                        // Replace with empty queue

#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_INFO, L"AI command queue cleared - %zu commands removed", clearedCommands);
#endif
    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_TERMINATION, L"Exception clearing command queue: %S", e.what());
    }
}

//==============================================================================
// AI Command Processing Methods (Private)
//==============================================================================

// Process individual AI commands from queue (called by AI thread)
void GamingAI::ProcessAICommand(const AICommand& command) {
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
    debug.logDebugMessage(LogLevel::LOG_DEBUG,
        L"Processing AI command - Type: 0x%08X, Priority: %d, PlayerID: %u",
        static_cast<uint32_t>(command.commandType), static_cast<int>(command.priority), command.playerID);
#endif

    // Record command processing start time for performance measurement
    auto processingStartTime = std::chrono::steady_clock::now();

    try {
        // Process command based on its type
        switch (command.commandType) {
        case AICommandType::CMD_ANALYZE_PLAYER_MOVEMENT:
        {
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_DEBUG, L"Processing player movement analysis for player %u", command.playerID);
#endif

            if (command.playerID == 0) {
                // Analyze all active players
                std::vector<int> activePlayerIDs = gamePlayer.GetActivePlayerIDs();
                for (int playerID : activePlayerIDs) {
                    AnalyzePlayerMovement(static_cast<uint32_t>(playerID));
                }
            }
            else {
                // Analyze specific player
                AnalyzePlayerMovement(command.playerID);
            }
            break;
        }

        case AICommandType::CMD_ANALYZE_PLAYER_COMBAT:
        {
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_DEBUG, L"Processing player combat analysis for player %u", command.playerID);
#endif

            if (command.playerID == 0) {
                // Analyze all active players
                std::vector<int> activePlayerIDs = gamePlayer.GetActivePlayerIDs();
                for (int playerID : activePlayerIDs) {
                    AnalyzePlayerCombat(static_cast<uint32_t>(playerID));
                }
            }
            else {
                // Analyze specific player
                AnalyzePlayerCombat(command.playerID);
            }
            break;
        }

        case AICommandType::CMD_ANALYZE_PLAYER_STRATEGY:
        {
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_DEBUG, L"Processing player strategy analysis");
#endif

            // Analyze overall player strategic patterns
            GenerateEnemyStrategy();                                // Generate strategic recommendations
            UpdateDifficultyRecommendations();                     // Update difficulty settings
            break;
        }

        case AICommandType::CMD_UPDATE_DIFFICULTY:
        {
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_DEBUG, L"Processing difficulty update command");
#endif

            UpdateDifficultyRecommendations();                     // Recalculate difficulty recommendations
            break;
        }

        case AICommandType::CMD_SAVE_AI_MODEL:
        {
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"Processing AI model save command");
#endif

            std::string filename = command.commandData.empty() ? GetDefaultModelFilename() : command.commandData;
            if (!SaveModelToDisk(filename)) {
                debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"Failed to save AI model during command processing");
            }
            break;
        }

        case AICommandType::CMD_LOAD_AI_MODEL:
        {
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"Processing AI model load command");
#endif

            std::string filename = command.commandData.empty() ? GetDefaultModelFilename() : command.commandData;
            if (!LoadModelFromDisk(filename)) {
                debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"Failed to load AI model during command processing");
            }
            break;
        }

        case AICommandType::CMD_CLEAR_OUTDATED_DATA:
        {
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_DEBUG, L"Processing outdated data cleanup command");
#endif

            ClearOutdatedData();                                    // Remove old analysis data
            break;
        }

        case AICommandType::CMD_GENERATE_ENEMY_STRATEGY:
        {
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_DEBUG, L"Processing enemy strategy generation command");
#endif

            GenerateEnemyStrategy();                                // Generate new enemy strategies
            break;
        }

        case AICommandType::CMD_ANALYZE_INPUT_PATTERNS:
        {
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_DEBUG, L"Processing input pattern analysis for player %u", command.playerID);
#endif

            if (command.playerID == 0) {
                // Analyze all active players
                std::vector<int> activePlayerIDs = gamePlayer.GetActivePlayerIDs();
                for (int playerID : activePlayerIDs) {
                    AnalyzePlayerInput(static_cast<uint32_t>(playerID));
                }
            }
            else {
                // Analyze specific player
                AnalyzePlayerInput(command.playerID);
            }
            break;
        }

        case AICommandType::CMD_PREDICT_PLAYER_ACTION:
        {
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_DEBUG, L"Processing player action prediction for player %u", command.playerID);
#endif

            // Predict next player action using historical patterns
            Vector2 predictedAction = PredictPlayerNextAction(command.playerID);

            // Store prediction results in current analysis data
            auto playerIt = m_playerAnalysisData.find(command.playerID);
            if (playerIt != m_playerAnalysisData.end()) {
                // Update player analysis with prediction data
                PlayerAnalysisData& playerData = playerIt->second;
                // Prediction results could be stored in a future enhancement
            }
            break;
        }

        case AICommandType::CMD_EMERGENCY_SHUTDOWN:
        {
            debug.logDiagLevelMessage(LogLevel::LOG_CRITICAL, L"Processing emergency shutdown command");

            // Set shutdown flag and force immediate cleanup
            m_shouldShutdown.store(true);                           // Signal shutdown

            // Save critical data before shutdown
            if (m_currentModelSize.load() > 0) {
                SaveModelToDisk(GetDefaultModelFilename());         // Emergency model save
            }
            break;
        }

        default:
        {
            debug.logDiagMessage(LogLevel::LOG_WARNING,
                L"Unknown AI command type: 0x%08X - ignoring command", static_cast<uint32_t>(command.commandType));
            break;
        }
        }

        // Update command processing statistics
        m_commandsProcessed.fetch_add(1);                               // Increment processed command counter

        // Record processing time for performance monitoring
        auto processingEndTime = std::chrono::steady_clock::now();
        auto processingDuration = std::chrono::duration_cast<std::chrono::milliseconds>(
            processingEndTime - processingStartTime);

        // Store timing data for performance analysis
        {
            ThreadLockHelper timingLock(threadManager, "gamingai_timing", 100, true); // Silent timing lock
            if (timingLock.IsLocked()) {
                m_analysisTimings.push_back(processingDuration);       // Store processing time

                // Maintain reasonable timing history size
                if (m_analysisTimings.size() > 1000) {
                    m_analysisTimings.erase(m_analysisTimings.begin(), m_analysisTimings.begin() + 200);
                }
            }
        }

#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_DEBUG,
            L"AI command processed successfully - Duration: %lld ms, Total processed: %zu",
            processingDuration.count(), m_commandsProcessed.load());
#endif
    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_TERMINATION,
            L"Exception processing AI command 0x%08X: %S", static_cast<uint32_t>(command.commandType), e.what());
    }
}

//==============================================================================
// Analysis Result Methods Implementation
//==============================================================================

// Return comprehensive AI analysis results (thread-safe)
AIAnalysisResult GamingAI::ReturnAIAnalysis() {
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
    debug.logLevelMessage(LogLevel::LOG_INFO, L"GamingAI::ReturnAIAnalysis() called - retrieving current analysis results");
#endif

    // Check if system is initialized
    if (!m_isInitialized.load()) {
        debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"Cannot return analysis - GamingAI system not initialized");

        // Return empty result with error indication
        AIAnalysisResult emptyResult;
        emptyResult.isAnalysisValid = false;
        emptyResult.analysisNotes = "AI system not initialized";
        return emptyResult;
    }

    // Use ThreadLockHelper for thread-safe analysis data access with extended timeout
    ThreadLockHelper analysisLock(threadManager, "gamingai_analysis_result", 5000);
    if (!analysisLock.IsLocked()) {
        debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"Failed to acquire analysis lock - returning last known results");

        // Return last known analysis with warning
        AIAnalysisResult warningResult = m_currentAnalysisResult;
        warningResult.analysisNotes += " [WARNING: Lock timeout - data may be stale]";
        return warningResult;
    }

    try {
        // Create comprehensive analysis result structure
        AIAnalysisResult analysisResult;

        // Set basic result metadata
        analysisResult.isAnalysisValid = true;                         // Mark as valid analysis
        analysisResult.analysisTimestamp = std::chrono::steady_clock::now(); // Set current timestamp
        analysisResult.analysisVersion = m_currentAnalysisResult.analysisVersion + 1; // Increment version

        // Get current active players for analysis
        std::vector<int> activePlayerIDs = gamePlayer.GetActivePlayerIDs();
        analysisResult.analyzedPlayerCount = static_cast<uint32_t>(activePlayerIDs.size());

#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_DEBUG,
            L"Preparing analysis results for %u active players", analysisResult.analyzedPlayerCount);
#endif

        // Clear and reserve space for player analysis data
        analysisResult.playerAnalysis.clear();
        analysisResult.playerAnalysis.reserve(activePlayerIDs.size());

        // Compile analysis data for each active player
        float totalSkillLevel = 0.0f;                                  // For calculating average skill
        uint32_t validPlayerCount = 0;                                 // Count of players with valid data

        for (int playerID : activePlayerIDs) {
            auto playerIt = m_playerAnalysisData.find(static_cast<uint32_t>(playerID));
            if (playerIt != m_playerAnalysisData.end()) {
                const PlayerAnalysisData& playerData = playerIt->second;

                // Validate player data quality before including in results
                if (ValidateAnalysisData(playerData)) {
                    // Copy player analysis data to result
                    analysisResult.playerAnalysis.push_back(playerData);

                    // Accumulate skill levels for average calculation
                    totalSkillLevel += static_cast<float>(playerData.skillLevel);
                    validPlayerCount++;

#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
                    debug.logDebugMessage(LogLevel::LOG_DEBUG,
                        L"Added player %u analysis - Skill: %u, Sessions: %u",
                        playerData.playerID, playerData.skillLevel, playerData.sessionsAnalyzed);
#endif
                }
                else {
                    debug.logDiagMessage(LogLevel::LOG_WARNING,
                        L"Player %u analysis data failed validation - excluding from results",
                        static_cast<uint32_t>(playerID));
                }
            }
        }

        // Calculate overall difficulty recommendation based on player skill levels
        if (validPlayerCount > 0) {
            float averageSkillLevel = totalSkillLevel / static_cast<float>(validPlayerCount);

            // Use MathPrecalculation for smooth difficulty curve calculation
            float normalizedSkill = averageSkillLevel / 100.0f;         // Normalize to [0, 1] range

            // Apply smooth step interpolation for difficulty curve
            analysisResult.overallDifficultyRecommendation = FAST_MATH.FastSmoothStep(0.1f, 0.9f, normalizedSkill);

#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_DEBUG,
                L"Calculated difficulty recommendation: %.3f (based on average skill: %.1f)",
                analysisResult.overallDifficultyRecommendation, averageSkillLevel);
#endif
        }
        else {
            // Default difficulty if no valid player data
            analysisResult.overallDifficultyRecommendation = 0.5f;      // Medium difficulty default

            debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"No valid player data - using default difficulty");
        }

        // Copy current enemy strategy recommendations as one synchronized
        // snapshot; the worker may publish a new strategy concurrently.
        {
            std::lock_guard<std::mutex> lock(m_strategyMutex);
            analysisResult.recommendedStrategy = m_currentStrategy;
        }

        // Generate comprehensive analysis notes
        std::ostringstream notesStream;
        notesStream << "Analysis based on " << validPlayerCount << " players. ";
        notesStream << "Total analysis operations: " << m_totalAnalysisCount.load() << ". ";

        // Add performance metrics to notes
        if (!m_analysisTimings.empty()) {
            // Calculate average analysis time using MathPrecalculation
            float totalTime = 0.0f;
            for (const auto& timing : m_analysisTimings) {
                totalTime += static_cast<float>(timing.count());
            }
            float averageTime = totalTime / static_cast<float>(m_analysisTimings.size());

            notesStream << "Average analysis time: " << std::fixed << std::setprecision(2) << averageTime << "ms. ";
        }

        // Add monitoring status to notes
        if (m_isMonitoring.load()) {
            auto monitorDuration = std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::steady_clock::now() - m_sessionStartTime);
            notesStream << "Currently monitoring (Session duration: " << monitorDuration.count() << "s). ";
        }

        // Add model size information
        size_t currentModelSize = m_currentModelSize.load();
        notesStream << "AI model size: " << (currentModelSize / 1024) << "KB";
        if (currentModelSize > m_configuration.maxModelSizeBytes * 0.8f) {
            notesStream << " [WARNING: Approaching size limit]";
        }

        analysisResult.analysisNotes = notesStream.str();

        // Update stored analysis result for future reference
        m_currentAnalysisResult = analysisResult;

        // Mark analysis as ready for external consumption
        m_analysisReady.store(true);

        // Increment total analysis count for statistics
        m_totalAnalysisCount.fetch_add(1);

#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_INFO,
            L"Analysis results compiled successfully - Players: %u, Difficulty: %.3f, Valid: %s",
            analysisResult.analyzedPlayerCount, analysisResult.overallDifficultyRecommendation,
            analysisResult.isAnalysisValid ? L"Yes" : L"No");
#endif

        return analysisResult;                                          // Return complete analysis result

    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_TERMINATION, L"Exception generating analysis results: %S", e.what());

        // Return error result on exception
        AIAnalysisResult errorResult;
        errorResult.isAnalysisValid = false;
        errorResult.analysisNotes = "Exception occurred during analysis generation";
        errorResult.analysisTimestamp = std::chrono::steady_clock::now();
        return errorResult;
    }
}

// Force immediate analysis update
bool GamingAI::ForceAnalysisUpdate() {
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
    debug.logLevelMessage(LogLevel::LOG_INFO, L"GamingAI::ForceAnalysisUpdate() called - forcing immediate analysis");
#endif

    // Check if system is initialized
    if (!m_isInitialized.load()) {
        debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"Cannot force analysis update - system not initialized");
        return false;                                                   // System not initialized
    }

    try {
        // Inject high-priority analysis commands for immediate processing
        bool allCommandsInjected = true;

        // Force player movement analysis
        if (!InjectAICommand(AICommandType::CMD_ANALYZE_PLAYER_MOVEMENT, AICommandPriority::PRIORITY_HIGH)) {
            allCommandsInjected = false;
            debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"Failed to inject movement analysis command");
        }

        // Force player combat analysis
        if (!InjectAICommand(AICommandType::CMD_ANALYZE_PLAYER_COMBAT, AICommandPriority::PRIORITY_HIGH)) {
            allCommandsInjected = false;
            debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"Failed to inject combat analysis command");
        }

        // Force input pattern analysis
        if (!InjectAICommand(AICommandType::CMD_ANALYZE_INPUT_PATTERNS, AICommandPriority::PRIORITY_HIGH)) {
            allCommandsInjected = false;
            debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"Failed to inject input analysis command");
        }

        // Force strategy generation
        if (!InjectAICommand(AICommandType::CMD_GENERATE_ENEMY_STRATEGY, AICommandPriority::PRIORITY_HIGH)) {
            allCommandsInjected = false;
            debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"Failed to inject strategy generation command");
        }

        // Force difficulty update
        if (!InjectAICommand(AICommandType::CMD_UPDATE_DIFFICULTY, AICommandPriority::PRIORITY_HIGH)) {
            allCommandsInjected = false;
            debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"Failed to inject difficulty update command");
        }

        // Wake up AI thread to process commands immediately
        {
            ThreadLockHelper notifyLock(threadManager, "gamingai_force_notify", 1000);
            if (notifyLock.IsLocked()) {
                m_commandAvailableCV.notify_all();                     // Wake up AI processing thread

#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
                debug.logLevelMessage(LogLevel::LOG_DEBUG, L"AI thread notified for immediate analysis processing");
#endif
            }
        }

        // Wait briefly for processing to begin (non-blocking check)
        std::this_thread::sleep_for(std::chrono::milliseconds(50));    // Brief wait for processing start

#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_INFO,
            L"Force analysis update completed - Commands injected: %s, Queue size: %zu",
            allCommandsInjected ? L"Success" : L"Partial", GetCommandQueueSize());
#endif

        return allCommandsInjected;                                     // Return success status
    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_TERMINATION, L"Exception forcing analysis update: %S", e.what());
        return false;                                                   // Failed to force update
    }
}

//==============================================================================
// Analysis Data Validation and Quality Assurance Methods
//==============================================================================

// Validate player analysis data quality before including in results
bool GamingAI::ValidateAnalysisData(const PlayerAnalysisData& data) const {
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
    debug.logDebugMessage(LogLevel::LOG_DEBUG, L"Validating analysis data for player %u", data.playerID);
#endif

    try {
        // Check basic data validity flags
        if (!data.isDataValid) {
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_DEBUG, L"Player %u data marked as invalid", data.playerID);
#endif
            return false;                                               // Data marked as invalid
        }

        // Validate player ID range
        if (data.playerID >= 100) {                                     // Reasonable player ID limit
            debug.logDiagMessage(LogLevel::LOG_WARNING, L"Player ID %u exceeds reasonable range", data.playerID);
            return false;                                               // Invalid player ID
        }

        // Validate skill level range
        if (data.skillLevel > 100) {
            debug.logDiagMessage(LogLevel::LOG_WARNING, L"Player %u skill level %u exceeds maximum",
                data.playerID, data.skillLevel);
            return false;                                               // Invalid skill level
        }

        // Validate adaptability factor range
        if (data.adaptabilityFactor < 0.0f || data.adaptabilityFactor > 1.0f) {
            debug.logDiagMessage(LogLevel::LOG_WARNING, L"Player %u adaptability factor %.3f out of range",
                data.playerID, data.adaptabilityFactor);
            return false;                                               // Invalid adaptability factor
        }

        // Validate movement data
        if (data.movementData.movementPredictability < 0.0f || data.movementData.movementPredictability > 1.0f) {
            debug.logDiagMessage(LogLevel::LOG_WARNING, L"Player %u movement predictability %.3f out of range",
                data.playerID, data.movementData.movementPredictability);
            return false;                                               // Invalid movement predictability
        }

        // Validate reaction time (should be reasonable for human players)
        if (data.movementData.reactionTime < 50.0f || data.movementData.reactionTime > 5000.0f) {
            debug.logDiagMessage(LogLevel::LOG_WARNING, L"Player %u reaction time %.1fms unrealistic",
                data.playerID, data.movementData.reactionTime);
            return false;                                               // Unrealistic reaction time
        }

        // Validate combat data
        if (data.combatData.accuracyPercentage < 0.0f || data.combatData.accuracyPercentage > 1.0f) {
            debug.logDiagMessage(LogLevel::LOG_WARNING, L"Player %u accuracy %.3f out of range",
                data.playerID, data.combatData.accuracyPercentage);
            return false;                                               // Invalid accuracy percentage
        }

        // Validate that player has sufficient data for meaningful analysis
        if (data.sessionsAnalyzed == 0) {
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_DEBUG, L"Player %u has no analyzed sessions", data.playerID);
#endif
            return false;                                               // No session data available
        }

        // Check data freshness (analysis should be recent)
        auto currentTime = std::chrono::system_clock::now();
        auto dataAge = std::chrono::duration_cast<std::chrono::hours>(currentTime - data.lastAnalysisTime);

        if (dataAge.count() > 72) {                                     // Data older than 72 hours
            debug.logDiagMessage(LogLevel::LOG_WARNING, L"Player %u analysis data is %lld hours old",
                data.playerID, dataAge.count());
            return false;                                               // Data too old
        }

        // Validate movement sample count
        if (data.movementData.totalMovementSamples < 10) {              // Minimum samples for valid analysis
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_DEBUG, L"Player %u has insufficient movement samples: %u",
                data.playerID, data.movementData.totalMovementSamples);
#endif
            return false;                                               // Insufficient movement data
        }

#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_DEBUG, L"Player %u analysis data validation passed", data.playerID);
#endif

        return true;                                                    // All validation checks passed
    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_TERMINATION, L"Exception validating player %u data: %S",
            data.playerID, e.what());
        return false;                                                   // Failed validation due to exception
    }
}

//==============================================================================
// Performance Monitoring Methods for Analysis
//==============================================================================

// Get average analysis processing time
std::chrono::milliseconds GamingAI::GetAverageAnalysisTime() const {
    // Use ThreadLockHelper for thread-safe access to timing data
    ThreadLockHelper timingLock(threadManager, "gamingai_avg_timing", 1000, true); // Silent with timeout
    if (!timingLock.IsLocked()) {
        debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"Failed to acquire timing lock - returning zero");
        return std::chrono::milliseconds(0);                           // Cannot access timing data
    }

    try {
        if (m_analysisTimings.empty()) {
            return std::chrono::milliseconds(0);                       // No timing data available
        }

        // Calculate average using MathPrecalculation for precision
        uint64_t totalTime = 0;
        for (const auto& timing : m_analysisTimings) {
            totalTime += static_cast<uint64_t>(timing.count());
        }

        uint64_t averageTime = totalTime / m_analysisTimings.size();

#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_DEBUG,
            L"Average analysis time calculated: %llu ms (from %zu samples)",
            averageTime, m_analysisTimings.size());
#endif

        return std::chrono::milliseconds(averageTime);
    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_ERROR, L"Exception calculating average analysis time: %S", e.what());
        return std::chrono::milliseconds(0);                           // Return zero on error
    }
}

// Get AI thread performance metrics
bool GamingAI::GetThreadPerformanceMetrics(float& cpuUsage, uint64_t& memoryUsage) const {
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
    debug.logLevelMessage(LogLevel::LOG_DEBUG, L"Retrieving AI thread performance metrics");
#endif

    try {
        // Initialize output parameters
        cpuUsage = 0.0f;
        memoryUsage = 0;

        // Check if AI thread exists and is running
        if (!threadManager.DoesThreadExist(THREAD_AI_PROCESSING)) {
            debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"AI thread does not exist - cannot get performance metrics");
            return false;                                               // Thread doesn't exist
        }

        // Get current model size as memory usage approximation
        memoryUsage = m_currentModelSize.load();

        // Add estimated memory usage for analysis structures
        memoryUsage += m_playerAnalysisData.size() * sizeof(PlayerAnalysisData);
        memoryUsage += m_sessionPlayerPositions.size() * sizeof(Vector2);
        memoryUsage += m_sessionInputEvents.size() * sizeof(uint32_t);
        memoryUsage += m_analysisTimings.size() * sizeof(std::chrono::milliseconds);

        // Estimate CPU usage based on recent processing activity
        auto currentTime = std::chrono::steady_clock::now();
        auto timeSinceLastAnalysis = std::chrono::duration_cast<std::chrono::seconds>(
            currentTime - m_lastAnalysisTime);

        // Calculate CPU usage estimate based on analysis frequency and timing
        if (timeSinceLastAnalysis.count() < m_configuration.analysisIntervalSeconds * 2) {
            // Recent activity detected
            if (!m_analysisTimings.empty()) {
                // Estimate CPU usage based on average analysis time vs interval
                uint64_t avgAnalysisMs = static_cast<uint64_t>(GetAverageAnalysisTime().count());
                uint64_t intervalMs = static_cast<uint64_t>(m_configuration.analysisIntervalSeconds) * 1000;

                cpuUsage = static_cast<float>(avgAnalysisMs) / static_cast<float>(intervalMs);
                cpuUsage = std::min(cpuUsage, 1.0f);                   // Cap at 100%
            }
            else {
                cpuUsage = 0.1f;                                        // Minimal usage estimate
            }
        }
        else {
            cpuUsage = 0.05f;                                           // Low usage when inactive
        }

#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_DEBUG,
            L"Performance metrics - CPU: %.1f%%, Memory: %llu bytes",
            cpuUsage * 100.0f, memoryUsage);
#endif

        return true;                                                    // Successfully retrieved metrics
    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_TERMINATION, L"Exception getting performance metrics: %S", e.what());

        // Reset output parameters on error
        cpuUsage = 0.0f;
        memoryUsage = 0;
        return false;                                                   // Failed to get metrics
    }
}

//==============================================================================
// Configuration Management Methods Implementation
//==============================================================================

// Update AI configuration settings
bool GamingAI::UpdateConfiguration(const AIModelConfiguration& config) {
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
    debug.logLevelMessage(LogLevel::LOG_INFO, L"GamingAI::UpdateConfiguration() called - updating AI configuration settings");
#endif

    // Check if system is initialized
    if (!m_isInitialized.load()) {
        debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"Cannot update configuration - GamingAI system not initialized");
        return false;                                                   // System not initialized
    }

    // Use ThreadLockHelper for thread-safe configuration update
    ThreadLockHelper configLock(threadManager, "gamingai_config_update", 3000);
    if (!configLock.IsLocked()) {
        debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"Failed to acquire configuration lock - update rejected");
        return false;                                                   // Failed to acquire lock
    }

    try {
        // Store current configuration for rollback if needed
        AIModelConfiguration previousConfig = m_configuration;

        // Validate new configuration parameters before applying
        AIModelConfiguration validatedConfig = config;                 // Copy for validation

        // Validate maximum model size (minimum 1MB, maximum 2GB)
        if (validatedConfig.maxModelSizeBytes < 1024 * 1024) {
            debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"Model size too small, adjusting to minimum 1MB");
            validatedConfig.maxModelSizeBytes = 1024 * 1024;           // Set minimum 1MB
        }
        else if (validatedConfig.maxModelSizeBytes > 2ULL * 1024 * 1024 * 1024) {
            debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"Model size too large, adjusting to maximum 2GB");
            validatedConfig.maxModelSizeBytes = 2ULL * 1024 * 1024 * 1024; // Set maximum 2GB
        }

        // Validate analysis interval (minimum 5 seconds, maximum 300 seconds)
        if (validatedConfig.analysisIntervalSeconds < 5) {
            debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"Analysis interval too short, adjusting to minimum 5 seconds");
            validatedConfig.analysisIntervalSeconds = 5;               // Set minimum 5 seconds
        }
        else if (validatedConfig.analysisIntervalSeconds > 300) {
            debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"Analysis interval too long, adjusting to maximum 300 seconds");
            validatedConfig.analysisIntervalSeconds = 300;             // Set maximum 5 minutes
        }

        // Validate data retention period (minimum 1 day, maximum 365 days)
        if (validatedConfig.dataRetentionDays < 1.0f) {
            debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"Data retention too short, adjusting to minimum 1 day");
            validatedConfig.dataRetentionDays = 1.0f;                  // Set minimum 1 day
        }
        else if (validatedConfig.dataRetentionDays > 21.0f) {
            debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"Data retention too long, adjusting to maximum 365 days");
            validatedConfig.dataRetentionDays = 21.0f;                // Set maximum 21 days
        }

        // Validate learning rate (must be between 0.01 and 1.0)
        if (validatedConfig.learningRate < 0.01f) {
            debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"Learning rate too low, adjusting to minimum 0.01");
            validatedConfig.learningRate = 0.01f;                      // Set minimum learning rate
        }
        else if (validatedConfig.learningRate > 1.0f) {
            debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"Learning rate too high, adjusting to maximum 1.0");
            validatedConfig.learningRate = 1.0f;                       // Set maximum learning rate
        }

        // Validate max player history entries (minimum 100, maximum 10000)
        if (validatedConfig.maxPlayerHistoryEntries < 100) {
            debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"Player history entries too few, adjusting to minimum 100");
            validatedConfig.maxPlayerHistoryEntries = 100;             // Set minimum entries
        }
        else if (validatedConfig.maxPlayerHistoryEntries > 10000) {
            debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"Player history entries too many, adjusting to maximum 10000");
            validatedConfig.maxPlayerHistoryEntries = 10000;           // Set maximum entries
        }

        // Check if current model size exceeds new limit
        size_t currentModelSize = m_currentModelSize.load();
        if (currentModelSize > validatedConfig.maxModelSizeBytes) {
            debug.logDiagMessage(LogLevel::LOG_WARNING,
                L"Current model size (%zu bytes) exceeds new limit (%zu bytes) - cleanup required",
                currentModelSize, validatedConfig.maxModelSizeBytes);

            // Inject command to clean outdated data to reduce model size
            InjectAICommand(AICommandType::CMD_CLEAR_OUTDATED_DATA, AICommandPriority::PRIORITY_HIGH);
        }

        // Apply validated configuration
        m_configuration = validatedConfig;

        // Log configuration changes for debugging
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_INFO,
            L"Configuration updated successfully:");
        debug.logDebugMessage(LogLevel::LOG_INFO,
            L"  Max model size: %zu bytes (%.1f MB)",
            m_configuration.maxModelSizeBytes,
            static_cast<float>(m_configuration.maxModelSizeBytes) / (1024.0f * 1024.0f));
        debug.logDebugMessage(LogLevel::LOG_INFO,
            L"  Analysis interval: %u seconds",
            m_configuration.analysisIntervalSeconds);
        debug.logDebugMessage(LogLevel::LOG_INFO,
            L"  Data retention: %.1f days",
            m_configuration.dataRetentionDays);
        debug.logDebugMessage(LogLevel::LOG_INFO,
            L"  Learning rate: %.3f",
            m_configuration.learningRate);
        debug.logDebugMessage(LogLevel::LOG_INFO,
            L"  Max history entries: %u",
            m_configuration.maxPlayerHistoryEntries);
        debug.logDebugMessage(LogLevel::LOG_INFO,
            L"  Advanced prediction: %s",
            m_configuration.enableAdvancedPrediction ? L"Enabled" : L"Disabled");
        debug.logDebugMessage(LogLevel::LOG_INFO,
            L"  Cross-session learning: %s",
            m_configuration.enableCrossSessionLearning ? L"Enabled" : L"Disabled");
        debug.logDebugMessage(LogLevel::LOG_INFO,
            L"  Real-time analysis: %s",
            m_configuration.enableRealTimeAnalysis ? L"Enabled" : L"Disabled");
#endif

        return true;                                                    // Configuration updated successfully
    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_TERMINATION, L"Exception updating configuration: %S", e.what());
        return false;                                                   // Failed to update configuration
    }
}

// Get current AI configuration
AIModelConfiguration GamingAI::GetConfiguration() const {
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
    debug.logLevelMessage(LogLevel::LOG_DEBUG, L"GamingAI::GetConfiguration() called - retrieving current configuration");
#endif

    // Use ThreadLockHelper for thread-safe configuration access
    ThreadLockHelper configLock(threadManager, "gamingai_config_get", 1000, true); // Silent with short timeout
    if (!configLock.IsLocked()) {
        debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"Failed to acquire configuration lock - returning default config");
        return AIModelConfiguration();                                  // Return default configuration
    }

    try {
        // Return copy of current configuration
        AIModelConfiguration currentConfig = m_configuration;

#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_DEBUG,
            L"Configuration retrieved - Model size: %zu bytes, Analysis interval: %u seconds",
            currentConfig.maxModelSizeBytes, currentConfig.analysisIntervalSeconds);
#endif

        return currentConfig;                                           // Return current configuration
    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_ERROR, L"Exception getting configuration: %S", e.what());
        return AIModelConfiguration();                                  // Return default on error
    }
}

// Set maximum AI model size
void GamingAI::SetMaxModelSize(size_t sizeInBytes) {
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
    debug.logDebugMessage(LogLevel::LOG_INFO, L"GamingAI::SetMaxModelSize() called - setting size to %zu bytes", sizeInBytes);
#endif

    // Use ThreadLockHelper for thread-safe model size update
    ThreadLockHelper configLock(threadManager, "gamingai_modelsize_set", 2000);
    if (!configLock.IsLocked()) {
        debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"Failed to acquire lock for model size update");
        return;                                                         // Failed to acquire lock
    }

    try {
        // Validate new model size
        size_t validatedSize = sizeInBytes;

        // Apply minimum and maximum limits
        const size_t MIN_MODEL_SIZE = 1024 * 1024;                     // 1MB minimum
        const size_t MAX_MODEL_SIZE = 2ULL * 1024 * 1024 * 1024;       // 2GB maximum

        if (validatedSize < MIN_MODEL_SIZE) {
            debug.logDiagMessage(LogLevel::LOG_WARNING,
                L"Model size %zu too small, adjusting to minimum %zu bytes",
                validatedSize, MIN_MODEL_SIZE);
            validatedSize = MIN_MODEL_SIZE;                             // Set to minimum
        }
        else if (validatedSize > MAX_MODEL_SIZE) {
            debug.logDiagMessage(LogLevel::LOG_WARNING,
                L"Model size %zu too large, adjusting to maximum %zu bytes",
                validatedSize, MAX_MODEL_SIZE);
            validatedSize = MAX_MODEL_SIZE;                             // Set to maximum
        }

        // Check if current model exceeds new size limit
        size_t currentModelSize = m_currentModelSize.load();
        if (currentModelSize > validatedSize) {
            debug.logDiagMessage(LogLevel::LOG_WARNING,
                L"Current model size (%zu) exceeds new limit (%zu) - triggering cleanup",
                currentModelSize, validatedSize);

            // Inject cleanup command to reduce model size
            InjectAICommand(AICommandType::CMD_CLEAR_OUTDATED_DATA, AICommandPriority::PRIORITY_HIGH);
        }

        // Update configuration with new model size
        m_configuration.maxModelSizeBytes = validatedSize;

#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_INFO,
            L"Max model size updated to %zu bytes (%.2f MB)",
            validatedSize, static_cast<float>(validatedSize) / (1024.0f * 1024.0f));
#endif
    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_TERMINATION, L"Exception setting max model size: %S", e.what());
    }
}

// Set analysis interval
void GamingAI::SetAnalysisInterval(uint32_t seconds) {
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
    debug.logDebugMessage(LogLevel::LOG_INFO, L"GamingAI::SetAnalysisInterval() called - setting interval to %u seconds", seconds);
#endif

    // Use ThreadLockHelper for thread-safe interval update
    ThreadLockHelper configLock(threadManager, "gamingai_interval_set", 2000);
    if (!configLock.IsLocked()) {
        debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"Failed to acquire lock for analysis interval update");
        return;                                                         // Failed to acquire lock
    }

    try {
        // Validate new analysis interval
        uint32_t validatedInterval = seconds;

        // Apply minimum and maximum limits
        const uint32_t MIN_INTERVAL = 5;                               // 5 seconds minimum
        const uint32_t MAX_INTERVAL = 300;                             // 5 minutes maximum

        if (validatedInterval < MIN_INTERVAL) {
            debug.logDiagMessage(LogLevel::LOG_WARNING,
                L"Analysis interval %u too short, adjusting to minimum %u seconds",
                validatedInterval, MIN_INTERVAL);
            validatedInterval = MIN_INTERVAL;                           // Set to minimum
        }
        else if (validatedInterval > MAX_INTERVAL) {
            debug.logDiagMessage(LogLevel::LOG_WARNING,
                L"Analysis interval %u too long, adjusting to maximum %u seconds",
                validatedInterval, MAX_INTERVAL);
            validatedInterval = MAX_INTERVAL;                           // Set to maximum
        }

        // Update configuration with new analysis interval
        uint32_t previousInterval = m_configuration.analysisIntervalSeconds;
        m_configuration.analysisIntervalSeconds = validatedInterval;

#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_INFO,
            L"Analysis interval updated from %u to %u seconds",
            previousInterval, validatedInterval);
#endif

        // If interval was shortened significantly, trigger immediate analysis
        if (validatedInterval < previousInterval / 2) {
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_DEBUG, L"Interval shortened significantly - triggering immediate analysis");
#endif

            // Inject analysis command to adapt to new timing
            InjectAICommand(AICommandType::CMD_ANALYZE_PLAYER_MOVEMENT, AICommandPriority::PRIORITY_NORMAL);
        }
    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_TERMINATION, L"Exception setting analysis interval: %S", e.what());
    }
}

//==============================================================================
// Advanced Configuration Management Methods
//==============================================================================

// Update specific configuration parameter by name (for external config systems)
bool GamingAI::UpdateConfigurationParameter(const std::string& parameterName, const std::string& parameterValue) {
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
    debug.logDebugMessage(LogLevel::LOG_INFO,
        L"GamingAI::UpdateConfigurationParameter() called - Parameter: %S, Value: %S",
        parameterName.c_str(), parameterValue.c_str());
#endif

    // Check if system is initialized
    if (!m_isInitialized.load()) {
        debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"Cannot update parameter - system not initialized");
        return false;                                                   // System not initialized
    }

    // Use ThreadLockHelper for thread-safe parameter update
    ThreadLockHelper configLock(threadManager, "gamingai_param_update", 2000);
    if (!configLock.IsLocked()) {
        debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"Failed to acquire lock for parameter update");
        return false;                                                   // Failed to acquire lock
    }

    try {
        // Process parameter updates based on parameter name
        if (parameterName == "maxModelSizeBytes") {
            size_t newSize = std::stoull(parameterValue);
            SetMaxModelSize(newSize);
            return true;
        }
        else if (parameterName == "analysisIntervalSeconds") {
            uint32_t newInterval = static_cast<uint32_t>(std::stoul(parameterValue));
            SetAnalysisInterval(newInterval);
            return true;
        }
        else if (parameterName == "dataRetentionDays") {
            float newRetention = std::stof(parameterValue);
            if (newRetention >= 1.0f && newRetention <= 21.0f) {
                m_configuration.dataRetentionDays = newRetention;
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
                debug.logDebugMessage(LogLevel::LOG_INFO, L"Data retention updated to %.1f days", newRetention);
#endif
                return true;
            }
        }
        else if (parameterName == "learningRate") {
            float newRate = std::stof(parameterValue);
            if (newRate >= 0.01f && newRate <= 1.0f) {
                m_configuration.learningRate = newRate;
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
                debug.logDebugMessage(LogLevel::LOG_INFO, L"Learning rate updated to %.3f", newRate);
#endif
                return true;
            }
        }
        else if (parameterName == "maxPlayerHistoryEntries") {
            uint32_t newEntries = static_cast<uint32_t>(std::stoul(parameterValue));
            if (newEntries >= 100 && newEntries <= 10000) {
                m_configuration.maxPlayerHistoryEntries = newEntries;
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
                debug.logDebugMessage(LogLevel::LOG_INFO, L"Max player history entries updated to %u", newEntries);
#endif
                return true;
            }
        }
        else if (parameterName == "enableAdvancedPrediction") {
            bool newValue = (parameterValue == "true" || parameterValue == "1");
            m_configuration.enableAdvancedPrediction = newValue;
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_INFO, L"Advanced prediction %s", newValue ? L"enabled" : L"disabled");
#endif
            return true;
        }
        else if (parameterName == "enableCrossSessionLearning") {
            bool newValue = (parameterValue == "true" || parameterValue == "1");
            m_configuration.enableCrossSessionLearning = newValue;
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_INFO, L"Cross-session learning %s", newValue ? L"enabled" : L"disabled");
#endif
            return true;
        }
        else if (parameterName == "enableRealTimeAnalysis") {
            bool newValue = (parameterValue == "true" || parameterValue == "1");
            m_configuration.enableRealTimeAnalysis = newValue;
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_INFO, L"Real-time analysis %s", newValue ? L"enabled" : L"disabled");
#endif
            return true;
        }
        else {
            debug.logDiagMessage(LogLevel::LOG_WARNING, L"Unknown configuration parameter: %S", parameterName.c_str());
            return false;                                               // Unknown parameter
        }

        debug.logDiagMessage(LogLevel::LOG_WARNING,
            L"Parameter %S value %S out of valid range",
            parameterName.c_str(), parameterValue.c_str());
        return false;                                                   // Parameter value out of range
    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_TERMINATION,
            L"Exception updating parameter %S: %S", parameterName.c_str(), e.what());
        return false;                                                   // Failed to update parameter
    }
}

// Export current configuration to string format (for saving to config files)
std::string GamingAI::ExportConfiguration() const {
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
    debug.logLevelMessage(LogLevel::LOG_DEBUG, L"GamingAI::ExportConfiguration() called - exporting current configuration");
#endif

    // Use ThreadLockHelper for thread-safe configuration export
    ThreadLockHelper configLock(threadManager, "gamingai_config_export", 1000, true); // Silent with timeout
    if (!configLock.IsLocked()) {
        debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"Failed to acquire lock for config export - using cached data");
    }

    try {
        // Create configuration string in key=value format
        std::ostringstream configStream;

        configStream << "# GamingAI Configuration Export\n";
        configStream << "# Generated: " << std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()).count() << "\n\n";

        configStream << "maxModelSizeBytes=" << m_configuration.maxModelSizeBytes << "\n";
        configStream << "analysisIntervalSeconds=" << m_configuration.analysisIntervalSeconds << "\n";
        configStream << "dataRetentionDays=" << std::fixed << std::setprecision(1) << m_configuration.dataRetentionDays << "\n";
        configStream << "learningRate=" << std::fixed << std::setprecision(3) << m_configuration.learningRate << "\n";
        configStream << "maxPlayerHistoryEntries=" << m_configuration.maxPlayerHistoryEntries << "\n";
        configStream << "enableAdvancedPrediction=" << (m_configuration.enableAdvancedPrediction ? "true" : "false") << "\n";
        configStream << "enableCrossSessionLearning=" << (m_configuration.enableCrossSessionLearning ? "true" : "false") << "\n";
        configStream << "enableRealTimeAnalysis=" << (m_configuration.enableRealTimeAnalysis ? "true" : "false") << "\n";

        std::string configString = configStream.str();

#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_DEBUG, L"Configuration exported - %zu characters", configString.length());
#endif

        return configString;                                            // Return configuration string
    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_ERROR, L"Exception exporting configuration: %S", e.what());
        return "";                                                      // Return empty string on error
    }
}

// Import configuration from string format (for loading from config files)
bool GamingAI::ImportConfiguration(const std::string& configString) {
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
    debug.logDebugMessage(LogLevel::LOG_INFO,
        L"GamingAI::ImportConfiguration() called - importing configuration (%zu characters)",
        configString.length());
#endif

    try {
        // Parse configuration string line by line
        std::istringstream configStream(configString);
        std::string line;
        int parametersUpdated = 0;

        while (std::getline(configStream, line)) {
            // Skip empty lines and comments
            if (line.empty() || line[0] == '#') {
                continue;
            }

            // Find parameter=value separator
            size_t equalPos = line.find('=');
            if (equalPos == std::string::npos) {
                continue;                                               // Skip malformed lines
            }

            // Extract parameter name and value
            std::string paramName = line.substr(0, equalPos);
            std::string paramValue = line.substr(equalPos + 1);

            // Remove whitespace
            paramName.erase(0, paramName.find_first_not_of(" \t"));
            paramName.erase(paramName.find_last_not_of(" \t") + 1);
            paramValue.erase(0, paramValue.find_first_not_of(" \t"));
            paramValue.erase(paramValue.find_last_not_of(" \t") + 1);

            // Update parameter if valid
            if (UpdateConfigurationParameter(paramName, paramValue)) {
                parametersUpdated++;
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
                debug.logDebugMessage(LogLevel::LOG_DEBUG,
                    L"Updated parameter: %S = %S", paramName.c_str(), paramValue.c_str());
#endif
            }
            else {
                debug.logDiagMessage(LogLevel::LOG_WARNING,
                    L"Failed to update parameter: %S = %S", paramName.c_str(), paramValue.c_str());
            }
        }

#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_INFO,
            L"Configuration import completed - %d parameters updated", parametersUpdated);
#endif

        return parametersUpdated > 0;                                   // Return success if any parameters updated
    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_TERMINATION, L"Exception importing configuration: %S", e.what());
        return false;                                                   // Failed to import configuration
    }
}

//==============================================================================
// Model Persistence Methods Implementation
//==============================================================================

// Save current AI model to disk
bool GamingAI::SaveAIModel(const std::string& filename) {
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
    debug.logDebugMessage(LogLevel::LOG_INFO, L"GamingAI::SaveAIModel() called - saving model to: %S", filename.c_str());
#endif

    // Check if system is initialized
    if (!m_isInitialized.load()) {
        debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"Cannot save AI model - system not initialized");
        return false;                                                   // System not initialized
    }

    // Use specified filename or default
    std::string saveFilename = filename.empty() ? GetDefaultModelFilename() : filename;

    // Use ThreadLockHelper for thread-safe model saving
    ThreadLockHelper modelLock(threadManager, "gamingai_model_save", 10000); // Extended timeout for save operations
    if (!modelLock.IsLocked()) {
        debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"Failed to acquire model lock for saving - operation aborted");
        return false;                                                   // Failed to acquire lock
    }

    try {
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_INFO, L"Starting AI model save operation to: %S", saveFilename.c_str());
#endif

        // Save model using platform-appropriate method
        bool saveResult = SaveModelToDisk(saveFilename);

        if (saveResult) {
            // Update stored filename for future operations
            m_modelFilename = saveFilename;

#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_INFO,
                L"AI model saved successfully - File: %S, Size: %zu bytes",
                saveFilename.c_str(), m_currentModelSize.load());
#endif
        }
        else {
            debug.logDiagMessage(LogLevel::LOG_ERROR, L"Failed to save AI model to: %S", saveFilename.c_str());
        }

        return saveResult;                                              // Return save operation result
    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_TERMINATION, L"Exception saving AI model: %S", e.what());
        return false;                                                   // Failed to save model
    }
}

// Load AI model from disk
bool GamingAI::LoadAIModel(const std::string& filename) {
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
    debug.logDebugMessage(LogLevel::LOG_INFO, L"GamingAI::LoadAIModel() called - loading model from: %S", filename.c_str());
#endif

    // Check if system is initialized
    if (!m_isInitialized.load()) {
        debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"Cannot load AI model - system not initialized");
        return false;                                                   // System not initialized
    }

    // Use specified filename or default
    std::string loadFilename = filename.empty() ? GetDefaultModelFilename() : filename;

    // Check if model file exists before attempting load
    if (!ModelFileExists(loadFilename)) {
        debug.logDiagMessage(LogLevel::LOG_ERROR, L"AI model file does not exist: %S", loadFilename.c_str());
        return false;                                                   // File doesn't exist
    }

    // Use ThreadLockHelper for thread-safe model loading
    ThreadLockHelper modelLock(threadManager, "gamingai_model_load", 10000); // Extended timeout for load operations
    if (!modelLock.IsLocked()) {
        debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"Failed to acquire model lock for loading - operation aborted");
        return false;                                                   // Failed to acquire lock
    }

    try {
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_INFO, L"Starting AI model load operation from: %S", loadFilename.c_str());
#endif

        // Load model using platform-appropriate method
        bool loadResult = LoadModelFromDisk(loadFilename);

        if (loadResult) {
            // Update stored filename for future operations
            m_modelFilename = loadFilename;

            // Validate loaded model data
            if (ValidateModelData()) {
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
                debug.logDebugMessage(LogLevel::LOG_INFO,
                    L"AI model loaded and validated successfully - File: %S, Size: %zu bytes",
                    loadFilename.c_str(), m_currentModelSize.load());
#endif
            }
            else {
                debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"Loaded AI model failed validation - using with caution");
            }
        }
        else {
            debug.logDiagMessage(LogLevel::LOG_ERROR, L"Failed to load AI model from: %S", loadFilename.c_str());
        }

        return loadResult;                                              // Return load operation result
    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_TERMINATION, L"Exception loading AI model: %S", e.what());
        return false;                                                   // Failed to load model
    }
}

// Check if AI model file exists
bool GamingAI::ModelFileExists(const std::string& filename) const {
    // Use specified filename or default
    std::string checkFilename = filename.empty() ? GetDefaultModelFilename() : filename;

    try {
        // Platform-specific file existence check
#if defined(PLATFORM_WINDOWS)
    // Windows file existence check
        DWORD fileAttributes = GetFileAttributesA(checkFilename.c_str());
        bool exists = (fileAttributes != INVALID_FILE_ATTRIBUTES &&
            !(fileAttributes & FILE_ATTRIBUTE_DIRECTORY));
#elif defined(PLATFORM_LINUX) || defined(PLATFORM_MACOS) || defined(PLATFORM_ANDROID) || defined(PLATFORM_IOS)
    // POSIX file existence check
        struct stat fileStat;
        bool exists = (stat(checkFilename.c_str(), &fileStat) == 0 && S_ISREG(fileStat.st_mode));
#else
    // Fallback using standard C++ method
        std::ifstream file(checkFilename);
        bool exists = file.good();
        file.close();
#endif

#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_DEBUG,
            L"Model file existence check - File: %S, Exists: %s",
            checkFilename.c_str(), exists ? L"Yes" : L"No");
#endif

        return exists;                                                  // Return file existence status
    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_ERROR, L"Exception checking model file existence: %S", e.what());
        return false;                                                   // Assume file doesn't exist on error
    }
}

// Clear all learned AI data and reset to defaults
void GamingAI::ResetAIModel() {
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
    debug.logLevelMessage(LogLevel::LOG_INFO, L"GamingAI::ResetAIModel() called - resetting AI model to defaults");
#endif

    // Use ThreadLockHelper for thread-safe model reset
    ThreadLockHelper modelLock(threadManager, "gamingai_model_reset", 5000);
    if (!modelLock.IsLocked()) {
        debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"Failed to acquire model lock for reset - operation aborted");
        return;                                                         // Failed to acquire lock
    }

    try {
        // Clear all player analysis data
        {
            ThreadLockHelper dataLock(threadManager, "gamingai_data_reset", 2000);
            if (dataLock.IsLocked()) {
                m_playerAnalysisData.clear();                           // Clear all player data

#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
                debug.logLevelMessage(LogLevel::LOG_DEBUG, L"Player analysis data cleared");
#endif
            }
        }

        // Reset current analysis results
        m_currentAnalysisResult = AIAnalysisResult();                   // Reset to default state
        { std::lock_guard<std::mutex> lock(m_strategyMutex); m_currentStrategy = EnemyAIStrategy(); m_strategyVersion.fetch_add(1, std::memory_order_release); } // Reset strategy to defaults

        // Clear AI model data
        m_aiModelData.clear();                                          // Clear model data vector
        m_aiModelData.shrink_to_fit();                                  // Free allocated memory
        m_currentModelSize.store(0);                                   // Reset model size counter

        // Clear session tracking data
        m_sessionPlayerPositions.clear();                              // Clear position history
        m_sessionInputEvents.clear();                                  // Clear input history
        m_analysisTimings.clear();                                     // Clear timing history

        // Reserve memory for new data collection
        m_sessionPlayerPositions.reserve(10000);                       // Reserve space for positions
        m_sessionInputEvents.reserve(5000);                            // Reserve space for inputs
        m_analysisTimings.reserve(1000);                               // Reserve space for timings

        // Reset performance counters
        m_totalAnalysisCount.store(0);                                 // Reset analysis counter
        m_commandsProcessed.store(0);                                  // Reset command counter
        m_analysisReady.store(false);                                  // Mark analysis as not ready

        // Reset timing references
        m_performanceStartTime = std::chrono::steady_clock::now();     // Reset performance start time
        m_lastAnalysisTime = std::chrono::steady_clock::now();         // Reset last analysis time

#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logLevelMessage(LogLevel::LOG_INFO, L"AI model reset completed successfully - all data cleared");
#endif
    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_TERMINATION, L"Exception resetting AI model: %S", e.what());
    }
}

//==============================================================================
// Private Model Persistence Implementation Methods
//==============================================================================

// Load AI model from disk storage (platform-specific implementation)
bool GamingAI::LoadModelFromDisk(const std::string& filename) {
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
    debug.logDebugMessage(LogLevel::LOG_DEBUG, L"Loading AI model from disk: %S", filename.c_str());
#endif

    try {
        // Open model file for binary reading
        std::ifstream modelFile(filename, std::ios::binary | std::ios::ate);
        if (!modelFile.is_open()) {
            debug.logDiagMessage(LogLevel::LOG_ERROR, L"Failed to open model file for reading: %S", filename.c_str());
            return false;                                               // Failed to open file
        }

        // Get file size
        std::streamsize fileSize = modelFile.tellg();
        modelFile.seekg(0, std::ios::beg);

        // Validate file size
        if (fileSize <= 0 || static_cast<size_t>(fileSize) > m_configuration.maxModelSizeBytes) {
            debug.logDiagMessage(LogLevel::LOG_ERROR,
                L"Invalid model file size: %lld bytes (max: %zu bytes)",
                static_cast<long long>(fileSize), m_configuration.maxModelSizeBytes);
            modelFile.close();
            return false;                                               // Invalid file size
        }

        // Read model header for validation
        struct ModelHeader {
            uint32_t magic;                                             // Magic number for validation
            uint32_t version;                                           // Model format version
            uint64_t dataSize;                                          // Size of model data
            uint32_t checksum;                                          // CRC32 checksum for integrity
            uint32_t compressionType;                                   // Compression method used
            char reserved[32];                                          // Reserved for future use
        } header;

        modelFile.read(reinterpret_cast<char*>(&header), sizeof(header));
        if (!modelFile.good()) {
            debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"Failed to read model header");
            modelFile.close();
            return false;                                               // Failed to read header
        }

        // Validate magic number
        const uint32_t EXPECTED_MAGIC = 0x41494D4F;                    // "AIMO" in hex
        if (header.magic != EXPECTED_MAGIC) {
            debug.logDiagMessage(LogLevel::LOG_ERROR,
                L"Invalid model file magic number: 0x%08X (expected: 0x%08X)",
                header.magic, EXPECTED_MAGIC);
            modelFile.close();
            return false;                                               // Invalid magic number
        }

        // Validate version
        const uint32_t SUPPORTED_VERSION = 1;
        if (header.version > SUPPORTED_VERSION) {
            debug.logDiagMessage(LogLevel::LOG_ERROR,
                L"Unsupported model version: %u (max supported: %u)",
                header.version, SUPPORTED_VERSION);
            modelFile.close();
            return false;                                               // Unsupported version
        }

        // Validate data size
        if (header.dataSize != static_cast<uint64_t>(fileSize - sizeof(header))) {
            debug.logDiagMessage(LogLevel::LOG_ERROR,
                L"Model data size mismatch: header says %llu, file has %lld",
                header.dataSize, static_cast<long long>(fileSize - sizeof(header)));
            modelFile.close();
            return false;                                               // Size mismatch
        }

        // Read model data
        m_aiModelData.clear();
        m_aiModelData.resize(static_cast<size_t>(header.dataSize));

        modelFile.read(reinterpret_cast<char*>(m_aiModelData.data()), static_cast<std::streamsize>(header.dataSize));
        if (!modelFile.good()) {
            debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"Failed to read model data");
            modelFile.close();
            m_aiModelData.clear();
            return false;                                               // Failed to read data
        }

        modelFile.close();

        // Verify checksum using MathPrecalculation for fast CRC32
        uint32_t calculatedChecksum = FAST_MATH.FastFNV1aHash(m_aiModelData.data(), m_aiModelData.size());
        if (calculatedChecksum != header.checksum) {
            debug.logDiagMessage(LogLevel::LOG_WARNING,
                L"Model checksum mismatch: calculated 0x%08X, expected 0x%08X",
                calculatedChecksum, header.checksum);
            // Continue loading despite checksum mismatch (with warning)
        }

        // Decompress model data if needed
        if (header.compressionType != 0) {
            if (!DecompressModelData()) {
                debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"Failed to decompress model data");
                m_aiModelData.clear();
                return false;                                           // Failed to decompress
            }
        }

        // Deserialize model data into analysis structures
        if (!DeserializeModelData()) {
            debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"Failed to deserialize model data");
            m_aiModelData.clear();
            return false;                                               // Failed to deserialize
        }

        // Update model size tracking
        m_currentModelSize.store(m_aiModelData.size());

#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_INFO,
            L"AI model loaded successfully - Size: %zu bytes, Version: %u, Players: %zu",
            m_aiModelData.size(), header.version, m_playerAnalysisData.size());
#endif

        return true;                                                    // Model loaded successfully
    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_TERMINATION, L"Exception loading model from disk: %S", e.what());
        m_aiModelData.clear();                                          // Clear data on error
        return false;                                                   // Failed to load model
    }
}

// Save AI model to disk storage (platform-specific implementation)
bool GamingAI::SaveModelToDisk(const std::string& filename) {
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
    debug.logDebugMessage(LogLevel::LOG_DEBUG, L"Saving AI model to disk: %S", filename.c_str());
#endif

    try {
        // Serialize current analysis data into model format
        if (!SerializeModelData()) {
            debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"Failed to serialize model data for saving");
            return false;                                               // Failed to serialize
        }

        // Compress model data if enabled and beneficial
        bool compressionUsed = false;
        if (m_aiModelData.size() > 1024 * 1024) {                      // Compress if larger than 1MB
            size_t originalSize = m_aiModelData.size();
            if (CompressModelData()) {
                compressionUsed = true;
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
                debug.logDebugMessage(LogLevel::LOG_DEBUG,
                    L"Model data compressed - Original: %zu bytes, Compressed: %zu bytes",
                    originalSize, m_aiModelData.size());
#endif
            }
        }

        // Create model header
        struct ModelHeader {
            uint32_t magic;                                             // Magic number for validation
            uint32_t version;                                           // Model format version
            uint64_t dataSize;                                          // Size of model data
            uint32_t checksum;                                          // CRC32 checksum for integrity
            uint32_t compressionType;                                   // Compression method used
            char reserved[32];                                          // Reserved for future use
        } header;

        // Initialize header
        header.magic = 0x41494D4F;                                     // "AIMO" magic number
        header.version = 1;                                             // Current model version
        header.dataSize = static_cast<uint64_t>(m_aiModelData.size());
        header.checksum = FAST_MATH.FastFNV1aHash(m_aiModelData.data(), m_aiModelData.size()); // Calculate checksum
        header.compressionType = compressionUsed ? 1 : 0;              // Compression type indicator
        memset(header.reserved, 0, sizeof(header.reserved));           // Clear reserved space

        // Open file for binary writing
        std::ofstream modelFile(filename, std::ios::binary | std::ios::trunc);
        if (!modelFile.is_open()) {
            debug.logDiagMessage(LogLevel::LOG_ERROR, L"Failed to open model file for writing: %S", filename.c_str());
            return false;                                               // Failed to open file
        }

        // Write model header
        modelFile.write(reinterpret_cast<const char*>(&header), sizeof(header));
        if (!modelFile.good()) {
            debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"Failed to write model header");
            modelFile.close();
            return false;                                               // Failed to write header
        }

        // Write model data
        modelFile.write(reinterpret_cast<const char*>(m_aiModelData.data()),
            static_cast<std::streamsize>(m_aiModelData.size()));
        if (!modelFile.good()) {
            debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"Failed to write model data");
            modelFile.close();
            return false;                                               // Failed to write data
        }

        modelFile.close();

        // Update model size tracking
        m_currentModelSize.store(m_aiModelData.size());

#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_INFO,
            L"AI model saved successfully - File: %S, Size: %zu bytes, Compressed: %s",
            filename.c_str(), m_aiModelData.size(), compressionUsed ? L"Yes" : L"No");
#endif

        return true;                                                    // Model saved successfully
    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_TERMINATION, L"Exception saving model to disk: %S", e.what());
        return false;                                                   // Failed to save model
    }
}

// Get default AI model filename for current platform
std::string GamingAI::GetDefaultModelFilename() const {
    try {
        // Platform-specific default paths
#if defined(PLATFORM_WINDOWS)
    // Windows: Use Documents folder or current directory
        std::string defaultPath = "GamingAI_Model.dat";
#elif defined(PLATFORM_LINUX)
    // Linux: Use home directory or /tmp
        std::string defaultPath = "./GamingAI_Model.dat";
#elif defined(PLATFORM_MACOS)
    // macOS: Use Application Support directory
        std::string defaultPath = "./GamingAI_Model.dat";
#elif defined(PLATFORM_ANDROID)
    // Android: Use internal storage
        std::string defaultPath = "/data/data/gamingai/GamingAI_Model.dat";
#elif defined(PLATFORM_IOS)
    // iOS: Use Documents directory
        std::string defaultPath = "./GamingAI_Model.dat";
#else
    // Generic fallback
        std::string defaultPath = "GamingAI_Model.dat";
#endif

#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_DEBUG, L"Default model filename: %S", defaultPath.c_str());
#endif

        return defaultPath;                                             // Return platform-specific path
    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_ERROR, L"Exception getting default model filename: %S", e.what());
        return "GamingAI_Model.dat";                                    // Return fallback filename
    }
}

//==============================================================================
// Main AI Thread Implementation (AIThreadTasking)
//==============================================================================

// Main AI thread processing function
void GamingAI::AIThreadTasking() {
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
    debug.logLevelMessage(LogLevel::LOG_INFO, L"AI thread started - beginning AI processing loop");
#endif

    // Set thread-specific initialization
    try {
        // Initialize thread-local performance monitoring
        auto threadStartTime = std::chrono::steady_clock::now();
        uint64_t totalCommandsProcessed = 0;
        uint64_t totalAnalysisOperations = 0;

#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logLevelMessage(LogLevel::LOG_INFO, L"AI thread initialization completed - entering main processing loop");
#endif

        // Main AI processing loop - continues until shutdown requested
        try { m_gameHistory->Load(); } catch (...) { m_gameHistory->healthy.store(false); }
        while (!m_shouldShutdown.load()) {
            try {
                // Record loop iteration start time for performance monitoring
                auto loopStartTime = std::chrono::steady_clock::now();
                bool processedCommands = false;
                try { m_gameHistory->Pump(); }
                catch (...) {
                    if (m_gameHistory->healthy.exchange(false)) debug.logLevelMessage(LogLevel::LOG_WARNING, L"[CPGE-AI-LISTENER] History IO failed; batch retained for retry.");       // (a warning, not an error: the game carries on - an ERROR here popped a dialog and closed it)
                    // Replay the whole unflushed batch; event IDs suppress repeated side effects.
                    m_gameHistory->retryOffset=0;
                    m_gameHistory->journal.close(); m_gameHistory->journalHour=-1;
                }

                // A bounded command batch cannot starve session recording. Dispatch
                // outside the queue mutex because commands may enqueue more work.
                for (int budget=0; budget<64 && !m_shouldShutdown.load(); ++budget)
                {
                    AICommand currentCommand;
                    {
                        std::lock_guard<std::mutex> lock(m_commandQueueMutex);
                        if (m_commandQueue.empty()) break;
                        currentCommand=m_commandQueue.top(); m_commandQueue.pop();
                    }
                    ProcessAICommand(currentCommand); ++totalCommandsProcessed; processedCommands=true;
                    if (currentCommand.commandType==AICommandType::CMD_EMERGENCY_SHUTDOWN) { m_shouldShutdown.store(true); break; }
                }

                // Perform periodic analysis if interval has elapsed
                auto currentTime = std::chrono::steady_clock::now();
                auto timeSinceLastAnalysis = std::chrono::duration_cast<std::chrono::seconds>(
                    currentTime - m_lastAnalysisTime);

                if (timeSinceLastAnalysis.count() >= static_cast<long>(m_configuration.analysisIntervalSeconds)) {
                    #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
                        debug.logDebugMessage(LogLevel::LOG_DEBUG,
                            L"Analysis interval elapsed (%lld seconds) - performing periodic analysis",
                            timeSinceLastAnalysis.count());
                    #endif

                    // Perform comprehensive periodic analysis
                    PerformPeriodicAnalysis();
                    totalAnalysisOperations++;

                    // Update last analysis time
                    m_lastAnalysisTime = currentTime;
                }

                // Calculate and log thread performance metrics periodically
                if (totalCommandsProcessed % 100 == 0 && totalCommandsProcessed > 0) {
                    auto threadRunTime = std::chrono::duration_cast<std::chrono::seconds>(
                        currentTime - threadStartTime);

                    #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
                        debug.logDebugMessage(LogLevel::LOG_DEBUG,
                            L"AI thread performance - Runtime: %lld sec, Commands: %llu, Analysis ops: %llu",
                            threadRunTime.count(), totalCommandsProcessed, totalAnalysisOperations);
                    #endif
                }

                // Sleep briefly if no work was done to prevent CPU spinning
                if (!processedCommands && timeSinceLastAnalysis.count() < static_cast<long>(m_configuration.analysisIntervalSeconds)) {
                    // Use condition variable to wait for commands or timeout
                    std::unique_lock<std::mutex> lock(m_commandQueueMutex);
                    auto sleepDuration = std::chrono::milliseconds(500); // 500ms sleep when idle

                    m_commandAvailableCV.wait_for(lock, sleepDuration, [this] {
                        return !m_commandQueue.empty() || m_shouldShutdown.load();
                        });
                }

            }
            catch (const std::exception& e) {
                debug.logDiagMessage(LogLevel::LOG_TERMINATION, L"Exception in AI thread main loop: %S", e.what());

                // Continue operation unless it's a critical error
                std::this_thread::sleep_for(std::chrono::milliseconds(1000)); // Brief pause before retry
            }
        }

        #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_INFO,
                L"AI thread shutdown completed - Processed %llu commands, %llu analysis operations",
                totalCommandsProcessed, totalAnalysisOperations);
        #endif

    }
    catch (const std::exception& e) 
    {
        debug.logDiagMessage(LogLevel::LOG_TERMINATION, L"Fatal exception in AI thread: %S", e.what());
    }

    #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logLevelMessage(LogLevel::LOG_INFO, L"AI thread terminated");
    #endif
}

// Perform periodic analysis operations
void GamingAI::PerformPeriodicAnalysis() {
    #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logLevelMessage(LogLevel::LOG_DEBUG, L"Performing periodic AI analysis");
    #endif

    try {
        // Record analysis start time for performance measurement
        auto analysisStartTime = std::chrono::steady_clock::now();

        // Only perform analysis if we have active players and are monitoring
        if (m_isMonitoring.load()) {
            std::vector<int> activePlayerIDs = gamePlayer.GetActivePlayerIDs();

            if (!activePlayerIDs.empty()) {
                #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
                    debug.logDebugMessage(LogLevel::LOG_DEBUG,
                        L"Performing analysis for %zu active players", activePlayerIDs.size());
                #endif

                // Analyze each active player
                for (int playerID : activePlayerIDs) {
                    uint32_t playerId = static_cast<uint32_t>(playerID);

                    // Perform comprehensive player analysis
                    AnalyzePlayerMovement(playerId);
                    AnalyzePlayerCombat(playerId);
                    AnalyzePlayerInput(playerId);
                }

                // Generate strategic recommendations based on analysis
                GenerateEnemyStrategy();
                UpdateDifficultyRecommendations();

                // Periodically clean outdated data to manage memory usage
                static uint32_t cleanupCounter = 0;
                cleanupCounter++;
                if (cleanupCounter % 10 == 0) {                         // Clean every 10th analysis cycle
                    ClearOutdatedData();
                }

                // Mark analysis as ready for external consumption
                m_analysisReady.store(true);

                #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
                    debug.logLevelMessage(LogLevel::LOG_DEBUG, L"Periodic analysis completed successfully");
                #endif
            }
            else {
                #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
                    debug.logLevelMessage(LogLevel::LOG_DEBUG, L"No active players for analysis");
                #endif
            }
        }
        else {
            #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
                debug.logLevelMessage(LogLevel::LOG_DEBUG, L"Not monitoring - skipping periodic analysis");
            #endif
        }

        // Record analysis timing for performance monitoring
        auto analysisEndTime = std::chrono::steady_clock::now();
        auto analysisDuration = std::chrono::duration_cast<std::chrono::milliseconds>(
            analysisEndTime - analysisStartTime);

        // Store timing data with thread safety
        {
            ThreadLockHelper timingLock(threadManager, "gamingai_periodic_timing", 100, true);
            if (timingLock.IsLocked()) {
                m_analysisTimings.push_back(analysisDuration);

                // Maintain reasonable timing history size
                if (m_analysisTimings.size() > 1000) {
                    m_analysisTimings.erase(m_analysisTimings.begin(), m_analysisTimings.begin() + 200);
                }
            }
        }

        #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_DEBUG,
                L"Periodic analysis timing: %lld ms", analysisDuration.count());
        #endif

    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_TERMINATION, L"Exception in periodic analysis: %S", e.what());
    }
}

//==============================================================================
// Core Analysis Methods Implementation
//==============================================================================

// Analyze player movement patterns for specific player
void GamingAI::AnalyzePlayerMovement(uint32_t playerID) {
    #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_DEBUG, L"Analyzing movement patterns for player %u", playerID);
    #endif

    try {
        // Get player information from GamePlayer system
        const PlayerInfo* playerInfo = gamePlayer.GetPlayerInfo(static_cast<int>(playerID));
        if (playerInfo == nullptr) {
            debug.logDiagMessage(LogLevel::LOG_WARNING, L"Player %u not found for movement analysis", playerID);
            return;                                                     // Player not found
        }

        // Use ThreadLockHelper for thread-safe analysis data access
        ThreadLockHelper analysisLock(threadManager, "gamingai_movement_analysis", 2000);
        if (!analysisLock.IsLocked()) {
            debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"Failed to acquire lock for movement analysis");
            return;                                                     // Failed to acquire lock
        }

        // Get or create player analysis data entry
        PlayerAnalysisData& playerData = m_playerAnalysisData[playerID];
        PlayerMovementPattern& movementData = playerData.movementData;

        // Calculate current velocity using MathPrecalculation for precision
        Vector2 currentPosition = playerInfo->position2D;
        Vector2 currentVelocity = playerInfo->velocity2D;

        // Update movement statistics if we have sufficient position history
        if (movementData.recentPositions.size() >= 2) {
            // Calculate average velocity over recent positions
            Vector2 totalVelocity(0.0f, 0.0f);
            uint32_t validSamples = 0;

            for (size_t i = 1; i < movementData.recentPositions.size(); ++i) {
                Vector2 deltaPos = Vector2(
                    movementData.recentPositions[i].x - movementData.recentPositions[i - 1].x,
                    movementData.recentPositions[i].y - movementData.recentPositions[i - 1].y
                );

                // Only include reasonable velocity changes (filter out teleports/glitches)
                float deltaDistance = FAST_MATH.FastSqrt(deltaPos.x * deltaPos.x + deltaPos.y * deltaPos.y);
                if (deltaDistance < 100.0f) {                           // Reasonable movement distance
                    totalVelocity.x += deltaPos.x;
                    totalVelocity.y += deltaPos.y;
                    validSamples++;
                }
            }

            if (validSamples > 0) {
                // Calculate average velocity using MathPrecalculation
                movementData.averageVelocity.x = totalVelocity.x / static_cast<float>(validSamples);
                movementData.averageVelocity.y = totalVelocity.y / static_cast<float>(validSamples);

                // Calculate movement predictability based on velocity consistency
                float velocityVariance = 0.0f;
                uint32_t varianceSamples = 0;

                for (size_t i = 1; i < movementData.recentPositions.size(); ++i) {
                    Vector2 deltaPos = Vector2(
                        movementData.recentPositions[i].x - movementData.recentPositions[i - 1].x,
                        movementData.recentPositions[i].y - movementData.recentPositions[i - 1].y
                    );

                    float deltaDistance = FAST_MATH.FastSqrt(deltaPos.x * deltaPos.x + deltaPos.y * deltaPos.y);
                    if (deltaDistance < 100.0f) {
                        Vector2 velocityDiff = Vector2(
                            deltaPos.x - movementData.averageVelocity.x,
                            deltaPos.y - movementData.averageVelocity.y
                        );

                        velocityVariance += velocityDiff.x * velocityDiff.x + velocityDiff.y * velocityDiff.y;
                        varianceSamples++;
                    }
                }

                if (varianceSamples > 0) {
                    velocityVariance /= static_cast<float>(varianceSamples);
                    // Convert variance to predictability (lower variance = higher predictability)
                    movementData.movementPredictability = 1.0f / (1.0f + velocityVariance * 0.1f);
                    movementData.movementPredictability = std::clamp(movementData.movementPredictability, 0.0f, 1.0f);
                }

                // Determine preferred movement direction using mathematical analysis
                if (FAST_MATH.FastSqrt(movementData.averageVelocity.x * movementData.averageVelocity.x +
                    movementData.averageVelocity.y * movementData.averageVelocity.y) > 0.1f) {
                    // Normalize preferred direction using MathPrecalculation
                    float velocityMagnitude = FAST_MATH.FastSqrt(
                        movementData.averageVelocity.x * movementData.averageVelocity.x +
                        movementData.averageVelocity.y * movementData.averageVelocity.y
                    );

                    if (velocityMagnitude > 0.0f) {
                        movementData.preferredDirection.x = movementData.averageVelocity.x / velocityMagnitude;
                        movementData.preferredDirection.y = movementData.averageVelocity.y / velocityMagnitude;
                    }
                }

                // Calculate aggressiveness factor based on movement speed and direction changes
                float averageSpeed = FAST_MATH.FastSqrt(
                    movementData.averageVelocity.x * movementData.averageVelocity.x +
                    movementData.averageVelocity.y * movementData.averageVelocity.y
                );

                // Higher speed and lower predictability indicate more aggressive movement
                movementData.aggressivenessFactor = (averageSpeed * 0.1f) + ((1.0f - movementData.movementPredictability) * 0.5f);
                movementData.aggressivenessFactor = std::clamp(movementData.aggressivenessFactor, 0.0f, 1.0f);
            }
        }

        // Update movement sample count
        movementData.totalMovementSamples++;

        // Estimate reaction time based on movement response to threats
        // This would typically involve analyzing response to enemy actions
        // For now, use a baseline calculation based on movement consistency
        if (movementData.movementPredictability > 0.8f) {
            movementData.reactionTime = 200.0f;                        // Fast, predictable movement
        }
        else if (movementData.movementPredictability > 0.5f) {
            movementData.reactionTime = 350.0f;                        // Average reaction time
        }
        else {
            movementData.reactionTime = 500.0f;                        // Slower, more erratic movement
        }

        // Update player skill level based on movement analysis
        playerData.skillLevel = CalculatePlayerSkillLevel(playerData);

        #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_DEBUG,
                L"Movement analysis completed for player %u - Predictability: %.3f, Aggressiveness: %.3f, Skill: %u",
                playerID, movementData.movementPredictability, movementData.aggressivenessFactor, playerData.skillLevel);
        #endif

    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_TERMINATION, L"Exception analyzing player %u movement: %S", playerID, e.what());
    }
}

// Analyze player combat behavior patterns
void GamingAI::AnalyzePlayerCombat(uint32_t playerID) {
    #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_DEBUG, L"Analyzing combat patterns for player %u", playerID);
    #endif

    try {
        // Get player information from GamePlayer system
        const PlayerInfo* playerInfo = gamePlayer.GetPlayerInfo(static_cast<int>(playerID));
        if (playerInfo == nullptr) {
            debug.logDiagMessage(LogLevel::LOG_WARNING, L"Player %u not found for combat analysis", playerID);
            return;                                                     // Player not found
        }

        // Use ThreadLockHelper for thread-safe analysis data access
        ThreadLockHelper analysisLock(threadManager, "gamingai_combat_analysis", 2000);
        if (!analysisLock.IsLocked()) {
            debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"Failed to acquire lock for combat analysis");
            return;                                                     // Failed to acquire lock
        }

        // Get or create player analysis data entry
        PlayerAnalysisData& playerData = m_playerAnalysisData[playerID];
        PlayerCombatPattern& combatData = playerData.combatData;

        // Analyze current player combat status
        bool isInCombat = (playerInfo->currentState == PlayerState::ACTIVE &&
            playerInfo->health < playerInfo->maxHealth);

        // Calculate accuracy based on hit/miss ratio (simulated for now)
        // In a real implementation, this would track actual shots fired vs hits
        float baseAccuracy = 0.5f;                                     // Base accuracy assumption

        // Adjust accuracy based on player skill level and movement patterns
        if (playerData.movementData.movementPredictability > 0.7f) {
            baseAccuracy += 0.2f;                                      // Steady aim bonus
        }

        if (playerData.movementData.aggressivenessFactor > 0.8f) {
            baseAccuracy -= 0.1f;                                      // Aggressive movement penalty
        }

        // Apply skill level modifier using MathPrecalculation for smooth scaling
        float skillModifier = static_cast<float>(playerData.skillLevel) / 100.0f;
        combatData.accuracyPercentage = FAST_MATH.FastLerp(0.2f, 0.9f, skillModifier);
        combatData.accuracyPercentage = std::clamp(combatData.accuracyPercentage, 0.0f, 1.0f);

        // Calculate preferred engagement range based on player behavior
        // This would typically be based on distance analysis during combat encounters
        if (playerData.movementData.aggressivenessFactor > 0.7f) {
            combatData.preferredEngagementRange = 5.0f;                // Close-range aggressive player
        }
        else if (playerData.movementData.movementPredictability > 0.7f) {
            combatData.preferredEngagementRange = 15.0f;               // Mid-range tactical player
        }
        else {
            combatData.preferredEngagementRange = 25.0f;               // Long-range cautious player
        }

        // Calculate combat aggression based on movement and health management
        float healthRatio = static_cast<float>(playerInfo->health) / static_cast<float>(playerInfo->maxHealth);
        combatData.combatAggression = (playerData.movementData.aggressivenessFactor * 0.7f) +
            ((1.0f - healthRatio) * 0.3f);    // More aggressive when injured
        combatData.combatAggression = std::clamp(combatData.combatAggression, 0.0f, 1.0f);

        // Determine preferred combat position based on movement patterns
        combatData.preferredCombatPosition = playerData.movementData.preferredDirection;

        // Update combat engagement statistics
        if (isInCombat) {
            combatData.totalCombatEngagements++;

            // Determine if engagement was successful (simplified)
            if (playerInfo->health > playerInfo->maxHealth * 0.5f) {
                combatData.successfulEngagements++;
            }
        }

        // Calculate average combat duration (simulated)
        // In real implementation, this would track actual combat encounter durations
        float skillBasedDuration = FAST_MATH.FastLerp(8000.0f, 3000.0f, skillModifier); // 3-8 seconds based on skill
        combatData.averageCombatDuration = std::chrono::milliseconds(static_cast<long long>(skillBasedDuration));

        // Weapon switch frequency analysis (based on equipment changes)
        // This would track actual weapon switching in a real implementation
        combatData.weaponSwitchFrequency = static_cast<uint32_t>(playerData.skillLevel / 20); // More skilled = more weapon switching

        #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_DEBUG,
                L"Combat analysis completed for player %u - Accuracy: %.3f, Aggression: %.3f, Range: %.1f",
                playerID, combatData.accuracyPercentage, combatData.combatAggression, combatData.preferredEngagementRange);
        #endif

    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_TERMINATION, L"Exception analyzing player %u combat: %S", playerID, e.what());
    }
}

// Analyze player input patterns and timing
void GamingAI::AnalyzePlayerInput(uint32_t playerID) {
    #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_DEBUG, L"Analyzing input patterns for player %u", playerID);
    #endif

    try {
        // Use ThreadLockHelper for thread-safe analysis data access
        ThreadLockHelper analysisLock(threadManager, "gamingai_input_analysis", 2000);
        if (!analysisLock.IsLocked()) {
            debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"Failed to acquire lock for input analysis");
            return;                                                     // Failed to acquire lock
        }

        // Get or create player analysis data entry
        PlayerAnalysisData& playerData = m_playerAnalysisData[playerID];
        PlayerInputPattern& inputData = playerData.inputData;

        // Analyze session input events to calculate actions per minute
        if (!m_sessionInputEvents.empty()) {
            auto sessionDuration = std::chrono::duration_cast<std::chrono::minutes>(
                std::chrono::steady_clock::now() - m_sessionStartTime);

            if (sessionDuration.count() > 0) {
                // Count different types of input events
                uint32_t keyboardEvents = 0;
                uint32_t mouseEvents = 0;
                uint32_t joystickEvents = 0;

                // Analyze encoded input events
                for (uint32_t encodedInput : m_sessionInputEvents) {
                    uint32_t inputType = (encodedInput >> 16) & 0xFFFF;

                    switch (inputType) {
                    case INPUT_TYPE_KEYBOARD:
                        keyboardEvents++;
                        break;
                    case INPUT_TYPE_MOUSE:
                        mouseEvents++;
                        break;
                    case INPUT_TYPE_JOYSTICK:
                        joystickEvents++;
                        break;
                    }
                }

                // Calculate actions per minute
                float minutesElapsed = static_cast<float>(sessionDuration.count());
                inputData.keyboardActionsPerMinute = static_cast<uint32_t>(keyboardEvents / minutesElapsed);
                inputData.mouseActionsPerMinute = static_cast<uint32_t>(mouseEvents / minutesElapsed);
                inputData.joystickActionsPerMinute = static_cast<uint32_t>(joystickEvents / minutesElapsed);

                // Calculate input consistency based on timing variance
                // Higher APM with consistent timing indicates skilled input patterns
                if (keyboardEvents + mouseEvents + joystickEvents > 10) {
                    float totalAPM = static_cast<float>(keyboardEvents + mouseEvents + joystickEvents) / minutesElapsed;

                    // Normalize consistency based on APM (higher APM generally means more consistent input)
                    inputData.inputConsistency = std::min(totalAPM / 200.0f, 1.0f); // 200 APM = perfect consistency
                }
                else {
                    inputData.inputConsistency = 0.1f;                  // Low consistency for minimal input
                }

                #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
                    debug.logDebugMessage(LogLevel::LOG_DEBUG,
                        L"Input analysis for player %u - KB APM: %u, Mouse APM: %u, Consistency: %.3f",
                        playerID, inputData.keyboardActionsPerMinute, inputData.mouseActionsPerMinute, inputData.inputConsistency);
                #endif
            }
        }

        // Analyze input latency based on response times
        // This would typically measure time between input and game response
        // For now, estimate based on input consistency and session performance
        if (inputData.inputConsistency > 0.8f) {
            inputData.inputLatency = 25.0f;                             // Low latency for consistent input
        }
        else if (inputData.inputConsistency > 0.5f) {
            inputData.inputLatency = 50.0f;                             // Average latency
        }
        else {
            inputData.inputLatency = 100.0f;                            // Higher latency for inconsistent input
        }

        // Update mouse movement pattern analysis
        // This would track actual mouse movement in a real implementation
        Vector2 estimatedMouseMovement = playerData.movementData.averageVelocity;
        inputData.mouseMovementPattern = Vector2(
            estimatedMouseMovement.x * 0.1f,                           // Scale movement to mouse sensitivity
            estimatedMouseMovement.y * 0.1f
        );

    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_TERMINATION, L"Exception analyzing player %u input: %S", playerID, e.what());
    }
}

//==============================================================================
// Strategic Analysis Methods Implementation
//==============================================================================

// Generate strategic recommendations based on analysis
void GamingAI::GenerateEnemyStrategy() {
    #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logLevelMessage(LogLevel::LOG_DEBUG, L"Generating enemy AI strategy based on player analysis");
    #endif

    try {
        // Use ThreadLockHelper for thread-safe strategy generation
        ThreadLockHelper strategyLock(threadManager, "gamingai_strategy_gen", 3000);
        if (!strategyLock.IsLocked()) {
            debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"Failed to acquire lock for strategy generation");
            return;                                                     // Failed to acquire lock
        }

        // Initialize strategy with current timestamp
        EnemyAIStrategy newStrategy;
        newStrategy.strategyTimestamp = std::chrono::steady_clock::now();

        // Calculate overall player metrics for strategy determination
        float averageSkillLevel = 0.0f;
        float averageAggressiveness = 0.0f;
        float averagePredictability = 0.0f;
        float averageAccuracy = 0.0f;
        uint32_t validPlayerCount = 0;

        // Aggregate player statistics for strategy calculation
        for (const auto& playerPair : m_playerAnalysisData) {
            const PlayerAnalysisData& playerData = playerPair.second;

            if (ValidateAnalysisData(playerData)) {
                averageSkillLevel += static_cast<float>(playerData.skillLevel);
                averageAggressiveness += playerData.movementData.aggressivenessFactor;
                averagePredictability += playerData.movementData.movementPredictability;
                averageAccuracy += playerData.combatData.accuracyPercentage;
                validPlayerCount++;
            }
        }

        if (validPlayerCount == 0) {
            debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"No valid player data for strategy generation - using defaults");

            // Use default strategy for no player data
            newStrategy.recommendedDifficulty = 0.5f;                  // Medium difficulty
            newStrategy.aggressionLevel = 0.5f;                       // Medium aggression
            newStrategy.tacticalIntelligence = 0.5f;                  // Medium intelligence
            newStrategy.recommendedEnemyCount = 3;                    // Default enemy count
        }
        else {
            // Calculate averages using MathPrecalculation for precision
            averageSkillLevel /= static_cast<float>(validPlayerCount);
            averageAggressiveness /= static_cast<float>(validPlayerCount);
            averagePredictability /= static_cast<float>(validPlayerCount);
            averageAccuracy /= static_cast<float>(validPlayerCount);

            // Normalize skill level to [0, 1] range
            float normalizedSkill = averageSkillLevel / 100.0f;

            // Calculate recommended difficulty using smooth curves
            // Higher skill = higher difficulty, but with diminishing returns
            newStrategy.recommendedDifficulty = FAST_MATH.FastSmoothStep(0.2f, 0.9f, normalizedSkill);

            // Adjust difficulty based on player behavior patterns
            if (averageAggressiveness > 0.8f) {
                // Very aggressive players can handle higher difficulty
                newStrategy.recommendedDifficulty = std::min(newStrategy.recommendedDifficulty + 0.1f, 1.0f);
            }
            else if (averagePredictability > 0.8f) {
                // Predictable players may need adaptive challenge
                newStrategy.recommendedDifficulty = FAST_MATH.FastLerp(newStrategy.recommendedDifficulty, 0.7f, 0.3f);
            }

            // Calculate AI aggression level to counter player behavior
            if (averageAggressiveness > 0.7f) {
                // Counter aggressive players with tactical AI
                newStrategy.aggressionLevel = FAST_MATH.FastLerp(0.3f, 0.6f, normalizedSkill);
            }
            else if (averagePredictability > 0.7f) {
                // Use unpredictable aggression against predictable players
                newStrategy.aggressionLevel = FAST_MATH.FastLerp(0.5f, 0.8f, normalizedSkill);
            }
            else {
                // Standard aggression scaling with skill
                newStrategy.aggressionLevel = FAST_MATH.FastLerp(0.4f, 0.7f, normalizedSkill);
            }

            // Calculate tactical intelligence based on player accuracy and skill
            float intelligenceBase = (normalizedSkill * 0.7f) + (averageAccuracy * 0.3f);
            newStrategy.tacticalIntelligence = FAST_MATH.FastSmoothStep(0.3f, 0.9f, intelligenceBase);

            // Determine optimal enemy count based on player performance
            if (averageSkillLevel > 80.0f && averageAccuracy > 0.8f) {
                newStrategy.recommendedEnemyCount = 6;                  // High skill = more enemies
            }
            else if (averageSkillLevel > 60.0f) {
                newStrategy.recommendedEnemyCount = 4;                  // Medium skill = moderate enemies
            }
            else if (averageSkillLevel > 30.0f) {
                newStrategy.recommendedEnemyCount = 3;                  // Low-medium skill = fewer enemies
            }
            else {
                newStrategy.recommendedEnemyCount = 2;                  // Low skill = minimal enemies
            }

            // Calculate optimal engagement range based on player combat preferences
            float totalPreferredRange = 0.0f;
            uint32_t rangeCount = 0;

            for (const auto& playerPair : m_playerAnalysisData) {
                const PlayerAnalysisData& playerData = playerPair.second;
                if (ValidateAnalysisData(playerData)) {
                    totalPreferredRange += playerData.combatData.preferredEngagementRange;
                    rangeCount++;
                }
            }

            if (rangeCount > 0) {
                float averagePlayerRange = totalPreferredRange / static_cast<float>(rangeCount);
                // AI should engage at range that challenges but doesn't overwhelm players
                newStrategy.engagementRange = averagePlayerRange * 1.2f; // 20% farther than player preference
            }
            else {
                newStrategy.engagementRange = 15.0f;                    // Default engagement range
            }
        }

        // Determine recommended positioning strategy
        if (averagePredictability > 0.7f) {
            // Counter predictable movement with flanking positions
            newStrategy.recommendedPositioning = Vector2(0.8f, 0.6f);  // Aggressive flanking
        }
        else if (averageAggressiveness > 0.7f) {
            // Counter aggressive players with defensive positions
            newStrategy.recommendedPositioning = Vector2(0.3f, 0.8f);  // Defensive positioning
        }
        else {
            // Balanced positioning for average players
            newStrategy.recommendedPositioning = Vector2(0.5f, 0.5f);  // Balanced positioning
        }

        // Generate tactical recommendations based on analysis
        newStrategy.recommendedTactics.clear();

        if (averageSkillLevel > 70.0f) {
            newStrategy.recommendedTactics.push_back("advanced_flanking");
            newStrategy.recommendedTactics.push_back("coordinated_attacks");
            newStrategy.recommendedTactics.push_back("predictive_movement");
        }
        else if (averageSkillLevel > 40.0f) {
            newStrategy.recommendedTactics.push_back("basic_flanking");
            newStrategy.recommendedTactics.push_back("pattern_variation");
            newStrategy.recommendedTactics.push_back("adaptive_timing");
        }
        else {
            newStrategy.recommendedTactics.push_back("direct_engagement");
            newStrategy.recommendedTactics.push_back("simple_patterns");
            newStrategy.recommendedTactics.push_back("fair_timing");
        }

        // Add behavioral counters based on player patterns
        if (averageAggressiveness > 0.8f) {
            newStrategy.recommendedTactics.push_back("defensive_counters");
            newStrategy.recommendedTactics.push_back("patience_tactics");
        }

        if (averagePredictability > 0.8f) {
            newStrategy.recommendedTactics.push_back("unpredictable_movement");
            newStrategy.recommendedTactics.push_back("pattern_breaking");
        }

        // Calculate prediction accuracy based on data quality and quantity
        float dataQuality = static_cast<float>(validPlayerCount) / 8.0f; // Assuming max 8 players
        uint64_t totalAnalysisOps = m_totalAnalysisCount.load();
        float experienceFactor = std::min(static_cast<float>(totalAnalysisOps) / 100.0f, 1.0f);

        newStrategy.predictionAccuracy = (dataQuality * 0.5f) + (experienceFactor * 0.5f);
        newStrategy.predictionAccuracy = std::clamp(newStrategy.predictionAccuracy, 0.3f, 0.95f);

        // Store the new strategy
        {
            std::lock_guard<std::mutex> lock(m_strategyMutex);
            m_currentStrategy = newStrategy;
            m_strategyVersion.fetch_add(1, std::memory_order_release);
        }

        #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_INFO,
                L"Enemy strategy generated - Difficulty: %.3f, Aggression: %.3f, Intelligence: %.3f, Enemies: %u",
                newStrategy.recommendedDifficulty, newStrategy.aggressionLevel,
                newStrategy.tacticalIntelligence, newStrategy.recommendedEnemyCount);

            debug.logDebugMessage(LogLevel::LOG_DEBUG,
                L"Strategy details - Range: %.1f, Prediction accuracy: %.3f, Tactics: %zu",
                newStrategy.engagementRange, newStrategy.predictionAccuracy, newStrategy.recommendedTactics.size());
        #endif

    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_TERMINATION, L"Exception generating enemy strategy: %S", e.what());
    }
}

// Update overall difficulty recommendations
void GamingAI::UpdateDifficultyRecommendations() {
    #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logLevelMessage(LogLevel::LOG_DEBUG, L"Updating difficulty recommendations based on player performance");
    #endif

    try {
        // Use ThreadLockHelper for thread-safe difficulty update
        ThreadLockHelper difficultyLock(threadManager, "gamingai_difficulty_update", 2000);
        if (!difficultyLock.IsLocked()) {
            debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"Failed to acquire lock for difficulty update");
            return;                                                     // Failed to acquire lock
        }

        // Calculate adaptive difficulty based on current strategy and player performance
        float baseDifficulty = m_currentStrategy.recommendedDifficulty;

        // Adjust difficulty based on recent player performance trends
        float performanceTrend = CalculatePerformanceTrend();

        // Apply learning rate to difficulty adjustments for smooth transitions
        float adjustedDifficulty = FAST_MATH.FastLerp(baseDifficulty, baseDifficulty + performanceTrend,
            m_configuration.learningRate);

        // Clamp difficulty to reasonable bounds
        adjustedDifficulty = std::clamp(adjustedDifficulty, 0.1f, 0.95f);

        // Update current analysis result with new difficulty recommendation
        m_currentAnalysisResult.overallDifficultyRecommendation = adjustedDifficulty;

        #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_DEBUG,
                L"Difficulty updated - Base: %.3f, Trend: %.3f, Final: %.3f",
                baseDifficulty, performanceTrend, adjustedDifficulty);
        #endif

    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_TERMINATION, L"Exception updating difficulty: %S", e.what());
    }
}

// Clean up outdated analysis data
void GamingAI::ClearOutdatedData() {
    #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logLevelMessage(LogLevel::LOG_DEBUG, L"Clearing outdated AI analysis data");
    #endif

    try {
        // Use ThreadLockHelper for thread-safe data cleanup
        ThreadLockHelper cleanupLock(threadManager, "gamingai_data_cleanup", 5000);
        if (!cleanupLock.IsLocked()) {
            debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"Failed to acquire lock for data cleanup");
            return;                                                     // Failed to acquire lock
        }

        auto currentTime = std::chrono::system_clock::now();
        auto retentionDuration = std::chrono::hours(static_cast<long>(m_configuration.dataRetentionDays * 24));

        size_t playersRemoved = 0;
        size_t entriesCleared = 0;

        // Remove outdated player analysis data
        for (auto it = m_playerAnalysisData.begin(); it != m_playerAnalysisData.end();) {
            const PlayerAnalysisData& playerData = it->second;
            auto dataAge = currentTime - playerData.lastAnalysisTime;

            if (dataAge > retentionDuration) {
                #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
                    debug.logDebugMessage(LogLevel::LOG_DEBUG,
                        L"Removing outdated data for player %u (age: %lld hours)",
                        playerData.playerID, std::chrono::duration_cast<std::chrono::hours>(dataAge).count());
                #endif

                it = m_playerAnalysisData.erase(it);
                playersRemoved++;
            }
            else {
                // Clear excessive movement history to save memory
                PlayerAnalysisData& mutablePlayerData = it->second;
                if (mutablePlayerData.movementData.recentPositions.size() > m_configuration.maxPlayerHistoryEntries) {
                    size_t entriesToRemove = mutablePlayerData.movementData.recentPositions.size() -
                        (m_configuration.maxPlayerHistoryEntries / 2);

                    mutablePlayerData.movementData.recentPositions.erase(
                        mutablePlayerData.movementData.recentPositions.begin(),
                        mutablePlayerData.movementData.recentPositions.begin() + entriesToRemove);

                    entriesCleared += entriesToRemove;
                }
                ++it;
            }
        }

        // Trim analysis timing history to reasonable size
        if (m_analysisTimings.size() > 1000) {
            size_t timingsToRemove = m_analysisTimings.size() - 500;
            m_analysisTimings.erase(m_analysisTimings.begin(),
                m_analysisTimings.begin() + timingsToRemove);
            entriesCleared += timingsToRemove;
        }

        // Trim session data if it's getting too large
        if (m_sessionPlayerPositions.size() > 15000) {
            size_t positionsToRemove = m_sessionPlayerPositions.size() - 10000;
            m_sessionPlayerPositions.erase(m_sessionPlayerPositions.begin(),
                m_sessionPlayerPositions.begin() + positionsToRemove);
            entriesCleared += positionsToRemove;
        }

        if (m_sessionInputEvents.size() > 10000) {
            size_t eventsToRemove = m_sessionInputEvents.size() - 5000;
            m_sessionInputEvents.erase(m_sessionInputEvents.begin(),
                m_sessionInputEvents.begin() + eventsToRemove);
            entriesCleared += eventsToRemove;
        }

        // Update model size tracking
        size_t newModelSize = CalculateCurrentModelSize();
        m_currentModelSize.store(newModelSize);

        #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_INFO,
                L"Data cleanup completed - Players removed: %zu, Entries cleared: %zu, New model size: %zu bytes",
                playersRemoved, entriesCleared, newModelSize);
        #endif

    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_TERMINATION, L"Exception clearing outdated data: %S", e.what());
    }
}

//==============================================================================
// Utility and Helper Methods Implementation
//==============================================================================

// Calculate player skill level based on performance metrics
uint32_t GamingAI::CalculatePlayerSkillLevel(const PlayerAnalysisData& playerData) const {
    try {
        // Weight different aspects of player performance
        const float MOVEMENT_WEIGHT = 0.3f;
        const float COMBAT_WEIGHT = 0.4f;
        const float INPUT_WEIGHT = 0.3f;

        // Calculate movement skill component
        float movementSkill = 0.0f;
        if (playerData.movementData.totalMovementSamples > 0) {
            // Higher predictability and appropriate aggression indicate skill
            movementSkill = (playerData.movementData.movementPredictability * 0.4f) +
                (std::min(playerData.movementData.aggressivenessFactor * 1.5f, 1.0f) * 0.4f) +
                (std::max(0.0f, 1.0f - (playerData.movementData.reactionTime / 1000.0f)) * 0.2f);
        }

        // Calculate combat skill component
        float combatSkill = 0.0f;
        if (playerData.combatData.totalCombatEngagements > 0) {
            float successRate = static_cast<float>(playerData.combatData.successfulEngagements) /
                static_cast<float>(playerData.combatData.totalCombatEngagements);

            combatSkill = (playerData.combatData.accuracyPercentage * 0.5f) +
                (successRate * 0.3f) +
                (std::min(playerData.combatData.combatAggression * 1.2f, 1.0f) * 0.2f);
        }

        // Calculate input skill component
        float inputSkill = 0.0f;
        uint32_t totalAPM = playerData.inputData.keyboardActionsPerMinute +
            playerData.inputData.mouseActionsPerMinute +
            playerData.inputData.joystickActionsPerMinute;

        if (totalAPM > 0) {
            // Normalize APM to skill range (200 APM = max skill for input)
            float apmSkill = std::min(static_cast<float>(totalAPM) / 200.0f, 1.0f);
            inputSkill = (apmSkill * 0.6f) + (playerData.inputData.inputConsistency * 0.4f);
        }

        // Combine skill components using weights
        float overallSkill = (movementSkill * MOVEMENT_WEIGHT) +
            (combatSkill * COMBAT_WEIGHT) +
            (inputSkill * INPUT_WEIGHT);

        // Apply experience modifier based on sessions analyzed
        float experienceModifier = 1.0f + (std::min(static_cast<float>(playerData.sessionsAnalyzed), 20.0f) * 0.025f);
        overallSkill *= experienceModifier;

        // Convert to skill level (1-100) using smooth scaling
        uint32_t skillLevel = static_cast<uint32_t>(FAST_MATH.FastSmoothStep(1.0f, 100.0f, overallSkill));
        skillLevel = std::clamp(skillLevel, 1U, 100U);

        return skillLevel;
    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_ERROR, L"Exception calculating skill level: %S", e.what());
        return 50;                                                      // Return average skill on error
    }
}

// Predict next player action based on historical patterns
Vector2 GamingAI::PredictPlayerNextAction(uint32_t playerID) const {
    try {
        auto playerIt = m_playerAnalysisData.find(playerID);
        if (playerIt == m_playerAnalysisData.end()) {
            return Vector2(0.0f, 0.0f);                                 // No data available
        }

        const PlayerAnalysisData& playerData = playerIt->second;
        const PlayerMovementPattern& movementData = playerData.movementData;

        // Use movement predictability to determine prediction confidence
        if (movementData.movementPredictability > 0.7f && movementData.recentPositions.size() >= 3) {
            // High predictability - use pattern extrapolation
            size_t posCount = movementData.recentPositions.size();
            Vector2 recentDirection = Vector2(
                movementData.recentPositions[posCount - 1].x - movementData.recentPositions[posCount - 2].x,
                movementData.recentPositions[posCount - 1].y - movementData.recentPositions[posCount - 2].y
            );

            // Apply predictability factor and preferred direction bias
            Vector2 predictedAction = Vector2(
                (recentDirection.x * movementData.movementPredictability) +
                (movementData.preferredDirection.x * (1.0f - movementData.movementPredictability)),
                (recentDirection.y * movementData.movementPredictability) +
                (movementData.preferredDirection.y * (1.0f - movementData.movementPredictability))
            );

            return predictedAction;
        }
        else if (movementData.totalMovementSamples > 10) {
            // Medium predictability - use average behavior
            return movementData.preferredDirection;
        }
        else {
            // Low predictability - return neutral prediction
            return Vector2(0.0f, 0.0f);
        }
    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_ERROR, L"Exception predicting player action: %S", e.what());
        return Vector2(0.0f, 0.0f);                                     // Return neutral on error
    }
}

// Calculate adaptive difficulty adjustment
float GamingAI::CalculateAdaptiveDifficulty(const PlayerAnalysisData& playerData) const {
    try {
        // Base difficulty on player skill level
        float baseDifficulty = static_cast<float>(playerData.skillLevel) / 100.0f;

        // Adjust for player behavior patterns
        if (playerData.movementData.aggressivenessFactor > 0.8f) {
            baseDifficulty += 0.1f;                                     // Aggressive players can handle more
        }

        if (playerData.combatData.accuracyPercentage > 0.8f) {
            baseDifficulty += 0.15f;                                    // Accurate players need more challenge
        }

        if (playerData.inputData.inputConsistency > 0.8f) {
            baseDifficulty += 0.05f;                                    // Consistent input indicates skill
        }

        // Adjust based on recent performance (if available)
        if (playerData.combatData.totalCombatEngagements > 5) {
            float recentSuccessRate = static_cast<float>(playerData.combatData.successfulEngagements) /
                static_cast<float>(playerData.combatData.totalCombatEngagements);

            if (recentSuccessRate > 0.8f) {
                baseDifficulty += 0.1f;                                 // High success rate = increase difficulty
            }
            else if (recentSuccessRate < 0.3f) {
                baseDifficulty -= 0.1f;                                 // Low success rate = decrease difficulty
            }
        }

        // Apply learning rate for smooth transitions
        return std::clamp(baseDifficulty, 0.1f, 0.95f);
    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_ERROR, L"Exception calculating adaptive difficulty: %S", e.what());
        return 0.5f;                                                    // Return medium difficulty on error
    }
}

//==============================================================================
// Performance and Statistics Helper Methods
//==============================================================================

// Calculate performance trend for difficulty adjustment
float GamingAI::CalculatePerformanceTrend() const {
    try {
        // Calculate average performance change over recent sessions
        float totalTrend = 0.0f;
        uint32_t trendSamples = 0;

        for (const auto& playerPair : m_playerAnalysisData) {
            const PlayerAnalysisData& playerData = playerPair.second;

            if (playerData.sessionsAnalyzed >= 3) {
                // Estimate performance trend based on combat success and skill
                float currentPerformance = static_cast<float>(playerData.skillLevel) / 100.0f;

                if (playerData.combatData.totalCombatEngagements > 0) {
                    float successRate = static_cast<float>(playerData.combatData.successfulEngagements) /
                        static_cast<float>(playerData.combatData.totalCombatEngagements);
                    currentPerformance = (currentPerformance + successRate) * 0.5f;
                }

                // Simple trend calculation (would be more sophisticated with historical data)
                float trend = (currentPerformance - 0.5f) * 0.2f;      // Scale trend impact
                totalTrend += trend;
                trendSamples++;
            }
        }

        if (trendSamples > 0) {
            return totalTrend / static_cast<float>(trendSamples);
        }

        return 0.0f;                                                    // No trend data available
    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_ERROR, L"Exception calculating performance trend: %S", e.what());
        return 0.0f;                                                    // Return neutral trend on error
    }
}

// Calculate current model size for memory management
size_t GamingAI::CalculateCurrentModelSize() const {
    try {
        size_t totalSize = 0;

        // Calculate size of player analysis data
        totalSize += m_playerAnalysisData.size() * sizeof(PlayerAnalysisData);

        // Add size of movement history for each player
        for (const auto& playerPair : m_playerAnalysisData) {
            const PlayerAnalysisData& playerData = playerPair.second;
            totalSize += playerData.movementData.recentPositions.size() * sizeof(Vector2);
        }

        // Add size of session data
        totalSize += m_sessionPlayerPositions.size() * sizeof(Vector2);
        totalSize += m_sessionInputEvents.size() * sizeof(uint32_t);
        totalSize += m_analysisTimings.size() * sizeof(std::chrono::milliseconds);

        // Add size of AI model data
        totalSize += m_aiModelData.size();

        // Add overhead estimates for containers and structures
        totalSize += m_playerAnalysisData.size() * 64;                  // Container overhead estimate

        return totalSize;
    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_ERROR, L"Exception calculating model size: %S", e.what());
        return m_currentModelSize.load();                               // Return last known size on error
    }
}

//==============================================================================
// Model Data Serialization Methods (Implementation Stubs)
//==============================================================================

// Serialize current analysis data into model format
bool GamingAI::SerializeModelData() {
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
    debug.logLevelMessage(LogLevel::LOG_DEBUG, L"Serializing AI model data for storage");
#endif

    try {
        // Clear existing model data
        m_aiModelData.clear();

        // Reserve space for serialized data
        m_aiModelData.reserve(1024 * 1024);                             // Reserve 1MB initially

        // Serialize player analysis data (simplified binary format)
        uint32_t playerCount = static_cast<uint32_t>(m_playerAnalysisData.size());

        // Write player count
        m_aiModelData.insert(m_aiModelData.end(),
            reinterpret_cast<uint8_t*>(&playerCount),
            reinterpret_cast<uint8_t*>(&playerCount) + sizeof(playerCount));

        // Serialize each player's data
        for (const auto& playerPair : m_playerAnalysisData) {
            const PlayerAnalysisData& playerData = playerPair.second;

            // Serialize basic player info (simplified)
            m_aiModelData.insert(m_aiModelData.end(),
                reinterpret_cast<const uint8_t*>(&playerData),
                reinterpret_cast<const uint8_t*>(&playerData) + sizeof(PlayerAnalysisData));
        }

        // Update model size
        m_currentModelSize.store(m_aiModelData.size());

#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_DEBUG,
            L"Model data serialized - Size: %zu bytes, Players: %u",
            m_aiModelData.size(), playerCount);
#endif

        return true;
    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_TERMINATION, L"Exception serializing model data: %S", e.what());
        m_aiModelData.clear();                                          // Clear data on error
        return false;                                                   // Failed to serialize
    }
}

// Deserialize model data into analysis structures
bool GamingAI::DeserializeModelData() {
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
    debug.logLevelMessage(LogLevel::LOG_DEBUG, L"Deserializing AI model data from storage");
#endif

    try {
        if (m_aiModelData.empty()) {
            debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"No model data available for deserialization");
            return false;                                               // No data to deserialize
        }

        // Clear existing analysis data
        m_playerAnalysisData.clear();

        // Read player count
        if (m_aiModelData.size() < sizeof(uint32_t)) {
            debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"Model data too small for player count");
            return false;                                               // Insufficient data
        }

        uint32_t playerCount;
        memcpy(&playerCount, m_aiModelData.data(), sizeof(playerCount));
        size_t offset = sizeof(playerCount);

        // Validate player count
        if (playerCount > 100) {                                        // Reasonable limit
            debug.logDiagMessage(LogLevel::LOG_ERROR, L"Invalid player count in model data: %u", playerCount);
            return false;                                               // Invalid player count
        }

        // Deserialize each player's data
        for (uint32_t i = 0; i < playerCount; ++i) {
            if (offset + sizeof(PlayerAnalysisData) > m_aiModelData.size()) {
                debug.logDiagMessage(LogLevel::LOG_ERROR,
                    L"Insufficient data for player %u (offset: %zu, total: %zu)",
                    i, offset, m_aiModelData.size());
                return false;                                           // Insufficient data
            }

            PlayerAnalysisData playerData;
            memcpy(&playerData, m_aiModelData.data() + offset, sizeof(PlayerAnalysisData));
            offset += sizeof(PlayerAnalysisData);

            // Validate player data
            if (ValidateAnalysisData(playerData)) {
                m_playerAnalysisData[playerData.playerID] = playerData;

#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
                debug.logDebugMessage(LogLevel::LOG_DEBUG,
                    L"Deserialized player %u data - Skill: %u, Sessions: %u",
                    playerData.playerID, playerData.skillLevel, playerData.sessionsAnalyzed);
#endif
            }
            else {
                debug.logDiagMessage(LogLevel::LOG_WARNING,
                    L"Player %u data failed validation - skipping", playerData.playerID);
            }
        }

#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_INFO,
            L"Model data deserialized successfully - Players loaded: %zu", m_playerAnalysisData.size());
#endif

        return true;                                                    // Deserialization successful
    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_TERMINATION, L"Exception deserializing model data: %S", e.what());
        m_playerAnalysisData.clear();                                   // Clear data on error
        return false;                                                   // Failed to deserialize
    }
}

// Validate AI model data integrity
bool GamingAI::ValidateModelData() const {
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
    debug.logLevelMessage(LogLevel::LOG_DEBUG, L"Validating AI model data integrity");
#endif

    try {
        // Check if model data exists
        if (m_aiModelData.empty()) {
            debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"No model data to validate");
            return false;                                               // No data to validate
        }

        // Check model size constraints
        if (m_aiModelData.size() > m_configuration.maxModelSizeBytes) {
            debug.logDiagMessage(LogLevel::LOG_ERROR,
                L"Model data exceeds size limit: %zu > %zu bytes",
                m_aiModelData.size(), m_configuration.maxModelSizeBytes);
            return false;                                               // Model too large
        }

        // Validate minimum data size
        if (m_aiModelData.size() < sizeof(uint32_t)) {
            debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"Model data too small for basic structure");
            return false;                                               // Data too small
        }

        // Validate player analysis data
        size_t validPlayers = 0;
        size_t invalidPlayers = 0;

        for (const auto& playerPair : m_playerAnalysisData) {
            if (ValidateAnalysisData(playerPair.second)) {
                validPlayers++;
            }
            else {
                invalidPlayers++;
            }
        }

        // Require at least some valid data
        if (validPlayers == 0 && !m_playerAnalysisData.empty()) {
            debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"No valid player analysis data found in model");
            return false;                                               // No valid data
        }

#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_INFO,
            L"Model validation completed - Valid players: %zu, Invalid: %zu, Size: %zu bytes",
            validPlayers, invalidPlayers, m_aiModelData.size());
#endif

        return true;                                                    // Model validation passed
    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_TERMINATION, L"Exception validating model data: %S", e.what());
        return false;                                                   // Failed validation
    }
}

// Compress model data for storage efficiency
bool GamingAI::CompressModelData() {
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
    debug.logLevelMessage(LogLevel::LOG_DEBUG, L"Compressing AI model data for storage");
#endif

    try {
        if (m_aiModelData.empty()) {
            return true;                                                // Nothing to compress
        }

        size_t originalSize = m_aiModelData.size();

        // Simple compression placeholder - in a real implementation, you would use
        // a compression library like zlib, lz4, or integrate with PUNPack if available

        // For now, we'll implement a basic run-length encoding for demonstration
        std::vector<uint8_t> compressedData;
        compressedData.reserve(originalSize);                           // Reserve space

        if (originalSize > 0) {
            uint8_t currentByte = m_aiModelData[0];
            uint8_t count = 1;

            for (size_t i = 1; i < originalSize; ++i) {
                if (m_aiModelData[i] == currentByte && count < 255) {
                    count++;
                }
                else {
                    // Write count and byte
                    compressedData.push_back(count);
                    compressedData.push_back(currentByte);

                    currentByte = m_aiModelData[i];
                    count = 1;
                }
            }

            // Write final count and byte
            compressedData.push_back(count);
            compressedData.push_back(currentByte);
        }

        // Only use compression if it actually reduces size
        if (compressedData.size() < originalSize) {
            m_aiModelData = std::move(compressedData);

#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_INFO,
                L"Model data compressed - Original: %zu bytes, Compressed: %zu bytes (%.1f%% reduction)",
                originalSize, m_aiModelData.size(),
                ((float)(originalSize - m_aiModelData.size()) / (float)originalSize) * 100.0f);
#endif

            return true;                                                // Compression successful
        }
        else {
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_DEBUG, L"Compression did not reduce size - keeping original data");
#endif

            return false;                                               // Compression not beneficial
        }
    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_TERMINATION, L"Exception compressing model data: %S", e.what());
        return false;                                                   // Failed to compress
    }
}

// Decompress model data after loading
bool GamingAI::DecompressModelData() {
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
    debug.logLevelMessage(LogLevel::LOG_DEBUG, L"Decompressing AI model data after loading");
#endif

    try {
        if (m_aiModelData.empty()) {
            return true;                                                // Nothing to decompress
        }

        size_t compressedSize = m_aiModelData.size();

        // Decompress using simple run-length decoding (matching compression above)
        std::vector<uint8_t> decompressedData;
        decompressedData.reserve(compressedSize * 2);                   // Estimate decompressed size

        for (size_t i = 0; i < compressedSize; i += 2) {
            if (i + 1 < compressedSize) {
                uint8_t count = m_aiModelData[i];
                uint8_t byte = m_aiModelData[i + 1];

                // Add repeated bytes to decompressed data
                for (uint8_t j = 0; j < count; ++j) {
                    decompressedData.push_back(byte);
                }
            }
        }

        // Replace compressed data with decompressed data
        m_aiModelData = std::move(decompressedData);

#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_INFO,
            L"Model data decompressed - Compressed: %zu bytes, Decompressed: %zu bytes",
            compressedSize, m_aiModelData.size());
#endif

        return true;                                                    // Decompression successful
    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_TERMINATION, L"Exception decompressing model data: %S", e.what());
        return false;                                                   // Failed to decompress
    }
}

//==============================================================================
// High-Performance Optimized Methods (Assembly when beneficial)
//==============================================================================

// Optimized vector distance calculation using SIMD when available
float GamingAI::FastVectorDistance(const Vector2& pos1, const Vector2& pos2) const {
    try {
        // Calculate distance using MathPrecalculation for optimal performance
        float dx = pos2.x - pos1.x;
        float dy = pos2.y - pos1.y;

        // Use fast square root from MathPrecalculation
        return FAST_MATH.FastSqrt(dx * dx + dy * dy);
    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_ERROR, L"Exception in fast vector distance: %S", e.what());
        return 0.0f;                                                    // Return 0 on error
    }
}

// Optimized pattern matching algorithm
float GamingAI::FastPatternMatch(const std::vector<Vector2>& pattern1, const std::vector<Vector2>& pattern2) const {
    try {
        if (pattern1.empty() || pattern2.empty()) {
            return 0.0f;                                                // No patterns to match
        }

        size_t minSize = std::min(pattern1.size(), pattern2.size());
        if (minSize == 0) {
            return 0.0f;                                                // No valid comparison size
        }

        float totalSimilarity = 0.0f;

        // Compare corresponding points in both patterns
        for (size_t i = 0; i < minSize; ++i) {
            float distance = FastVectorDistance(pattern1[i], pattern2[i]);

            // Convert distance to similarity (closer = more similar)
            float similarity = 1.0f / (1.0f + distance);
            totalSimilarity += similarity;
        }

        // Return average similarity
        return totalSimilarity / static_cast<float>(minSize);
    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_ERROR, L"Exception in fast pattern match: %S", e.what());
        return 0.0f;                                                    // Return 0 on error
    }
}

// Optimized data correlation analysis
float GamingAI::FastCorrelationAnalysis(const float* data1, const float* data2, size_t dataCount) const {
    try {
        if (data1 == nullptr || data2 == nullptr || dataCount == 0) {
            return 0.0f;                                                // Invalid input parameters
        }

        // Calculate means
        float mean1 = 0.0f, mean2 = 0.0f;
        for (size_t i = 0; i < dataCount; ++i) {
            mean1 += data1[i];
            mean2 += data2[i];
        }
        mean1 /= static_cast<float>(dataCount);
        mean2 /= static_cast<float>(dataCount);

        // Calculate correlation coefficient
        float numerator = 0.0f;
        float sum1Sq = 0.0f, sum2Sq = 0.0f;

        for (size_t i = 0; i < dataCount; ++i) {
            float diff1 = data1[i] - mean1;
            float diff2 = data2[i] - mean2;

            numerator += diff1 * diff2;
            sum1Sq += diff1 * diff1;
            sum2Sq += diff2 * diff2;
        }

        // Calculate correlation coefficient using MathPrecalculation
        float denominator = FAST_MATH.FastSqrt(sum1Sq * sum2Sq);

        if (denominator > 1e-8f) {
            return numerator / denominator;                             // Return correlation coefficient
        }
        else {
            return 0.0f;                                                // No correlation (zero variance)
        }
    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_ERROR, L"Exception in fast correlation analysis: %S", e.what());
        return 0.0f;                                                    // Return 0 on error
    }
}

//==============================================================================
// Assembly Optimized Methods (Platform-Specific)
//==============================================================================
//==============================================================================
// High-Performance Optimized Methods (Fixed for x64 Visual Studio)
//==============================================================================

#if defined(PLATFORM_WINDOWS) && defined(_M_X64)
// High-performance memory copy for large data sets using MSVC intrinsics
void GamingAI::FastMemoryCopy(void* dest, const void* src, size_t size) const {
#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
    debug.logDebugMessage(LogLevel::LOG_DEBUG, L"Performing fast memory copy - Size: %zu bytes", size);
#endif

    try {
        // Use optimized intrinsics for large copies (>1KB)
        if (size > 1024) {
            // Use MSVC intrinsics instead of inline assembly for x64 compatibility
#if defined(_MSC_VER)
    #include <intrin.h>
#endif
#include <nlohmann/json.hpp>
#include <unordered_set>
#include <cmath>
#include <stdexcept>

// Ensure 16-byte alignment for optimal SIMD performance
            const size_t SIMD_ALIGNMENT = 16;
            uint8_t* destPtr = static_cast<uint8_t*>(dest);
            const uint8_t* srcPtr = static_cast<const uint8_t*>(src);

            // Handle unaligned start
            while (((uintptr_t)destPtr & (SIMD_ALIGNMENT - 1)) && size > 0) {
                *destPtr++ = *srcPtr++;                                // Copy byte by byte until aligned
                size--;
            }

            // Perform 16-byte aligned copies using SSE2 intrinsics
            while (size >= 16) {
                __m128i data = _mm_loadu_si128(reinterpret_cast<const __m128i*>(srcPtr)); // Load 16 bytes
                _mm_store_si128(reinterpret_cast<__m128i*>(destPtr), data);              // Store 16 bytes
                srcPtr += 16;                                           // Advance source pointer
                destPtr += 16;                                          // Advance destination pointer
                size -= 16;                                             // Decrease remaining size
            }

            // Copy remaining bytes
            while (size > 0) {
                *destPtr++ = *srcPtr++;                                // Copy remaining bytes
                size--;
            }

#if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_DEBUG, L"SSE2-optimized memory copy completed");
#endif
        }
        else {
            // Use standard copy for small sizes (compiler will optimize)
            memcpy(dest, src, size);                                   // Standard library for small copies
        }
    }
    catch (...) {
        debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"Exception in optimized memory copy - falling back to memcpy");

        // Fallback to standard memory copy on any error
        memcpy(dest, src, size);                                       // Safe fallback implementation
    }
}
#else
// Fallback implementation for non-Windows or non-x64 platforms
void GamingAI::FastMemoryCopy(void* dest, const void* src, size_t size) const {
    // Use standard library function on unsupported platforms
    memcpy(dest, src, size);                                           // Cross-platform compatibility
}
#endif

// High-performance data processing using SSE2 intrinsics
#if defined(PLATFORM_WINDOWS) && defined(_M_X64)
uint32_t GamingAI::FastDataChecksum(const uint8_t* data, size_t size) const {
    #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_DEBUG, L"Calculating fast checksum - Size: %zu bytes", size);
    #endif

    try {
        uint32_t checksum = 0;

        if (size >= 16) {
            const uint8_t* dataPtr = data;                             // Pointer to current data position
            size_t remainingSize = size;                               // Track remaining bytes to process

            // Process 16 bytes at a time using SSE2 intrinsics
            while (remainingSize >= 16) {
                __m128i dataChunk = _mm_loadu_si128(reinterpret_cast<const __m128i*>(dataPtr)); // Load 16 bytes

                // Sum bytes using horizontal add operations
                __m128i zero = _mm_setzero_si128();                    // Create zero vector for SAD operation
                __m128i sad = _mm_sad_epu8(dataChunk, zero);           // Sum of absolute differences (byte sum)

                // Extract the sum from the SSE register
                uint32_t chunkSum = static_cast<uint32_t>(_mm_cvtsi128_si32(sad)); // Extract low 32 bits
                checksum += chunkSum;                                  // Add to running checksum

                dataPtr += 16;                                         // Advance data pointer
                remainingSize -= 16;                                   // Decrease remaining size
            }

            // Process remaining bytes with standard loop
            while (remainingSize > 0) {
                checksum += *dataPtr++;                                // Add each remaining byte
                remainingSize--;                                       // Decrease counter
            }

            #if defined(_DEBUG_GAMINGAI_) && defined(_DEBUG)
                debug.logDebugMessage(LogLevel::LOG_DEBUG, L"SSE2-optimized checksum calculated: 0x%08X", checksum);
            #endif
        }
        else {
            // Process small data sizes with simple loop
            for (size_t i = 0; i < size; ++i) {
                checksum += data[i];                                   // Simple byte summation for small data
            }
        }

        return checksum;                                               // Return calculated checksum
    }
    catch (...) {
        debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"Exception in optimized checksum - using fallback");

        // Fallback to MathPrecalculation hash function on error
        return FAST_MATH.FastFNV1aHash(data, size);                   // Safe fallback using existing hash
    }
}
#else
// Fallback implementation for non-Windows or non-x64 platforms
uint32_t GamingAI::FastDataChecksum(const uint8_t* data, size_t size) const {
    // Use MathPrecalculation hash function on unsupported platforms
    return FAST_MATH.FastFNV1aHash(data, size);                       // Cross-platform compatibility
}
#endif

#pragma warning(pop)

// Pick a combined threat budget, rather than rounding every enemy family up to
// one (which would keep almost the entire roster after an 85% reduction).
uint64_t GamingAI::SelectThreatBudget(int count, float pressure, uint32_t seed)
{
    count = (std::clamp)(count, 0, 64);
    if (!count) return 0;
    const int budget = (std::clamp)(static_cast<int>(std::lround(count * (std::clamp)(pressure, 0.0f, 1.0f))), 1, count);
    std::array<int, 64> order{}; for (int i = 0; i < count; ++i) order[i] = i;
    uint64_t selected = 0;
    for (int i = 0; i < budget; ++i)
    {
        MyRandomizer::LcgStep(seed);
        const int j = i + static_cast<int>(seed % static_cast<uint32_t>(count - i));
        std::swap(order[i], order[j]); selected |= uint64_t(1) << order[i];
    }
    return selected;
}

// Outdoor keep-away rule: while inside the safety margin, no tangential border
// crawl is accepted. A displaced actor may still move strictly inward to recover.
bool GamingAI::NavigationStepAllowed(float fromX, float fromY, float toX, float toY, float width, float height, float margin)
{
    if (!std::isfinite(toX) || !std::isfinite(toY) || toX < 1 || toY < 1 || toX >= width - 1 || toY >= height - 1) return false;
    const float before = (std::min)((std::min)(fromX, fromY), (std::min)(width - fromX, height - fromY));
    const float after = (std::min)((std::min)(toX, toY), (std::min)(width - toX, height - toY));
    return after >= margin || after > before + 0.001f;
}
// Board games retain their existing rule engines and private search workers.
// GamingAI supplies strategic move ordering and acknowledges both the proposed
// move and the move actually committed against the current position hash.
bool GamingAI::FullBoardStrength(int iq) { return iq >= 160; }
int GamingAI::BoardSlot(int scene) { return (scene>=33 && scene<=35) ? scene-33 : (scene==kBoardSceneGo ? 3 : -1); }
// ---- GO policy.  Everything that decides HOW a Go move is valued lives here; the game only measures facts (see AIGoMoveFacts) and searches.
// The value is built from three layers: (1) tactics that are always true (capture, rescue a group in atari, never fill an own eye, avoid self-atari), (2) the strategic GOAL chosen by
// RequestBoardStrategy (Develop = opening: corners, sides and star points far from other stones; Initiative = middle game: contact and influence; KingSafety = defend: connect and
// keep liberties; Endgame = yose: boundary moves where both colours meet) and (3) the opponent's own character (aggression / positional / tactics / endgame / risk) plus what the
// history has LEARNED about the human (a capture-happy human makes us defend, a centre-hungry one makes us take the edges and corners).  Integer maths only: it runs for hundreds of
// candidates per search node on the worker thread.
int GamingAI::ScoreGoMove(const AIBoardPlan& plan, const AIGoMoveFacts& f, const AIGoStyle& st)
{
    if (f.isPass) return plan.goal==AIBoardGoal::Endgame ? -20 : -400;           // passing is only worth looking at when the board is settled
    if (f.fillsOwnEye) return -600;                                              // filling an own eye kills the group's life
    const int tact=st.tact, aggr=st.aggr, posi=st.posi, endg=st.endg, risk=st.risk;
    const bool defend=plan.humanCaptureRate>0.30f, edgeHuman=plan.humanCentreRate<0.45f;
    int v=0;
    v+=f.captured*(60+tact*40/100);                                              // capturing is always attractive
    v+=f.ownSaved*((45+tact*30/100)*(defend?13:10)/10);                          // rescuing a group from atari (more so against a human who captures a lot)
    v+=f.enemyAtari*(20+aggr*25/100+tact*10/100);                                // putting an enemy group in atari
    if (f.selfAtari && f.captured==0) v-=140-risk*60/100;                        // handing the enemy a capture (the bold ones accept it more often)
    else if (f.libertiesAfter<=2 && f.captured==0) v-=20;
    v+=f.connects*(6+(defend?6:0));                                              // joining groups makes them harder to attack
    if (f.koTake) v-=15;                                                         // retaking a ko right away is rarely best
    const int line=f.lineFromEdge;
    switch (plan.goal)
    {
    case AIBoardGoal::Develop:                                                   // opening: third / fourth line, star points, empty surroundings
        v+=(line==3||line==4)?(posi/4+22):(line==2?4:(line==1?-30:6));
        if (f.starPoint) v+=24;
        v+=f.emptyAround*(edgeHuman?1:2);
        if (edgeHuman) v+=static_cast<int>(f.centre*10.0f); else v+=(line<=4?8:0);
        v-=f.nearEnemy>0&&f.nearOwn==0&&f.emptyAround<10?10:0;
        break;
    case AIBoardGoal::Initiative:                                                // middle game: touch the enemy while staying connected to something
        v+=f.nearEnemy*(3+aggr*4/100)+f.nearOwn*2+static_cast<int>(f.centre*(10.0f+aggr*0.12f));
        if (line==1) v-=24; else if (line==2) v-=6;
        break;
    case AIBoardGoal::KingSafety:                                                // defend: liberties and company
        v+=f.libertiesAfter*3+f.nearOwn*4+(f.nearEnemy>0?4:0);
        if (line==1) v-=14;
        break;
    default:                                                                     // endgame: boundary moves where the colours meet
        v+=(f.nearOwn>0&&f.nearEnemy>0)?(18+endg*14/100):(f.nearEnemy>0||f.nearOwn>0?4:-8);
        if (f.emptyAround>=14) v-=6;
        break;
    }
    return v;
}
// Should the AI pass?  When the opponent has just passed, the game ends if our own estimated win rate says we are ahead (otherwise we play on and try to win the count); in the
// endgame we pass when nothing on the board has a positive priority; the hard cap on the length of a game ends it for good.
bool GamingAI::ShouldPassGo(const AIBoardPlan& plan, bool opponentPassed, float winRate, int bestPrior, int moveNumber, int boardSize)
{
    if (moveNumber>=boardSize*boardSize*2) return true;                          // a game never runs on forever
    if (opponentPassed) return winRate>=0.55f;
    return plan.goal==AIBoardGoal::Endgame && bestPrior<=0 && winRate>=0.5f;
}
// ---- HEARTS policy.  The game (Hearts*.inl) only reports facts - the legal plays, the trick so far, the scores, which cards are gone - and executes the answer; every decision on HOW
// a card is valued lives here.  The aim is to take no points: follow suit as low as the trick allows, shed the dangerous cards (queen of spades "Rickety Kate", the high spades, the high
// hearts) onto other players whenever the rules let us discard, and create voids so that later discards are possible.  Difficulty scales the noise added to every value (EASY plays
// a random legal card now and then); HARD and EXPERT also count the cards already played to judge whether a card can still be overtaken.  Integer maths only; no allocation.
namespace
{
    inline int HtSuit(int c) { return c / 13; }
    inline int HtRank(int c) { return c % 13; }
    inline int HtPts(int c) { return (c == kHeartsJackHearts) ? 5 : ((c / 13 == 3) ? 1 : (c == kHeartsQueenSpades ? 13 : 0)); }      // must match HtPointsOf in HeartsCore.inl
    // A pseudo-random value in [-amp, +amp] for candidate i, derived from the caller's single random number (golden-ratio stepping spreads the candidates).
    inline int HtNoise(float base, int i, int amp)
    {
        if (amp <= 0) return 0;
        float n = base + 0.6180339f * static_cast<float>(i + 1); n -= std::floor(n);
        return static_cast<int>((n - 0.5f) * 2.0f * static_cast<float>(amp));
    }
}
int GamingAI::ChooseHeartsCard(const AIHeartsFacts& f)
{
    const int level = f.difficulty < 0 ? 0 : (f.difficulty > 3 ? 3 : f.difficulty);
    int suitCount[4] = { 0, 0, 0, 0 }; bool haveQS = false, haveHighSpade = false;
    for (int i = 0; i < f.handN; ++i)
    {
        const int c = f.hand[i]; ++suitCount[HtSuit(c)];
        if (c == kHeartsQueenSpades) haveQS = true;
        if (HtSuit(c) == 2 && HtRank(c) >= 11) haveHighSpade = true;
    }
    const bool qsGone = ((f.playedMask >> kHeartsQueenSpades) & 1ull) != 0;
    int curHigh = -1;                                                              // the rank currently winning the trick (led suit only)
    for (int k = 0; k < f.trickN; ++k) if (HtSuit(f.trick[k]) == f.ledSuit && HtRank(f.trick[k]) > curHigh) curHigh = HtRank(f.trick[k]);
    const int careful = 10 + f.myScore / 10;                                       // the closer to 101, the more a point costs
    const int noiseAmp = (level == 0) ? 70 : (level == 1 ? 28 : (level == 2 ? 10 : 0));
    // EASY blunders: a quarter of its plays are a random legal card.
    if (level == 0 && f.noise > 0.75f)
    {
        int legal[18], ln = 0; for (int i = 0; i < f.handN; ++i) if ((f.legalMask >> i) & 1u) legal[ln++] = i;
        if (ln > 0) { float n = f.noise * 97.0f; n -= std::floor(n); return legal[static_cast<int>(n * static_cast<float>(ln)) % ln]; }
    }
    int best = -1, bestVal = -1000000;
    for (int i = 0; i < f.handN; ++i)
    {
        if (!((f.legalMask >> i) & 1u)) continue;
        const int c = f.hand[i], s = HtSuit(c), r = HtRank(c), pts = HtPts(c);
        // how many cards of this suit that are higher than c are still out there (not played, not mine, not in the trick): 0 = nothing can overtake c
        int higher = 0;
        if (level >= 2) for (int rr = r + 1; rr < 13; ++rr)
        {
            const int id = s * 13 + rr; bool mine = false;
            for (int j = 0; j < f.handN; ++j) if (f.hand[j] == id) { mine = true; break; }
            for (int k = 0; k < f.trickN && !mine; ++k) if (f.trick[k] == id) mine = true;
            if (!mine && !((f.playedMask >> id) & 1ull)) ++higher;
        }
        int v = 0;
        if (f.ledSuit < 0)                                                         // LEADING: low cards of a safe suit; hearts only when forced; spades only if Kate is not a danger to us
        {
            if (s == 3) v = 15 - r * 2;
            else if (s == 2)
            {
                v = 55 - r * 3;
                if (haveQS && !qsGone) v -= 45; else if (haveHighSpade && !qsGone) v -= 15; else if (!qsGone) v += 8;   // a low spade lead can flush Kate out of someone else's hand
                if (c == kHeartsQueenSpades) v -= 300;
            }
            else v = 70 - r * 4 + (suitCount[s] <= 2 ? 6 : 0);
        }
        else if (s == f.ledSuit)                                                   // FOLLOWING SUIT
        {
            if (r < curHigh)                                                       // cannot win the trick: the highest card that is still safe goes (shed the big ones)
            {
                v = 100 + r;
                if (c == kHeartsQueenSpades) v += 120;                              // Kate under a higher spade: the best moment to be rid of her
            }
            else if (f.playersLeft == 0)                                           // last to act and winning: the trick (and its points) is ours for certain
            {
                const int take = f.pointsOnTable + pts;
                v = 60 - take * careful + (take == 0 ? r : 0);
                if (c == kHeartsQueenSpades) v -= 400;
            }
            else                                                                   // winning for now but others may still overtake: dislike points on the table
            {
                v = 45 - f.pointsOnTable * 14 - r * 2 - pts * 14;
                if (c == kHeartsQueenSpades) v -= 400;
                if (level >= 2) { if (higher == 0) v -= f.pointsOnTable * 10 + 10; else v += (higher > 4 ? 4 : higher) * 3; }
                if (s == 2 && r >= 11 && !qsGone && !haveQS) v -= 18;              // the ace or king of spades before Kate is out invites her onto us
            }
        }
        else                                                                       // VOID IN THE LED SUIT: discard - Kate first, then the highest hearts, then dangerous or lone cards
        {
            if (c == kHeartsQueenSpades) v = 400;
            else if (s == 3) v = 150 + r * 4 + (c == kHeartsJackHearts ? 60 : 0);       // the 5-point Jack of Hearts is the next thing to dump after Kate
            else
            {
                v = 40 + r * 2;
                if (level >= 1 && suitCount[s] <= 2) v += 12 - suitCount[s] * 4;   // empty a short suit: more discards later
                if (s == 2 && r >= 11 && !qsGone) v += 30;                          // the high spades are a liability while Kate is out
            }
        }
        v += HtNoise(f.noise, i, noiseAmp);
        if (v > bestVal) { bestVal = v; best = i; }
    }
    if (best < 0) for (int i = 0; i < f.handN; ++i) if ((f.legalMask >> i) & 1u) { best = i; break; }      // (a policy must always answer)
    return best < 0 ? 0 : best;
}
void GamingAI::ChooseHeartsPass(const AIHeartsPassFacts& f, int out[3])
{
    const int level = f.difficulty < 0 ? 0 : (f.difficulty > 3 ? 3 : f.difficulty);
    const int noiseAmp = (level == 0) ? 60 : (level == 1 ? 24 : (level == 2 ? 8 : 0));
    int suitCount[4] = { 0, 0, 0, 0 }; bool haveQS = false;
    for (int i = 0; i < f.handN; ++i) { ++suitCount[HtSuit(f.hand[i])]; if (f.hand[i] == kHeartsQueenSpades) haveQS = true; }
    int val[18];
    for (int i = 0; i < f.handN && i < 18; ++i)
    {
        const int c = f.hand[i], s = HtSuit(c), r = HtRank(c); int v;
        if (c == kHeartsQueenSpades) v = (suitCount[2] >= 5) ? 20 : 200;           // Kate goes unless she is guarded by many low spades
        else if (s == 2) { v = (r >= 11) ? 80 : (r >= 8 ? 20 : 0); if (suitCount[2] >= 5 && !haveQS) v -= 40; }
        else if (s == 3) v = (r >= 9) ? 60 + r * 3 + (c == kHeartsJackHearts ? 40 : 0) : (r >= 6 ? 25 : 5);      // high hearts (the Jack of Hearts worst of all) are liabilities, low ones are harmless
        else v = r * 3 + (suitCount[s] <= 2 ? 35 : 0);                            // high cards, and the cards of a short suit (so the suit can be emptied)
        val[i] = v + HtNoise(f.noise[i], i, noiseAmp);
    }
    bool used[18] = {};
    for (int k = 0; k < 3; ++k)
    {
        int bi = -1;
        for (int i = 0; i < f.handN && i < 18; ++i) if (!used[i] && (bi < 0 || val[i] > val[bi])) bi = i;
        out[k] = bi < 0 ? k : bi; if (bi >= 0) used[bi] = true;
    }
}
// ---- DOMINION (RTS) master AI strategy (see AIRtsFacts in GamingAI.h).  Pure and allocation-free: a few small arrays and loops, called about once a second.
AIRtsPlan GamingAI::PlanRtsStrategy(const AIRtsFacts& f)
{
    AIRtsPlan p;
    const int lv = (std::max)(1, f.level), style = (std::min)((std::max)(f.style, 0), 2), diff = (std::min)((std::max)(f.difficulty, 0), 3);
    auto cnt = [&](int k) { return f.have[k] + f.building[k]; };
    // ---- how many of each kind the commander wants at this level (the CITY, the ARSENAL and the DEFENCES) ----
    int want[kAiRtsBCount] = {};
    // MINE EVERYTHING: the commander wants an extractor on every free mining spot near its base (the game reports how many remain), not just a level-scaled handful.  Extractors are the first
    // entry of the city list, so the economy is claimed before the army grows; spots out of reach simply stay "blocked" and are skipped.
    want[kAiRtsExtractor] = (std::min)((std::max)(3 + lv / 2 + (style == 0 ? 1 : 0), cnt(kAiRtsExtractor) + f.freeMines), 16);
    want[kAiRtsRefinery]  = (lv >= 2) ? (std::min)(1 + lv / 3, 4) : 0;
    const bool crowded = f.unitsTotal + 8 >= f.unitCap;                                                       // near the unit limit: supply depots first
    want[kAiRtsDepot]     = (std::max)((std::min)(lv / 3, 3), crowded ? (std::min)(cnt(kAiRtsDepot) + 1, 6) : 0);
    want[kAiRtsCityHall]  = (lv >= 3) ? (std::min)(1 + lv / 5, 3) : 0;
    want[kAiRtsBarracks]  = (std::min)(1 + lv / 2 + (style == 2 ? 1 : 0), 4);
    want[kAiRtsFactory]   = (std::min)(1 + lv / 3 + (style == 2 ? 1 : 0), 3);
    want[kAiRtsAirfield]  = (lv >= 2) ? (std::min)(1 + lv / 6, 2) : 0;
    want[kAiRtsAcademy]   = (lv >= 4) ? 1 : 0;
    want[kAiRtsHelipad]   = (lv >= 4) ? 1 : 0;
    // THE NUCLEAR PROGRAMME: from level 2, or late in a first level.  Easy commanders wait until level 4.  A silo needs the tech center, so wanting one pulls the tech center forward.
    const bool nukeWanted = (diff == 0) ? (lv >= 4) : (lv >= 2 || f.time > RtsNukeHoldSeconds(lv, diff));
    want[kAiRtsTech]      = (lv >= 4 || nukeWanted) ? 1 : 0;
    want[kAiRtsSilo]      = nukeWanted ? 1 : 0;
    // the fourth wave of buildings: heavier defences, three new arsenals and three income buildings
    want[kAiRtsPillbox]   = (lv >= 2) ? (std::min)(lv / 2 + 1, 4) : 0;
    want[kAiRtsHowitzer]  = (lv >= 4) ? (std::min)(lv / 4, 2) : 0;
    want[kAiRtsSam]       = (lv >= 4) ? (std::min)(lv / 5 + (f.enemyAirShare > 0.3f ? 1 : 0), 3) : 0;
    want[kAiRtsTesla]     = (lv >= 5) ? (std::min)(lv / 5, 3) : 0;
    want[kAiRtsLaser]     = (lv >= 6) ? (std::min)(lv / 6, 2) : 0;
    want[kAiRtsSpecOps]   = (lv >= 5) ? 1 : 0;
    want[kAiRtsMechBay]   = (lv >= 5) ? 1 : 0;
    want[kAiRtsAirbase]   = (lv >= 7) ? 1 : 0;
    want[kAiRtsTrade]     = (lv >= 4) ? 1 : 0;
    want[kAiRtsFoundry]   = (lv >= 4) ? 1 : 0;
    want[kAiRtsFusion]    = (lv >= 6) ? 1 : 0;
    want[kAiRtsArmory]    = (lv >= 4) ? (std::min)(1 + lv / 8, 3) : 0;
    want[kAiRtsHangar]    = (lv >= 6) ? (std::min)(1 + lv / 10, 2) : 0;
    want[kAiRtsPower]     = (lv >= 3) ? (std::min)(1 + lv / 7, 2) : 0;
    want[kAiRtsDroneHub]  = (lv >= 5) ? 1 : 0;
    want[kAiRtsShield]    = (lv >= 5) ? (std::min)(1 + lv / 9 + (f.underThreat ? 1 : 0), 3) : 0;
    want[kAiRtsSiegeWorks]= (lv >= 6) ? (std::min)(1 + lv / 10, 2) : 0;
    const int threatBoost = f.underThreat ? 2 : 0, airBoost = (f.enemyAirShare > 0.3f) ? 2 : 0;
    want[kAiRtsTurret]    = (std::min)(1 + lv + (style == 0 ? 1 : 0) + threatBoost, 8);
    want[kAiRtsWatch]     = (lv >= 2) ? (std::min)(lv + threatBoost, 6) : 0;
    want[kAiRtsAABattery] = (std::min)(lv / 2 + airBoost, 5);
    want[kAiRtsBunker]    = (lv >= 2) ? (std::min)(lv / 2 + threatBoost / 2, 4) : 0;
    want[kAiRtsMissile]   = (lv >= 5) ? (std::min)(lv / 3, 3) : 0;
    want[kAiRtsRepair]    = 1;
    want[kAiRtsHospital]  = (lv >= 3) ? 1 : 0;
    want[kAiRtsSensor]    = (lv >= 3) ? 1 : 0;
    // ---- the three investment classes, each an ordered priority list (the first entry with a deficit that can be built is chosen) ----
    static const int kCity[] = { kAiRtsExtractor, kAiRtsDepot, kAiRtsRefinery, kAiRtsCityHall, kAiRtsPower, kAiRtsTrade, kAiRtsFoundry, kAiRtsFusion };
    static const int kArs[]  = { kAiRtsBarracks, kAiRtsFactory, kAiRtsAirfield, kAiRtsAcademy, kAiRtsTech, kAiRtsArmory, kAiRtsHelipad, kAiRtsDroneHub, kAiRtsHangar, kAiRtsSiegeWorks, kAiRtsMissile, kAiRtsSpecOps, kAiRtsMechBay, kAiRtsAirbase };
    static const int kDef[]  = { kAiRtsTurret, kAiRtsBunker, kAiRtsAABattery, kAiRtsWatch, kAiRtsShield, kAiRtsRepair, kAiRtsHospital, kAiRtsSensor,
                                 kAiRtsPillbox, kAiRtsHowitzer, kAiRtsSam, kAiRtsTesla, kAiRtsLaser };
    auto deficit = [&](int k) { return (std::max)(0, want[k] - cnt(k)); };
    float def[3] = { 0, 0, 0 };
    for (int k : kCity) def[0] += static_cast<float>(deficit(k));
    for (int k : kArs)  def[1] += static_cast<float>(deficit(k));
    for (int k : kDef)  def[2] += static_cast<float>(deficit(k));
    // style weights: the builder invests in the city and the walls, the rusher in the arsenal; a threat at the gates pushes defences up; a full stockpile means "spend it on the army"
    static const float kW[3][3] = { { 1.5f, 0.8f, 1.1f }, { 1.0f, 1.0f, 1.0f }, { 0.8f, 1.5f, 0.7f } };
    float score[3];
    for (int c = 0; c < 3; ++c) score[c] = def[c] * kW[style][c];
    if (f.underThreat) score[2] *= 3.0f;
    if (f.gold > 600.0f) score[1] *= 1.4f; else if (f.gold < 90.0f) score[0] *= 1.5f;                          // rich: arm; poor: dig
    // the opening is fixed: two extractors, then a barracks, whatever the weights say
    int order[3] = { 0, 1, 2 };
    if (cnt(kAiRtsExtractor) < 2 && deficit(kAiRtsExtractor) > 0) { order[0] = 0; order[1] = 1; order[2] = 2; }
    else if (cnt(kAiRtsBarracks) < 1) { order[0] = 1; order[1] = 0; order[2] = 2; }
    else { for (int a = 0; a < 2; ++a) for (int b = a + 1; b < 3; ++b) if (score[order[b]] > score[order[a]]) std::swap(order[a], order[b]); }
    const int* lists[3] = { kCity, kArs, kDef };
    const int  sizes[3] = { static_cast<int>(sizeof(kCity) / sizeof(int)), static_cast<int>(sizeof(kArs) / sizeof(int)), static_cast<int>(sizeof(kDef) / sizeof(int)) };
    // The silo is dear and would starve in the ordinary priority lists, so it is decided first: build it the moment it can be paid for, otherwise (with the base quiet and an army
    // standing) put money aside for it.  The same reserve is held while a finished silo waits for its warhead.
    if (nukeWanted && deficit(kAiRtsSilo) > 0 && f.unlocked[kAiRtsSilo] && !f.blocked[kAiRtsSilo])
    {
        if (f.affordable[kAiRtsSilo]) { p.build = kAiRtsSilo; p.focus = 1; }
        else if (!f.underThreat && f.armyUnits >= 6 && cnt(kAiRtsExtractor) >= 2) { p.reserve = true; p.saving = true; p.focus = 1; }
    }
    if (f.siloNeedsWarhead && !f.underThreat && f.armyUnits >= 4) p.reserve = true;
    for (int oi = 0; oi < 3 && p.build < 0 && !p.saving; ++oi)
    {
        const int c = order[oi];
        for (int i = 0; i < sizes[c]; ++i)
        {
            const int k = lists[c][i];
            if (deficit(k) <= 0 || !f.unlocked[k] || f.blocked[k]) continue;
            p.focus = c;
            if (f.affordable[k]) p.build = k; else p.saving = true;                                         // can't pay yet: keep the money rather than spend it on something less important
            break;
        }
    }
    // ---- THE FULL BUILD-OUT.  The level-scaled wants above gate the advanced buildings behind the level number.  When the commander has nothing else to build (not saving, not under threat) it
    // keeps growing its base anyway: one of every unlocked building kind (economy first, then arsenals, then defences), then a second of every unit producer.  This is also what the attack
    // decision measures ("buildout"): the first wave does not leave until the base is mostly complete or the deadline below passes. ----
    static const int kFull[] = { kAiRtsExtractor, kAiRtsDepot, kAiRtsRefinery, kAiRtsPower, kAiRtsCityHall, kAiRtsTrade, kAiRtsFoundry, kAiRtsFusion,
                                 kAiRtsBarracks, kAiRtsFactory, kAiRtsAirfield, kAiRtsTech, kAiRtsAcademy, kAiRtsArmory, kAiRtsHelipad, kAiRtsDroneHub, kAiRtsHangar, kAiRtsSpecOps, kAiRtsMechBay, kAiRtsSiegeWorks, kAiRtsAirbase,
                                 kAiRtsRepair, kAiRtsHospital, kAiRtsSensor, kAiRtsTurret, kAiRtsAABattery, kAiRtsBunker, kAiRtsWatch, kAiRtsShield, kAiRtsPillbox, kAiRtsMissile, kAiRtsSam, kAiRtsTesla, kAiRtsLaser, kAiRtsHowitzer };
    static const int kProducers[] = { kAiRtsBarracks, kAiRtsFactory, kAiRtsAirfield, kAiRtsHelipad, kAiRtsArmory, kAiRtsAcademy };
    int fullWant = 0, fullHave = 0;
    for (int k : kFull) if (f.unlocked[k]) { ++fullWant; if (cnt(k) > 0) ++fullHave; }
    const float buildout = fullWant > 0 ? static_cast<float>(fullHave) / static_cast<float>(fullWant) : 1.0f;
    if (p.build < 0 && !p.saving && !f.underThreat)
    {
        for (int k : kFull)
        {
            if (cnt(k) >= 1 || !f.unlocked[k] || f.blocked[k]) continue;
            p.focus = (k == kAiRtsExtractor || k == kAiRtsDepot || k == kAiRtsRefinery || k == kAiRtsPower || k == kAiRtsCityHall || k == kAiRtsTrade || k == kAiRtsFoundry || k == kAiRtsFusion) ? 0 : 1;
            if (f.affordable[k]) p.build = k; else p.saving = true;
            break;
        }
        if (p.build < 0 && !p.saving && f.unitsTotal + 10 < f.unitCap)                  // everything stands once: add a second production building so the army grows faster
            for (int k : kProducers)
            {
                if (cnt(k) >= 2 || !f.unlocked[k] || f.blocked[k]) continue;
                p.focus = 1; if (f.affordable[k]) p.build = k; else p.saving = true;
                break;
            }
    }
    // ---- when to attack: the army must outweigh what the player is believed to field by a margin that depends on the style and difficulty, and the last wave must be a while ago ----
    static const float kDiffPow[4] = { 1.25f, 1.0f, 0.85f, 0.7f }, kDiffGap[4] = { 1.3f, 1.0f, 0.85f, 0.7f }, kStyleRatio[3] = { 1.6f, 1.25f, 0.95f };
    const float floorPower = (30.0f + 22.0f * static_cast<float>(lv)) * kDiffPow[diff];
    const float required = (std::max)(floorPower, f.enemyPower * kStyleRatio[style] * kDiffPow[diff] + f.enemyDefensePower * 0.85f);
    const float gap = (std::max)(14.0f, 30.0f - 2.0f * static_cast<float>(lv)) * kDiffGap[diff] * (style == 2 ? 0.8f : (style == 0 ? 1.2f : 1.0f));
    // STRIKE AT THE EARLIEST MOMENT: nothing marches until the player has been located; the FIRST wave then leaves as soon as a raiding force stands (no waiting period), and later
    // waves follow after a short regroup.  A weak or crumbling opponent is hit at once with whatever is already enough to hurt.
    // ENLARGE FIRST: a wave only leaves once the army is MASSED (a size that grows with the level, up to 60% of the unit cap) and the base is mostly built out; units, aircraft and drones keep
    // being produced meanwhile.  Deadlines stop a stalemate: a full unit cap, or a timeout that shortens with the difficulty, releases the wave anyway.  A clearly weak foe is still hit early.
    const bool first = f.wavesSent == 0;
    const int  massMin = (std::min)(10 + 4 * lv + 2 * diff, (std::max)(10, f.unitCap * 6 / 10));
    const bool massed = f.armyUnits >= massMin, builtUp = buildout >= 0.75f || f.time > 480.0f - 60.0f * static_cast<float>(diff);
    const bool nearCap = f.unitsTotal + 6 >= f.unitCap, timedOut = f.time > 900.0f - 90.0f * static_cast<float>(diff);
    const bool released = (massed && builtUp) || nearCap || timedOut;
    const bool ready = f.armyUnits >= 3 && f.armyPower >= required * (first ? 0.8f : 1.0f) && (first || f.sinceAttack >= gap) && released;
    const bool weakFoe = f.armyUnits >= 6 && f.armyPower >= floorPower * 0.5f && f.armyPower >= (f.enemyPower + f.enemyDefensePower * 0.85f) * 1.35f && f.sinceAttack >= gap * 0.5f;
    const bool opportunity = weakFoe || (f.enemyFortHp < 0.5f && f.armyPower >= required * 0.5f && f.sinceAttack >= gap * 0.4f);
    p.recall = f.underThreat;
    p.wantScouts = f.playerFound ? 1 : (lv >= 3 || diff >= 2 ? 3 : 2);
    p.press = f.playerFound && f.wavesSent > 0;
    if (f.playerFound && (ready || opportunity) && !(f.underThreat && f.armyPower < required * 1.3f))     // a threat at home delays the wave unless the army is clearly strong enough for both
    {
        p.attack = true;
        p.attackFraction = (f.armyPower >= required * 1.6f || opportunity || style == 2 || f.enemyDefensePower >= required * 0.45f) ? 1.0f : 0.75f; // concentrate the wave to break a known fortified position
    }
    p.antiAir = (std::min)(0.6f, 0.1f + f.enemyAirShare * 0.9f);
    return p;
}

int GamingAI::PickRtsScoutSector(const AIRtsScoutFacts& f)
{
    const float cell = (std::max)(1.0f, f.mapSize) / 8.0f;
    int best = -1; float bestScore = -1.0e9f;
    for (int k = 0; k < 64; ++k)
    {
        const uint64_t bit = uint64_t(1) << k;
        if (f.searched & bit) continue;
        const float x = (static_cast<float>(k % 8) + 0.5f) * cell, z = (static_cast<float>(k / 8) + 0.5f) * cell;
        const float fromHome = std::hypot(x - f.homeX, z - f.homeZ), fromUnit = std::hypot(x - f.unitX, z - f.unitZ);
        // Opponents start far from each other, so ground about two thirds of a map away is the most promising; a short trip is preferred; two scouts do not share a sector.
        float score = -std::fabs(fromHome - 0.68f * f.mapSize) - 0.55f * fromUnit;
        if (f.claimed & bit) score -= f.mapSize;
        if (score > bestScore) { bestScore = score; best = k; }
    }
    return best;
}

float GamingAI::RtsIntelSeconds(int level, int difficulty)
{
    static const float kIntel[4] = { 420.0f, 270.0f, 200.0f, 140.0f };
    const int d = (std::min)((std::max)(difficulty, 0), 3);
    return (std::max)(90.0f, kIntel[d] - 10.0f * static_cast<float>((std::max)(level, 1) - 1));
}

float GamingAI::RtsNukeHoldSeconds(int level, int difficulty)
{
    // Higher levels and harder settings shorten the grace period, never below two minutes.
    static const float kHold[4] = { 480.0f, 330.0f, 260.0f, 200.0f };
    const int d = (std::min)((std::max)(difficulty, 0), 3);
    return (std::max)(120.0f, kHold[d] - 12.0f * static_cast<float>((std::max)(level, 1) - 1));
}

AIRtsNukePlan GamingAI::PlanRtsNuke(const AIRtsNukeFacts& f)
{
    AIRtsNukePlan p;
    const int n = (std::min)((std::max)(f.count, 0), kAiRtsNukeMax);
    const float r2 = (std::max)(1.0f, f.radius * f.radius);
    // Every positive mark is tried as the epicentre.  O(n * n) over at most 160 marks, and only while a warhead is ready (once a second).
    for (int i = 0; i < n; ++i)
    {
        if (f.mark[i].value <= 0.0f) continue;
        float score = 0.0f;
        for (int k = 0; k < n; ++k)
        {
            const float dx = f.mark[k].x - f.mark[i].x, dz = f.mark[k].z - f.mark[i].z, d2 = dx * dx + dz * dz;
            if (d2 > r2) continue;
            // value falls off toward the rim; the commander's own assets weigh half as much again, so it avoids hitting itself
            const float w = 1.0f - 0.5f * (d2 / r2);
            score += f.mark[k].value * w * (f.mark[k].value < 0.0f ? 1.5f : 1.0f);
        }
        if (score > p.score) { p.score = score; p.x = f.mark[i].x; p.z = f.mark[i].z; }
    }
    p.launch = p.score >= 25.0f && f.time >= RtsNukeHoldSeconds(f.level, f.difficulty);
    return p;
}

// Unit ids mirror Dominion's RtUnitT enum.  Keeping the mix here means the game adapter only supplies current facts, pays the cost and queues the returned type.
int GamingAI::PlanRtsProduction(const AIRtsProductionFacts& f)
{
    switch (f.producer)
    {
    case kAiRtsBarracks:   return (f.rollB < f.antiAir) ? 31 : ((f.rollA < 0.18f) ? 1 : ((f.rollA < 0.43f) ? 8 : 0));   // rocket trooper against aircraft, medic, grenadier, rifleman
    case kAiRtsSpecOps:    return (f.rollA < 0.40f) ? 32 : ((f.rollA < 0.74f) ? 33 : 34);                              // mortar team, juggernaut, ghost operative
    case kAiRtsMechBay:    return (f.scouts < 1 || f.rollA < 0.28f) ? 35 : ((f.rollA < 0.74f || !f.hasPower) ? 36 : 37);  // strider, assault walker, titan
    case kAiRtsAirbase:    return (f.rollA < f.antiAir) ? 43 : ((f.rollB < 0.5f) ? 42 : 44);                           // strike jet, stealth bomber, tank buster
    case kAiRtsFactory:
        if (f.scouts < f.wantScouts) return 2;
        if (f.rollB < f.antiAir * 0.7f) return 12;
        if (f.enemyDefensePower >= 35.0f && f.rollA < 0.34f) return 4;                                             // artillery outranges most perimeter guns
        return (f.rollA < 0.30f) ? 3 : ((f.rollA < 0.46f) ? 4 : ((f.rollA < 0.62f) ? 13 : ((f.rollA < 0.78f) ? 27 : (f.hasTech ? 14 : 3))));
    case kAiRtsAirfield:   return (f.rollA < f.antiAir) ? 5 : ((f.rollB < 0.5f) ? 5 : 6);
    case kAiRtsAcademy:    return (f.rollA < 0.38f) ? 9 : ((f.rollA < 0.72f) ? 11 : (f.hasPower ? 26 : 9));
    case kAiRtsHelipad:    return (f.rollA < 0.60f) ? 15 : 21;
    case kAiRtsHangar:     return (f.rollA < f.antiAir) ? 18 : ((f.rollB < 0.40f) ? 17 : ((f.rollB < 0.70f && f.hasTech) ? 20 : 19));
    case kAiRtsArmory:     // flame trooper, railgun, machine gunner, tesla tank (needs power), flame tank, laser tank (needs the tech center)
        if (f.rollB < 0.45f) return (f.hasTech && f.rollA < 0.35f) ? 40 : ((f.hasPower && f.rollA < 0.65f) ? 38 : 39);
        return (f.hasTech && f.rollA < 0.35f) ? 23 : ((f.rollA < 0.68f) ? 22 : 25);
    case kAiRtsCityHall:   return (f.workers < 3) ? 7 : ((f.armyUnits < 6) ? 24 : -1);
    case kAiRtsDroneHub:   return 30;
    case kAiRtsSiegeWorks: return (f.rollA < 0.40f) ? 28 : ((f.rollA < 0.70f) ? 29 : 41);                              // siege tank, missile crawler, heavy howitzer
    default:               return -1;
    }
}

// ---- BACKGAMMON policy (see AIBackgammonFacts in GamingAI.h).  The game lists the positions every legal turn can end in; this scores them.  Values are scaled by 10 (one pip of race lead = 10).
// The terms are the classic ones: the pip count (the race), checkers on the bar, exposed blots (weighted by how many opposing checkers could hit them), made points (home board, blocking
// the opponent's entry, anchors) and primes (an unbroken row of made points).  Weaker levels add noise and count blots less; no allocation, every table is a small stack array. ----
int GamingAI::EvaluateBackgammon(const AIBgPosition& p, int side, int difficulty)
{
    const int level = difficulty < 0 ? 0 : (difficulty > 3 ? 3 : difficulty);
    // The position seen from `side`: mine[q] / opp[q] with q = 1..24 numbered so that my checkers move 24 -> 1 and the opponent's move 1 -> 24 (White's own numbering; Black is mirrored).
    int mine[26] = {}, opp[26] = {};
    for (int a = 1; a <= 24; ++a)
    {
        const int q = (side == 0) ? a : 25 - a, v = (side == 0) ? p.pt[a] : -p.pt[a];
        if (v > 0) mine[q] = v; else if (v < 0) opp[q] = -v;
    }
    const int myBar = p.bar[side], opBar = p.bar[1 - side], myOff = p.off[side], opOff = p.off[1 - side];
    int myPips = myBar * 25, opPips = opBar * 25, maxMine = myBar > 0 ? 25 : 0, minOpp = opBar > 0 ? 0 : 99;
    for (int q = 1; q <= 24; ++q)
    {
        myPips += mine[q] * q; opPips += opp[q] * (25 - q);
        if (mine[q] > 0 && q > maxMine) maxMine = q;
        if (opp[q] > 0 && q < minOpp) minOpp = q;
    }
    // Contact: some opposing checker is still behind one of mine (the bar counts as position 0 / 25).  Without contact nothing can be hit, so only the race matters (and it matters twice as much).
    const bool contact = (minOpp < maxMine);
    int v = (opPips - myPips) * (contact ? 10 : 20) + (myOff - opOff) * 5;
    if (!contact) return v;
    v += opBar * 90 - myBar * 110;                                                  // an opponent on the bar loses time; mine must enter first
    static const int kBlotCost[4] = { 0, 6, 10, 12 };                              // how much of an exposed blot's risk each level counts (tenths)
    int run = 0;                                                                    // length of the current row of made points (a prime)
    for (int q = 1; q <= 24; ++q)
    {
        if (mine[q] == 1 && kBlotCost[level] > 0)
        {
            int shot = 0;                                                           // a rough chance (%) that some opposing checker hits this blot: direct shots 1-6 away, combination shots 7-12
            for (int r = 0; r < q; ++r)
            {
                const int n = (r == 0) ? opBar : opp[r];                            // (an opposing checker on the bar enters at the start of the board, position 0)
                if (n <= 0) continue;
                const int d = q - r;
                shot += (d <= 6) ? 30 : (d <= 11 ? 11 : (d == 12 ? 3 : 0));
            }
            if (shot > 75) shot = 75;
            const int loss = (25 - q) + 8 + (q <= 6 ? 12 : 0);                      // pips lost when sent back, a tempo, and a hit in the home board is worse
            v -= shot * loss * kBlotCost[level] / 100;
        }
        if (mine[q] >= 2)
        {
            int b;
            if (q <= 6) b = 50 + (opBar > 0 ? 20 : 0);                              // a home-board point (also blocks the entry of a checker on the bar)
            else if (q <= 12) b = 25; else if (q <= 18) b = 15; else b = 35;        // bar-side points, mid points, an anchor in the opponent's home board
            v += b;
            if (mine[q] > 4) v -= (mine[q] - 4) * 15;                               // too many checkers on one point are wasted
            if (++run >= 3) v += 30;                                                // each point beyond the second in an unbroken row builds a prime
        }
        else run = 0;
    }
    return v;
}
int GamingAI::ChooseBackgammonTurn(const AIBackgammonFacts& f)
{
    if (!f.cand || f.candN <= 0) return 0;
    const int level = f.difficulty < 0 ? 0 : (f.difficulty > 3 ? 3 : f.difficulty);
    const int noiseAmp = (level == 0) ? 160 : (level == 1 ? 45 : (level == 2 ? 12 : 0));
    // EASY blunders: a fifth of its turns are a random legal play.
    if (level == 0 && f.noise > 0.8f) { float n = f.noise * 97.0f; n -= std::floor(n); return static_cast<int>(n * static_cast<float>(f.candN)) % f.candN; }
    int best = 0, bestVal = -2000000000;
    for (int i = 0; i < f.candN; ++i)
    {
        const int v = EvaluateBackgammon(f.cand[i], f.side, level) + HtNoise(f.noise, i, noiseAmp);
        if (v > bestVal) { bestVal = v; best = i; }
    }
    return best;
}
AIBoardPlan GamingAI::RequestBoardStrategy(int scene, uint64_t position, int iq, int moveNumber, int pieces, int purpose, bool demo)
{
    AIBoardPlan plan; plan.scene=scene; plan.position=position; plan.iq=iq;
    plan.moveNumber=moveNumber; plan.purpose=purpose; plan.demo=demo;
    if (BoardSlot(scene)<0 || !m_isInitialized.load()) return plan;
    const AIGameStrategy profile=m_gameHistory->Strategy(scene,1,demo);
    plan.humanCaptureRate=profile.boardCaptureRate; plan.humanCentreRate=profile.boardCentreRate;
    plan.goal=pieces<=12 ? AIBoardGoal::Endgame : (moveNumber<=8 ? AIBoardGoal::Develop
        : (profile.boardCaptureRate>.30f ? AIBoardGoal::KingSafety : AIBoardGoal::Initiative));
    plan.request=m_gameHistory->nextSequence.fetch_add(1);
    GameHistory::Event event;
    { std::lock_guard<std::mutex> lock(m_gameHistory->lifecycleMutex); event=m_gameHistory->Make(GameHistory::BoardRequest); }
    event.sequence=plan.request; event.frame.scene=scene; event.frame.demo=demo; event.board.plan=plan;
    plan.acknowledged=true; event.board.plan=plan;
    if (!m_gameHistory->Push(event)) plan.acknowledged=false;
    { std::lock_guard<std::mutex> lock(m_gameHistory->cacheMutex); m_gameHistory->boardStatus[BoardSlot(scene)]=AIBoardStatus(); m_gameHistory->boardStatus[BoardSlot(scene)].plan=plan; }
    return plan;
}
void GamingAI::OrderBoardMoves(const AIBoardPlan& plan, const AIBoardCandidate* moves, int count, int* order)
{
    count=(std::clamp)(count,0,512); if (!moves || !order) return;
    std::array<int,512> priority{};
    for (int i=0;i<count;++i)
    {
        const auto& m=moves[i]; order[i]=i;
        int value=(m.flags&2u ? 50 : 0)+(m.flags&4u ? 70 : 0)+(m.flags&1u ? 30+m.captured*2-m.piece : 0);
        if (plan.goal==AIBoardGoal::Develop) value+=(m.development?20:0)+static_cast<int>(m.centre*12.0f);
        else if (plan.goal==AIBoardGoal::KingSafety) value+=(m.flags&8u?30:0)+(m.flags&2u?10:0);
        else if (plan.goal==AIBoardGoal::Initiative) value+=static_cast<int>(m.centre*18.0f)+(m.flags&1u?10:0);
        else value+=(m.piece==1?12:0)+static_cast<int>(m.centre*8.0f);
        priority[i]=value;
    }
    std::sort(order,order+count,[&](int a,int b){return priority[a]!=priority[b]?priority[a]>priority[b]:a<b;});
}
bool GamingAI::AcknowledgeBoardSuggestion(const AIBoardPlan& plan, const AIBoardCandidate& move, int score, int depth, bool valid)
{
    if (BoardSlot(plan.scene)<0) return false;
    AIBoardStatus status; status.plan=plan; status.move=move; status.score=score; status.depth=depth; status.ready=valid;
    GameHistory::Event event;
    { std::lock_guard<std::mutex> lock(m_gameHistory->lifecycleMutex); event=m_gameHistory->Make(GameHistory::BoardSuggestion); }
    event.frame.scene=plan.scene; event.frame.demo=plan.demo; event.sequence=plan.request; event.board=status;
    const bool acknowledged=m_gameHistory->Push(event);
    { std::lock_guard<std::mutex> lock(m_gameHistory->cacheMutex); auto& cached=m_gameHistory->boardStatus[BoardSlot(plan.scene)];
        if (cached.plan.request==plan.request) { status.plan.acknowledged=acknowledged&&plan.acknowledged; cached=status; } }
    return acknowledged;
}
void GamingAI::RecordBoardMove(int scene, uint64_t before, uint64_t after, uint64_t request,
    const AIBoardCandidate& move, bool human, bool demo, bool applied)
{
    if (BoardSlot(scene)<0) return;
    AIBoardStatus status;
    { std::lock_guard<std::mutex> lock(m_gameHistory->cacheMutex); auto& cached=m_gameHistory->boardStatus[BoardSlot(scene)];
        status=cached;
        if (!request && human && cached.ready && before==cached.plan.position && move.from==cached.move.from && move.to==cached.move.to && move.promotion==cached.move.promotion) request=cached.plan.request;
        status.applied=applied; status.accepted=applied && before==status.plan.position && request!=0 && request==status.plan.request;
        status.observedPosition=before;
        status.move=move; status.resultingPosition=after; status.human=human;
        if (request && cached.plan.request==request) cached=status; }
    status.plan.scene=scene; if (!request) status.plan.position=before; status.plan.request=request; status.plan.demo=demo;
    GameHistory::Event event;
    { std::lock_guard<std::mutex> lock(m_gameHistory->lifecycleMutex); event=m_gameHistory->Make(GameHistory::BoardMove); }
    event.frame.scene=scene; event.frame.demo=demo; event.board=status; event.sequence=request; m_gameHistory->Push(event);
}
AIBoardStatus GamingAI::GetBoardStatus(int scene) const
{
    if (BoardSlot(scene)<0) return {};
    std::lock_guard<std::mutex> lock(m_gameHistory->cacheMutex); return m_gameHistory->boardStatus[BoardSlot(scene)];
}
void GamingAI::ResetBoardAdvisor(int scene)
{
    if (BoardSlot(scene)<0) return;
    std::lock_guard<std::mutex> lock(m_gameHistory->cacheMutex); m_gameHistory->boardStatus[BoardSlot(scene)]=AIBoardStatus();
}

// =============================================================================================================
// STREET THUG POLICE POLICY.  Pure functions of the facts the game supplies (see AIPoliceFacts / AIPoliceUnit).
// Heat -> wanted stars -> squad size; each unit gets a ROLE (pursue, intercept, block, flank, ram, surround, search, hold)
// from its slot in the squad.  The force gets SMARTER with the wanted level, the game level and what it has learned
// (AIPoliceMemory: the thug's usual heading and speed, and how often he has escaped), so it leads and cuts him off.
// =============================================================================================================
float GamingAI::PoliceHeatFor(AICrime crime, bool witnessed, int wanted)
{
    static const float base[11] = { 6.0f, 8.0f, 30.0f, 22.0f, 26.0f, 40.0f, 90.0f, 12.0f, 45.0f, 60.0f, 38.0f };       // per AICrime
    float h = base[static_cast<int>(crime)];
    if (!witnessed && crime != AICrime::Alarm && crime != AICrime::Robbery) h *= 0.25f;                                // nobody saw: a rumour, not a manhunt
    return h * (1.0f + 0.08f * static_cast<float>(wanted));                                                              // the more wanted he is, the faster it climbs
}
int GamingAI::PoliceWantedFromHeat(float heat)
{
    static const float t[5] = { 20.0f, 60.0f, 130.0f, 240.0f, 400.0f }; int w = 0;
    for (int i = 0; i < 5; ++i) if (heat >= t[i]) w = i + 1;
    return w;
}
int GamingAI::PoliceSquadSize(int wanted, int level, float aggression)
{
    static const int base[6] = { 0, 2, 4, 6, 8, 11 };
    const float n = static_cast<float>(base[wanted < 0 ? 0 : (wanted > 5 ? 5 : wanted)]) * (0.7f + 0.3f * aggression) + (wanted > 0 ? static_cast<float>(level) / 6.0f : 0.0f);
    return n < 0.0f ? 0 : (n > 14.0f ? 14 : static_cast<int>(n + 0.5f));
}
float GamingAI::PoliceLoseTime(int wanted, float aggression)
{
    const float t = (8.0f + 6.0f * static_cast<float>(wanted)) / (aggression < 0.4f ? 0.4f : aggression);                // seconds out of sight before a star falls
    return t;
}
void GamingAI::ObservePolice(AIPoliceMemory& m, const AIPoliceFacts& f, float dt)
{
    if (f.speed < 1.5f || f.wanted <= 0) return;
    const float len = std::sqrt(f.pvx * f.pvx + f.pvy * f.pvy); if (len < 0.01f) return;
    const float k = 1.0f - std::exp(-0.35f * dt);                                                                       // a slow average: habits, not twitches
    m.headX += (f.pvx / len - m.headX) * k; m.headY += (f.pvy / len - m.headY) * k;
    const float hl = std::sqrt(m.headX * m.headX + m.headY * m.headY); if (hl > 0.001f) { m.headX /= hl; m.headY /= hl; }
    m.avgSpeed += (f.speed - m.avgSpeed) * k; ++m.encounters;
    const float target = 0.06f * static_cast<float>(f.level) + 0.10f * static_cast<float>(m.losses);                      // sharper with the game level and with every escape
    m.cunning += ((target > 1.0f ? 1.0f : target) - m.cunning) * k;
}
long GamingAI::ObserveMissionProgress(AIMissionProgress& p, int completed, float distance, float work)
{
    bool advanced = completed > p.completed;
    if (advanced) { p.completed = completed; p.bestDistance = 1.0e9f; p.bestWork = 0; }
    if (std::isfinite(distance) && distance >= 0 && distance < p.bestDistance - 1.0f) {
        p.bestDistance = distance; advanced = true;
    }
    if (std::isfinite(work) && work > p.bestWork + 0.1f) { p.bestWork = work; advanced = true; }
    if (advanced) ++p.signature;
    return p.signature;
}

AIStreetVehicleOrder GamingAI::PlanStreetVehicleTask(AIStreetVehicleMemory& m, const AIStreetVehicleTask& f)
{
    AIStreetVehicleOrder order; const float dt = (std::clamp)(f.dt, 0.0f, 0.1f);
    m.enterLock = (std::max)(0.0f, m.enterLock - dt); m.rideHold = (std::max)(0.0f, m.rideHold - dt);
    // Observe actual game transitions rather than button requests. A completed exit
    // locks out every ordinary re-entry long enough for the on-foot route to clear the
    // car. A new ride is held briefly so consecutive planner frames cannot eject it.
    if (m.wasInVehicle && !f.inVehicle) { m.enterLock = 8.0f; m.rideHold = 0.0f; m.vehicle = -1; }
    else if ((!m.wasInVehicle && f.inVehicle) || (f.inVehicle && f.vehicle != m.vehicle)) { m.rideHold = 4.0f; m.vehicle = f.vehicle; }
    // Delivering the marked car is the active mission. Ordinary wanted status
    // must not replace its destination with an endless sequence of flee points.
    order.recoverMarked = f.delivery && !f.markedVehicle;
    order.escape = !f.delivery && (f.hunted || f.escapeObjective);
    order.allowEnter = m.enterLock <= 0.0f || order.escape;
    order.allowExit = m.rideHold <= 0.0f;
    if (order.escape) order.pace = 2.0f;
    else if (f.delivery && f.markedVehicle) {
        order.pace = f.distance < 45.0f ? 0.55f : 1.3f;
        // Stop inside the completion region, with room for integration/braking
        // error. The old nine-metre stop lay outside the eight-metre garage.
        order.stop = f.distance < f.completionRadius * 0.7f;
    }
    // ABANDON A DYING CAR.  Smoke starts at half damage and the fire at 78 %%, after which the car burns down and blows up with the driver in it.  An ordinary car is given up at 58 %% damage - the bot
    // brakes to a stop (a car can only be left under 5 m/s) and gets out at once, whatever the ride commitment says, and does not take another damaged car; the marked job car is worth more, so it is
    // held until it is on fire (80 %%).  Not while escaping from the police at speed: the bot only leaves when it can stop, and the escape plan then picks another car.
    if (f.inVehicle && f.damage >= (f.markedVehicle ? 0.80f : 0.58f)) { order.abandon = true; order.stop = true; order.allowExit = true; order.escape = false; }
    m.wasInVehicle = f.inVehicle;
    return order;
}
AIStreetRampOrder GamingAI::PlanStreetRampRoute(AIStreetRampMemory& m, const AIStreetRampFacts& f,
    const AIStreetRampCandidate* candidates, int count)
{
    AIStreetRampOrder order; count = (std::clamp)(count, 0, 160); m.hold = (std::max)(0.0f, m.hold - (std::max)(0.0f, f.dt));
    if (!f.hasTarget || !candidates || count == 0) { m.candidate = -1; m.hold = 0; return order; }
    if (m.onFreeway != f.onFreeway) { m.candidate = -1; m.hold = 0; m.onFreeway = f.onFreeway; }
    if (!f.onFreeway && m.hold > 0 && m.candidate >= 0 && m.candidate < count && candidates[m.candidate].clear) {
        order.candidate = m.candidate; order.useRamp = true; return order;
    }
    float best = 1.0e30f; int pick = -1;
    for (int i = 0; i < count; ++i) {
        const AIStreetRampCandidate& c = candidates[i]; if (!c.clear) continue;
        // A ground car can only climb an ENTRANCE ramp; choosing an exit-only ramp made the driver pass beneath it and never reach the freeway.
        if (!f.onFreeway && !c.entry) continue;
        // Elevated travel is faster and avoids ground intersections. During an
        // escape, additional separation from police is independently valuable.
        // On the freeway the exit nearest the objective wins (distance still to drive after leaving
        // dominates), so the driver leaves the freeway as it nears the objective area.
        float score = f.onFreeway ? c.toRamp * 0.35f + c.goalDistance : c.toRamp + c.goalDistance * 0.55f;
        if (f.hunted) score -= (std::min)(120.0f, c.policeDistance) * 0.32f;
        if (score < best) { best = score; pick = i; }
    }
    if (pick < 0) return order;
    const AIStreetRampCandidate& chosen = candidates[pick];
    const bool faster = f.directDistance > 90.0f && best + 10.0f < f.directDistance;       // freeway traffic is about 1.8 x faster: use the ramps for any real distance
    const bool safer = f.hunted && chosen.toRamp < 105.0f && chosen.policeDistance > f.policeDistance + 16.0f;
    if (f.onFreeway || faster || safer) {
        m.candidate = pick; m.hold = f.onFreeway ? 1.0f : 6.0f;
        order.candidate = pick; order.useRamp = true;
    }
    return order;
}
AIStreetEdgeOrder GamingAI::PlanStreetEdgeRecovery(AIStreetEdgeMemory& m, const AIStreetEdgeFacts& f)
{
    AIStreetEdgeOrder order; const float dt = (std::clamp)(f.dt, 0.0f, 0.1f); m.hold = (std::max)(0.0f, m.hold - dt);
    if (!f.driving || f.mapSize < 32.0f) { m = {}; return order; }
    constexpr float margin = 16.0f; float inX = 0.0f, inZ = 0.0f;
    if (f.x < margin) inX += 1.0f; else if (f.x > f.mapSize - margin) inX -= 1.0f;
    if (f.z < margin) inZ += 1.0f; else if (f.z > f.mapSize - margin) inZ -= 1.0f;
    const float il = std::sqrt(inX * inX + inZ * inZ); if (il > 0.001f) { inX /= il; inZ /= il; }
    if (m.active) {
        const float inwardHeading = f.forwardX * inX + f.forwardZ * inZ;
        if ((il <= 0.001f && m.hold <= 0.0f) || (m.hold < 2.0f && inwardHeading > 0.72f && f.vx * inX + f.vz * inZ > 2.0f)) m.active = false;
        else { order.targetX = m.targetX; order.targetZ = m.targetZ; order.direction = m.direction; order.turnAround = true; return order; }
    }
    if (il <= 0.001f || !f.oppositeClear) return order;
    const float outwardFacing = -(f.forwardX * inX + f.forwardZ * inZ), outwardVelocity = -(f.vx * inX + f.vz * inZ);
    if (outwardFacing < 0.45f && outwardVelocity < 1.0f) return order;
    float goalX = f.goalX - f.x, goalZ = f.goalZ - f.z; const float gl = std::sqrt(goalX * goalX + goalZ * goalZ);
    if (gl > 0.01f) { goalX /= gl; goalZ /= gl; } else { goalX = goalZ = 0.0f; }
    // Inward travel dominates; a small goal component selects the useful lane
    // after the U-turn without allowing the objective to point outside again.
    float tx = inX + goalX * 0.22f, tz = inZ + goalZ * 0.22f; const float tl = std::sqrt(tx * tx + tz * tz); tx /= tl; tz /= tl;
    m.targetX = (std::clamp)(f.x + tx * 70.0f, 7.0f, f.mapSize - 7.0f); m.targetZ = (std::clamp)(f.z + tz * 70.0f, 7.0f, f.mapSize - 7.0f);
    m.direction = (f.direction + 2) & 3; m.hold = 5.0f; m.active = true; order.targetX = m.targetX; order.targetZ = m.targetZ; order.direction = m.direction; order.turnAround = true; return order;
}
int GamingAI::SelectStreetAmmo(int modes, bool armoured, int nearby)
{
    if (armoured && (modes & 2)) return 1;
    if (nearby >= 3 && (modes & 4)) return 2;
    return (modes & 2) ? 1 : 0;
}
float GamingAI::StreetHelicopterMissileCooldown(int wanted, bool playerInCar, float distance)
{
    if (wanted < 4 || distance < 18.0f || distance > 95.0f) return -1.0f;
    // Cars receive slightly more pressure because they can outrun the impact;
    // five-star pursuit shortens the interval but remains human-readable.
    const float base = wanted >= 5 ? 3.2f : 4.8f;
    return playerInCar ? base * 0.82f : base;
}
float GamingAI::StreetLaneSteering(float lateral, float forward, float speed, float yawRate, float wb, float limit, float current, float dt)
{
    // Pure pursuit plus yaw damping, with a dead band once aligned. The same
    // time constant applies at every frame rate; there is no cruising weave.
    const float distance2 = (std::max)(4.0f, lateral * lateral + forward * forward);
    float target = std::atan2(2 * wb * lateral, distance2) - yawRate * .18f;
    if (forward < 0) target = lateral < 0 ? -limit : limit;
    if (std::fabs(lateral) < .06f && std::fabs(yawRate) < .02f && forward > 0) target = 0;
    target = (std::clamp)(target, -limit, limit);
    const float blend = 1 - std::exp(-(speed > 15 ? 7.0f : 10.0f) * (std::clamp)(dt, 0.0f, .1f));
    return current + (target - current) * blend;
}
float GamingAI::StreetObstacleSteering(AIStreetAvoidanceMemory& m, float ahead, float left, float right, float reach, float dt)
{
    if (ahead >= reach - .5f) {
        m.clearTime += dt; if (m.clearTime > .35f) m.side = 0;
        return 0; // memory may hold a side, but a clear path never asks to swerve
    }
    m.clearTime = 0;
    if ((std::max)(left, right) <= ahead + 1.5f) return 0; // brake if neither side improves clearance
    if (m.side == 0 || (m.side < 0 ? left : right) <= ahead + 1) m.side = right >= left ? 1 : -1;
    const float urgency = (std::clamp)(1 - ahead / (std::max)(1.0f, reach), 0.0f, 1.0f);
    return m.side * (.15f + .45f * urgency);
}
AIStreetSupplyOrder GamingAI::PlanStreetSupply(AIStreetSupplyMemory& m, const AIStreetSupplyFacts& f, const AIStreetShop* shops, int count)
{
    AIStreetSupplyOrder order;
    if (!f.insideShop) m.serviced = false;
    if (f.delivery || f.threatened) { m.target = -1; return order; }
    if (f.insideShop) {
        if (!m.serviced) {
            int cash = f.cash;
            if (f.upgrade >= 0 && cash >= f.upgradeCost) { order.buyWeapon = f.upgrade; cash -= f.upgradeCost; }
            if (f.ammoWeapon >= 0 && f.ammo < f.pack * 2 && cash >= 105) order.buyAmmo = f.ammoWeapon;
            m.serviced = true; m.nextVisit = f.time + 90;
        }
        m.target = -1; order.leave = true; return order;
    }
    const bool urgent = f.needsGun || (f.ammoWeapon >= 0 && f.ammo < f.pack);
    // GIVE UP on a shop that cannot be reached: a target held for 75 s without the thug getting inside is dropped and the next visit is put off for two minutes (it used to chase it for ever).
    if (m.target >= 0 && f.time - m.since > 75.0f) { m.target = -1; m.nextVisit = f.time + 120.0f; return order; }
    if (m.target < 0 && f.cash >= 105 && (urgent || f.time >= m.nextVisit)) {
        float best = 1.0e30f;
        for (int i = 0; shops && i < (std::min)(count, 256); ++i) {
            const float dx = shops[i].x - f.x, dz = shops[i].z - f.z, d = dx * dx + dz * dz;
            if (d < best) { best = d; m.target = shops[i].building; }
        }
        m.since = f.time;                                                                                  // when this visit began (for the give-up above)
    }
    order.building = m.target; return order;
}
// STREET PRIORITIES.  1: the current task, always, so the bot never wanders off a job.  The one safety valve is a near-death thug ($200 in hand, a safehouse within 120 m): staying alive is a part of
// finishing the task, so he heals first.  2: the police and the safehouse - heal / lay low at a safehouse when the safehouse policy says so, otherwise get away from the police when hunted.
// 3: everything else - restock at a gun shop, and in free roam (no job) pick a building to rob.
AIStreetGoal GamingAI::PlanStreetPriority(const AIStreetPriorityFacts& f)
{
    const bool nearDeath = f.hpFrac < 0.30f && f.cash >= 200 && f.safehouseDist < 120.0f && !f.hunted;
    if (f.haveObjective && !nearDeath) return AIStreetGoal::Objective;
    if (f.safehouseWanted && !f.hunted) return AIStreetGoal::Safehouse;
    if (f.hunted && f.vehicleAvailable) return AIStreetGoal::Evade;
    if (f.shoppingWanted) return AIStreetGoal::Shopping;
    return AIStreetGoal::Wander;
}
// STREET TACTICS, STAGE 1: should the thug fight, and whom?  The fight is weighed in time: how long the thug needs to kill every relevant hostile (their health over his damage rate, plus a
// handling overhead per target) against how long he survives their combined fire (those with a line to him count fully, the rest a third).  He EVADES when that is lost, when he has no
// ammunition, or when he is badly hurt; the choice is held (2.5 s) so he does not flip between fighting and fleeing every frame.  Otherwise he picks ONE target (the one who sees him and
// hurts most, the weak ones first, the near ones first; kept for 1.5 s once chosen) and ATTACKS if he has a shot from where he stands, else REPOSITIONS (the game offers candidate spots in stage 2).
// Cost: one pass over at most a few dozen threats, no allocation.
AIStreetTacticOrder GamingAI::DecideStreetTactics(AIStreetTacticMemory& m, const AIStreetTacticFacts& f, const AIStreetTacticThreat* T, int n)
{
    AIStreetTacticOrder o; m.modeT -= f.dt; m.spotT -= f.dt;
    float pressure = 0.0f, enemyHp = 0.0f; int relevant = 0;
    for (int i = 0; i < n; ++i)
    {
        const float d = std::hypot(T[i].x - f.x, T[i].z - f.z); if (!T[i].sees && d > T[i].range * 1.5f) continue;
        ++relevant; pressure += T[i].dps * ((T[i].los || T[i].sees) ? 1.0f : 0.35f); enemyHp += T[i].hp;
    }
    if (relevant == 0) { if (m.modeT <= 0.0f) m = AIStreetTacticMemory{}; return o; }                                  // nobody who matters: the normal plan carries on
    const float hpFrac = f.hp / (std::max)(1.0f, f.maxHp);
    const float killTime = enemyHp / (std::max)(1.0f, f.weaponDps * 0.6f) + 0.7f * static_cast<float>(relevant), dieTime = f.hp / (std::max)(0.1f, pressure * 0.5f);
    bool outgunned = (!f.hasAmmo && !f.melee) || hpFrac < 0.30f || killTime > dieTime * 0.85f || (relevant >= 3 && hpFrac < 0.6f);
    if (m.mode == AIStreetTacticMode::Evade && m.modeT > 0.0f) outgunned = true;                                       // hysteresis: finish the retreat before re-deciding
    // the target: the remembered one while it is still in the list and the commitment lasts, else the best score
    int best = -1; float bestScore = -1.0e9f;
    for (int i = 0; i < n; ++i)
    {
        const float d = std::hypot(T[i].x - f.x, T[i].z - f.z); if (!T[i].sees && d > T[i].range * 1.5f) continue;
        float score = T[i].dps * 0.6f + (T[i].los ? 2.0f : 0.0f) + (T[i].sees ? 1.0f : 0.0f) - d * 0.12f - T[i].hp * 0.02f;
        if (T[i].id == m.targetId && m.modeT > 0.0f) score += 100.0f;                                                   // stickiness
        if (score > bestScore) { bestScore = score; best = i; }
    }
    const AIStreetTacticThreat& t = T[best]; const float td = std::hypot(t.x - f.x, t.z - f.z);
    const bool inReach = f.melee ? td <= f.weaponRange + 0.4f : td <= f.weaponRange * 0.9f, shot = t.los && inReach && (f.hasAmmo || f.melee);
    bool anySees = false; for (int i = 0; i < n; ++i) if (T[i].sees) anySees = true;
    o.target = t.id; o.centerX = f.x; o.centerZ = f.z;
    if (outgunned) { o.mode = AIStreetTacticMode::Evade; o.wantSpots = true; o.sprint = true; o.fire = shot; }          // run for ground nobody can see, shooting back if a shot offers itself
    else if (shot) { o.mode = AIStreetTacticMode::Attack; o.fire = true; o.haveGoal = true; o.goalX = f.x; o.goalZ = f.z; }      // a shot from here: stand and fight
    else { o.mode = AIStreetTacticMode::Reposition; o.wantSpots = true; o.sprint = anySees; o.centerX = t.x; o.centerZ = t.z; }   // no shot: find a spot that sees him
    if (o.mode != m.mode || t.id != m.targetId) { m.haveSpot = false; m.spotT = 0.0f; m.modeT = o.mode == AIStreetTacticMode::Evade ? 2.5f : 1.5f; }
    else if (m.modeT <= 0.0f) m.modeT = 1.5f;
    m.mode = o.mode; m.targetId = t.id; return o;
}
// STAGE 2: choose the spot.  EVADE: low exposure first (ideally none: out of every hostile's sight), then near, and away from where the hostiles are.  REPOSITION: a spot that sees the target
// (otherwise heavily penalised), exposed to few other hostiles, and at a good range from him (65% of the weapon's reach, a metre for fists).  The pick is held (1 s / 1.6 s) so the thug
// walks to it rather than dithering between near-equal spots; with no usable spot he closes on a lone target or backs away from the crowd.
void GamingAI::SelectStreetTacticSpot(AIStreetTacticMemory& m, AIStreetTacticOrder& o, const AIStreetTacticFacts& f, const AIStreetTacticThreat* T, int n, const AIStreetTacticSpot* S, int k)
{
    if (o.mode != AIStreetTacticMode::Evade && o.mode != AIStreetTacticMode::Reposition) return;
    if (m.haveSpot && m.spotT > 0.0f) { o.haveGoal = true; o.goalX = m.spotX; o.goalZ = m.spotZ; return; }
    const bool evade = o.mode == AIStreetTacticMode::Evade; int tIdx = -1; for (int i = 0; i < n; ++i) if (T[i].id == o.target) tIdx = i;
    const float ideal = f.melee ? 1.0f : f.weaponRange * 0.65f; int pick = -1; float bestCost = 1.0e9f;
    for (int i = 0; i < k; ++i)
    {
        if (!S[i].clear) continue; float cost = std::hypot(S[i].x - f.x, S[i].z - f.z) * 0.12f + static_cast<float>(S[i].exposure) * 8.0f;
        if (evade) { for (int j = 0; j < n; ++j) cost += (std::max)(0.0f, T[j].range * 0.8f - std::hypot(T[j].x - S[i].x, T[j].z - S[i].z)) * 0.5f; }       // not toward them
        else { if (!S[i].seesTarget) cost += 60.0f; if (tIdx >= 0) cost += std::fabs(std::hypot(T[tIdx].x - S[i].x, T[tIdx].z - S[i].z) - ideal) * 0.4f; }
        if (cost < bestCost) { bestCost = cost; pick = i; }
    }
    if (pick >= 0 && (evade || S[pick].seesTarget)) { m.haveSpot = true; m.spotX = S[pick].x; m.spotZ = S[pick].z; m.spotT = evade ? 1.6f : 1.0f; o.haveGoal = true; o.goalX = m.spotX; o.goalZ = m.spotZ; return; }
    if (!evade && tIdx >= 0 && (n == 1 || f.melee)) { o.haveGoal = true; o.goalX = T[tIdx].x; o.goalZ = T[tIdx].z; return; }      // no sighting spot: close on a lone target
    float cx = 0.0f, cz = 0.0f; for (int j = 0; j < n; ++j) { cx += T[j].x; cz += T[j].z; } if (n > 0) { cx /= static_cast<float>(n); cz /= static_cast<float>(n); }
    const float ax = f.x - cx, az = f.z - cz, l = std::hypot(ax, az) + 0.01f; o.haveGoal = true; o.goalX = f.x + ax / l * 12.0f; o.goalZ = f.z + az / l * 12.0f;     // back away from the crowd
}
// GANG EVASION.  A gang member a cop can see runs: flat out directly away from the cop until he has chosen a hiding spot (the game offers candidates and says which are covered from the cop; the
// nearest covered one wins), then to that spot.  Once there (or once the cop has lost sight of him) he holds still, crouched and quiet, for 7 seconds; if a cop sees him while he holds, he runs again.
AIStreetGangOrder GamingAI::PlanStreetGangEvade(const AIStreetGangFacts& f)
{
    AIStreetGangOrder o; o.holdT = f.holdT;
    if (f.copSees && f.copDist < 48.0f)
    {
        o.holdT = 0.0f;
        if (f.hasHide)
        {
            const float dx = f.hideX - f.selfX, dz = f.hideZ - f.selfZ;
            if (dx * dx + dz * dz < 1.2f * 1.2f) { o.act = AIStreetGangAct::Hold; return o; }                       // reached the spot, though a cop still looks this way: stay put, keep low
            o.act = AIStreetGangAct::Flee; o.goalX = f.hideX; o.goalZ = f.hideZ; o.speedK = 2.5f; return o;
        }
        o.act = AIStreetGangAct::Flee; o.pickHide = true; o.goalX = f.selfX + f.awayX * 14.0f; o.goalZ = f.selfZ + f.awayZ * 14.0f; o.speedK = 2.5f; return o;      // away first, pick cover as we go
    }
    if (f.hasHide)                                                                                                  // out of sight: go to the spot (if not there yet), hold, then carry on with the day
    {
        const float dx = f.hideX - f.selfX, dz = f.hideZ - f.selfZ;
        if (dx * dx + dz * dz > 1.2f * 1.2f && f.holdT < 7.0f) { o.act = AIStreetGangAct::Flee; o.goalX = f.hideX; o.goalZ = f.hideZ; o.speedK = 2.0f; return o; }
        o.holdT = f.holdT + f.dt; if (o.holdT < 7.0f) { o.act = AIStreetGangAct::Hold; return o; }
        o.clearHide = true; o.holdT = 0.0f;
    }
    return o;
}
int GamingAI::SelectStreetHideSpot(const float* px, const float* pz, const bool* covered, int count, float fromX, float fromZ)
{
    int best = -1; float bd = 1.0e30f;
    for (int i = 0; px && pz && covered && i < count; ++i) { if (!covered[i]) continue; const float dx = px[i] - fromX, dz = pz[i] - fromZ, d = dx * dx + dz * dz; if (d < bd) { bd = d; best = i; } }
    return best;
}
// The police chase a visible gang member when he is close and either they are not after the thug (under 2 stars) or he is clearly nearer than the thug.
bool GamingAI::PoliceChaseGang(float gangDist, float thugDist, int wanted)
{
    return gangDist < 38.0f && (wanted < 2 || gangDist < thugDist * 0.7f);
}
// SAFEHOUSE POLICY.  A safehouse patches the thug up ($200: full health, armour to 40, every gun restocked to three packs) and lets him lay low when the police have lost him, so the Master AI
// should use one whenever it is cheap to do so, not only when near death.  Visiting costs $200 and a walk, so the rules widen as a safehouse gets closer:
//   * critical (health under 45 %, or recovering from a bad fight): go whatever the distance, unless hunted;
//   * hurt (under 80 %), armour gone with health under 95 %, or the current gun low on ammunition: detour if one is within 55 m;
//   * lying low (wanted, the police have not seen him for 6 s): go if one is within 90 m;
//   * and once standing at one (within 3 m), use it for any of those reasons.
// Never while hunted (the fight / flight logic owns that), never without the $200, never from a vehicle.
AIStreetSafehouseOrder GamingAI::PlanStreetSafehouse(const AIStreetSafehouseFacts& f)
{
    AIStreetSafehouseOrder o; if (f.cash < 200 || f.inVehicle) return o;
    const bool critical = f.hpFrac < 0.45f || f.recovering, hurt = f.hpFrac < 0.80f || (f.armor < 1.0f && f.hpFrac < 0.95f) || f.ammoLow, lowProfile = f.wanted > 0 && f.policeSeeT > 6.0f;
    if (!f.hunted) o.goTo = critical || (hurt && f.distance < 55.0f) || (lowProfile && f.distance < 90.0f);
    o.useNow = f.distance < 3.0f && (critical || hurt || lowProfile);
    return o;
}
AIStreetCarEgressOrder GamingAI::PlanStreetCarEgress(AIStreetCarEgressMemory& m, const AIStreetCarEgressFacts& f)
{
    AIStreetCarEgressOrder o; const float dt = (f.dt > 0.0f && f.dt < 0.5f) ? f.dt : 0.0f;
    m.banT = (std::max)(0.0f, m.banT - dt); if (m.banT <= 0.0f) m.banCar = -1;
    if (!f.inVehicle || f.markedCar) { m.slowT = m.offT = m.fightT = 0.0f; return o; }
    m.slowT = (f.travelling && f.speed < 1.2f) ? m.slowT + dt : 0.0f;                                   // hardly moving while it should be driving
    m.offT = f.offRoad ? m.offT + dt : (std::max)(0.0f, m.offT - 2.0f * dt);                            // on grass / paths / plazas
    const bool fight = !f.hunted && f.hostileDist < 24.0f && (f.hostileShooting || f.fightObjective);
    m.fightT = fight ? m.fightT + dt : 0.0f;
    const bool stuck = m.slowT > (f.offRoad ? 2.5f : 9.0f), park = m.offT > 2.0f, brawl = m.fightT > 0.4f;
    if (stuck || park) { o.reason = stuck ? 1 : 2; m.banCar = f.car; m.banT = 30.0f; }
    else if (brawl) { o.reason = 3; m.banCar = f.car; m.banT = (std::max)(m.banT, 8.0f); }          // out to fight: do not hop straight back in
    o.brake = o.exit = o.reason != 0;
    return o;
}
AIStreetSafehouseVisitOrder GamingAI::PlanStreetSafehouseVisit(AIStreetSafehouseMemory& m, const AIStreetSafehouseFacts& f, bool styleHeal, bool atHouse, float dt)
{
    AIStreetSafehouseVisitOrder o; const float step = (dt > 0.0f && dt < 0.5f) ? dt : 0.0f;
    m.lockT = (std::max)(0.0f, m.lockT - step); m.useCool = (std::max)(0.0f, m.useCool - step);
    auto fail = [&]() { ++m.fails; m.lockT = (std::min)(180.0f, 25.0f * static_cast<float>(m.fails)); m.nearT = 0.0f; m.checkT = 0.0f; };       // longer lock-out after every failure
    // Judge the last use: the $200 must have left the purse within 0.6 s, otherwise the game refused it (or the pad was not really under him).
    if (m.checkT > 0.0f)
    {
        m.checkT -= step;
        if (f.cash <= m.cashAtUse - 150) { m.fails = 0; ++m.visits; m.lockT = 20.0f; m.nearT = 0.0f; m.checkT = 0.0f; }                        // it worked
        else if (m.checkT <= 0.0f) fail();
    }
    if (f.cash < 200 || f.inVehicle) { m.nearT = 0.0f; return o; }                                                                           // never without the money or from a car
    const AIStreetSafehouseOrder plain = PlanStreetSafehouse(f);
    const bool critical = f.hpFrac < 0.45f || f.recovering;
    const bool want = (plain.goTo || (styleHeal && !f.hunted)) && (m.lockT <= 0.0f || (critical && m.fails < 3));
    o.goTo = want;
    if (want && atHouse)
    {
        m.nearT += step;
        if (m.nearT > 12.0f) { fail(); o.goTo = false; return o; }                                                                          // stood at it for 12 s with nothing happening
        if (m.useCool <= 0.0f && m.checkT <= 0.0f) { o.use = true; m.useCool = 6.0f; m.checkT = 0.6f; m.cashAtUse = f.cash; }
    }
    else if (!atHouse) m.nearT = 0.0f;
    return o;
}
int GamingAI::SelectStreetSafehouse(float x, float z, const float* hx, const float* hz, int count)
{
    int best = -1; float distance = 1.0e30f;
    for (int i = 0; hx && hz && i < (std::min)(count, 3); ++i) {
        const float dx = hx[i] - x, dz = hz[i] - z, d = dx * dx + dz * dz;
        if (d < distance) { distance = d; best = i; }
    }
    return best;
}
int GamingAI::SelectStreetRoadExit(float x, float z, float gx, float gz, const float* ex, const float* ez, int count)
{
    int best = -1; float cost = 1.0e30f;
    for (int i = 0; ex && ez && i < (std::min)(count, 160); ++i) {
        const float score = std::hypot(ex[i] - x, ez[i] - z) + .15f * std::hypot(ex[i] - gx, ez[i] - gz);
        if (score < cost) { cost = score; best = i; }
    }
    return best;
}

// ------------------------------------------------------------------------------------------------
//  SPACE DOGFIGHT POLICY (see AIDogfightMemory in GamingAI.h).  Allocation free; one call per pilot per frame.
// ------------------------------------------------------------------------------------------------
static float DogRand(AIDogfightMemory& m)                                           // tiny LCG: deterministic per pilot, no global state
{
    MyRandomizer::LcgStep(m.rng);
    return static_cast<float>((m.rng >> 8) & 0xFFFFu) / 65535.0f;
}
AIDogfightOrders GamingAI::StepDogfighter(AIDogfightMemory& m, const AIDogfightFacts& f)
{
    AIDogfightOrders o;
    const float dt = (std::clamp)(f.dt, 0.0f, 0.1f);
    const int sk = (std::clamp)(f.skill, 0, 3);
    // Freelancer pilot-block values per skill tier (easy / medium / hard / ace): gun accuracy cone (deg), seconds between bursts, dodge interval and length, missile gap.
    static const float kCone[4] = { 15.0f, 10.0f, 8.0f, 6.0f }, kRest[4] = { 2.0f, 1.2f, 0.8f, 0.5f }, kDodgeGap[4] = { 3.0f, 2.6f, 2.0f, 2.0f }, kDodgeLen[4] = { 2.5f, 2.0f, 2.0f, 2.0f }, kMissGap[4] = { 10.0f, 9.0f, 8.0f, 7.0f };
    m.stateT += dt; m.dodgeT -= dt; m.burstT -= dt; m.missileT -= dt; m.mineT -= dt;
    const float len = std::sqrt(f.lx * f.lx + f.ly * f.ly + f.lz * f.lz);
    if (len < 1.0e-4f) return o;
    const float ux = f.lx / len, uy = f.ly / len, uz = f.lz / len;
    const float yawErr = std::atan2(ux, uz), pitchErr = std::atan2(uy, std::sqrt(ux * ux + uz * uz));        // radians; target right / above = positive
    const float angDeg = std::acos((std::clamp)(uz, -1.0f, 1.0f)) * 57.29578f;                               // angle between the nose and the target
    auto aim = [&](float gain) { o.yaw = (std::clamp)(yawErr * gain, -1.0f, 1.0f); o.pitch = (std::clamp)(pitchErr * gain, -1.0f, 1.0f); };
    // Damage reaction: a sudden loss of hull triggers a hard break (DamageReactionBlock); a nearly dead pilot of medium skill or better runs.
    if (m.lastHp < 0.0f) m.lastHp = f.hpFrac;
    const float lost = m.lastHp - f.hpFrac; m.lastHp = f.hpFrac > m.lastHp ? f.hpFrac : m.lastHp - (m.lastHp - f.hpFrac) * 0.5f;
    if (f.hpFrac < 0.18f && sk >= 1) { if (m.state != AIDogState::Flee) { m.state = AIDogState::Flee; m.stateT = 0; } }
    else if (lost > 0.10f && m.state != AIDogState::Break && m.state != AIDogState::Flee) { m.state = AIDogState::Break; m.stateT = 0; m.rollDir = DogRand(m) < 0.5f ? -1.0f : 1.0f; }
    // An enemy nose pointed at us inside gun range starts a dodge (EvadeDodgeBlock): slide for the easy tiers, corkscrew for hard and ace.
    if ((m.state == AIDogState::Trail || m.state == AIDogState::Strafe || m.state == AIDogState::Buzz) && f.tgtFacingMe > 0.90f && f.dist < f.gunRange && m.dodgeT <= -kDodgeGap[sk] * (0.6f + 0.8f * DogRand(m)))
    { m.state = AIDogState::Dodge; m.stateT = 0; m.dodgeT = kDodgeLen[sk]; m.dodgeSide = DogRand(m) < 0.5f ? -1.0f : 1.0f; m.dodgeUp = DogRand(m) < 0.5f ? -1.0f : 1.0f; }
    switch (m.state)
    {
    case AIDogState::Buzz:                                                           // BuzzHeadToward: approach at 0.8 throttle, sliding left / right
        aim(2.0f); o.throttle = 0.8f; o.slideX = std::sin(m.stateT * 2.2f) * 0.6f;
        if (f.dist < 220.0f) { m.state = AIDogState::PassBy; m.stateT = 0; m.dodgeSide = DogRand(m) < 0.5f ? -1.0f : 1.0f; }
        break;
    case AIDogState::PassBy:                                                         // BuzzPassBy: break away at roughly 90 degrees for two seconds
        o.yaw = m.dodgeSide; o.pitch = 0.25f * m.dodgeSide; o.throttle = 1.0f; o.roll = m.dodgeSide * 0.4f;
        if (m.stateT > 2.0f) { m.state = AIDogState::Trail; m.stateT = 0; }
        break;
    case AIDogState::Trail:                                                          // TrailBlock: turn at up to 0.6 throttle until the lock cone (30 deg) holds on the target
        aim(2.4f); o.throttle = f.dist > 300.0f ? 1.0f : 0.6f; o.boost = f.dist > 900.0f;
        if (sk >= 1 && !f.tgtEngineDead && f.dist < 500.0f && m.stateT > 3.0f && DogRand(m) < 0.4f * f.dt) { m.state = AIDogState::EngineKill; m.stateT = 0; }
        else if (angDeg < 30.0f && f.dist < 450.0f && m.stateT > 1.0f) { m.state = AIDogState::Strafe; m.stateT = 0; m.wobble = 0; }
        else if (m.stateT > 10.0f) { m.state = AIDogState::Buzz; m.stateT = 0; }
        break;
    case AIDogState::Strafe:                                                         // StrafeBlock: attack at full throttle, then run away until 600 m clear
        if (m.wobble < 0.5f) { aim(2.6f); o.throttle = 1.0f; if (f.dist < 90.0f || m.stateT > 8.0f) { m.wobble = 1.0f; m.stateT = 0; } }
        else { o.yaw = 0.5f * m.dodgeSide; o.pitch = -0.2f; o.throttle = 1.0f; o.boost = true; if (f.dist > 600.0f || m.stateT > 6.0f) { m.state = AIDogState::Buzz; m.stateT = 0; } }
        break;
    case AIDogState::Dodge:                                                          // EvadeDodge: slide (easy / medium) or corkscrew (hard / ace) while still turning toward the target
        aim(1.2f); o.throttle = 1.0f;
        if (sk >= 2) { o.roll = m.dodgeSide; o.yaw += 0.5f * std::sin(m.stateT * 7.0f); o.pitch += 0.5f * std::cos(m.stateT * 7.0f); o.slideX = m.dodgeSide * 0.5f; }
        else { o.slideX = m.dodgeSide; o.slideY = m.dodgeUp * 0.7f; o.roll = m.dodgeSide * 0.3f; }
        if (m.dodgeT <= 0.0f) { m.state = AIDogState::Trail; m.stateT = 0; }
        break;
    case AIDogState::Break:                                                          // EvadeBreak: roll hard, pull up and outrun for about two and a half seconds
        o.roll = m.rollDir; o.pitch = 0.8f; o.yaw = 0.4f * m.rollDir; o.throttle = 1.0f; o.boost = true; o.slideX = m.rollDir * 0.6f;
        if (m.stateT > 2.5f) { m.state = AIDogState::Trail; m.stateT = 0; }
        break;
    case AIDogState::EngineKill:                                                     // EngineKillBlock: face the target for two seconds and fire the engine disruptor
        aim(3.0f); o.throttle = 0.7f; o.disableEngine = angDeg < 12.0f && f.dist < 520.0f;
        if (m.stateT > 2.0f || f.tgtEngineDead) { m.state = AIDogState::Trail; m.stateT = 0; }
        break;
    case AIDogState::Flee:                                                           // nearly dead: turn tail and burn away, come back when the hull has recovered
        o.yaw = -(std::clamp)(yawErr * 2.0f, -1.0f, 1.0f); o.pitch = -(std::clamp)(pitchErr * 2.0f, -1.0f, 1.0f); o.throttle = 1.0f; o.boost = true; o.slideX = std::sin(m.stateT * 3.0f);
        if (f.hpFrac > 0.30f || m.stateT > 20.0f) { m.state = AIDogState::Buzz; m.stateT = 0; }
        break;
    }
    // Guns: bursts (6 s on, then a rest that shrinks with skill) fired only inside the accuracy cone and gun range.
    if (m.burstT <= 0.0f) { m.burstOn = !m.burstOn; m.burstT = m.burstOn ? 6.0f * (0.75f + 0.5f * DogRand(m)) : kRest[sk] * (0.75f + 0.5f * DogRand(m)); }
    o.fire = m.burstOn && uz > 0.0f && angDeg < kCone[sk] && f.dist < f.gunRange * 1.1f && m.state != AIDogState::PassBy && m.state != AIDogState::Flee;
    // Missiles: range 1000, cone 22.5 deg, a gap of 7 - 10 s; mines when the target sits behind the pilot inside 250 m.
    if (f.hasMissile && m.missileT <= 0.0f && f.dist < 1000.0f && f.dist > 150.0f && uz > 0.0f && angDeg < 22.5f) { o.missile = true; m.missileT = kMissGap[sk] * (0.75f + 0.5f * DogRand(m)); }
    if (f.hasMine && m.mineT <= 0.0f && uz < 0.0f && f.dist < 250.0f) { o.mine = true; m.mineT = 5.0f; }
    if (f.missileInbound) { o.countermeasure = true; o.slideX = m.dodgeSide; o.slideY = m.dodgeUp * 0.5f; o.boost = true; }
    return o;
}
AIDogfightOrders GamingAI::FlyToward(float lx, float ly, float lz, float dist, float arriveDist, float cruiseThrottle)
{
    AIDogfightOrders o; const float len = std::sqrt(lx * lx + ly * ly + lz * lz); if (len < 1.0e-4f) return o;
    const float ux = lx / len, uy = ly / len, uz = lz / len, yawErr = std::atan2(ux, uz), pitchErr = std::atan2(uy, std::sqrt(ux * ux + uz * uz));
    o.yaw = (std::clamp)(yawErr * 2.0f, -1.0f, 1.0f); o.pitch = (std::clamp)(pitchErr * 2.0f, -1.0f, 1.0f);
    float t = cruiseThrottle; if (std::fabs(yawErr) > 1.0f) t *= 0.4f;                                       // a sharp turn first, then full speed
    if (dist < arriveDist * 3.0f) t *= (std::max)(0.15f, dist / (arriveDist * 3.0f));                        // ease off on arrival
    o.throttle = t; return o;
}
AILandingOrders GamingAI::StepLanding(AILandingMemory& m, const AILandingFacts& f)
{
    AILandingOrders o; m.phaseT += f.dt; m.totalT += f.dt;
    const float spd = (std::max)(1.0f, f.spdMax);
    const float apLen = std::sqrt(f.ax * f.ax + f.ay * f.ay + f.az * f.az);
    const bool aligned = apLen > 1.0e-3f && f.az / apLen > 0.97f;                                     // nose within about 14 degrees of the approach point
    switch (m.phase)
    {
    case AILandPhase::Approach:
    {
        // Full speed toward the standoff point, easing off on arrival (the same steering as a waypoint flight).
        const AIDogfightOrders s = FlyToward(f.ax, f.ay, f.az, f.apDist, f.standoff * 0.4f, 1.0f);
        o.yaw = s.yaw; o.pitch = s.pitch; o.throttle = s.throttle;
        if (!f.cruising && !f.cruiseCharging && f.apDist > 4500.0f && aligned) o.cruiseToggle = true;     // far and lined up: engage the cruise drive
        if (f.cruising) { o.throttle = 1.0f; if (f.apDist < 3500.0f) o.cruiseToggle = true; }          // cruise must be off well before the portal
        if (!f.detour && !f.cruising && f.apDist < f.standoff * 0.35f) { m.phase = AILandPhase::Align; m.phaseT = 0.0f; }
        else if (!f.detour && !f.cruising && f.along > 0.0f && f.dist < f.standoff * 1.15f) { m.phase = AILandPhase::Align; m.phaseT = 0.0f; }       // already on the bay's side and inside the standoff distance: go straight in (it used to fly OUT to the standoff point first, away from the target)
        break;
    }
    case AILandPhase::Align:
    {
        // Creep onto the landing axis at the standoff point; once on the right side and close to the axis, start the descent.
        const AIDogfightOrders s = FlyToward(f.ax, f.ay, f.az, f.apDist, (std::max)(60.0f, f.standoff * 0.15f), 0.35f);
        o.yaw = s.yaw; o.pitch = s.pitch; o.throttle = (std::min)(s.throttle, 0.3f);
        if (f.cruising) o.cruiseToggle = true;
        if (f.along > 0.0f && f.lateral < f.radius * 0.4f && f.lz > 0.0f) { m.phase = AILandPhase::Descend; m.phaseT = 0.0f; }
        else if (m.phaseT > 30.0f) { m.phase = AILandPhase::Approach; m.phaseT = 0.0f; }                // lost the axis: fly the approach again
        break;
    }
    default:                                                                                              // Descend
    {
        const AIDogfightOrders s = FlyToward(f.lx, f.ly, f.lz, f.dist, f.radius, 1.0f);
        o.yaw = s.yaw; o.pitch = s.pitch;
        // The speed profile: slow as the portal nears, never above the limit.  Above the wanted speed the engine is cut and the velocity chase brakes the ship.
        const float want = (std::min)(f.maxLandSpeed * 0.8f, 20.0f + f.dist * 0.12f);
        o.throttle = f.speed > want * 1.3f ? 0.0f : (std::clamp)(want / spd, 0.03f, 1.0f);
        // The funnel narrows toward the portal; leaving it (or ending up on the wrong side) sends the ship back to line up again.
        const float funnel = f.radius * 0.5f + (std::max)(0.0f, f.dist - f.radius) * 0.12f;
        if (f.lateral > funnel * 1.6f || f.along < -f.radius * 0.2f) { m.phase = AILandPhase::Align; m.phaseT = 0.0f; }
        else if (f.dist < f.radius * 1.1f && f.speed <= f.maxLandSpeed) o.requestLand = true;
        break;
    }
    }
    o.phase = m.phase; return o;
}

// ------------------------------------------------------------------------------------------------
//  MASTER AI SPACE COMMAND (see AISpaceMemory in GamingAI.h).  Allocation free, bounded loops (16 contacts, goal arrays as given), called a few times a second per demo pilot.
// ------------------------------------------------------------------------------------------------
void GamingAI::ResetSpaceMemory(AISpaceMemory& m)
{
    const uint32_t d = m.decisions, s = m.stalls; m = AISpaceMemory(); m.decisions = d; m.stalls = s;                // goals are per system, so ids and rejections must not leak into the next one
}
static bool SpaceRejected(const AISpaceMemory& m, int id, AISpaceGoalKind k)
{
    for (size_t i = 0; i < m.rejId.size(); ++i) if (m.rejId[i] == id && m.rejKind[i] == static_cast<uint8_t>(k) && m.rejUntil[i] > m.clock) return true;
    return false;
}
AISpaceOrders GamingAI::PlanSpaceMission(AISpaceMemory& m, const AISpaceFacts& f, const AISpaceContact* contacts, int contactCount, const AISpaceGoal* goals, int goalCount)
{
    AISpaceOrders o; const float dt = (std::clamp)(f.dt, 0.0f, 0.5f); m.clock += dt; m.modeT += dt; m.goalT += dt;
    const int nc = (std::clamp)(contactCount, 0, 16), ng = (std::max)(0, goalCount);
    // ---- condition: vitality (hull weighs more than shields) and a damage-pressure meter that fades over about three seconds; a fast drop means someone is hurting us right now
    const float vit = (std::clamp)(f.hull * 0.65f + f.shield * 0.35f, 0.0f, 1.0f); if (m.lastVit < 0.0f) m.lastVit = vit;
    m.pressure = m.pressure * std::exp(-dt / 3.0f) + (std::max)(0.0f, m.lastVit - vit); m.lastVit = vit;
    // ---- THREAT ASSESSMENT: danger per contact = role weight x (skill) x proximity, doubled-ish when its nose is on us at close range, discounted when it is nearly dead
    float total = 0.0f, bestScore = -1.0f, nearD = 1.0e30f; int bestC = -1, nearC = -1;
    for (int i = 0; i < nc; ++i)
    {
        const AISpaceContact& c = contacts[i]; const float lin = (std::max)(0.0f, 1.0f - c.dist / 9000.0f), prox = (std::max)(0.03f, lin * lin);
        float w = c.weight * (0.6f + 0.25f * (std::clamp)(c.skill, 0.0f, 3.0f)); if (c.facingMe && c.dist < 1800.0f) w *= 1.5f; if (c.hpFrac < 0.25f) w *= 0.8f;
        const float th = w * prox; total += th;
        const float score = th + 0.3f * (1.0f - c.hpFrac) * prox + (c.id == m.targetId ? 0.12f : 0.0f);      // the kill order: most dangerous, finish the wounded, stay on the current target (hysteresis)
        if (score > bestScore) { bestScore = score; bestC = i; }
        if (c.dist < nearD) { nearD = c.dist; nearC = i; }
    }
    const float strength = (std::max)(0.05f, vit * (0.55f + 0.25f * (std::min)(1.0f, static_cast<float>(f.missiles) / 4.0f) + 0.20f * (std::clamp)(f.energy, 0.0f, 1.0f)));
    const float ratio = total / (strength * 2.2f);                                                                 // > 1: we are outgunned
    m.threatSm += (total - m.threatSm) * (1.0f - std::exp(-dt * 2.0f));
    o.threat = total; o.strength = strength; o.fightRatio = ratio;
    // ATTACKED FIRST: a hit (damage pressure) or a hostile with its nose on us at close range starts a ten second "fight back" window; inside it every contact within 9 km is engaged, and the pilot does not
    // run unless it is badly outgunned.  Without it a hostile is engaged inside 5.5 km (or 8 km when it is aiming at us).
    if (m.pressure > 0.02f || (nc > 0 && contacts[nearC].facingMe && nearD < 2500.0f)) m.attackedT = 10.0f; else m.attackedT = (std::max)(0.0f, m.attackedT - dt);
    const float engageR = f.warping ? 2000.0f : 5500.0f, faceR = f.warping ? 2500.0f : 8000.0f;                       // under warp, hostiles that are not close or not attacking are flown past
    const bool pressing = nc > 0 && (nearD < engageR || (contacts[nearC].facingMe && nearD < faceR) || (m.attackedT > 0.0f && nearD < 9000.0f) || m.pressure > 0.04f);
    const bool hurt = vit < 0.55f, crit = vit < 0.30f;
    // ---- TASK PRIORITY: survive (missile, outgunned, critical) > repair > fight what presses us > the job > explore.  Modes have a minimum dwell so the pilot does not flip-flop.
    AISpaceMode want = AISpaceMode::Patrol; AISpaceReason why = AISpaceReason::Idle;
    if (m.evadeT > 0.0f) m.evadeT -= dt;
    if (f.missileInbound && nc > 0) { m.evadeT = 2.5f; }
    if (m.evadeT > 0.0f && nc > 0) { want = AISpaceMode::Evade; why = AISpaceReason::Missile; }
    else if (pressing && f.haveHaven && (ratio > (m.attackedT > 0.0f ? 1.6f : 1.0f) || (crit && total > 0.05f))) { want = AISpaceMode::Retreat; why = crit ? AISpaceReason::Damaged : AISpaceReason::Outgunned; }
    else if (m.mode == AISpaceMode::Retreat && m.modeT < 4.0f && nc > 0 && f.haveHaven) { want = AISpaceMode::Retreat; why = m.reason; }      // commit to a fall-back for at least four seconds
    else if (pressing) { want = AISpaceMode::Engage; why = AISpaceReason::Hostiles; }
    else if (m.mode == AISpaceMode::Engage && m.modeT < 2.0f && nc > 0) { want = AISpaceMode::Engage; why = AISpaceReason::Hostiles; }               // keep fighting two more seconds after the pressure lifts
    else if (hurt && f.haveHaven) { want = AISpaceMode::Repair; why = AISpaceReason::Damaged; }
    // ---- DESTINATION: only when nothing above claims the pilot.  Jobs first; without a job an exploration target or a small task (pick up work, discover, scan).
    int goalIdx = -1;
    auto pickGoal = [&]() -> int
    {
        int best = -1; float bs = 0.02f;
        for (int i = 0; i < ng; ++i)
        {
            const AISpaceGoal& g = goals[i]; if (SpaceRejected(m, g.id, g.kind)) continue;
            float want01 = g.jobValue * 2.2f + (g.onRoute ? 1.0f : 0.0f) + g.value * 0.7f * ((f.hasJob && g.jobValue <= 0.0f && !g.onRoute) ? 0.2f : 1.0f);      // with a job, everything that is not the job counts for a fifth
            float s = want01 / (1.0f + g.dist / 7000.0f) - g.hazard * 0.9f; if (g.id == m.goalId && g.kind == m.goalKind) s = s * 1.6f + 0.15f;       // the current goal is sticky: another must clearly beat it (a flip of goal cancelled the autopilot and reopened the map)
            if (s > bs) { bs = s; best = i; }
        }
        return best;
    };
    auto pickHaven = [&](bool ignoreRejections) -> int
    {
        int best = -1; float bd = 1.0e30f;
        for (int i = 0; i < ng; ++i)
        {
            const AISpaceGoal& g = goals[i]; if (g.kind != AISpaceGoalKind::Station && g.kind != AISpaceGoalKind::Planet) continue; if (!ignoreRejections && SpaceRejected(m, g.id, g.kind)) continue;
            const float d = g.dist * (g.kind == AISpaceGoalKind::Station ? 0.8f : 1.0f);                                  // a station is preferred: its police patrol the safe zone
            if (d < bd) { bd = d; best = i; }
        }
        return best;
    };
    if (want == AISpaceMode::Retreat || want == AISpaceMode::Repair) { goalIdx = pickHaven(want == AISpaceMode::Retreat); if (goalIdx < 0) { want = pressing ? AISpaceMode::Engage : AISpaceMode::Patrol; why = pressing ? AISpaceReason::Hostiles : AISpaceReason::Idle; } }
    if (want == AISpaceMode::Patrol)
    {
        goalIdx = pickGoal();
        if (goalIdx >= 0)
        {
            const AISpaceGoal& g = goals[goalIdx]; const bool job = g.jobValue > 0.0f || (g.onRoute && f.hasJob);
            if (job) { want = g.kind == AISpaceGoalKind::Gate ? AISpaceMode::Travel : AISpaceMode::Job; why = g.kind == AISpaceGoalKind::Gate ? AISpaceReason::JobTravel : AISpaceReason::JobWork; }
            else if (g.kind == AISpaceGoalKind::Gate) { want = AISpaceMode::Travel; why = AISpaceReason::Explore; }
            else { want = AISpaceMode::Patrol; why = (g.kind == AISpaceGoalKind::Station && !f.hasJob) ? AISpaceReason::SeekWork : AISpaceReason::Explore; }
        }
    }
    // ---- PROBLEM SOLVING: watch the progress toward the goal; no meaningful gain for 30 s (gates 40, havens 45) or 5 minutes on one goal rejects it for two minutes and the next best is taken
    if (goalIdx >= 0 && want != AISpaceMode::Engage && want != AISpaceMode::Evade)
    {
        const AISpaceGoal& g = goals[goalIdx]; const bool changed = g.id != m.goalId || g.kind != m.goalKind;
        if (changed) { m.goalId = g.id; m.goalKind = g.kind; m.bestDist = g.dist; m.stallT = 0.0f; m.goalT = 0.0f; o.goalChanged = true; ++m.decisions; }
        else if (g.dist < m.bestDist - 30.0f) { m.bestDist = g.dist; m.stallT = 0.0f; }
        else m.stallT += dt;
        const float limit = g.kind == AISpaceGoalKind::Gate ? 40.0f : ((g.kind == AISpaceGoalKind::Station || g.kind == AISpaceGoalKind::Planet) ? 45.0f : 30.0f);
        if ((m.stallT > limit || m.goalT > 300.0f) && want != AISpaceMode::Retreat)
        {
            const int s = m.nextRej; m.nextRej = (m.nextRej + 1) % static_cast<int>(m.rejId.size()); m.rejId[s] = g.id; m.rejKind[s] = static_cast<uint8_t>(g.kind); m.rejUntil[s] = m.clock + 120.0f; ++m.stalls;
            m.goalId = -1; m.stallT = 0.0f; m.goalT = 0.0f; why = AISpaceReason::Stalled; goalIdx = (want == AISpaceMode::Repair) ? pickHaven(false) : pickGoal();
            if (goalIdx >= 0) { m.goalId = goals[goalIdx].id; m.goalKind = goals[goalIdx].kind; m.bestDist = goals[goalIdx].dist; o.goalChanged = true; }
            else if (want != AISpaceMode::Repair) { want = AISpaceMode::Patrol; }
        }
    }
    else if (goalIdx < 0 && want != AISpaceMode::Engage && want != AISpaceMode::Evade) { m.goalId = -1; }
    // ---- publish
    if (want != m.mode) { m.mode = want; m.modeT = 0.0f; ++m.decisions; }
    m.reason = why;
    if (want == AISpaceMode::Engage || want == AISpaceMode::Evade) { o.targetContact = want == AISpaceMode::Evade && nearC >= 0 ? nearC : bestC; if (o.targetContact >= 0) m.targetId = contacts[o.targetContact].id; }
    else if (nc == 0) m.targetId = -1;
    o.mode = m.mode; o.reason = m.reason; o.goalIndex = goalIdx;
    // cruise is only sensible with the guns quiet and nobody close (a fall-back may cruise once it has some distance)
    if (m.cruiseOk) { if (nearD < 2500.0f) m.cruiseOk = false; } else if (nearD > 4000.0f) m.cruiseOk = true;       // HYSTERESIS: warp is refused inside 2.5 km of a hostile and allowed again beyond 4 km (a contact hovering near one distance used to flip it every plan)
    o.allowCruise = (m.mode == AISpaceMode::Travel || m.mode == AISpaceMode::Job || m.mode == AISpaceMode::Patrol || m.mode == AISpaceMode::Repair) ? m.cruiseOk : (m.mode == AISpaceMode::Retreat && nearD > 1200.0f);
    return o;
}

float GamingAI::ReputationPriceMul(int rep) { return (std::clamp)(1.0f - 0.0015f * static_cast<float>(rep), 0.85f, 1.15f); }
bool GamingAI::PoliceHostileToPlayer(int rep, float wanted) { return wanted > 0.0f || rep < -40; }
int GamingAI::MissionBounty(float basePerUnit, int units, int hops, float threat, float roll)
{
    const float h = static_cast<float>((std::max)(0, hops)), th = (std::clamp)(threat, 0.0f, 2.5f); const float v = basePerUnit * static_cast<float>((std::max)(1, units)) * (1.0f + 0.45f * h + 0.06f * h * h) * (1.0f + 1.6f * th + 1.0f * th * th) * (0.8f + 0.4f * roll);
    return (std::max)(50, static_cast<int>(v / 50.0f + 0.5f) * 50);
}
// ---- FACTION POLITICS (System Explorer galaxy; the adapter is in SysExpPlay.inl) ----------------------------------------------------------------------------------------------------------
namespace
{
    // A tiny xorshift kept inside the world itself: the same galaxy seed always produces the same history, and no global random state is touched.
    inline float PolRand(AIFactionWorld& w) { MyRandomizer::XorStep(w.rng); return static_cast<float>(w.rng & 0xFFFFFFu) / 16777216.0f; }
    inline float PolClampRel(float v) { return (std::clamp)(v, -100.0f, 100.0f); }
}
void GamingAI::FactionWorldInit(AIFactionWorld& w, int count, const int* kinds, uint32_t seed)
{
    w = AIFactionWorld(); w.count = (std::clamp)(count, 0, kAIFactionMax); w.rng = seed * 2654435761u + 0x9E3779B9u; if (w.rng == 0) w.rng = 1;
    // Temperament per faction.  Kinds: 0 friendly power (calm, rarely anarchic), 1 always-hostile rim power (aggressive, unstable), 2 conditional (police-state or guild: middling), 3 lawless (very unstable).
    for (int a = 0; a < w.count; ++a)
    {
        const int ka = kinds ? kinds[a] : 0; w.ally[a] = -1; w.foe[a] = -1; w.stance[a] = AIFactionStance::Neutral;
        w.aggression[a] = ka == 1 ? 0.55f + 0.45f * PolRand(w) : (ka == 3 ? 0.45f + 0.40f * PolRand(w) : (ka == 2 ? 0.25f + 0.40f * PolRand(w) : 0.10f + 0.50f * PolRand(w)));
        w.deceit[a] = PolRand(w); w.curiosity[a] = PolRand(w);
        w.chaosBase[a] = ka == 3 ? 0.30f + 0.38f * PolRand(w) : (ka == 1 ? 0.22f + 0.30f * PolRand(w) : 0.02f + 0.10f * PolRand(w)); w.chaos[a] = w.chaosBase[a];
    }
    // The long-term relation of every pair (computed once per pair, then each side adds its own small bias, so feelings are close to mutual but not identical).
    for (int a = 0; a < w.count; ++a)
        for (int b = a + 1; b < w.count; ++b)
        {
            const int ka = kinds ? kinds[a] : 0, kb = kinds ? kinds[b] : 0; const bool ha = ka == 1 || ka == 3, hb = kb == 1 || kb == 3; float f;
            if (!ha && !hb) f = (ka == 2 || kb == 2) ? -5.0f + 30.0f * PolRand(w) : 20.0f + 40.0f * PolRand(w);        // powers of the core: mostly warm to each other
            else if (ha && hb) f = -50.0f + 75.0f * PolRand(w);                                                         // two rim powers: rivals or sometimes partners in crime
            else if (ka == 2 || kb == 2) f = -30.0f + 40.0f * PolRand(w);                                               // a conditional power and a hostile one: wary
            else f = -35.0f - 35.0f * PolRand(w);                                                                       // core against rim: bad blood
            w.base[a][b] = PolClampRel(f + 6.0f * (PolRand(w) - 0.5f)); w.base[b][a] = PolClampRel(f + 6.0f * (PolRand(w) - 0.5f));
            w.rel[a][b] = w.base[a][b]; w.rel[b][a] = w.base[b][a];
        }
}
// OPENING DISPOSITIONS: a quarter of the factions that exist start FRIENDLY, a quarter CURIOUS (explorers who trade and help others - the good class) and the rest NEUTRAL until relations move them.
// Candidates are the non-hostile factions (kind 0 / 2) shuffled by the world's own RNG, so the choice varies per galaxy seed but is repeatable; the home power (index 0) is always one of the friendly.
// Only factions flagged in `active` are counted.  Runs once at galaxy creation: a handful of loops over <= 16 entries.
void GamingAI::FactionOpeningStances(AIFactionWorld& w, const bool* active, const int* kinds)
{
    int cand[kAIFactionMax], other[kAIFactionMax], nC = 0, nO = 0, nActive = 0;
    for (int a = 0; a < w.count; ++a)
    {
        if (active && !active[a]) continue; ++nActive; w.stance[a] = AIFactionStance::Neutral;
        const int k = kinds ? kinds[a] : 0; if (k == 0 || k == 2) cand[nC++] = a; else other[nO++] = a;
    }
    for (int i = nC - 1; i > 1; --i) { const int j = 1 + static_cast<int>(PolRand(w) * static_cast<float>(i)) % i; std::swap(cand[i], cand[j]); }       // shuffle (slot 0 stays put: the home power when it is first)
    for (int i = nO - 1; i > 0; --i) { const int j = static_cast<int>(PolRand(w) * static_cast<float>(i + 1)) % (i + 1); std::swap(other[i], other[j]); }
    const int want = (std::max)(1, (nActive + 2) / 4);                                       // 25 % (rounded to nearest, at least one) for each class
    int order[kAIFactionMax], n = 0; for (int i = 0; i < nC; ++i) order[n++] = cand[i]; for (int i = 0; i < nO; ++i) order[n++] = other[i];     // good candidates first, others only if short
    for (int i = 0; i < n; ++i) w.stance[order[i]] = i < want ? AIFactionStance::Friendly : (i < 2 * want ? AIFactionStance::Curious : AIFactionStance::Neutral);
}
bool GamingAI::FactionAggressive(AIFactionStance s) { return s == AIFactionStance::Anarchy || s == AIFactionStance::Hostile || s == AIFactionStance::War; }
bool GamingAI::FactionsFight(const AIFactionWorld& w, int a, int b)
{
    if (w.calmT > 0.0f || a == b || a < 0 || b < 0 || a >= w.count || b >= w.count || w.ally[a] == b) return false;     // (during the opening calm nobody fights)
    const float ra = w.rel[a][b], rb = w.rel[b][a];
    if ((std::min)(ra, rb) < -45.0f) return true;                                             // hatred on either side is enough
    if (FactionAggressive(w.stance[a]) && ra < -15.0f) return true;                           // an aggressive power picks fights with anyone it dislikes
    return FactionAggressive(w.stance[b]) && rb < -15.0f;
}
void GamingAI::FactionWorldStep(AIFactionWorld& w, const int* counts, const uint16_t* border, float dt)
{
    const int n = w.count; if (n <= 1 || dt <= 0.0f) return; const float k = dt / 60.0f; w.calmT = (std::max)(0.0f, w.calmT - dt);      // the rates below are per minute (and the opening calm runs down)
    for (int a = 0; a < n; ++a) { w.power[a] = static_cast<float>(counts[a]); w.holdT[a] -= dt; w.chaos[a] += (w.chaosBase[a] - w.chaos[a]) * (std::min)(1.0f, 0.25f * k); }
    // ---- relations: memory fades toward temperament; aggressive neighbours grate on each other; allies mend
    for (int a = 0; a < n; ++a)
        for (int b = 0; b < n; ++b)
        {
            if (a == b) continue; float& r = w.rel[a][b]; r += (w.base[a][b] - r) * (std::min)(1.0f, 0.06f * k);
            const float lanes = static_cast<float>(border[a * n + b] + border[b * n + a]);
            if (lanes > 0.0f)
            {
                const float contact = (std::min)(1.0f, lanes / 14.0f); float friction = w.aggression[a] * contact * (FactionAggressive(w.stance[a]) ? 1.8f : 0.7f);
                if (w.ally[a] == b) friction = -0.75f; else if (r > 40.0f) friction *= 0.3f;     // allies and good friends do not feud
                r -= friction * 2.0f * k;
            }
            if (w.ally[a] == b) r += 1.0f * k; r = PolClampRel(r);
        }
    // ---- one random event per step at most: a border incident or a peace gesture between two neighbouring factions (about one every two minutes)
    if (PolRand(w) < 0.5f * k)
        for (int tries = 0; tries < 12; ++tries)
        {
            const int a = static_cast<int>(PolRand(w) * static_cast<float>(n)) % n, b = static_cast<int>(PolRand(w) * static_cast<float>(n)) % n; if (a == b || border[a * n + b] + border[b * n + a] == 0) continue;
            if (w.rel[a][b] < -25.0f && PolRand(w) < 0.4f) { const float g = 20.0f + 15.0f * PolRand(w); w.rel[a][b] = PolClampRel(w.rel[a][b] + g); w.rel[b][a] = PolClampRel(w.rel[b][a] + g); }       // a treaty
            else { w.rel[a][b] = PolClampRel(w.rel[a][b] - (6.0f + 10.0f * PolRand(w))); w.rel[b][a] = PolClampRel(w.rel[b][a] - (3.0f + 5.0f * PolRand(w))); if (w.ally[b] >= 0) w.rel[w.ally[b]][a] = PolClampRel(w.rel[w.ally[b]][a] - 4.0f); }   // a skirmish: the victim's ally takes offence too
            break;
        }
    // ---- war weariness: a long war can end in a ceasefire
    for (int a = 0; a < n; ++a)
        if (w.stance[a] == AIFactionStance::War && w.warT[a] > 360.0f && w.foe[a] >= 0 && PolRand(w) < 0.7f * k) { const int f = w.foe[a]; w.rel[a][f] = PolClampRel(w.rel[a][f] + 40.0f); w.rel[f][a] = PolClampRel(w.rel[f][a] + 40.0f); w.warT[a] = 0.0f; }
    // ---- alliances: a pair that thinks very well of each other joins up; the bond breaks when the feeling cools; an ally slowly takes on its partner's enemies
    for (int a = 0; a < n; ++a) { const int al = w.ally[a]; if (al >= 0 && (w.rel[a][al] < 28.0f || w.rel[al][a] < 28.0f)) { w.ally[a] = -1; if (w.ally[al] == a) w.ally[al] = -1; } }
    for (int a = 0; a < n; ++a)
    {
        if (w.ally[a] >= 0) continue; int best = -1; float bv = 50.0f;
        for (int b = 0; b < n; ++b) if (b != a && w.ally[b] < 0 && w.rel[a][b] > bv && w.rel[b][a] > 50.0f) { bv = w.rel[a][b]; best = b; }
        if (best >= 0) { w.ally[a] = static_cast<int8_t>(best); w.ally[best] = static_cast<int8_t>(a); }
    }
    for (int a = 0; a < n; ++a) { const int al = w.ally[a]; if (al < 0) continue; for (int c = 0; c < n; ++c) if (c != a && c != al && w.rel[a][c] < -45.0f) w.rel[al][c] = PolClampRel(w.rel[al][c] - 1.2f * k); }
    // ---- stance: from how the faction feels about its NEIGHBOURS (the ones it can actually fight), its temperament and its instability
    for (int a = 0; a < n; ++a)
    {
        float sumB = 0.0f, worstB = 100.0f, sumA = 0.0f, worstA = 100.0f; int cntB = 0, foeIdx = -1;
        for (int b = 0; b < n; ++b)
        {
            if (b == a) continue; const float r = w.rel[a][b]; sumA += r; if (r < worstA) worstA = r;
            if (border[a * n + b] + border[b * n + a] > 0) { sumB += r; ++cntB; if (r < worstB) { worstB = r; foeIdx = b; } }
        }
        const float avg = cntB > 0 ? sumB / static_cast<float>(cntB) : sumA / static_cast<float>(n - 1), worst = cntB > 0 ? worstB : worstA * 0.5f;     // with no neighbours there is nobody to fight: only a mood
        w.foe[a] = (cntB > 0 && worstB < -50.0f) ? static_cast<int8_t>(foeIdx) : static_cast<int8_t>(-1);
        // The opening calm: every faction starts (and stays, for a while) NEUTRAL - except the ones FactionOpeningStances made Friendly or Curious, whose disposition is kept until the calm ends.
        if (w.calmT > 0.0f) { w.foe[a] = -1; if (w.stance[a] != AIFactionStance::Friendly && w.stance[a] != AIFactionStance::Curious) w.stance[a] = AIFactionStance::Neutral; w.holdT[a] = 0.0f; w.warT[a] = 0.0f; continue; }
        const float allyRel = w.ally[a] >= 0 ? w.rel[a][w.ally[a]] : -100.0f; AIFactionStance want;
        if (w.chaos[a] > 0.62f) want = AIFactionStance::Anarchy;
        else if (worst < -62.0f && cntB > 0) want = AIFactionStance::War;
        else if (worst < -38.0f || avg < -22.0f) want = AIFactionStance::Hostile;
        else if (w.deceit[a] > 0.55f && (worst < -12.0f || avg < 0.0f)) want = AIFactionStance::Deceiving;      // smiles in public while it schemes
        else if (allyRel > 55.0f && avg > 8.0f) want = AIFactionStance::Friendly;
        else if (avg > 18.0f) want = AIFactionStance::Welcoming;
        else if (w.curiosity[a] > 0.5f && avg > -8.0f) want = AIFactionStance::Curious;
        else want = AIFactionStance::Neutral;
        const bool escalate = want == AIFactionStance::Anarchy || want == AIFactionStance::War;         // trouble is declared at once; calming down waits out the dwell time (no flicker)
        if (want != w.stance[a] && (w.holdT[a] <= 0.0f || escalate)) { w.stance[a] = want; w.holdT[a] = 30.0f; }
        if (w.stance[a] == AIFactionStance::War) w.warT[a] += dt; else w.warT[a] = 0.0f;
    }
}
void GamingAI::FactionIncident(AIFactionWorld& w, int attacker, int victim, float severity)
{
    if (attacker == victim || attacker < 0 || victim < 0 || attacker >= w.count || victim >= w.count) return; const float s = (std::clamp)(severity, 0.0f, 30.0f);
    w.rel[victim][attacker] = PolClampRel(w.rel[victim][attacker] - s); w.rel[attacker][victim] = PolClampRel(w.rel[attacker][victim] - 0.4f * s);
    const int v = w.ally[victim]; if (v >= 0 && v != attacker) { w.rel[v][attacker] = PolClampRel(w.rel[v][attacker] - 0.5f * s); w.rel[attacker][v] = PolClampRel(w.rel[attacker][v] - 0.2f * s); }      // the victim's ally takes sides
    w.chaos[attacker] = (std::min)(1.0f, w.chaos[attacker] + 0.003f * s);                      // an aggressor only makes its own matters worse
}
float GamingAI::TerritoryDelta(const AIFactionWorld& w, const AITerritoryFacts& f, float roll)
{
    if (f.owner < 0 || f.attacker < 0 || f.owner >= w.count || f.attacker >= w.count || f.owner == f.attacker) return 0.0f;
    const float noise = (roll - 0.5f) * 0.8f;
    if (!FactionsFight(w, f.attacker, f.owner)) return 1.0f + 0.5f * noise;                    // no quarrel with this neighbour: the owner's grip mends
    const AIFactionStance sa = w.stance[f.attacker], so = w.stance[f.owner];
    const float stanceMul = sa == AIFactionStance::War ? 1.6f : (sa == AIFactionStance::Anarchy ? 1.3f : (sa == AIFactionStance::Hostile ? 1.2f : (sa == AIFactionStance::Deceiving ? 1.0f : 0.7f)));
    const float ratio = (std::clamp)(w.power[f.attacker] / (std::max)(1.0f, w.power[f.owner]), 0.5f, 2.0f);
    const float push = (0.5f + 1.2f * w.aggression[f.attacker]) * stanceMul * (1.0f + 0.35f * (static_cast<float>(f.attackerLinks) + 0.6f * static_cast<float>(f.attackerAllyLinks))) * ratio;
    const float ownerMul = so == AIFactionStance::War ? 1.2f : (so == AIFactionStance::Anarchy ? 0.6f : 1.0f);     // a mobilised power digs in; an anarchic one cannot hold anything
    const float hold = 0.9f * ownerMul * (1.0f + 0.3f * (static_cast<float>(f.ownerLinks) + 0.6f * static_cast<float>(f.ownerAllyLinks))) * (0.6f + 0.6f * f.influence / 100.0f) * (1.0f - 0.5f * w.chaos[f.owner]) * (1.0f - 0.04f * static_cast<float>(f.danger));
    return (std::clamp)((hold - push) * 1.6f + noise, -6.0f, 1.5f);
}
void GamingAI::FactionTerritoryChanged(AIFactionWorld& w, int loser, int winner)
{
    if (loser < 0 || winner < 0 || loser >= w.count || winner >= w.count) return;
    w.chaos[loser] = (std::min)(1.0f, w.chaos[loser] + 0.06f); w.chaos[winner] = (std::max)(0.0f, w.chaos[winner] - 0.01f);
    w.rel[loser][winner] = PolClampRel(w.rel[loser][winner] - 5.0f); w.rel[winner][loser] = PolClampRel(w.rel[winner][loser] - 2.0f);
}
bool GamingAI::FactionHostileToPlayer(const AIFactionWorld& w, int fac, int standing)
{
    if (standing < -40) return true;                                                          // hated outright, whatever the faction's mood
    if (fac < 0 || fac >= w.count) return false; const AIFactionStance s = w.stance[fac];
    if (FactionAggressive(s)) return standing < 0;                                            // Anarchy, Hostile and War: anyone below neutral is a target
    return s == AIFactionStance::Deceiving && standing < -25;                                  // the deceiver only drops its smile for someone it clearly dislikes
}
int GamingAI::FactionPatrolCount(AIFactionStance s, int baseCount, int danger)
{
    int extra = 0; switch (s) { case AIFactionStance::Anarchy: extra = 3; break; case AIFactionStance::War: extra = 4; break; case AIFactionStance::Hostile: extra = 2; break; case AIFactionStance::Deceiving: extra = 1; break; default: break; }
    return (std::min)(7, baseCount + extra + (danger >= 3 ? 1 : 0));                           // (the ship table is small: the cap keeps room for traders and raiders)
}
const wchar_t* GamingAI::FactionStanceName(AIFactionStance s)
{
    switch (s) { case AIFactionStance::Anarchy: return L"ANARCHY"; case AIFactionStance::Hostile: return L"HOSTILE"; case AIFactionStance::Deceiving: return L"DECEIVING"; case AIFactionStance::Neutral: return L"NEUTRAL";
                 case AIFactionStance::Welcoming: return L"WELCOMING"; case AIFactionStance::Friendly: return L"FRIENDLY"; case AIFactionStance::Curious: return L"CURIOUS"; default: return L"WAR"; }
}
float GamingAI::BountyJobStanding(AIFactionStance s, int hops) { return (std::clamp)(6.0f + static_cast<float>((std::max)(0, hops)) + (FactionAggressive(s) ? 4.0f : (s == AIFactionStance::Deceiving ? 2.0f : 0.0f)), 6.0f, 16.0f); }
AIMarketQuote GamingAI::QuoteMarket(const AIMarketFacts& f)
{
    AIMarketQuote q; q.supply = (std::clamp)(f.baseline + f.delta + f.wobble, -1.2f, 1.2f);
    q.mult = (std::clamp)(std::exp(-0.85f * q.supply), 0.42f, 2.35f);                 // plenty -> cheap, scarce -> dear
    q.price = (std::max)(5, static_cast<int>(static_cast<float>(f.basePrice) * q.mult + 0.5f)); return q;
}
float GamingAI::MarketTrade(float delta, int units, bool bought) { return (std::clamp)(delta + (bought ? -0.035f : 0.035f) * static_cast<float>(units), -1.0f, 1.0f); }
float GamingAI::MarketRecover(float delta, float seconds) { return delta * std::exp(-(std::max)(0.0f, seconds) * 0.004f); }      // a half-life of about three minutes
AIAvoidOrders GamingAI::AvoidObstacles(const AIObstacle* obs, int n, float gx, float gy, float gz, float speed)
{
    AIAvoidOrders o; o.ax = gx; o.ay = gy; o.az = gz; const float gl2 = gx * gx + gy * gy + gz * gz; if (gl2 < 1.0f || !obs) return o;
    // Clearance beyond the surface grows with speed: at cruise a ship needs thousands of metres to turn.  But a body that sits NEXT TO THE GOAL (a station beside a planet, a portal over a world) must not
    // push the aim point away from it: near the goal the clearance is limited to 60 % of the goal's own gap to the body's surface, so the goal itself is never inside the inflated sphere (this made the
    // autopilot circle or fly away from a target that lay close to a planet).
    auto clearance = [&](const AIObstacle& b)
    {
        const float full = b.radius * 0.35f + (std::min)(speed, 900.0f) * 2.2f + 150.0f, gdx = gx - b.x, gdy = gy - b.y, gdz = gz - b.z, gap = std::sqrt(gdx * gdx + gdy * gdy + gdz * gdz) - b.radius;
        return gap > 0.0f ? (std::min)(full, (std::max)(60.0f, gap * 0.6f)) : full;
    };
    int worst = -1; float worstT = 2.0f;
    for (int i = 0; i < n; ++i)
    {
        const AIObstacle& b = obs[i]; const float t = (b.x * gx + b.y * gy + b.z * gz) / gl2; if (t <= 0.0f) continue;      // behind: no threat
        const float tc = (std::min)(t, 1.0f), px = gx * tc - b.x, py = gy * tc - b.y, pz = gz * tc - b.z, R = b.radius + clearance(b);
        if (px * px + py * py + pz * pz < R * R && tc < worstT) { worstT = tc; worst = i; }                               // the nearest sphere along the path is dealt with first
    }
    if (worst < 0) return o;
    const AIObstacle& b = obs[worst]; const float R = b.radius + clearance(b), tc = (std::min)(1.0f, (b.x * gx + b.y * gy + b.z * gz) / gl2);
    float mx = gx * tc - b.x, my = gy * tc - b.y, mz = gz * tc - b.z; float ml = std::sqrt(mx * mx + my * my + mz * mz);
    if (ml < 1.0f) { mx = 0.0f; my = 1.0f; mz = 0.0f; ml = 1.0f; }                                                      // dead centre: pass over the top
    const float k = R * 1.15f / ml; o.ax = b.x + mx * k; o.ay = b.y + my * k; o.az = b.z + mz * k; o.avoiding = true;      // a waypoint beside the sphere, on the side the path already leans to
    const float dc = std::sqrt(b.x * b.x + b.y * b.y + b.z * b.z) - b.radius;                                           // metres to the surface
    const float sp = (std::min)(speed, 900.0f); o.dropCruise = dc < sp * 0.8f + 600.0f; o.throttleScale = dc < sp * 2.0f ? 0.5f : 1.0f;       // the zone is sized from the speed CAPPED at 900 m/s: at warp speed (2.9 km/s) it used to grow to 12 km, so any planet near the 80 km route dropped the warp drive again and again (the path-based waypoint already steers round a body from far away)
    return o;
}

// ------------------------------------------------------------------------------------------------
//  STEADY AIM and WARP POLICY (see AISteadyAim / AIWarpMemory in GamingAI.h).  Allocation free.
// ------------------------------------------------------------------------------------------------
void GamingAI::SteadyAim(AISteadyAim& s, const AISteadyAimFacts& f, float& ox, float& oy, float& oz)
{
    const float gl = std::sqrt(f.gx * f.gx + f.gy * f.gy + f.gz * f.gz); if (gl < 1.0e-4f) { ox = s.wx; oy = s.wy; oz = s.wz; return; }
    const float ux = f.gx / gl, uy = f.gy / gl, uz = f.gz / gl, sp = std::sqrt(f.vx * f.vx + f.vy * f.vy + f.vz * f.vz); float ax = ux, ay = uy, az = uz;
    if (sp > 40.0f && f.dist > f.arrive * 2.0f)                                       // velocity compensation: lead against the sideways drift
    {
        const float along = f.vx * ux + f.vy * uy + f.vz * uz, lx = f.vx - ux * along, ly = f.vy - uy * along, lz = f.vz - uz * along, k = (std::max)(sp, 150.0f);
        ax = ux * k - lx * 0.9f; ay = uy * k - ly * 0.9f; az = uz * k - lz * 0.9f; const float al = std::sqrt(ax * ax + ay * ay + az * az); if (al > 1.0e-4f) { ax /= al; ay /= al; az /= al; }
    }
    if (f.time - s.lastTime > 0.25f) { s.wx = ax; s.wy = ay; s.wz = az; }              // a new trip: no history
    else
    {
        const float k = 1.0f - std::exp(-(std::min)(f.dt, 0.1f) * 7.0f); s.wx += (ax - s.wx) * k; s.wy += (ay - s.wy) * k; s.wz += (az - s.wz) * k;
        const float l = std::sqrt(s.wx * s.wx + s.wy * s.wy + s.wz * s.wz); if (l > 1.0e-4f) { s.wx /= l; s.wy /= l; s.wz /= l; } else { s.wx = ax; s.wy = ay; s.wz = az; }
    }
    s.lastTime = f.time; ox = s.wx; oy = s.wy; oz = s.wz;
}
bool GamingAI::StepWarp(AIWarpMemory& m, const AIWarpFacts& f)
{
    if (!f.cruising && !f.charging && f.allowed && f.time >= m.lockUntil && f.dist > f.engageDist && f.steerDemand < 0.25f && !f.obstacleClose) return true;     // a long trip, lined up: engage
    if (f.cruising && (f.dist < f.dropDist || !f.allowed)) return true;                                                                                                // arrived, or stand down for a fight
    if (f.cruising && f.obstacleClose) { m.lockUntil = f.time + f.lockSeconds; return true; }                                                                         // an obstacle is close: drop it and keep it off for a while
    return false;
}

// GOAL-DIRECTED STEERING.  The route has already chosen where to walk, so a clear and safe straight step is simply taken.  Only when it is blocked or dangerous are the other headings
// compared: closeness to the wanted heading against danger, with a short hold on the last choice so he does not alternate left / right.  (This used to score "progress", penalise places
// already visited and learn per-heading values; near a waypoint that made him wander in circles.)
int GamingAI::PlanMissionMove(AIMissionNavigation& m, float x, float y, float gx, float gy,
    float dt, const AINavigationCandidate* candidates, int count, bool committed)
{
    if (!candidates || count <= 0) return -1;
    count = (std::min)(count, 16); dt = (std::clamp)(dt, 0.0f, 0.1f);
    m.holdT -= dt;
    if (candidates[0].clear && candidates[0].danger < 0.05f) { m.action = 0; return 0; }
    const float distance = std::hypot(gx - x, gy - y);
    const float ux = distance > 0.01f ? (gx - x) / distance : 0.0f, uy = distance > 0.01f ? (gy - y) / distance : 0.0f;
    float best = -1.0e30f; int selected = -1;
    for (int i = 0; i < count; ++i) {
        const auto& c = candidates[i]; if (!c.clear) continue;
        const float dx = c.x - x, dy = c.y - y, length = std::hypot(dx, dy);
        const float align = length > 0.001f ? (dx * ux + dy * uy) / length : 0.0f;
        const float score = align * 2.0f - c.danger * (committed ? 1.2f : 4.0f) + (i == m.action && m.holdT > 0 ? 0.6f : 0.0f);
        if (score > best) { best = score; selected = i; }
    }
    if (selected != m.action) { m.action = selected; m.holdT = 0.5f; }
    return selected;
}

int GamingAI::SelectStreetPathPoint(float x, float z, const float* pathX, const float* pathZ, int count,
    AIStreetSegmentTest clear, const void* context, int& cursor)
{
    if (!pathX || !pathZ || count <= 0 || !clear) return -1;
    cursor = (std::clamp)(cursor, 0, count - 1);
    // The route point nearest to him, looking only forward.
    int nearest = cursor; float bestD = 1.0e30f;
    for (int i = cursor; i < (std::min)(count, cursor + 24); ++i) {
        const float dx = pathX[i] - x, dz = pathZ[i] - z, d = dx * dx + dz * dz;
        if (d < bestD) { bestD = d; nearest = i; }
    }
    cursor = nearest;
    // Aim well ahead: a distant aim point cannot be overshot and orbited the way the next 1 m cell could.
    for (int i = (std::min)(count - 1, nearest + 10); i > nearest; --i)
        if (clear(context, pathX[i], pathZ[i])) return i;
    if (bestD < 0.25f && nearest + 1 < count) return nearest + 1;       // standing on it: carry on to the next
    return nearest;
}

int GamingAI::FindStreetBreakoutCell(int width, int height, int start, AITerrainReader reader, const void* context,
    float preferX, float preferY, float minDistance, float maxDistance)
{
    constexpr int MaxCells = 192 * 192;
    static thread_local std::array<int, MaxCells> queue{};
    static thread_local std::array<uint8_t, MaxCells> seen{};
    if (width <= 0 || height <= 0 || width > 192 || height > 192 || !reader || start < 0 || start >= width * height) return -1;
    std::fill_n(seen.begin(), width * height, static_cast<uint8_t>(0));
    const int sx = start % width, sy = start / width;
    int head = 0, tail = 0, farthest = -1, chosen = -1; float farthestD = 4.0f, chosenScore = -1.0e30f;
    queue[tail++] = start; seen[start] = 1;
    while (head < tail) {
        const int cell = queue[head++], x = cell % width, y = cell / width;
        const float dx = static_cast<float>(x - sx), dy = static_cast<float>(y - sy), d = std::sqrt(dx * dx + dy * dy);
        if (d > farthestD) { farthestD = d; farthest = cell; }
        if (d >= minDistance && d <= maxDistance) {
            const float score = dx * preferX + dy * preferY + d * 0.25f;
            if (score > chosenScore) { chosenScore = score; chosen = cell; }
        }
        const int nx[4] = { x - 1, x + 1, x, x }, ny[4] = { y, y, y - 1, y + 1 };
        for (int i = 0; i < 4; ++i) {
            if (nx[i] < 0 || ny[i] < 0 || nx[i] >= width || ny[i] >= height) continue;
            const int next = ny[i] * width + nx[i]; if (seen[next]) continue;
            seen[next] = 1;
            if (reader(context, next).clear) queue[tail++] = next;
        }
    }
    return chosen >= 0 ? chosen : farthest;
}

int GamingAI::SelectStreetRouteExit(int size, int ix, int iz, int heading, int goalX, int goalZ, AIStreetExitTest test, const void* context, int& junctions)
{
    constexpr int Side = 64, States = Side * Side * 4;
    // Breadth-first over (junction, heading).  Each queued state remembers the first exit that led to it.  Fixed scratch, no allocation.
    static thread_local std::array<int16_t, States> queue{}, depth{};
    static thread_local std::array<int8_t, States> first{};
    static const int stepX[4] = { 1, 0, -1, 0 }, stepZ[4] = { 0, 1, 0, -1 };
    junctions = 0;
    if (!test || size <= 0 || size > Side || ix < 0 || iz < 0 || ix >= size || iz >= size || goalX < 0 || goalZ < 0 || goalX >= size || goalZ >= size) return -1;
    if (ix == goalX && iz == goalZ) return heading & 3;
    std::fill(depth.begin(), depth.end(), static_cast<int16_t>(-1));
    int head = 0, tail = 0;
    const int start = (iz * Side + ix) * 4 + (heading & 3);
    queue[tail++] = static_cast<int16_t>(start); depth[start] = 0; first[start] = -1;
    while (head < tail) {
        const int state = queue[head++], dir = state & 3, x = (state / 4) % Side, z = (state / 4) / Side;
        bool any = false;
        for (int turn = 0; turn < 4; ++turn) {
            static const int order[4] = { 0, 1, 3, 2 };                  // straight, the two turns, and back only if nothing else leads on
            if (turn == 3 && any) break;
            const int exit = (dir + order[turn]) & 3, nx = x + stepX[exit], nz = z + stepZ[exit];
            if (nx < 0 || nz < 0 || nx >= size || nz >= size || !test(context, x, z, exit)) continue;
            any = true;
            const int next = (nz * Side + nx) * 4 + exit;
            if (depth[next] >= 0) continue;
            depth[next] = static_cast<int16_t>(depth[state] + 1);
            first[next] = first[state] < 0 ? static_cast<int8_t>(exit) : first[state];
            if (nx == goalX && nz == goalZ) { junctions = depth[next]; return first[next]; }
            queue[tail++] = static_cast<int16_t>(next);
        }
    }
    return -1;
}

int GamingAI::ObserveStreetDelivery(AIStreetDeliveryMemory& m, float distance, float dt)
{
    // Driving round a block can take the car farther away for a while, so only a long spell with no new best counts.
    if (distance < m.best - 5.0f) { m.best = distance; m.idle = 0.0f; return 0; }
    m.idle += (std::clamp)(dt, 0.0f, 0.1f);
    if (m.idle < 40.0f) return 0;
    m.idle = 0.0f; m.best = 1.0e9f;
    return ++m.rescues;
}

AIStreetWorkOrder GamingAI::CommitStreetWork(AIStreetWorkMemory& m, const AIStreetWorkFacts& f)
{
    AIStreetWorkOrder o;
    if (!f.inBuilding) { m = AIStreetWorkMemory{}; return o; }
    const float dt = (std::clamp)(f.dt, 0.0f, 0.1f);
    if (f.objective != m.objective) { m.objective = f.objective; m.have = f.have; m.idle = 0.0f; m.started = false; }
    const bool working = f.work > m.work + 0.0001f;                    // the work bar moved on
    const bool counted = f.have > m.have;                              // one more of the objective is done
    m.itemIdle = working || f.work <= 0.0f ? 0.0f : m.itemIdle + dt;
    m.idle = working || counted ? 0.0f : m.idle + dt;
    m.work = f.work; m.have = f.have;
    if (f.objectiveHere && (f.have > 0 || working)) m.started = true;
    o.holdItem = f.atItem && f.work > 0.0f && m.itemIdle < 6.0f;       // a bar that has not moved for 6 s never will
    o.finishHere = f.objectiveHere && m.started && m.idle < 60.0f;     // a minute with nothing done: give the other behaviour a chance
    return o;
}

AIStreetLoopOrder GamingAI::GuardStreetLoop(AIStreetLoopMemory& m, const AIStreetLoopFacts& f)
{
    AIStreetLoopOrder o;
    const float dt = (std::clamp)(f.dt, 0.0f, 0.1f);
    m.clock += dt; m.breakT -= dt; m.shelveT -= dt; m.calmT += dt;
    if (m.calmT > 90.0f) m.strikes = 0;                                 // a long stretch without a loop: forgiven
    if (!m.primed) { m.primed = true; m.area = f.area; m.progress = f.progress; }
    if (f.progress != m.progress) {                                     // something was achieved: all is well
        m.progress = f.progress; m.count = m.next = 0; m.strikes = 0; m.changes = 0; m.breakT = m.shelveT = 0.0f;
    }
    bool looping = false;
    if (f.area != m.area) {
        // In and out of the same doors (or car) again and again is a loop too: five changes inside half a minute.
        m.area = f.area; m.count = m.next = 0;
        const int slots = static_cast<int>(m.changeAt.size());
        m.changeAt[m.changeNext] = m.clock; m.changeNext = (m.changeNext + 1) % slots;
        if (m.changes < slots) ++m.changes;
        if (m.changes >= 5 && m.clock - m.changeAt[(m.changeNext + slots - 5) % slots] < 30.0f) { looping = true; m.changes = 0; }
    }
    m.sampleT += dt;
    if (m.sampleT >= 1.0f) {
        m.sampleT -= 1.0f;
        m.x[m.next] = f.x; m.z[m.next] = f.z; m.busy[m.next] = f.working ? 1 : 0;
        m.next = (m.next + 1) % AIStreetLoopMemory::Samples;
        if (m.count < AIStreetLoopMemory::Samples) ++m.count;
        // Two windows: a tight one (stuck on the spot / circling) and a long one (shuffling round a wider patch).
        const int window[2] = { f.inCar ? 30 : (f.indoors ? 20 : 14), f.inCar ? 90 : (f.indoors ? 60 : 45) };
        const float limit[2] = { f.inCar ? 50.0f : (f.indoors ? 7.0f : 12.0f), f.inCar ? 120.0f : (f.indoors ? 20.0f : 30.0f) };
        for (int tier = 0; tier < 2 && !looping; ++tier) {
            if (m.count < window[tier]) continue;
            float lowX = f.x, highX = f.x, lowZ = f.z, highZ = f.z; int busy = 0;
            for (int i = 1; i <= window[tier]; ++i) {
                const int k = (m.next + AIStreetLoopMemory::Samples - i) % AIStreetLoopMemory::Samples;
                lowX = (std::min)(lowX, m.x[k]); highX = (std::max)(highX, m.x[k]);
                lowZ = (std::min)(lowZ, m.z[k]); highZ = (std::max)(highZ, m.z[k]); busy += m.busy[k];
            }
            if (tier == 0 && busy * 10 > window[tier] * 6) continue;    // busy at something: only the long window judges that
            looping = (std::max)(highX - lowX, highZ - lowZ) < limit[tier];
        }
    }
    if (looping) {
        ++m.strikes; m.calmT = 0.0f; m.centreX = f.x; m.centreZ = f.z; m.count = m.next = 0;
        m.breakT = 25.0f; m.shelveT = (std::min)(120.0f, 35.0f * static_cast<float>(m.strikes));
        o.fresh = true;
        if (m.strikes >= 3 && !f.inCar) { o.relocate = true; m.strikes = 0; m.breakT = 0.0f; }
    }
    else if (m.breakT > 0.0f && (f.arrived || std::hypot(f.x - m.centreX, f.z - m.centreZ) > (f.inCar ? 90.0f : 35.0f))) m.breakT = 0.0f;
    o.breakOut = m.breakT > 0.0f; o.shelve = m.shelveT > 0.0f; o.strikes = m.strikes;
    o.leaveCar = o.breakOut && f.inCar && m.strikes >= 2;
    o.centreX = m.centreX; o.centreZ = m.centreZ;
    return o;
}

AIGoalFix GamingAI::SolveGoalStall(AIGoalMemory& mem, AIGoalWatch& w, long sig, float dt, float rollA, float rollB, bool canVehicle, bool canFight, bool canRecover)
{
    w.fresh = false;
    if (sig != w.sig)                                                                                                             // the task moved on: whatever was being tried gets the credit
    {
        if (w.fix != AIGoalFix::None) { const int i = static_cast<int>(w.fix) - 1; ++mem.tries[i]; ++mem.wins[i]; mem.value[i] += (1.0f - mem.value[i]) * 0.2f; }
        w.sig = sig; w.stallT = 0.0f; w.fix = AIGoalFix::None; w.fixT = 0.0f; w.fails = 0; w.lastFix = -1; return AIGoalFix::None;
    }
    w.stallT += dt;
    if (w.fix != AIGoalFix::None)
    {
        if ((w.fixT -= dt) > 0.0f) return w.fix;                                                                                  // still giving it a chance
        const int i = static_cast<int>(w.fix) - 1; ++mem.tries[i]; mem.value[i] += (0.0f - mem.value[i]) * 0.2f; w.lastFix = i; w.fix = AIGoalFix::None; ++w.fails; w.stallT = 6.0f;        // it did not help: blamed, and the next one is tried soon
    }
    if (w.stallT < 8.0f) return AIGoalFix::None;
    bool ok[5] = { true, true, canVehicle, canFight, canRecover }; if (w.lastFix >= 0 && w.lastFix < 5) ok[w.lastFix] = false;       // never the same fix twice running
    int total = 0; for (int i = 0; i < 5; ++i) total += mem.tries[i]; const float eps = 0.25f / (1.0f + 0.1f * static_cast<float>(total));
    int pick = -1; if (rollA < eps) { int n = 0; for (int i = 0; i < 5; ++i) if (ok[i]) ++n; int k = static_cast<int>(rollB * static_cast<float>(n) * 0.999f); for (int i = 0; i < 5; ++i) if (ok[i] && k-- == 0) { pick = i; break; } }
    if (pick < 0) { float bv = -1.0f; for (int i = 0; i < 5; ++i) if (ok[i] && mem.value[i] > bv) { bv = mem.value[i]; pick = i; } }
    if (pick < 0) pick = 0;
    w.fix = static_cast<AIGoalFix>(1 + pick); w.fixT = 10.0f; w.fresh = true; return w.fix;
}
AIMoveAdvice GamingAI::SolveMovementStall(AIProblemMemory& mem, AIStall& s, float x, float y, float cx, float cy, float dt, float rollA, float rollB)
{
    AIMoveAdvice r; const float cl = std::sqrt(cx * cx + cy * cy);
    if (s.cooldown > 0.0f) s.cooldown -= dt;
    if (!s.init || (cl < 0.3f && s.fix == AIFix::Direct)) { s.init = true; s.ax = x; s.ay = y; s.aT = 0.0f; s.stallT = 0.0f; return r; }     // not trying to move: nothing to solve
    if (s.fix != AIFix::Direct)                                                                                                                 // carrying out a fix
    {
        const float ux = cl > 0.01f ? cx / cl : 0.0f, uy = cl > 0.01f ? cy / cl : 0.0f; r.override = true; r.fix = s.fix;
        switch (s.fix) { case AIFix::SideLeft: r.mx = -uy; r.my = ux; break; case AIFix::SideRight: r.mx = uy; r.my = -ux; break; case AIFix::BackOff: r.mx = -ux; r.my = -uy; break; default: r.mx = s.dx; r.my = s.dy; break; }
        if ((s.fixT -= dt) <= 0.0f)                                                                                                             // judge it: did the actor get away from where it was stuck?
        {
            const int idx = static_cast<int>(s.fix) - 1; const float moved = std::sqrt((x - s.sx) * (x - s.sx) + (y - s.sy) * (y - s.sy)); const bool ok = moved > 0.8f;
            ++mem.tries[idx]; if (ok) ++mem.wins[idx]; mem.value[idx] += ((ok ? 1.0f : 0.0f) - mem.value[idx]) * 0.2f;
            s.fix = AIFix::Direct; s.ax = x; s.ay = y; s.aT = 0.0f; s.stallT = ok ? 0.0f : 0.5f;
            if (ok) s.attempts = 0; else if (++s.attempts >= 6) { r.abandon = true; s.attempts = 0; s.cooldown = 3.0f; s.stallT = 0.0f; }
        }
        return r;
    }
    s.aT += dt;                                                                                                                                 // watching: every half second, has it moved?
    if (s.aT >= 0.5f) { const float moved = std::sqrt((x - s.ax) * (x - s.ax) + (y - s.ay) * (y - s.ay)); s.stallT = (moved < 0.25f) ? s.stallT + s.aT : 0.0f; s.ax = x; s.ay = y; s.aT = 0.0f; }
    if (s.stallT >= 1.0f && s.cooldown <= 0.0f)                                                                                                 // stalled: pick a fix (the best-valued, now and then a random one)
    {
        int total = 0; for (int i = 0; i < 4; ++i) total += mem.tries[i]; const float eps = 0.25f / (1.0f + 0.1f * static_cast<float>(total));
        int pick = 0; if (rollA < eps) pick = static_cast<int>(rollB * 3.99f); else for (int i = 1; i < 4; ++i) if (mem.value[i] > mem.value[pick]) pick = i;
        s.fix = static_cast<AIFix>(1 + pick); s.fixT = 0.9f; s.sx = x; s.sy = y;
        const float side = (rollB < 0.5f) ? 1.0f : -1.0f, ang = side * (1.9f + 1.0f * rollA), ca = std::cos(ang), sa = std::sin(ang), ux = cl > 0.01f ? cx / cl : 1.0f, uy = cl > 0.01f ? cy / cl : 0.0f;
        s.dx = ux * ca - uy * sa; s.dy = ux * sa + uy * ca;                                                                                      // the detour heads off to one side (about 110 - 165 degrees round)
    }
    return r;
}
int GamingAI::UnstickChoose(const AIUnstickMemory& m, float roll)
{
    const int total = m.tries[0] + m.tries[1] + m.tries[2]; const float eps = 0.22f / (1.0f + 0.15f * static_cast<float>(total));       // explore a lot at first, less as the evidence builds
    if (roll < eps) { const int pick = static_cast<int>(roll / eps * 3.0f); return pick > 2 ? 2 : pick; }
    int best = 0; for (int i = 1; i < 3; ++i) if (m.value[i] > m.value[best]) best = i; return best;
}
void GamingAI::UnstickReport(AIUnstickMemory& m, int a, bool ok)
{
    if (a < 0 || a > 2) return; ++m.tries[a]; if (ok) ++m.wins[a]; m.value[a] += ((ok ? 1.0f : 0.0f) - m.value[a]) * 0.2f;
}
void GamingAI::PoliceThiefEscaped(AIPoliceMemory& m) { ++m.losses; m.cunning = m.cunning + 0.08f > 1.0f ? 1.0f : m.cunning + 0.08f; }
AIPoliceOrder GamingAI::PlanPoliceUnit(const AIPoliceMemory& m, const AIPoliceFacts& f, const AIPoliceUnit& u)
{
    AIPoliceOrder o; const float tau = 6.2831853f;
    float smart = 0.14f * static_cast<float>(f.wanted) + 0.04f * static_cast<float>(f.level) + m.cunning; smart = (smart > 1.0f ? 1.0f : smart) * (f.aggression > 1.4f ? 1.4f : f.aggression); if (smart > 1.0f) smart = 1.0f;
    o.reaction = (1.6f - 1.3f * smart) * (f.visible ? 1.0f : 1.4f); if (o.reaction < 0.15f) o.reaction = 0.15f;
    o.speedScale = 0.82f + 0.34f * smart + 0.04f * static_cast<float>(f.wanted);
    const float dx = f.px - u.x, dy = f.py - u.y, dist = std::sqrt(dx * dx + dy * dy) + 0.001f;
    const float ux = dx / dist, uy = dy / dist;                                                                         // from the unit toward the thug
    float hx = f.speed > 2.0f ? f.pvx / (f.speed + 0.001f) : m.headX, hy = f.speed > 2.0f ? f.pvy / (f.speed + 0.001f) : m.headY;     // the way he is going (or has usually gone)
    const float hl = std::sqrt(hx * hx + hy * hy); if (hl > 0.001f) { hx /= hl; hy /= hl; } else { hx = ux; hy = uy; }
    const float sp = f.speed > 4.0f ? f.speed : (m.avgSpeed > 4.0f ? m.avgSpeed : 6.0f);
    float lead = smart * (dist / (u.car ? 24.0f : 9.0f)); if (lead > 3.5f) lead = 3.5f;                                     // seconds of lead: a clever unit aims where he WILL be
    const float predX = f.px + hx * sp * lead, predY = f.py + hy * sp * lead;
    const bool blind = !f.visible && f.sinceSeen > 1.5f;
    if (f.inBuilding)                                                                                                   // he went inside: a cordon round the door
    {
        o.role = AIPoliceRole::Hold; const float a = tau * static_cast<float>(u.slot) / static_cast<float>(u.squad < 1 ? 1 : u.squad), r = u.car ? 16.0f : 8.0f;
        o.targetX = f.px + std::cos(a) * r; o.targetY = f.py + std::sin(a) * r; o.shoot = false; return o;
    }
    if (blind)                                                                                                          // lost sight: search where he was, biased along his usual heading
    {
        o.role = AIPoliceRole::Search; const float reach = smart * 30.0f * (f.sinceSeen > 6.0f ? 1.0f : f.sinceSeen / 6.0f);
        const float a = tau * static_cast<float>(u.slot) / static_cast<float>(u.squad < 1 ? 1 : u.squad);
        o.targetX = f.lastX + hx * reach + std::cos(a) * 10.0f; o.targetY = f.lastY + hy * reach + std::sin(a) * 10.0f; return o;
    }
    if (!u.car)                                                                                                         // on foot: close in from all sides
    {
        o.role = AIPoliceRole::Surround; const float a = tau * static_cast<float>(u.slot) / static_cast<float>(u.squad < 1 ? 1 : u.squad) + 0.5f * std::sin(static_cast<float>(u.slot));
        const float r = dist > 14.0f ? 4.0f : 7.0f; o.targetX = f.px + std::cos(a) * r; o.targetY = f.py + std::sin(a) * r; o.shoot = f.wanted >= 2; return o;
    }
    switch (u.slot % 4)                                                                                                 // cars share the work
    {
    case 0: o.role = AIPoliceRole::Pursue; o.targetX = f.px; o.targetY = f.py; break;
    case 1: o.role = AIPoliceRole::Intercept; o.targetX = predX; o.targetY = predY; break;
    case 2: { o.role = AIPoliceRole::Block; const float ahead = 18.0f + 14.0f * smart; o.targetX = f.px + hx * ahead; o.targetY = f.py + hy * ahead; break; }
    default: { o.role = AIPoliceRole::Flank; const float side = (u.slot & 4) ? 1.0f : -1.0f; o.targetX = predX - hy * 12.0f * side; o.targetY = predY + hx * 12.0f * side; break; }
    }
    if (f.wanted >= 3 && f.inVehicle && dist < 22.0f && smart > 0.4f && (u.slot & 1) == 0) { o.role = AIPoliceRole::Ram; o.ram = true; o.targetX = f.px; o.targetY = f.py; o.speedScale *= 1.12f; }
    o.shoot = f.wanted >= 4 && dist < 30.0f;
    return o;
}


// =============================================================================================================================================
// VEHICLE INTELLIGENCE  (see AIVehicleFacts in GamingAI.h)
// Cost model: the per-call work is a stuck/TTC bookkeeping scan over at most 16 neighbours.  The heavy tactical evaluation (about 30 candidate lateral
// positions x 16 neighbours x 6 horizons, in the worst case ~3000 float operations) runs only when it is DUE: at the profile's decision rate (lowered by
// distance-based LOD), at once on an emergency event, and not at all while nothing is nearby and the vehicle is not stuck.  No allocation anywhere.
// =============================================================================================================================================
namespace {
    constexpr float kVHorizon[7] = { 0.0f, 0.25f, 0.5f, 1.0f, 2.0f, 3.0f, 5.0f };               // prediction intervals in seconds (index 0 = now)
    constexpr float kVStageTime[kAIVehicleStages] = { 0.6f, 1.1f, 1.8f, 2.6f, 3.6f, 4.8f, 6.2f, 8.5f };   // seconds of no progress that open recovery stages 1..8
    std::atomic<bool> g_vehicleDebug{ false };

    inline float VCl(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
    inline float VAbs(float v) { return v < 0.0f ? -v : v; }

    // One candidate manoeuvre: where to steer and how fast to go, with the outcome of its evaluation.
    struct VCandidate {
        float lat = 0, speed = 0, score = -1.0e9f, ttc = 1.0e9f, clearance = 99.0f;
        AIVehicleReject reject = AIVehicleReject::None;
        bool opposing = false, emergency = false, passes = false;
    };

    // Where a neighbour will be sideways after t seconds: heading for its reserved (claimed) lateral position when it has one, else carrying on at its current sideways speed.
    inline float VNeighbourLat(const AIVehicleNeighbour& n, float t, float lo, float hi) {
        const float move = n.claimed ? VCl(n.claimLat - n.lat, -4.0f * t, 4.0f * t) : n.latVel * t;
        return VCl(n.lat + move, lo - 1.5f, hi + 1.5f);
    }

    // Remember a manoeuvre that did not work so it is not retried while the circumstances are unchanged.
    inline void VRememberFailure(AIVehicleMemory& m, float lat, float until) {
        m.failLat[m.failNext] = lat; m.failUntil[m.failNext] = until; m.failNext = (m.failNext + 1) % kAIVehicleFailSlots;
    }

    // EVALUATE one candidate: speed plan (follow / stop short of whatever blocks the swept lane), then the predicted collision sweep over the horizons, then the elimination tests
    // (collision, physics, oncoming conflict, reservation) and finally the utility score.  A rejected candidate keeps score = -1e9 and its reason.
    void VEvaluate(VCandidate& c, const AIVehicleFacts& f, const AIDriverProfile& p, const AIVehicleMemory& m, float brakeDecel, float tLook,
                   const AIVehicleNeighbour* lead, float leadBumper, float myPriority)
    {
        const AIVehicleBody& b = f.body;
        const float halfL = b.length * 0.5f, halfW = b.width * 0.5f, rate = (std::max)(0.5f, b.latRate);
        const float margin = 1.0f + 1.6f * (1.0f - p.awareness);                                                       // longitudinal safety margin (m)
        float latMargin = VCl(0.35f + 0.5f * p.defensive - 0.25f * p.aggression, 0.12f, 0.9f);                         // lateral clearance wanted beside another vehicle (m)
        if (m.stage >= 3) latMargin *= 0.8f;                                                                           // being stuck lowers the standards a little
        c.opposing = (c.lat < f.legalMinLat - 0.01f) || (c.lat > f.legalMaxLat + 0.01f);
        const float dLatMove = VAbs(c.lat - f.lat);

        // ---- SPEED PLAN: the fastest speed from which the vehicle can still match the speed of (or stop short of) whatever blocks the lane it will sweep ----
        // vSafe: what the vehicle may do while SWEEPING sideways (every lane it passes through counts).  vDest: what it could do once settled in the destination lane - a candidate that slides
        // into a free lane at low speed is judged by the speed it can then carry, which is what makes gaps and escape lanes worth taking.
        float vSafe = c.emergency ? 0.0f : (std::max)(0.0f, f.desiredSpeed), vDest = vSafe;
        const float headway = (0.35f + 0.75f * (1.0f - p.aggression)) * (1.0f + 0.3f * (1.0f - p.awareness));          // seconds of gap a cautious driver keeps
        const float swLo = (std::min)(f.lat, c.lat), swHi = (std::max)(f.lat, c.lat);
        for (int i = 0; i < f.count && !c.emergency; ++i) {
            const AIVehicleNeighbour& n = f.neighbours[i];
            const float band = (b.width + n.width) * 0.5f + latMargin;
            const float dLat = n.lat < swLo ? swLo - n.lat : (n.lat > swHi ? n.lat - swHi : 0.0f);
            if (dLat >= band) continue;                                                                                // not in the swept lane
            const float ahead = n.along - (halfL + n.length * 0.5f);
            if (ahead < -0.5f) continue;                                                                               // alongside / behind: the sweep below handles it
            const float nv = n.oncoming ? 0.0f : (std::max)(0.0f, n.speed);
            const float standoff = 2.0f + headway * nv;
            float stopDist;
            if (n.oncoming) { const float e = (std::max)(f.speed, 3.0f), share = e / (e + VAbs(n.speed)); stopDist = (std::max)(0.0f, ahead * share - standoff); }   // both close: only our share of the gap is ours to stop in
            else stopDist = (std::max)(0.0f, ahead - standoff);
            const float vLimit = std::sqrt(nv * nv + 2.0f * brakeDecel * stopDist);                                    // v^2 = vLead^2 + 2 a d: arrive at the stand-off no faster than the leader
            vSafe = (std::min)(vSafe, vLimit);
            if (VAbs(n.lat - c.lat) < band) vDest = (std::min)(vDest, vLimit);
        }
        c.speed = vSafe;

        // ---- PREDICTED COLLISION SWEEP over the configured horizons (limited by how far this driver looks) ----
        bool hit = false; float ttc = 1.0e9f, clear = 99.0f;
        for (int h = 0; h < 7; ++h) {
            const float t = kVHorizon[h]; if (h > 1 && t > tLook) break;
            float vt = f.speed > vSafe ? (std::max)(vSafe, f.speed - brakeDecel * t) : (std::min)(vSafe, f.speed + b.accel * t);   // speed after t seconds of the plan
            const float x = (f.speed + vt) * 0.5f * t;
            const float lt = f.lat + VCl(c.lat - f.lat, -rate * t, rate * t);
            for (int i = 0; i < f.count; ++i) {
                const AIVehicleNeighbour& n = f.neighbours[i];
                const float nx = n.along + n.speed * t - x, nl = VNeighbourLat(n, t, f.minLat, f.maxLat);
                const float lenPhys = halfL + n.length * 0.5f, widPhys = halfW + n.width * 0.5f, dl = VAbs(lt - nl);
                if (VAbs(nx) < lenPhys + margin) clear = (std::min)(clear, dl - widPhys);                              // how close it gets sideways while level with it
                if (h == 0) continue;
                // Vehicles already overlapping NOW are a contact situation to escape from, not a reason to reject every option.
                if (VAbs(n.along) < lenPhys && VAbs(n.lat - f.lat) < widPhys) continue;
                if (VAbs(nx) < lenPhys + 0.3f && dl < widPhys + 0.1f) { hit = true; if (t < ttc) ttc = t; }
            }
        }
        c.clearance = clear; c.ttc = ttc;
        if (hit && !c.emergency) { c.reject = AIVehicleReject::Collision; return; }

        // ---- PHYSICS: a sideways move too large for the speed and the tyres is not available ----
        const float stab = VCl(dLatMove * VAbs(f.speed) / (VCl(b.grip, 0.3f, 2.0f) * 9.81f * 12.0f), 0.0f, 4.0f);
        if (stab > 2.5f) { c.reject = AIVehicleReject::Physics; return; }

        // ---- OPPOSING SIDE: never without permission; with it, the WHOLE manoeuvre (out, past the leader, back) must finish before any oncoming vehicle reaches the conflict point ----
        if (c.opposing) {
            if (!f.allowOpposing) { c.reject = AIVehicleReject::Boundary; return; }
            float tPass = dLatMove / rate + VAbs(c.lat - f.desiredLat) / rate;                                         // out and back
            if (lead) {
                const float rel = (std::max)(1.5f, f.speed + b.accel * 1.0f - (std::max)(0.0f, lead->speed));
                tPass += (leadBumper + b.length + lead->length + 2.0f * margin + 4.0f) / rel;
            }
            const float safety = 1.15f + 0.6f * (1.0f - p.riskTolerance);
            for (int i = 0; i < f.count; ++i) {
                const AIVehicleNeighbour& n = f.neighbours[i];
                if (!n.oncoming || VAbs(n.lat - c.lat) > (halfW + n.width * 0.5f + 1.2f) || n.along < -n.length) continue;
                const float gapN = (std::max)(0.0f, n.along - halfL - n.length * 0.5f);
                if (gapN / ((std::max)(f.speed, 3.0f) + VAbs(n.speed)) < tPass * safety) { c.reject = AIVehicleReject::Oncoming; return; }
            }
        }

        // ---- RESERVATIONS: another vehicle with equal or higher priority has already claimed this space ----
        for (int i = 0; i < f.count; ++i) {
            const AIVehicleNeighbour& n = f.neighbours[i];
            if (!n.claimed || n.priority < myPriority) continue;
            if (VAbs(n.claimLat - c.lat) < (halfW + n.width * 0.5f + latMargin) * 0.9f && VAbs(n.along) < halfL + n.length * 0.5f + 10.0f + (std::max)(0.0f, f.speed - n.speed)) { c.reject = AIVehicleReject::Reserved; return; }
        }

        // ---- UTILITY SCORE (weights follow the driver's character) ----
        const float wProgress = 3.0f + 2.0f * p.aggression + (f.racing ? 1.5f : 0.0f);
        const float wClear = 1.2f + 1.5f * p.defensive, wRisk = 4.0f * (1.2f - 0.6f * p.riskTolerance);
        const float wRoute = 1.4f + 1.2f * (1.0f - p.aggression) + 2.0f * f.cornerK, wTime = 0.6f, wStab = 1.1f - 0.4f * p.experience;
        const float wOpp = 2.5f * (1.1f - p.overtakeConfidence) + 1.5f * (1.0f - p.aggression), wDisrupt = 1.0f + 1.5f * p.defensive;
        const float progress = (0.4f * vSafe + 0.6f * vDest) / (std::max)(f.desiredSpeed, 1.0f);
        const float clearTerm = VCl(clear / (2.0f * b.width), 0.0f, 1.0f);
        const float riskTerm = c.ttc < 4.0f ? 1.0f - c.ttc / 4.0f : 0.0f;
        const float deviation = VAbs(c.lat - f.desiredLat) / (std::max)(2.0f, (f.maxLat - f.minLat) * 0.5f);
        const float exec = VCl(dLatMove / rate / 5.0f, 0.0f, 1.0f);
        float disrupt = 0.0f;                                                                                          // would we cut in front of a faster vehicle behind?
        float fail = 0.0f;
        for (int i = 0; i < f.count; ++i) {
            const AIVehicleNeighbour& n = f.neighbours[i];
            if (n.along < 0.0f && n.along > -(15.0f + b.length) && !n.oncoming && n.speed > vSafe + 2.0f && VAbs(n.lat - c.lat) < (halfW + n.width * 0.5f + 0.6f) && dLatMove > 0.8f) disrupt = 1.0f;
        }
        for (int k = 0; k < kAIVehicleFailSlots; ++k) if (m.failUntil[k] > f.time && VAbs(m.failLat[k] - c.lat) < 0.8f) fail = 1.0f;
        const float win = (m.winUntil > f.time && VAbs(m.winLat - c.lat) < 0.8f) ? 1.0f : 0.0f;
        const float nudge = (m.stage == 2 && dLatMove > 0.4f && dLatMove < 1.6f) ? 0.8f : 0.0f;                         // recovery stage 2: a small change of position is worth trying
        c.score = wProgress * progress + wClear * clearTerm - wRisk * riskTerm - wRoute * deviation - wTime * exec - wStab * stab
                - (c.opposing ? wOpp : 0.0f) - wDisrupt * disrupt - 2.5f * fail + 0.6f * win + nudge;
    }

    // DECIDE: build the candidate set, evaluate it, drop the impossible, take the best, then apply commitment and hysteresis.  Called only when a decision is due.
    void VThink(AIVehicleMemory& m, const AIVehicleFacts& f, const AIDriverProfile& p, float ttcNow, bool emergency, float myPriority)
    {
        const AIVehicleBody& b = f.body;
        const float halfL = b.length * 0.5f, halfW = b.width * 0.5f, rate = (std::max)(0.5f, b.latRate);
        const float dmgK = 1.0f - 0.35f * VCl(b.damage, 0.0f, 1.0f);
        const float maxBrake = b.brake * dmgK, comfBrake = maxBrake * (0.55f + 0.45f * p.brakingConfidence);
        const float brakeDecel = emergency ? maxBrake : comfBrake;
        const float tLook = 2.0f + 3.0f * p.awareness;
        const float latMarginG = VCl(0.35f + 0.5f * p.defensive - 0.25f * p.aggression, 0.12f, 0.9f);
        ++m.dbg.evaluations;

        // The leader to pass: the nearest slower same-direction vehicle ahead in the current lane.
        const AIVehicleNeighbour* lead = nullptr; float leadBumper = 1.0e9f;
        for (int i = 0; i < f.count; ++i) {
            const AIVehicleNeighbour& n = f.neighbours[i];
            if (n.oncoming || VAbs(n.lat - f.lat) >= (b.width + n.width) * 0.5f + latMarginG) continue;
            const float ahead = n.along - (halfL + n.length * 0.5f);
            if (ahead < -0.5f || ahead > 140.0f || n.speed > f.desiredSpeed - 1.0f) continue;
            if (ahead < leadBumper) { leadBumper = ahead; lead = &n; }
        }

        // ---- CANDIDATE LATERAL POSITIONS: the navigation's wish, "stay here", an even grid across the corridor, and the exact pass lines hugging the nearest vehicles ----
        VCandidate cand[kAIVehicleMaxCandidates]; int nc = 0;
        const float maxDev = (m.stage >= 3) ? 1.0e9f : (6.0f + 6.0f * p.aggression) * (1.0f - 0.75f * f.cornerK);        // recovery stage 3: the search area widens
        auto add = [&](float lat, bool force) {
            lat = VCl(lat, f.minLat, f.maxLat);
            if (!force && VAbs(lat - f.desiredLat) > maxDev && VAbs(lat - f.lat) > 0.05f) return;
            lat = f.lat + VCl(lat - f.lat, -rate * 5.0f, rate * 5.0f);                                                 // only what can be reached within the longest horizon
            for (int k = 0; k < nc; ++k) if (VAbs(cand[k].lat - lat) < 0.15f) return;
            if (nc < kAIVehicleMaxCandidates - 1) cand[nc++].lat = lat;                                                // (one slot is kept for the emergency stop)
        };
        add(f.desiredLat, true); add(f.lat, true);
        const float span = f.maxLat - f.minLat;
        if (span > 0.1f) {
            const float step = (std::max)(halfW + 0.2f, span / 16.0f);
            for (float lat = f.minLat; lat <= f.maxLat + 0.001f; lat += step) add(lat, false);
        }
        for (int i = 0, used = 0; i < f.count && used < 4; ++i) {
            const AIVehicleNeighbour& n = f.neighbours[i]; if (VAbs(n.along) > 60.0f + VAbs(f.speed)) continue;
            const float off = (b.width + n.width) * 0.5f + latMarginG + 0.15f;
            add(n.lat + off, false); add(n.lat - off, false); ++used;
        }

        // ---- EVALUATE every candidate; eliminate the impossible BEFORE scoring ----
        int best = -1, viable = 0; float second = -1.0e9f;
        for (int k = 0; k < static_cast<int>(AIVehicleReject::Count); ++k) m.dbg.rejected[k] = 0;
        bool passViable = false;
        for (int k = 0; k < nc; ++k) {
            VEvaluate(cand[k], f, p, m, brakeDecel, tLook, lead, leadBumper, myPriority);
            if (lead) cand[k].passes = VAbs(cand[k].lat - lead->lat) > (halfW + lead->width * 0.5f + latMarginG);
            if (cand[k].reject != AIVehicleReject::None) { ++m.dbg.rejected[static_cast<int>(cand[k].reject)]; continue; }
            ++viable; if (cand[k].passes && lead) passViable = true;
            if (best < 0 || cand[k].score > cand[best].score) { if (best >= 0) second = cand[best].score; best = k; }
            else if (cand[k].score > second) second = cand[k].score;
        }
        m.dbg.candidates = static_cast<uint8_t>(nc); m.dbg.viable = static_cast<uint8_t>(viable);

        // ---- NOTHING VIABLE: the maximum controlled stop is always available ----
        VCandidate stop; stop.lat = f.lat; stop.emergency = true;
        if (best < 0) { VEvaluate(stop, f, p, m, maxBrake, tLook, lead, leadBumper, myPriority); stop.score = 0.0f; stop.reject = AIVehicleReject::None; emergency = true; }
        VCandidate chosen = (best >= 0) ? cand[best] : stop;

        // ---- COMMITMENT: keep the manoeuvre in progress unless the new one is clearly better (hysteresis).  Emergencies always override. ----
        const float hyst = 0.35f + 0.5f * (1.0f - p.aggression);
        if (!emergency && best >= 0 && m.commitT > 0.0f) {
            int keep = -1;
            for (int k = 0; k < nc; ++k) if (cand[k].reject == AIVehicleReject::None && VAbs(cand[k].lat - m.targetLat) < 0.45f && (keep < 0 || VAbs(cand[k].lat - m.targetLat) < VAbs(cand[keep].lat - m.targetLat))) keep = k;
            if (keep >= 0 && chosen.score < cand[keep].score + hyst) chosen = cand[keep];
        }

        // ---- CLASSIFY the decision ----
        const float shift = VAbs(chosen.lat - f.lat);
        AIManoeuvre kind;
        if (emergency) kind = AIManoeuvre::EmergencyBrake;
        else if (shift > 0.6f) kind = (lead && chosen.passes) ? AIManoeuvre::Overtake : AIManoeuvre::LaneShift;
        else if (chosen.speed < 0.6f && f.desiredSpeed > 2.0f) kind = AIManoeuvre::Wait;
        else if (chosen.speed < f.desiredSpeed * 0.97f) kind = (chosen.speed >= f.speed - 0.5f) ? AIManoeuvre::Follow : AIManoeuvre::Brake;
        else kind = AIManoeuvre::Cruise;

        // ---- OVERTAKE PHASES: opportunity -> preparation -> commitment -> execution -> return -> complete (or abort when the plan stops being safe) ----
        if (kind == AIManoeuvre::Overtake) {
            if (m.overtake == AIOvertakePhase::None || m.overtake == AIOvertakePhase::Complete || m.overtake == AIOvertakePhase::Opportunity) m.overtake = AIOvertakePhase::Preparation;
            else if (m.overtake == AIOvertakePhase::Preparation) m.overtake = AIOvertakePhase::Commitment;
            else if (m.overtake == AIOvertakePhase::Commitment) m.overtake = AIOvertakePhase::Execution;
            if (lead) m.overtakeLead = lead->id;
        }
        else if (m.overtake == AIOvertakePhase::Preparation || m.overtake == AIOvertakePhase::Commitment || m.overtake == AIOvertakePhase::Execution) {
            const AIVehicleNeighbour* L = nullptr;
            for (int i = 0; i < f.count; ++i) if (f.neighbours[i].id == m.overtakeLead) { L = &f.neighbours[i]; break; }
            if (!L || L->along < 0.0f) m.overtake = AIOvertakePhase::Return;                                           // the leader is behind us: swing back
            else { VRememberFailure(m, chosen.lat, f.time + 6.0f); m.overtake = AIOvertakePhase::Complete; }          // circumstances changed with the leader still ahead: ABORT and remember it
        }
        else if (m.overtake == AIOvertakePhase::Return) { if (VAbs(f.lat - f.desiredLat) < 0.6f) m.overtake = AIOvertakePhase::Complete; }
        else if (m.overtake == AIOvertakePhase::Complete) m.overtake = AIOvertakePhase::None;
        if (kind != AIManoeuvre::Overtake && m.overtake == AIOvertakePhase::None && passViable) m.overtake = AIOvertakePhase::Opportunity;
        if (m.overtake == AIOvertakePhase::Return && kind != AIManoeuvre::Overtake) kind = AIManoeuvre::LaneShift;    // returning to the lane is still a lateral move

        // ---- STABILITY: count direction reversals of the lateral decision (oscillation) and start the commitment timer for a new lateral decision ----
        const float dir = shift > 0.5f ? ((chosen.lat > f.lat) ? 1.0f : -1.0f) : 0.0f;
        if (dir != 0.0f && m.lastDir != 0.0f && dir != m.lastDir) { ++m.flips; m.flipT = 3.0f; }
        if (dir != 0.0f) m.lastDir = dir;
        if (VAbs(chosen.lat - m.targetLat) > 0.45f && !emergency) m.commitT = (kind == AIManoeuvre::Overtake ? 1.5f : 0.6f) + 0.8f * (1.0f - p.aggression) + (m.flips >= 3 ? 1.0f : 0.0f);

        // ---- CONFIDENCE and result ----
        const float riskTerm = chosen.ttc < 4.0f ? 1.0f - chosen.ttc / 4.0f : 0.0f;
        m.confidence = emergency ? 0.2f : VCl(1.0f - 0.8f * riskTerm - (viable <= 1 ? 0.2f : 0.0f), 0.1f, 1.0f);
        m.dbg.ttc = (std::min)(ttcNow, chosen.ttc); m.dbg.bestScore = chosen.score; m.dbg.confidence = m.confidence;
        m.targetLat = chosen.lat; m.targetSpeed = chosen.speed; m.manoeuvre = kind;
    }
}

AIDriverProfile GamingAI::VehicleDriverProfile(AIDriverType type, float difficulty01) {
    //                                aggr  pat   react risk  ovtk  def   brake aware exp   rate  recov
    struct Row { float v[11]; };
    static const Row kRows[8] = {
        { { 0.15f, 0.85f, 0.45f, 0.10f, 0.15f, 0.90f, 0.80f, 0.60f, 0.60f,  8.0f, 0.50f } },   // defensive civilian
        { { 0.30f, 0.70f, 0.35f, 0.25f, 0.35f, 0.60f, 0.80f, 0.70f, 0.75f, 10.0f, 0.65f } },   // experienced civilian
        { { 0.25f, 0.50f, 0.65f, 0.20f, 0.15f, 0.40f, 0.50f, 0.40f, 0.25f,  6.0f, 0.30f } },   // inexperienced
        { { 0.90f, 0.30f, 0.25f, 0.75f, 0.85f, 0.15f, 0.85f, 0.70f, 0.70f, 14.0f, 0.70f } },   // aggressive racer
        { { 0.70f, 0.60f, 0.15f, 0.50f, 0.70f, 0.50f, 0.95f, 0.95f, 0.95f, 18.0f, 0.90f } },   // professional racer
        { { 0.75f, 0.45f, 0.20f, 0.60f, 0.90f, 0.25f, 0.85f, 0.80f, 0.80f, 16.0f, 0.75f } },   // opportunistic racer
        { { 0.45f, 0.70f, 0.20f, 0.30f, 0.40f, 0.85f, 0.90f, 0.85f, 0.85f, 14.0f, 0.80f } },   // highly defensive racer
        { { 1.00f, 0.15f, 0.30f, 0.95f, 0.95f, 0.05f, 0.70f, 0.50f, 0.45f, 14.0f, 0.50f } },   // reckless racer
    };
    const Row& r = kRows[static_cast<int>(type) & 7];
    AIDriverProfile p;
    p.aggression = r.v[0]; p.patience = r.v[1]; p.reaction = r.v[2]; p.riskTolerance = r.v[3]; p.overtakeConfidence = r.v[4]; p.defensive = r.v[5];
    p.brakingConfidence = r.v[6]; p.awareness = r.v[7]; p.experience = r.v[8]; p.decisionRate = r.v[9]; p.recovery = r.v[10];
    // DIFFICULTY changes competence, never speed: a harder driver reacts sooner, sees more, decides faster and recovers better.
    const float d = VCl(difficulty01, 0.0f, 1.0f);
    p.reaction *= 1.5f - 0.9f * d; p.awareness = VCl(p.awareness * (0.8f + 0.35f * d), 0.0f, 1.0f); p.experience = VCl(p.experience * (0.8f + 0.35f * d), 0.0f, 1.0f);
    p.decisionRate *= 0.8f + 0.5f * d; p.recovery = VCl(p.recovery * (0.8f + 0.35f * d), 0.0f, 1.0f);
    return p;
}

AIVehicleOrder GamingAI::PlanVehicle(AIVehicleMemory& m, const AIVehicleFacts& f, const AIDriverProfile& p) {
    const float dt = VCl(f.dt, 0.0005f, 0.25f);
    const AIVehicleBody& b = f.body;
    if (!m.started) { m.started = true; m.outLat = f.lat; m.outSpeed = f.speed; m.targetLat = f.desiredLat; m.targetSpeed = f.desiredSpeed; m.thinkT = 0.0f; }
    const AIManoeuvre prevKind = m.manoeuvre; const uint8_t prevStage = m.stage;
    m.commitT = (std::max)(0.0f, m.commitT - dt); m.reverseCool = (std::max)(0.0f, m.reverseCool - dt);
    if (m.flipT > 0.0f) { m.flipT -= dt; if (m.flipT <= 0.0f) m.flips = 0; }
    const float myPriority = m.stuckT + static_cast<float>(f.id) * 1.0e-4f;                                          // deadlock priority: who has waited longest, id as the deterministic tie-break

    // ---- 1. CHEAP PER-CALL SCAN: time to collision with what is in the lane we are in (the event trigger for an emergency reassessment) ----
    float ttcNow = 1.0e9f;
    for (int i = 0; i < f.count; ++i) {
        const AIVehicleNeighbour& n = f.neighbours[i];
        if (VAbs(n.lat - f.lat) >= (b.width + n.width) * 0.5f + 0.35f) continue;
        const float ahead = n.along - (b.length + n.length) * 0.5f, closing = f.speed - n.speed;
        if (ahead < -0.5f || closing <= 0.1f) continue;
        ttcNow = (std::min)(ttcNow, (std::max)(0.0f, ahead) / closing);
    }
    const float emergTTC = VCl(1.0f + 1.6f * p.awareness + 0.8f * p.experience - 1.2f * p.reaction, 0.8f, 3.5f);        // slow reactions notice late
    const bool emergencyNow = ttcNow < emergTTC && !f.grace;
    if (emergencyNow && !m.emergency) { m.forceThink = true; ++m.dbg.emergencies; }
    m.emergency = emergencyNow;

    // ---- 2. PROGRESS / STUCK DETECTION and the eight recovery stages ----
    const bool wants = f.desiredSpeed > 2.5f && !f.legitimateStop;
    const float spd = VAbs(f.speed);
    if (wants && spd < 1.2f && m.reverseT <= 0.0f) { m.stuckT += dt * (1.0f + (f.inContact ? 0.8f : 0.0f) + (f.facingError > 1.9f ? 1.0f : 0.0f)); m.movingT = 0.0f; }
    else if (spd > 3.0f && m.reverseT <= 0.0f) {
        m.movingT += dt;
        if (m.movingT > 0.8f) {
            m.stuckT = (std::max)(0.0f, m.stuckT - dt * 3.0f);
            if (m.stage > 0 && m.stuckT < 0.2f) { m.winLat = m.targetLat; m.winUntil = f.time + 8.0f; ++m.dbg.recoveries; m.reversals = 0; m.stage = 0; m.yieldT = 0.0f; }   // it worked: favour it for a while
        }
    }
    else if (!wants) m.stuckT = (std::max)(0.0f, m.stuckT - dt * 2.0f);
    if (m.flips >= 4) m.stuckT += dt * 0.5f;                                                                        // left-right oscillation is no progress either
    const float scale = VCl(0.7f + 0.6f * p.patience - 0.25f * p.recovery, 0.5f, 1.5f);
    uint8_t stage = 0; for (int k = 0; k < kAIVehicleStages; ++k) if (m.stuckT >= kVStageTime[k] * scale) stage = static_cast<uint8_t>(k + 1);
    if (stage > m.stage) {                                                                                          // a stage has FAILED to free the vehicle: remember what was tried, reassess at once
        if (VAbs(m.targetLat - f.lat) > 0.3f) VRememberFailure(m, m.targetLat, f.time + 6.0f + 8.0f * p.patience);
        m.forceThink = true;
    }
    m.stage = stage;

    // ---- 3. DEADLOCK: stuck vehicles waiting on each other.  The one with the highest priority (waited longest, id as tie-break) goes; the others yield and make room. ----
    m.yieldNow = false;
    if (m.yieldT < 0.0f) m.yieldT = (std::min)(0.0f, m.yieldT + dt);                                               // a yield that ran too long is on cooldown: this vehicle tries too
    const AIVehicleNeighbour* winner = nullptr;
    if (stage >= 5 && m.yieldT >= 0.0f) {
        for (int i = 0; i < f.count; ++i) {
            const AIVehicleNeighbour& n = f.neighbours[i];
            if (!n.stuck || VAbs(n.along) > (b.length + n.length) * 0.5f + 14.0f || VAbs(n.lat - f.lat) > 6.0f) continue;
            if (n.priority > myPriority && (!winner || n.priority > winner->priority)) winner = &n;
        }
        if (winner) { m.yieldNow = true; m.yieldT += dt; if (m.yieldT > 3.5f) m.yieldT = -4.0f; }
    }

    // ---- 4. REVERSE (stage 6+): only with room behind and not twice in a row; afterwards the forward search resumes with the failures remembered ----
    if (m.reverseT > 0.0f) {
        m.reverseT -= dt;
        if (f.rearClear < 1.0f || m.reverseT <= 0.0f) {
            m.reverseT = 0.0f; m.reverseCool = 3.0f; ++m.reversals;
            m.stuckT = kVStageTime[(std::min)(1 + m.reversals, 6)] * scale;                                         // back to a mid stage, not zero: the next escalation comes sooner
            m.forceThink = true;
        }
    }
    else if (stage >= 6 && m.reverseCool <= 0.0f && f.mayReverse && f.rearClear > 2.0f) {
        m.reverseT = VCl(0.6f + f.rearClear * 0.22f, 0.7f, 1.9f);
        m.reverseSide = ((f.maxLat - f.lat) >= (f.lat - f.minLat)) ? 1.0f : -1.0f;                                  // the nose swings toward the side with more room
        m.manoeuvre = AIManoeuvre::Reverse;
    }

    // ---- 5. DECIDE (when due) ----
    const bool idle = f.count == 0 && stage == 0 && m.reverseT <= 0.0f;
    if (idle) {                                                                                                     // FAST PATH: nothing near, nothing wrong - the navigation's wish is the plan, at zero cost
        m.targetLat = f.desiredLat; m.targetSpeed = f.desiredSpeed; m.manoeuvre = AIManoeuvre::Cruise; m.confidence = 1.0f; m.dbg.ttc = 1.0e9f; m.dbg.candidates = 0; m.dbg.viable = 0;
        if (m.overtake == AIOvertakePhase::Execution || m.overtake == AIOvertakePhase::Commitment || m.overtake == AIOvertakePhase::Preparation) m.overtake = AIOvertakePhase::Return;
        else if (m.overtake == AIOvertakePhase::Return && VAbs(f.lat - f.desiredLat) < 0.6f) m.overtake = AIOvertakePhase::Complete;
        else if (m.overtake == AIOvertakePhase::Complete || m.overtake == AIOvertakePhase::Opportunity) m.overtake = AIOvertakePhase::None;
        m.thinkT = 0.0f;
    }
    else if (m.reverseT <= 0.0f) {
        m.thinkT -= dt;
        const float interval = (1.0f / VCl(p.decisionRate, 2.0f, 40.0f)) * (1.0f + 3.0f * VCl(f.lod, 0.0f, 1.0f));   // distant / unimportant vehicles think less often
        if (m.forceThink || m.thinkT <= 0.0f) {
            VThink(m, f, p, ttcNow, emergencyNow, myPriority);
            m.thinkT = (ttcNow < 3.0f) ? (std::min)(interval, 0.05f) : interval;                                   // vehicles in danger get tactical priority
            m.forceThink = false;
        }
    }

    // ---- 6. COMPOSE THE ORDER (smoothed: no sudden steering or pedal jumps except in an emergency) ----
    AIVehicleOrder o; o.stage = stage; o.ttc = ttcNow; o.confidence = m.confidence; o.overtake = m.overtake;
    o.manoeuvre = m.manoeuvre; o.emergency = m.emergency;
    float tLat = m.targetLat, tSpeed = m.targetSpeed;
    if (m.yieldNow) {                                                                                               // yield: hold position and slide away from the vehicle that has priority to give it room
        const float away = (winner && winner->lat > f.lat) ? -1.0f : 1.0f;
        tLat = VCl(f.lat + away * 1.2f, f.minLat, f.maxLat); tSpeed = 0.0f; o.manoeuvre = AIManoeuvre::Yield; o.yield = true;
    }
    if (m.reverseT > 0.0f) { o.reverse = true; o.manoeuvre = AIManoeuvre::Reverse; tSpeed = -2.0f; tLat = VCl(f.lat + m.reverseSide * 1.0f, f.minLat, f.maxLat); }
    else if (stage >= 2 && stage < 6 && o.manoeuvre == AIManoeuvre::Cruise) o.manoeuvre = AIManoeuvre::Recover;
    const bool following = (o.manoeuvre == AIManoeuvre::Cruise || o.manoeuvre == AIManoeuvre::Follow || o.manoeuvre == AIManoeuvre::Brake || o.manoeuvre == AIManoeuvre::Wait);
    const float latStep = b.latRate * (m.emergency ? 3.0f : 1.4f) * dt;
    if (following && VAbs(tLat - f.desiredLat) < 0.05f) m.outLat = tLat;                                            // cruising: the navigation's own line, untouched
    else m.outLat += VCl(tLat - m.outLat, -latStep, latStep);
    m.outLat = VCl(m.outLat, f.lat - 4.0f, f.lat + 4.0f);
    if (m.emergency || o.reverse) m.outSpeed = tSpeed;
    else {
        if (tSpeed < m.outSpeed) m.outSpeed = (std::max)(tSpeed, m.outSpeed - b.brake * 1.4f * dt);                // smooth braking ...
        else m.outSpeed = (std::min)(tSpeed, m.outSpeed + b.accel * 2.0f * dt);                                     // ... and throttle
        if (tSpeed > f.speed) m.outSpeed = (std::max)(m.outSpeed, f.speed);                                         // never hold a vehicle back below what it is already doing
    }
    o.targetLat = m.outLat; o.targetSpeed = m.outSpeed;
    o.replan = stage >= 7;
    o.resetAllowed = stage >= 8 && (m.reversals >= 1 || !f.mayReverse || f.rearClear < 2.0f);                       // the emergency recovery mechanism is the LAST resort
    m.resetAllowed = o.resetAllowed; m.replan = o.replan;

    // ---- 7. DIAGNOSTICS (state changes only, and only when switched on) ----
    if (g_vehicleDebug.load(std::memory_order_relaxed) && (o.manoeuvre != prevKind || stage != prevStage)) {
        static const wchar_t* const kNames[10] = { L"Cruise", L"Follow", L"Brake", L"Emergency", L"LaneShift", L"Overtake", L"Yield", L"Wait", L"Reverse", L"Recover" };
        debug.logLevelMessage(LogLevel::LOG_DEBUG, L"[VehicleAI] id=" + std::to_wstring(f.id) + L" " + kNames[static_cast<int>(o.manoeuvre) % 10] + L" stage=" + std::to_wstring(static_cast<int>(stage))
            + L" ttc=" + std::to_wstring(ttcNow > 99.0f ? 99.0f : ttcNow) + L" conf=" + std::to_wstring(m.confidence) + L" viable=" + std::to_wstring(static_cast<int>(m.dbg.viable)) + L"/" + std::to_wstring(static_cast<int>(m.dbg.candidates))
            + L" stuck=" + std::to_wstring(m.stuckT));
    }
    return o;
}

// DEADLOCK RESOLUTION: who moves first when several vehicles wait on each other.  Deterministic: score from time waited, free escape space, right of way, urgency and the ability to
// reverse; the lowest id wins a tie.  Returns the index of the vehicle granted movement priority (-1 for an empty list); the others hold or make room.
int GamingAI::ResolveVehicleDeadlock(const AIVehicleDeadlockEntry* entries, int count) {
    int best = -1; float bestScore = -1.0e30f;
    for (int i = 0; i < count; ++i) {
        const AIVehicleDeadlockEntry& e = entries[i];
        const float s = e.waited * 1.0f + e.escapeSpace * 0.6f + e.rightOfWay * 2.0f + e.urgency + (e.canReverse ? 0.5f : 0.0f);
        if (best < 0 || s > bestScore + 1.0e-4f || (VAbs(s - bestScore) <= 1.0e-4f && e.id < entries[best].id)) { best = i; bestScore = s; }
    }
    return best;
}

void GamingAI::SetVehicleDebug(bool enabled) { g_vehicleDebug.store(enabled, std::memory_order_relaxed); }
bool GamingAI::VehicleDebugEnabled() { return g_vehicleDebug.load(std::memory_order_relaxed); }

// REPEATABLE SCENARIOS (section 23 of the brief).  A deterministic one-dimensional world drives real PlanVehicle brains through kinematics limited by each vehicle's body, so
// the same code the games run is checked for collisions, recovery time and failed manoeuvres.  Call on demand (for example from a debug key); nothing runs automatically.
namespace {
    struct VSim {
        float s = 0, x = 0, v = 0, len = 4.5f, wid = 1.8f, desiredSpeed = 0, desiredLat = 0, minLat = -3.5f, maxLat = 3.5f, legalMin = -3.5f, legalMax = 3.5f;
        float dir = 1.0f;                       // travel direction along s
        bool allowOpposing = false, fixed = false;
        AIVehicleMemory mem; AIDriverProfile prof = GamingAI::VehicleDriverProfile(AIDriverType::ProfessionalRacer, 0.7f);
    };
    // Runs `n` vehicles for `seconds`; returns the collision count and fills the result.  Lateral x is measured to the right of +s; each vehicle's own lat is x * dir.
    void VRunSim(VSim* v, int n, float seconds, AIVehicleScenarioResult& r) {
        const float dt = 0.05f; bool pairHit[8][8] = {}; r.minGap = 1.0e9f;
        for (float t = 0.0f; t < seconds; t += dt) {
            for (int i = 0; i < n; ++i) {
                VSim& e = v[i]; if (e.fixed) continue;
                AIVehicleNeighbour nb[kAIVehicleMaxNeighbours]; int nn = 0; float rear = 30.0f;
                for (int j = 0; j < n && nn < kAIVehicleMaxNeighbours; ++j) {
                    if (j == i) continue; const VSim& o = v[j]; const float along = (o.s - e.s) * e.dir; if (along > 160.0f || along < -60.0f) continue;
                    AIVehicleNeighbour& q = nb[nn++]; q = AIVehicleNeighbour();
                    q.along = along; q.lat = o.x * e.dir; q.speed = o.v * o.dir * e.dir; q.length = o.len; q.width = o.wid; q.id = j; q.oncoming = (o.dir != e.dir);
                    q.stationary = VAbs(o.v) < 0.3f; q.stuck = !o.fixed && o.mem.stuckT > 1.0f; q.claimed = o.mem.started && !o.fixed; q.claimLat = o.mem.outLat * (o.dir * e.dir); q.priority = o.mem.stuckT + static_cast<float>(j) * 1.0e-4f;
                    if (along < 0.0f && VAbs(q.lat - e.x * e.dir) < 2.0f) rear = (std::min)(rear, -along - (o.len + e.len) * 0.5f);
                }
                AIVehicleFacts f; f.id = i; f.time = t; f.dt = dt; f.lat = e.x * e.dir; f.speed = e.v;
                f.body.length = e.len; f.body.width = e.wid; f.body.accel = 5.0f; f.body.brake = 9.0f; f.body.latRate = 4.0f;
                f.minLat = e.minLat; f.maxLat = e.maxLat; f.legalMinLat = e.legalMin; f.legalMaxLat = e.legalMax; f.desiredLat = e.desiredLat; f.desiredSpeed = e.desiredSpeed;
                f.rearClear = (std::max)(0.0f, rear); f.allowOpposing = e.allowOpposing; f.racing = true; f.neighbours = nb; f.count = nn;
                const AIVehicleOrder o = GamingAI::PlanVehicle(e.mem, f, e.prof);
                // Execute through limited kinematics: the vehicle only accelerates / brakes / slides as its body allows.
                const float a = (o.targetSpeed > e.v) ? 5.0f : -9.0f * (o.emergency ? 1.0f : 0.8f);
                e.v = o.reverse ? -2.0f : (a > 0.0f ? (std::min)(o.targetSpeed, e.v + a * dt) : (std::max)(o.targetSpeed, e.v + a * dt));
                const float dl = VCl(o.targetLat - f.lat, -4.0f * dt, 4.0f * dt);
                e.x += dl * e.dir; e.x = VCl(e.x, e.minLat, e.maxLat);
            }
            for (int i = 0; i < n; ++i) if (!v[i].fixed) v[i].s += v[i].v * v[i].dir * dt;
            for (int i = 0; i < n; ++i) for (int j = i + 1; j < n; ++j) {
                const float ds = VAbs(v[i].s - v[j].s) - (v[i].len + v[j].len) * 0.5f, dx = VAbs(v[i].x - v[j].x) - (v[i].wid + v[j].wid) * 0.5f;
                if (dx < 0.4f) r.minGap = (std::min)(r.minGap, ds);
                if (ds < 0.0f && dx < 0.0f && i < 8 && j < 8 && !pairHit[i][j]) { pairHit[i][j] = true; ++r.collisions; }
            }
        }
        for (int i = 0; i < n; ++i) { r.evaluations += v[i].mem.dbg.evaluations; for (int k = 0; k < kAIVehicleFailSlots; ++k) if (v[i].mem.failUntil[k] > 0.0f) ++r.failedManoeuvres; }
    }
}

int GamingAI::RunVehicleScenarios(AIVehicleScenarioResult* results, int capacity, bool log) {
    int done = 0;
    auto finish = [&](AIVehicleScenarioResult& r) {
        if (log) debug.logLevelMessage(LogLevel::LOG_INFO, std::wstring(L"[VehicleAI scenario] ") + r.name + (r.passed ? L" PASS" : L" FAIL") + L" collisions=" + std::to_wstring(r.collisions)
            + L" minGap=" + std::to_wstring(r.minGap) + L" resolve=" + std::to_wstring(r.resolveTime) + L"s evals=" + std::to_wstring(r.evaluations) + L" failedManoeuvres=" + std::to_wstring(r.failedManoeuvres));
    };
    // 1. A slow vehicle in front of a faster one on a road wide enough to pass.
    if (done < capacity) {
        VSim v[2]; AIVehicleScenarioResult& r = results[done]; r = AIVehicleScenarioResult(); r.name = L"Slow vehicle obstructing";
        for (int i = 0; i < 2; ++i) { v[i].maxLat = 6.0f; v[i].legalMin = 0.5f; v[i].legalMax = 6.0f; }                // a road two vehicles wide on the driving side
        v[0].s = 0; v[0].v = 25; v[0].x = 2.0f; v[0].desiredLat = 2.0f; v[0].desiredSpeed = 30;
        v[1].s = 45; v[1].v = 10; v[1].x = 2.0f; v[1].desiredLat = 2.0f; v[1].desiredSpeed = 10; v[1].prof = VehicleDriverProfile(AIDriverType::ExperiencedCivilian, 0.5f);
        VRunSim(v, 2, 20.0f, r); r.passed = r.collisions == 0 && v[0].s > v[1].s + 8.0f; r.resolveTime = 20.0f; finish(r); ++done;
    }
    // 2. Overtaking in the opposing lane with oncoming traffic: whatever it chooses must not collide.
    if (done < capacity) {
        VSim v[3]; AIVehicleScenarioResult& r = results[done]; r = AIVehicleScenarioResult(); r.name = L"Overtake with oncoming traffic";
        for (int i = 0; i < 3; ++i) { v[i].minLat = -3.5f; v[i].maxLat = 3.5f; v[i].legalMin = 1.0f; v[i].legalMax = 3.5f; v[i].allowOpposing = true; }
        v[0].s = 0; v[0].v = 25; v[0].x = 2.2f; v[0].desiredLat = 2.2f; v[0].desiredSpeed = 30;
        v[1].s = 40; v[1].v = 10; v[1].x = 2.2f; v[1].desiredLat = 2.2f; v[1].desiredSpeed = 10; v[1].prof = VehicleDriverProfile(AIDriverType::DefensiveCivilian, 0.5f);
        v[2].s = 260; v[2].dir = -1.0f; v[2].v = 25; v[2].x = -2.2f; v[2].desiredLat = 2.2f; v[2].desiredSpeed = 25; v[2].legalMin = 1.0f; v[2].legalMax = 3.5f;
        VRunSim(v, 3, 20.0f, r); r.passed = r.collisions == 0; r.resolveTime = 20.0f; finish(r); ++done;
    }
    // 3. Head-on in the same lane (one driver is in the wrong lane): both brains must avoid it.
    if (done < capacity) {
        VSim v[2]; AIVehicleScenarioResult& r = results[done]; r = AIVehicleScenarioResult(); r.name = L"Head-on collision avoidance";
        v[0].s = 0; v[0].v = 20; v[0].x = 0.0f; v[0].desiredLat = 0.0f; v[0].desiredSpeed = 25; v[0].allowOpposing = true;
        v[1].s = 190; v[1].dir = -1.0f; v[1].v = 20; v[1].x = 0.0f; v[1].desiredLat = 0.0f; v[1].desiredSpeed = 25; v[1].allowOpposing = true;
        VRunSim(v, 2, 12.0f, r); r.passed = r.collisions == 0; r.resolveTime = 12.0f; finish(r); ++done;
    }
    // 4. Boxed in on three sides: it must try the legitimate options, then reverse.
    if (done < capacity) {
        VSim v[4]; AIVehicleScenarioResult& r = results[done]; r = AIVehicleScenarioResult(); r.name = L"Boxed in on all sides";
        v[0].s = 0; v[0].v = 0; v[0].x = 0.0f; v[0].desiredLat = 0.0f; v[0].desiredSpeed = 20; v[0].minLat = -2.0f; v[0].maxLat = 2.0f; v[0].legalMin = -2.0f; v[0].legalMax = 2.0f;
        v[1].s = 6.5f; v[1].fixed = true; v[1].x = 0.0f; v[2].s = 0.5f; v[2].fixed = true; v[2].x = -2.1f; v[3].s = 0.5f; v[3].fixed = true; v[3].x = 2.1f;
        VRunSim(v, 4, 20.0f, r); r.passed = r.collisions == 0 && v[0].mem.reversals >= 1; r.resolveTime = 20.0f; finish(r); ++done;
    }
    // 5. Two vehicles nose to nose on a road wide enough to pass sideways: deadlock resolution must separate them.
    if (done < capacity) {
        VSim v[2]; AIVehicleScenarioResult& r = results[done]; r = AIVehicleScenarioResult(); r.name = L"Mutual deadlock";
        v[0].s = 0; v[0].v = 0; v[0].x = 0.0f; v[0].desiredLat = 0.0f; v[0].desiredSpeed = 15; v[0].minLat = -3.0f; v[0].maxLat = 3.0f; v[0].legalMin = -3.0f; v[0].legalMax = 3.0f;
        v[1].s = 6.5f; v[1].dir = -1.0f; v[1].v = 0; v[1].x = 0.0f; v[1].desiredLat = 0.0f; v[1].desiredSpeed = 15; v[1].minLat = -3.0f; v[1].maxLat = 3.0f; v[1].legalMin = -3.0f; v[1].legalMax = 3.0f;
        VRunSim(v, 2, 25.0f, r); r.passed = r.collisions == 0 && v[0].s > v[1].s; r.resolveTime = 25.0f; finish(r); ++done;
    }
    return done;
}

//==============================================================================
// Strategic Intelligence and Adaptive Learning System (SIALS) - Phase 1
// Implementation of AIStrategyManager (see GamingAI.h for the design overview).
// Everything below works on fixed size arrays: no heap allocation happens in
// Update() / Evaluate(); strings are only built for logging and Explain().
//==============================================================================
namespace {
    inline float StratClamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
    inline float StratSane(float v, float fallback) { return std::isfinite(v) ? v : fallback; }
    inline int StratRank(StratPriority p) { return static_cast<int>(p); }

    // Default authority of each instruction source (a player or the environment outranks a chatty NPC).
    float StratDefaultAuthority(StratSource s) {
        static const float table[static_cast<int>(StratSource::Count)] = { 0.60f, 0.70f, 0.50f, 0.30f, 0.90f, 0.70f, 0.80f, 0.40f, 0.80f };
        const int i = static_cast<int>(s);
        return (i >= 0 && i < static_cast<int>(StratSource::Count)) ? table[i] : 0.5f;
    }
}

AIStrategyManager::AIStrategyManager(StratGame game) : m_cfg(DefaultConfig(game)), m_game(game), m_replan(false) {
    StratScope scope; scope.game = game;                     // the manager's own store is scoped to its game
    m_ownStore.SetScope(scope);
    m_store = &m_ownStore;
}

// Per game presets. Only data differs between games; the decision logic is shared.
StratConfig AIStrategyManager::DefaultConfig(StratGame game) {
    StratConfig c;
    switch (game) {
    case StratGame::StreetThug:         // jobs are optional and rewarding; pursuit handling must be quick
        c.wReward = 0.20f; c.wImportance = 0.15f; c.switchCooldown = 1.5f; c.retryLimit = 3; c.blockedTimeout = 90.0f;
        break;
    case StratGame::SoldierOn:          // mission discipline: longer commitment, survival weighs more, fewer retries
        c.wSurvival = 0.20f; c.wRisk = 0.18f; c.minExecute = 2.0f; c.hysteresis = 0.10f; c.retryLimit = 2; c.retryCooldown = 1.5f;
        break;
    case StratGame::SpaceExplorer:      // long travel legs: tolerate slower objectives
        c.timeHorizon = 300.0f; c.minExecute = 3.0f; c.blockedTimeout = 120.0f;
        break;
    case StratGame::NeonArena:          // fast arena: short commitment, quick replanning
        c.minExecute = 0.8f; c.switchCooldown = 0.5f; c.evalInterval = 0.10f; c.timeHorizon = 30.0f; c.retryCooldown = 1.0f;
        break;
    default: break;
    }
    return c;
}

void AIStrategyManager::Configure(const StratConfig& config) {
    StratConfig c = config;
    // Clamp everything so a bad profile cannot produce NaN scores, zero intervals or endless retries.
    auto nonNeg = [](float v, float lo, float hi) { return std::isfinite(v) ? (std::min)((std::max)(v, lo), hi) : lo; };
    c.wImportance = nonNeg(c.wImportance, 0.0f, 4.0f); c.wUrgency = nonNeg(c.wUrgency, 0.0f, 4.0f);
    c.wSuccess = nonNeg(c.wSuccess, 0.0f, 4.0f); c.wReward = nonNeg(c.wReward, 0.0f, 4.0f); c.wSurvival = nonNeg(c.wSurvival, 0.0f, 4.0f);
    c.wCost = nonNeg(c.wCost, 0.0f, 4.0f); c.wRisk = nonNeg(c.wRisk, 0.0f, 4.0f); c.wTime = nonNeg(c.wTime, 0.0f, 4.0f);
    c.wAuthority = nonNeg(c.wAuthority, 0.0f, 1.0f); c.bandWeight = nonNeg(c.bandWeight, 0.0f, 2.0f);
    c.agingRate = nonNeg(c.agingRate, 0.0f, 1.0f); c.agingMax = nonNeg(c.agingMax, 0.0f, 2.0f);
    c.hysteresis = nonNeg(c.hysteresis, 0.0f, 1.0f); c.minExecute = nonNeg(c.minExecute, 0.0f, 60.0f);
    c.switchCooldown = nonNeg(c.switchCooldown, 0.0f, 60.0f); c.evalInterval = nonNeg(c.evalInterval, 0.01f, 5.0f);
    c.retryLimit = (std::min)((std::max)(c.retryLimit, 0), 20); c.retryCooldown = nonNeg(c.retryCooldown, 0.0f, 120.0f);
    c.blockedTimeout = nonNeg(c.blockedTimeout, 0.0f, 3600.0f); c.timeHorizon = nonNeg(c.timeHorizon, 1.0f, 36000.0f);
    c.noMoveTime = nonNeg(c.noMoveTime, 0.5f, 120.0f); c.moveEpsilon = nonNeg(c.moveEpsilon, 0.01f, 1000.0f); c.failureWindow = nonNeg(c.failureWindow, 1.0f, 600.0f);
    c.timeoutFactor = nonNeg(c.timeoutFactor, 1.0f, 50.0f); c.categoryCooldown = nonNeg(c.categoryCooldown, 0.0f, 120.0f); c.recoveryHold = nonNeg(c.recoveryHold, 0.0f, 120.0f);
    c.penaltyAmount = nonNeg(c.penaltyAmount, 0.0f, 0.6f); c.penaltyDecayTime = nonNeg(c.penaltyDecayTime, 1.0f, 3600.0f);
    c.navRequestLimit = (std::max)(1, c.navRequestLimit); c.collisionLimit = (std::max)(1, c.collisionLimit); c.actionFailLimit = (std::max)(1, c.actionFailLimit);
    c.interruptLimit = (std::max)(1, c.interruptLimit); c.conflictLimit = (std::max)(1, c.conflictLimit); c.escalationLimit = (std::max)(1, c.escalationLimit);
    c.threat.targetMinHold = nonNeg(c.threat.targetMinHold, 0.0f, 60.0f); c.threat.switchMargin = nonNeg(c.threat.switchMargin, 0.0f, 1.0f);
    c.threat.emergencyHealth = nonNeg(c.threat.emergencyHealth, 0.0f, 1.0f); c.threat.confidenceMin = nonNeg(c.threat.confidenceMin, 0.0f, 1.0f);
    c.threat.engageThreshold = (std::min)((std::max)(std::isfinite(c.threat.engageThreshold) ? c.threat.engageThreshold : 0.2f, -1.0f), 1.0f);
    c.threat.responseHold = nonNeg(c.threat.responseHold, 0.0f, 60.0f); c.threat.staleTime = nonNeg(c.threat.staleTime, 0.1f, 60.0f);
    c.predictionBlend = nonNeg(c.predictionBlend, 0.0f, 1.0f); c.predictionHorizon = nonNeg(c.predictionHorizon, 1.0f, 3600.0f);
    c.wImpact = nonNeg(c.wImpact, 0.0f, 4.0f); c.wInterrupt = nonNeg(c.wInterrupt, 0.0f, 4.0f); c.teamTrust = nonNeg(c.teamTrust, 0.0f, 1.0f);
    c.planDepth = (std::min)((std::max)(c.planDepth, 1), kPlanMaxDepth); c.planNodeBudget = (std::min)((std::max)(c.planNodeBudget, 4), kPlanMaxNodes); c.maxReplans = (std::min)((std::max)(c.maxReplans, 0), 8);
    c.evalBudgetMicros = nonNeg(c.evalBudgetMicros, 0.0f, 1.0e6f); c.throttleMax = nonNeg(c.throttleMax, 1.0f, 16.0f);
    if (c.threat.targetPolicy > 4) c.threat.targetPolicy = 0;
    std::lock_guard<std::mutex> lock(m_mutex);
    m_cfg = c;
}

StratConfig AIStrategyManager::GetConfig() const { std::lock_guard<std::mutex> lock(m_mutex); return m_cfg; }

void AIStrategyManager::SetLogging(bool enabled) { std::lock_guard<std::mutex> lock(m_mutex); m_cfg.logging = enabled; }

void AIStrategyManager::Reset() {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (int i = 0; i < kStratMaxObjectives; ++i) m_obj[i] = StratObjective();
    for (int i = 0; i < kStratEndedRing; ++i) m_ended[i] = Ended();
    m_endedHead = 0; m_time = 0; m_sinceEval = 0; m_activeFor = 0; m_lastSwitch = -1000.0f;
    m_nextId = 1; m_lastFlags = 0; m_revision = 0; m_active = -1; m_first = true; m_replan.store(false);
    m_pendingReason = StratReason::Idle; m_decision = StratDecision(); m_stats = StratStats();
    // Phase 2 state: the personality and configuration are kept, everything learned in this run is forgotten.
    m_threat.Reset(); m_threatReport = StratThreatReport(); m_threatTime = -1000.0f; m_ctx = StratContext(); m_fm = FailMon();
    for (int i = 0; i < kStratPenalties; ++i) m_pen[i] = Penalty();
    for (int i = 0; i < kStratFailureHistory; ++i) m_failHist[i] = StratFailureRecord();
    for (int i = 0; i < kStratFailureKinds; ++i) m_catCooldown[i] = 0;
    m_failHead = 0; m_failCount = 0; m_conflict = 0; m_commitBoostUntil = 0; m_failureUntil = -1.0f;
    m_lastFailure = StratFailure::None; m_lastRecovery = StratRecovery::None; m_lastFailObj = 0; m_lastEscalated = false;
    m_mem.Clear(); m_row = StratQRow(); m_stateIdx = 0; m_visitId = 0; m_memT = 0; m_visitT = 0; m_prevFlags = 0;      // learned data lives in the store and is kept
}

const wchar_t* AIStrategyManager::StateName(StratTaskState s) {
    static const wchar_t* n[] = { L"Pending", L"Ready", L"Evaluating", L"Executing", L"Blocked", L"Interrupted", L"Suspended", L"Completed", L"Failed", L"Cancelled", L"Replanning" };
    const int i = static_cast<int>(s); return (i >= 0 && i < 11) ? n[i] : L"?";
}
const wchar_t* AIStrategyManager::ReasonName(StratReason r) {
    static const wchar_t* n[] = { L"idle", L"only candidate", L"highest score", L"preempted by higher priority", L"resumed", L"previous objective ended", L"previous task failed, retrying elsewhere" };
    const int i = static_cast<int>(r); return (i >= 0 && i < 7) ? n[i] : L"?";
}
const wchar_t* AIStrategyManager::HoldName(StratHold h) {
    static const wchar_t* n[] = { L"none", L"active objective not interruptible", L"minimum execution time", L"switch cooldown", L"hysteresis margin", L"critical objective active" };
    const int i = static_cast<int>(h); return (i >= 0 && i < 6) ? n[i] : L"?";
}
const wchar_t* AIStrategyManager::EndName(StratEnd e) {
    static const wchar_t* n[] = { L"none", L"completed", L"expired", L"failure condition", L"task timed out", L"retry limit reached", L"dependency failed", L"blocked too long", L"cancelled", L"unrecoverable" };
    const int i = static_cast<int>(e); return (i >= 0 && i < 10) ? n[i] : L"?";
}

// Diagnostics: [MasterAI][Tag] message. Only called on state changes, never per frame.
void AIStrategyManager::Log(const wchar_t* tag, const std::wstring& message) const {
    if (!m_cfg.logging) return;
    debug.logLevelMessage(LogLevel::LOG_DEBUG, std::wstring(L"[MasterAI][") + tag + L"] " + message);
}

int AIStrategyManager::FindSlot(uint32_t id) const {
    if (id == 0) return -1;
    int found = -1;
    for (int i = 0; i < kStratMaxObjectives; ++i) {
        if (!m_obj[i].used || m_obj[i].ins.id != id) continue;
        if (!IsTerminal(m_obj[i].state)) return i;      // a live objective always wins over an ended one with the same id
        found = i;
    }
    return found;
}

// A free slot, else the oldest ended objective (its record is recycled), else -1 (every slot is live).
int AIStrategyManager::AllocSlot() const {
    int oldest = -1;
    for (int i = 0; i < kStratMaxObjectives; ++i) {
        if (!m_obj[i].used) return i;
        if (IsTerminal(m_obj[i].state) && (oldest < 0 || m_obj[i].acceptedAt < m_obj[oldest].acceptedAt)) oldest = i;
    }
    return oldest;
}

int AIStrategyManager::DependencyState(uint32_t id) const {
    const int slot = FindSlot(id);
    if (slot >= 0 && !IsTerminal(m_obj[slot].state)) return 0;
    for (int i = 0; i < kStratEndedRing; ++i) if (m_ended[i].id == id) return m_ended[i].ok ? 1 : 2;
    if (slot >= 0) return m_obj[slot].state == StratTaskState::Completed ? 1 : 2;
    return 3;
}

StratPriority AIStrategyManager::EffectivePriority(const StratObjective& o) const {
    const StratPriority stepMin = o.steps[o.current].minPriority;
    return StratRank(stepMin) > StratRank(o.ins.priority) ? stepMin : o.ins.priority;
}

StratVerdict AIStrategyManager::SubmitInstruction(const StratInstruction& in, const StratTaskSpec* steps, int stepCount) {
    StratVerdict v;
    std::lock_guard<std::mutex> lock(m_mutex);
    auto reject = [&](StratReject why) {
        v.ack = StratAck::Rejected; v.reason = why; ++m_stats.rejected;
        if (why == StratReject::Duplicate) m_conflict += 1.0f;        // repeated conflicting orders are evidence of a conflict
        Log(L"Strategy", L"Instruction rejected (reason " + std::to_wstring(static_cast<int>(why)) + L")");
        return v;
    };
    // ---- validation ----
    if (!steps || stepCount <= 0) return reject(StratReject::NoSteps);
    if (stepCount > kStratMaxSteps) return reject(StratReject::TooManySteps);
    if (in.dependCount > kStratMaxDeps || static_cast<int>(in.source) >= static_cast<int>(StratSource::Count)) return reject(StratReject::Invalid);
    if (!std::isfinite(in.lifetime) || in.lifetime < 0.0f || !std::isfinite(in.x + in.y + in.z)) return reject(StratReject::Invalid);
    for (int s = 0; s < stepCount; ++s) {
        const StratTaskSpec& t = steps[s];
        if (!std::isfinite(t.estTime + t.resourceCost + t.exposure + t.survivalBenefit + t.successProb + t.timeout + t.x + t.y + t.z) || t.estTime < 0.0f || t.timeout < 0.0f) return reject(StratReject::Invalid);
        if ((in.permittedActions & (1u << (static_cast<uint32_t>(t.kind) & 31u))) == 0) return reject(StratReject::Unauthorised);
    }
    if (in.id != 0) { const int existing = FindSlot(in.id); if (existing >= 0 && !IsTerminal(m_obj[existing].state)) return reject(StratReject::Duplicate); }
    for (int i = 0; i < kStratMaxObjectives; ++i) {         // the same job aimed at the same target is a duplicate, not a second job
        const StratObjective& o = m_obj[i];
        if (!o.used || IsTerminal(o.state) || o.ins.objectiveKind != in.objectiveKind || o.ins.hasTarget != in.hasTarget) continue;
        if (in.hasTarget ? (o.ins.targetEntity == in.targetEntity && std::fabs(o.ins.x - in.x) < 0.5f && std::fabs(o.ins.y - in.y) < 0.5f && std::fabs(o.ins.z - in.z) < 0.5f) : o.ins.targetEntity == in.targetEntity)
            return reject(StratReject::Duplicate);
    }
    for (int d = 0; d < in.dependCount; ++d) {
        if (in.dependsOn[d] == 0 || (in.id != 0 && in.dependsOn[d] == in.id)) return reject(StratReject::Invalid);
        const int ds = DependencyState(in.dependsOn[d]);
        if (ds == 2) return reject(StratReject::DependencyFailed);
        if (ds == 3) return reject(StratReject::UnknownDependency);
    }
    const int slot = AllocSlot();
    if (slot < 0) return reject(StratReject::CapacityFull);
    if (m_team && in.teamKey != 0 && !m_team->Claim(in.teamKey, m_memberId, m_time)) return reject(StratReject::Duplicate);       // a team mate already holds this work

    // ---- accept: copy, clamp every normalised value, then report whether it competes now or waits ----
    StratObjective& o = m_obj[slot];
    o = StratObjective();
    o.used = true; o.ins = in;
    o.ins.id = in.id != 0 ? in.id : m_nextId++;
    if (in.id >= m_nextId) m_nextId = in.id + 1;                 // never hand out an id a caller already chose
    o.ins.importance = StratClamp01(StratSane(in.importance, 0.5f)); o.ins.urgency = StratClamp01(StratSane(in.urgency, 0.3f));
    o.ins.reward = StratClamp01(StratSane(in.reward, 0.5f)); o.ins.riskTolerance = StratClamp01(StratSane(in.riskTolerance, 0.5f));
    o.ins.requiredResource = StratClamp01(StratSane(in.requiredResource, 0.0f));
    o.ins.authority = in.authority < 0.0f ? StratDefaultAuthority(in.source) : StratClamp01(StratSane(in.authority, 0.5f));
    o.stepCount = stepCount;
    for (int s = 0; s < stepCount; ++s) {
        o.steps[s] = steps[s];
        o.steps[s].resourceCost = StratClamp01(o.steps[s].resourceCost); o.steps[s].exposure = StratClamp01(o.steps[s].exposure);
        o.steps[s].survivalBenefit = StratClamp01(o.steps[s].survivalBenefit); o.steps[s].successProb = StratClamp01(o.steps[s].successProb);
        o.stepState[s] = StratTaskState::Pending;
    }
    o.stepState[0] = StratTaskState::Ready;
    o.state = StratTaskState::Pending;
    o.acceptedAt = m_time; o.expiresAt = in.lifetime > 0.0f ? m_time + in.lifetime : 0.0f;
    v.id = o.ins.id; v.ack = StratAck::Accepted;
    m_mem.Remember(StratMemoryKind::Instruction, static_cast<int>(o.ins.id), o.ins.x, o.ins.y, o.ins.z, static_cast<float>(StratRank(o.ins.priority)), 1.0f, 1.0f, m_time);

    // An instruction does not automatically override the active objective: it must outrank it, or tie on
    // priority with clearly higher authority. A non-interruptible objective only yields to Critical work.
    if (m_active >= 0 && !IsTerminal(m_obj[m_active].state)) {
        const StratObjective& act = m_obj[m_active];
        const int rn = StratRank(EffectivePriority(o)), ra = StratRank(EffectivePriority(act));
        bool preempts = rn > ra || (rn == ra && o.ins.authority >= act.ins.authority + 0.15f);
        if (!act.ins.interruptible && !(rn == StratRank(StratPriority::Critical) && ra < rn)) preempts = false;
        if (!preempts) { v.ack = StratAck::Deferred; m_conflict += 0.5f; }
    }
    m_replan.store(true);
    Log(L"Strategy", L"Instruction " + std::to_wstring(o.ins.id) + (v.ack == StratAck::Accepted ? L" accepted" : L" deferred") + L" (priority " + std::to_wstring(StratRank(o.ins.priority)) + L", " + std::to_wstring(stepCount) + L" tasks)");
    return v;
}

bool AIStrategyManager::CancelInstruction(uint32_t id) {
    std::lock_guard<std::mutex> lock(m_mutex);
    const int i = FindSlot(id);
    if (i < 0 || IsTerminal(m_obj[i].state)) return false;
    EndObjective(i, StratTaskState::Cancelled, StratEnd::Cancelled);
    m_replan.store(true);
    return true;
}

bool AIStrategyManager::SuspendInstruction(uint32_t id) {
    std::lock_guard<std::mutex> lock(m_mutex);
    const int i = FindSlot(id);
    if (i < 0 || IsTerminal(m_obj[i].state)) return false;
    m_obj[i].externalHold = true;                           // Evaluate() moves it to Suspended and gives up control
    m_replan.store(true);
    return true;
}

bool AIStrategyManager::ResumeInstruction(uint32_t id) {
    std::lock_guard<std::mutex> lock(m_mutex);
    const int i = FindSlot(id);
    if (i < 0 || IsTerminal(m_obj[i].state) || !m_obj[i].externalHold) return false;
    m_obj[i].externalHold = false;                          // validity (expiry, conditions, dependencies) is rechecked by the next Evaluate()
    m_replan.store(true);
    return true;
}

bool AIStrategyManager::ReportProgress(uint32_t id, float progress01) {
    std::lock_guard<std::mutex> lock(m_mutex);
    const int i = FindSlot(id);
    if (i < 0 || IsTerminal(m_obj[i].state)) return false;
    const float np = StratClamp01(StratSane(progress01, 0.0f));
    if (np > m_obj[i].progress + 0.02f && m_fm.objectiveId == id) { m_fm.nav = 0; m_fm.collide *= 0.5f; }    // real progress forgives navigation / collision evidence
    m_obj[i].progress = np;
    return true;
}

bool AIStrategyManager::ReportTaskResult(uint32_t id, bool success) {
    std::lock_guard<std::mutex> lock(m_mutex);
    const int i = FindSlot(id);
    if (i < 0 || IsTerminal(m_obj[i].state)) return false;
    if (success) AdvanceStep(i); else TaskFailed(i);
    m_replan.store(true);
    return true;
}

void AIStrategyManager::RequestReplan() { m_replan.store(true); }

// Record the final outcome (dependencies of other objectives read it) and release control if it was active.
void AIStrategyManager::EndObjective(int index, StratTaskState terminal, StratEnd why) {
    StratObjective& o = m_obj[index];
    o.state = terminal; o.end = why;
    o.stepState[o.current] = terminal == StratTaskState::Completed ? StratTaskState::Completed : terminal;
    m_ended[m_endedHead].id = o.ins.id; m_ended[m_endedHead].ok = terminal == StratTaskState::Completed;
    m_endedHead = (m_endedHead + 1) % kStratEndedRing;
    if (terminal == StratTaskState::Completed) ++m_stats.completed; else if (terminal == StratTaskState::Cancelled) ++m_stats.cancelled; else ++m_stats.failed;
    LearnFromEnd(index, terminal, why);                      // Phase 3: reinforce / record the outcome before the slot's state is reused
    if (m_team) {                                            // Phase 6: free the team claim; tell the others when it was completed
        if (o.ins.teamKey != 0) m_team->Release(o.ins.teamKey, m_memberId);
        if (terminal == StratTaskState::Completed) ShareToTeam(TeamMessageKind::Completion, o.ins.objectiveKind, o.ins.x, o.ins.y, o.ins.z, static_cast<float>(o.ins.id), 1.0f);
    }
    if (index == m_active) { m_active = -1; m_pendingReason = terminal == StratTaskState::Completed ? StratReason::ObjectiveComplete : StratReason::Idle; }
    Log(L"Strategy", L"Objective " + std::to_wstring(o.ins.id) + L" " + StateName(terminal) + L" (" + EndName(why) + L")");
}

// The current step finished: move to the next one, or complete the objective after the last step.
void AIStrategyManager::AdvanceStep(int index) {
    StratObjective& o = m_obj[index];
    o.stepState[o.current] = StratTaskState::Completed;
    if (o.current + 1 >= o.stepCount) { EndObjective(index, StratTaskState::Completed, StratEnd::Completed); return; }
    LearnEvent(index, m_store->GetConfig().reward.stepComplete);      // a finished step reinforces the strategy a little (the last step is rewarded at the objective's end)
    ++o.current; o.progress = 0; o.stepExecuted = 0; o.stepStarted = false; o.retries = 0;
    o.stepState[o.current] = StratTaskState::Ready;
    if (o.state == StratTaskState::Executing) o.state = StratTaskState::Ready;     // Evaluate() re-promotes it if it keeps control
    Log(L"Task", L"Objective " + std::to_wstring(o.ins.id) + L" advanced to task " + std::to_wstring(o.current));
}

// A failed attempt: retry after a cooldown (the objective replans, letting alternatives run), or fail it for good.
void AIStrategyManager::TaskFailed(int index) {
    StratObjective& o = m_obj[index];
    ++o.retries; ++m_stats.retries;
    LearnEvent(index, m_store->GetConfig().reward.stepFail);          // a failed attempt discourages this strategy in this situation
    if (o.retries > (std::max)(0, m_cfg.retryLimit + m_mod.retryBonus)) { if (TryReplan(index)) return; EndObjective(index, StratTaskState::Failed, StratEnd::RetryLimit); return; }       // persistent personalities retry once more
    o.state = StratTaskState::Replanning; o.stepState[o.current] = StratTaskState::Replanning;
    o.cooldownUntil = m_time + m_cfg.retryCooldown;
    o.progress = 0; o.stepExecuted = 0; o.stepStarted = false;
    if (index == m_active) { m_active = -1; m_pendingReason = StratReason::TaskFailedRetry; }
    Log(L"Recovery", L"Objective " + std::to_wstring(o.ins.id) + L" task failed, replanning (attempt " + std::to_wstring(o.retries) + L")");
}

// The objective loses control without ending (blocked, held, expired preconditions). Its state is set by the caller.
void AIStrategyManager::Deactivate(int index, StratReason nextReason) {
    if (index != m_active) return;
    m_active = -1; m_pendingReason = nextReason;
    ++m_stats.interrupts;
}

// Utility score of one objective's current task. All inputs are normalised 0..1; the weighted sum is
// divided by the sum of the positive weights so the base stays comparable when weights are retuned.
// Priority band, authority and aging (anti-starvation) are added on top.
float AIStrategyManager::ScoreObjective(const StratObjective& o, const StratContext& ctx) const {
    const StratTaskSpec& s = o.steps[o.current];
    const float expiryPressure = o.expiresAt > 0.0f ? StratClamp01(1.0f - (o.expiresAt - m_time) / m_cfg.timeHorizon) : 0.0f;
    const float importance = o.ins.importance;
    const float urgency = (std::max)(o.ins.urgency, expiryPressure);
    const float rt = StratClamp01(o.ins.riskTolerance + m_mod.riskShift);                 // personality shifts the instruction's risk tolerance
    const StratPrediction pr = Predict(o, ctx);                                          // Phase 6: the plan's odds, adjusted by what is known about this kind of objective and its route
    const float success = pr.successProb;
    const float reward = o.ins.reward;
    const float survival = StratClamp01(s.survivalBenefit * (0.7f * ctx.threat + 0.3f * (1.0f - ctx.health)));      // survival tasks matter when it is dangerous / the agent is hurt
    const float cost = StratClamp01(s.resourceCost / (std::max)(0.05f, ctx.resources));
    const float risk = StratClamp01(ctx.threat * s.exposure * (1.2f - rt));
    const float time = StratClamp01(s.estTime * (1.0f - o.progress) / m_cfg.timeHorizon);
    const float positive = m_cfg.wImportance + m_cfg.wUrgency + m_cfg.wSuccess + m_cfg.wReward + m_cfg.wSurvival;
    const float raw = m_cfg.wImportance * importance + m_cfg.wUrgency * urgency + m_cfg.wSuccess * success + m_cfg.wReward * m_mod.rewardMul * reward
        + m_cfg.wSurvival * m_mod.survivalMul * survival - m_cfg.wCost * m_mod.costMul * cost - m_cfg.wRisk * risk - m_cfg.wTime * time - m_cfg.wImpact * pr.impactOnOthers - m_cfg.wInterrupt * pr.interruptProb;
    float base = positive > 0.0001f ? raw / positive : 0.0f;
    base = (std::min)((std::max)(base, -0.5f), 1.0f);
    const float aging = (std::min)(m_cfg.agingMax, o.waited * m_cfg.agingRate);
    // A strategy that recently failed is temporarily discouraged (Phase 2); the penalty fades so it can be tried again later.
    return base + StratRank(EffectivePriority(o)) * m_cfg.bandWeight + o.ins.authority * m_cfg.wAuthority + aging - PenaltyFor(o.ins.objectiveKind, s.kind) + LearnedBias(o, ctx);
}

// One strategic evaluation:
//   1. lifecycle: expiry, dependencies, completion / failure conditions, task timeouts
//   2. eligibility: preconditions and resources decide Ready / Blocked / Pending
//   3. scoring of every candidate objective
//   4. selection with commitment (minimum execute time, cooldown, hysteresis, interruptibility)
//   5. state transitions (suspend the old objective, resume or start the new one) and the published decision
void AIStrategyManager::Evaluate(const StratContext& ctx) {
    const auto t0 = std::chrono::steady_clock::now();
    ++m_stats.evaluations;
    const uint32_t flags = ctx.flags;
    DetectFailures(ctx);                                     // Phase 2: a failing active strategy is penalised / retried / escalated before anything else
    if (m_bt && m_btAction && m_active >= 0 && m_obj[m_active].state == StratTaskState::Executing && m_obj[m_active].stepStarted
        && m_time >= m_catCooldown[static_cast<int>(StratFailure::RepeatedAction) - 1]
        && m_bt->Tick(ctx, m_decision, m_btAction, m_btUser) == StratBtStatus::Failure)
        HandleFailure(m_active, StratFailure::RepeatedAction);                                   // Phase 7: the behaviour tree that monitors the running behaviour reports it failing
    m_stateIdx = StratLearningStore::StateIndex(ctx);        // Phase 3: copy the learned values of this state once (no lock while scoring)
    m_store->SnapshotRow(m_stateIdx, m_row);

    // ---- 1 + 2: lifecycle and eligibility ----
    for (int i = 0; i < kStratMaxObjectives; ++i) {
        StratObjective& o = m_obj[i];
        if (!o.used || IsTerminal(o.state)) continue;

        if (o.expiresAt > 0.0f && m_time >= o.expiresAt) { EndObjective(i, StratTaskState::Failed, StratEnd::Expired); continue; }

        bool depsMet = true, depsBroken = false;
        for (int d = 0; d < o.ins.dependCount; ++d) {
            const int ds = DependencyState(o.ins.dependsOn[d]);
            if (ds == 2 || ds == 3) depsBroken = true; else if (ds == 0) depsMet = false;
        }
        if (depsBroken) { EndObjective(i, StratTaskState::Failed, StratEnd::DependencyFailed); continue; }

        // Completion / failure conditions only count once the work has actually started, otherwise an
        // objective such as "escape the pursuit" would complete before the pursuit ever began.
        if (o.started) {
            if (o.ins.fail.Defined() && o.ins.fail.Met(flags)) { EndObjective(i, StratTaskState::Failed, StratEnd::ConditionFailed); continue; }
            if (o.ins.done.Defined() && o.ins.done.Met(flags)) { EndObjective(i, StratTaskState::Completed, StratEnd::Completed); continue; }
        }
        if (o.stepStarted) {
            const StratTaskSpec& step = o.steps[o.current];
            if (step.fail.Defined() && step.fail.Met(flags)) TaskFailed(i);
            else if (step.done.Defined() && step.done.Met(flags)) AdvanceStep(i);
            else if (step.timeout > 0.0f && o.stepExecuted >= step.timeout) TaskFailed(i);
            if (IsTerminal(o.state)) continue;
        }

        if (o.externalHold) {                                // held from outside: keeps its resume data, never competes
            if (o.state != StratTaskState::Suspended) { o.state = StratTaskState::Suspended; Deactivate(i, StratReason::Idle); }
            continue;
        }
        if (!depsMet) { o.state = StratTaskState::Pending; Deactivate(i, StratReason::Idle); continue; }
        if (o.state == StratTaskState::Replanning && m_time < o.cooldownUntil) continue;     // cooling down after a failed attempt

        if (o.state == StratTaskState::Pending) o.state = StratTaskState::Evaluating;
        const StratTaskSpec& step = o.steps[o.current];
        const bool preOk = o.ins.pre.Met(flags) && step.pre.Met(flags) && ctx.resources >= o.ins.requiredResource;
        if (!preOk) {
            if (o.state != StratTaskState::Blocked) { o.blockedFor = 0; Log(L"Task", L"Objective " + std::to_wstring(o.ins.id) + L" blocked"); }
            o.state = StratTaskState::Blocked;
            Deactivate(i, StratReason::Idle);
            const float limit = o.ins.blockTimeout >= 0.0f ? o.ins.blockTimeout : m_cfg.blockedTimeout;
            if (limit > 0.0f && o.blockedFor >= limit) EndObjective(i, StratTaskState::Failed, StratEnd::BlockedTimeout);
            continue;
        }
        if (o.state == StratTaskState::Evaluating || o.state == StratTaskState::Blocked || o.state == StratTaskState::Replanning || o.state == StratTaskState::Pending) {
            o.state = StratTaskState::Ready; o.blockedFor = 0;
        }
    }

    // ---- 3: score the candidates ----
    int best = -1, rival = -1;                               // rival: the strongest candidate that is not the winner of the pass
    float bestScore = -1000.0f;
    int candidates = 0;
    for (int i = 0; i < kStratMaxObjectives; ++i) {
        StratObjective& o = m_obj[i];
        if (!o.used || o.externalHold || !IsCandidateState(o.state)) continue;
        o.score = ScoreObjective(o, ctx);
        ++candidates;
        if (o.score > bestScore) { bestScore = o.score; best = i; }
    }

    // ---- 4: selection with commitment ----
    int target = best;
    StratReason reason = StratReason::HighestScore;
    StratHold hold = StratHold::None;
    bool forced = false;
    // Personality scales commitment (persistent, disciplined agents hold on longer); after an interruption storm commitment doubles for a while.
    const float minExec = m_cfg.minExecute * m_mod.commitMul * (m_time < m_commitBoostUntil ? 2.0f : 1.0f);
    const float hyst = m_cfg.hysteresis * m_mod.commitMul;
    const bool activeValid = m_active >= 0 && m_obj[m_active].used && !m_obj[m_active].externalHold && IsCandidateState(m_obj[m_active].state);
    if (activeValid && best != m_active) {
        const StratObjective& act = m_obj[m_active];
        const StratObjective& cand = m_obj[best];
        const int rc = StratRank(EffectivePriority(cand)), ra = StratRank(EffectivePriority(act));
        const int critical = StratRank(StratPriority::Critical);
        // Only strictly higher Critical work may break commitment (pursuit, survival emergencies).
        forced = rc >= critical && rc > ra;
        if (!forced && ra >= critical) hold = StratHold::CriticalActive;
        else if (!forced && !act.ins.interruptible) hold = StratHold::NonInterruptible;
        else if (!forced && m_activeFor < minExec) hold = StratHold::MinExecuteTime;
        else if (!forced && m_time - m_lastSwitch < m_cfg.switchCooldown) hold = StratHold::SwitchCooldown;
        else if (!forced && cand.score - act.score < hyst) hold = StratHold::Hysteresis;
        if (hold != StratHold::None) target = m_active;
        else reason = rc > ra ? StratReason::Preempted : StratReason::HighestScore;
    } else if (!activeValid && m_pendingReason != StratReason::Idle) {
        reason = m_pendingReason;                            // control became free because the previous objective ended / failed
    }
    if (candidates == 1) reason = StratReason::OnlyCandidate;

    // ---- 5: transitions ----
    uint32_t interruptedId = 0;
    if (target != m_active) {
        if (m_active >= 0) {
            StratObjective& prev = m_obj[m_active];
            if (prev.used && !IsTerminal(prev.state) && prev.state == StratTaskState::Executing) {
                prev.state = forced ? StratTaskState::Interrupted : StratTaskState::Suspended;
                ++prev.interrupts; prev.interruptLeaky += 1.0f; ++m_stats.interrupts; if (forced) ++m_stats.preemptions;
                interruptedId = prev.ins.id;
                Log(L"Strategy", L"Objective " + std::to_wstring(prev.ins.id) + L" suspended");
            }
        }
        m_active = target;
        if (target >= 0) {
            StratObjective& o = m_obj[target];
            const bool resumed = o.state == StratTaskState::Suspended || o.state == StratTaskState::Interrupted;
            if (resumed) { ++m_stats.resumes; if (reason != StratReason::Preempted) reason = StratReason::Resumed; }
            ++m_stats.switches; m_activeFor = 0; m_lastSwitch = m_time;
            o.learnState = m_stateIdx;                       // the state this strategy was chosen in: the "s" of its Q update
            if (!o.resourceSet) { o.resourceSet = true; o.resourceStart = ctx.resources; }
            Log(L"Strategy", L"Objective " + std::to_wstring(o.ins.id) + (resumed ? L" resumed" : L" started") + L" (" + ReasonName(reason) + L")");
        }
        m_pendingReason = StratReason::Idle;
    } else if (target >= 0) {
        reason = m_decision.objectiveId == m_obj[target].ins.id ? m_decision.reason : reason;   // unchanged selection keeps its original reason
    }
    if (m_active >= 0) {
        StratObjective& o = m_obj[m_active];
        o.state = StratTaskState::Executing; o.started = true; o.stepStarted = true; o.waited = 0;
        o.stepState[o.current] = StratTaskState::Executing;
    }
    // Any other objective still marked Executing (its control ended through a completion) is simply ready again.
    for (int i = 0; i < kStratMaxObjectives; ++i)
        if (i != m_active && m_obj[i].used && m_obj[i].state == StratTaskState::Executing) m_obj[i].state = StratTaskState::Suspended;

    // Strongest alternative, used for the confidence figure.
    float rivalScore = -1000.0f;
    for (int i = 0; i < kStratMaxObjectives; ++i) {
        const StratObjective& o = m_obj[i];
        if (i == m_active || !o.used || o.externalHold || !IsCandidateState(o.state)) continue;
        if (o.score > rivalScore) { rivalScore = o.score; rival = i; }
    }

    // ---- publish the decision ----
    StratDecision d;
    d.liveObjectives = 0;
    for (int i = 0; i < kStratMaxObjectives; ++i) if (m_obj[i].used && !IsTerminal(m_obj[i].state)) ++d.liveObjectives;
    d.reason = StratReason::Idle;
    if (m_threatReport.valid && m_time - m_threatTime <= m_cfg.threat.staleTime) { d.threatLevel = m_threatReport.overallLevel; d.response = m_threatReport.response; d.threatTarget = m_threatReport.targetId; }
    if (m_time < m_failureUntil) { d.failure = m_lastFailure; d.recovery = m_lastRecovery; d.failureObjectiveId = m_lastFailObj; d.escalated = m_lastEscalated; }
    if (m_active >= 0) {
        const StratObjective& o = m_obj[m_active];
        const StratTaskSpec& s = o.steps[o.current];
        d.objectiveId = o.ins.id; d.objectiveKind = o.ins.objectiveKind; d.taskKind = s.kind; d.step = o.current;
        d.state = o.state; d.priority = EffectivePriority(o); d.score = o.score; d.progress = o.progress;
        d.hasTarget = s.hasTarget || o.ins.hasTarget;
        if (s.hasTarget) { d.targetEntity = s.targetEntity; d.x = s.x; d.y = s.y; d.z = s.z; }
        else { d.targetEntity = o.ins.targetEntity; d.x = o.ins.x; d.y = o.ins.y; d.z = o.ins.z; }
        d.reason = reason; d.hold = hold; d.interruptedId = interruptedId;
        d.confidence = rival < 0 ? 1.0f : StratClamp01(0.5f + (o.score - rivalScore));
    }
    const bool changedSel = d.objectiveId != m_decision.objectiveId || d.step != m_decision.step || d.state != m_decision.state || d.failure != m_decision.failure;
    if (changedSel) ++m_revision;
    d.revision = m_revision; d.changed = changedSel;
    if (!changedSel && d.interruptedId == 0) d.interruptedId = m_decision.interruptedId;
    m_decision = d;

    const float micros = std::chrono::duration<float, std::micro>(std::chrono::steady_clock::now() - t0).count();
    m_stats.lastEvalMicros = micros;
    m_stats.avgEvalMicros += (micros - m_stats.avgEvalMicros) * (m_stats.evaluations > 1 ? 0.05f : 1.0f);     // cheap running average
    if (micros > m_stats.maxEvalMicros) m_stats.maxEvalMicros = micros;
    if (m_cfg.evalBudgetMicros > 0.0f) {                                                        // adaptive throttle: slow evaluations stretch the interval, fast ones relax it
        if (micros > m_cfg.evalBudgetMicros) m_throttle = (std::min)(m_cfg.throttleMax, m_throttle * 1.25f);
        else m_throttle = (std::max)(1.0f, m_throttle * 0.98f);
    }
    m_stats.throttle = m_throttle;
}

StratDecision AIStrategyManager::Update(const StratContext& rawContext, float dt) {
    std::lock_guard<std::mutex> lock(m_mutex);
    // A fresh threat report (AssessThreats) feeds the strategy: the danger level can only rise above what the game stated,
    // and an engaged / level 3+ picture raises the combat flag. Stale reports are ignored (the game stopped assessing).
    StratContext ctx = rawContext;
    if (m_threatReport.valid && m_time - m_threatTime <= m_cfg.threat.staleTime) {
        ctx.threat = (std::max)(ctx.threat, m_threatReport.overallThreat);
        if (m_threatReport.anyEngaged || m_threatReport.overallLevel >= 3) ctx.flags |= StratFlag::InCombat;
    }
    m_ctx = ctx;
    if (!(dt > 0.0f)) dt = 0.0f;                              // also rejects NaN
    if (dt > 0.5f) dt = 0.5f;                                 // a hitch must not age or expire everything at once
    m_time += dt; m_sinceEval += dt;

    // Per-call time accounting (cheap: at most 8 slots): the active objective executes, the others wait or stay blocked.
    for (int i = 0; i < kStratMaxObjectives; ++i) {
        StratObjective& o = m_obj[i];
        if (!o.used || IsTerminal(o.state)) continue;
        if (i == m_active && o.state == StratTaskState::Executing) { o.executed += dt; o.stepExecuted += dt; }
        else if (o.state == StratTaskState::Blocked) o.blockedFor += dt;
        else if (IsCandidateState(o.state) && !o.externalHold) o.waited += dt;
    }
    if (m_active >= 0) m_activeFor += dt;

    // Phase 2 bookkeeping: evidence fades (leaky counters), penalties decay, and movement is observed for the no-movement check.
    {
        const float fade = (std::max)(0.0f, 1.0f - dt / m_cfg.failureWindow);
        m_fm.nav *= fade; m_fm.collide *= fade; m_conflict *= fade;
        for (int i = 0; i < 3; ++i) m_fm.actCount[i] *= fade;
        const float slow = (std::max)(0.0f, 1.0f - dt / (3.0f * m_cfg.failureWindow));       // interruptions are counted over a longer window
        for (int i = 0; i < kStratMaxObjectives; ++i) m_obj[i].interruptLeaky *= slow;
        const float decay = dt * m_cfg.penaltyAmount / m_cfg.penaltyDecayTime;
        for (int i = 0; i < kStratPenalties; ++i) if (m_pen[i].value > 0.0f) { m_pen[i].value -= decay; if (m_pen[i].value <= 0.0f) m_pen[i] = Penalty(); }
        SyncMonitor();
        if (m_active >= 0 && m_obj[m_active].state == StratTaskState::Executing && ctx.hasPosition && ctx.expectMoving) {
            if (!m_fm.haveAnchor) { m_fm.haveAnchor = true; m_fm.ax = ctx.x; m_fm.az = ctx.z; m_fm.still = 0; }
            else {
                const float dx = ctx.x - m_fm.ax, dz = ctx.z - m_fm.az;
                if (dx * dx + dz * dz > m_cfg.moveEpsilon * m_cfg.moveEpsilon) { m_fm.ax = ctx.x; m_fm.az = ctx.z; m_fm.still = 0; }   // it moved: new anchor
                else m_fm.still += dt;
            }
        } else { m_fm.haveAnchor = false; m_fm.still = 0; }
    }

    // Phase 3 bookkeeping: pursuit changes, visited places and memory decay.
    if ((ctx.flags ^ m_prevFlags) & StratFlag::InPursuit)
        m_mem.Remember(StratMemoryKind::Pursuit, 0, ctx.x, 0, ctx.z, (ctx.flags & StratFlag::InPursuit) ? 1.0f : 0.0f, 1.0f, 1.0f, m_time);
    m_prevFlags = ctx.flags;
    m_visitT += dt;
    if (m_visitT >= 5.0f && ctx.hasPosition) {                // a place is only re-recorded once its memory has faded or the agent moved on
        m_visitT = 0;
        if (!m_mem.WasVisited(ctx.x, ctx.z, 6.0f, m_time)) m_mem.Remember(StratMemoryKind::Visited, m_visitId++, ctx.x, 0, ctx.z, 0.0f, 1.0f, 0.5f, m_time);
    }
    m_memT += dt;
    if (m_memT >= 1.0f) { m_memT = 0; m_mem.Update(m_time); }
    m_teamT += dt;
    if (m_teamT >= 1.0f) { m_teamT = 0; SyncTeam(); }                                       // Phase 6: report to the team and read what the others shared (once a second)

    // A flag change or an explicit request is an event: evaluate now instead of waiting for the interval.
    const bool event = m_replan.exchange(false) || ctx.flags != m_lastFlags || m_first;
    m_decision.changed = false;
    // Phase 7: level of detail and the adaptive throttle stretch the interval; a shared frame budget may defer a SCHEDULED evaluation to a later
    // frame (events are always evaluated at once).
    const float interval = m_cfg.evalInterval * StratLodGate::Scale(m_lod) * m_throttle;
    bool run = event || m_sinceEval >= interval;
    if (run && m_budget && !m_budget->TryAcquire((std::max)(5.0f, m_stats.avgEvalMicros), event)) { ++m_stats.deferred; run = false; }
    if (run) {
        Evaluate(ctx);
        m_sinceEval = 0; m_lastFlags = ctx.flags; m_first = false;
    }
    return m_decision;
}

StratDecision AIStrategyManager::GetDecision() const { std::lock_guard<std::mutex> lock(m_mutex); return m_decision; }
StratStats AIStrategyManager::GetStats() const { std::lock_guard<std::mutex> lock(m_mutex); return m_stats; }

bool AIStrategyManager::GetObjectiveInfo(uint32_t id, StratTaskState& state, StratEnd& end, int& step, float& progress, int* retries) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    const int i = FindSlot(id);
    if (i < 0) return false;
    state = m_obj[i].state; end = m_obj[i].end; step = m_obj[i].current; progress = m_obj[i].progress;
    if (retries) *retries = m_obj[i].retries;
    return true;
}

// Every decision must be explainable: objective, task, score, why it won, what was held back and the alternatives.
std::wstring AIStrategyManager::Explain() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::wstring s = L"[MasterAI] ";
    if (m_decision.objectiveId == 0) s += L"no active objective";
    else {
        s += L"objective " + std::to_wstring(m_decision.objectiveId) + L" task " + std::to_wstring(m_decision.step) + L" (kind " + std::to_wstring(m_decision.taskKind) + L") score "
            + std::to_wstring(m_decision.score) + L" confidence " + std::to_wstring(m_decision.confidence) + L" chosen: " + ReasonName(m_decision.reason);
        if (m_decision.hold != StratHold::None) s += std::wstring(L"; better candidate held back by ") + HoldName(m_decision.hold);
    }
    if (m_decision.threatLevel > 0) s += L" | threat level " + std::to_wstring(m_decision.threatLevel) + L" -> " + ResponseName(m_decision.response) + L" (target " + std::to_wstring(m_decision.threatTarget) + L")";
    if (m_decision.failure != StratFailure::None) s += std::wstring(L" | failure: ") + FailureName(m_decision.failure) + L" -> " + RecoveryName(m_decision.recovery) + (m_decision.escalated ? L" (escalated)" : L"");
    for (int i = 0; i < kStratMaxObjectives; ++i) {
        const StratObjective& o = m_obj[i];
        if (!o.used || i == m_active) continue;
        s += L" | #" + std::to_wstring(o.ins.id) + L" " + StateName(o.state);
        if (IsCandidateState(o.state)) s += L" score " + std::to_wstring(o.score);
        if (IsTerminal(o.state)) s += std::wstring(L" (") + EndName(o.end) + L")";
    }
    return s;
}

//==============================================================================
// SIALS Phase 1 - repeatable scenarios (no game needed). Same pattern as RunVehicleScenarios.
//==============================================================================
int GamingAI::RunStrategyScenarios(AIStrategyScenarioResult* results, int capacity, bool log) {
    int done = 0;
    if (!results || capacity <= 0) return 0;
    auto finish = [&](AIStrategyScenarioResult& r, const AIStrategyManager& m) {
        const StratStats st = m.GetStats();
        r.evaluations = st.evaluations; r.switches = st.switches; r.avgEvalMicros = st.avgEvalMicros;
        if (log) debug.logLevelMessage(LogLevel::LOG_INFO, std::wstring(L"[StrategyAI scenario] ") + r.name + (r.passed ? L" PASS" : L" FAIL") + L" evals=" + std::to_wstring(r.evaluations)
            + L" switches=" + std::to_wstring(r.switches) + L" avgEvalMicros=" + std::to_wstring(r.avgEvalMicros));
    };
    // Helpers: build an instruction / task, and run the clock forward.
    auto makeIns = [](StratPriority p, int kind, float importance, float urgency) { StratInstruction i; i.priority = p; i.objectiveKind = kind; i.importance = importance; i.urgency = urgency; return i; };
    auto makeStep = [](int kind, float est) { StratTaskSpec s; s.kind = kind; s.estTime = est; return s; };
    auto run = [](AIStrategyManager& m, const StratContext& c, float seconds) { StratDecision d; for (float t = 0; t < seconds; t += 0.1f) d = m.Update(c, 0.1f); return d; };
    auto stateOf = [](const AIStrategyManager& m, uint32_t id) { StratTaskState st = StratTaskState::Pending; StratEnd e; int step; float p; m.GetObjectiveInfo(id, st, e, step, p); return st; };
    auto endOf = [](const AIStrategyManager& m, uint32_t id) { StratTaskState st; StratEnd e = StratEnd::None; int step; float p; m.GetObjectiveInfo(id, st, e, step, p); return e; };

    // 1. A Street Thug job is interrupted by a police pursuit, suspended (not discarded) and resumed with its progress intact.
    if (done < capacity) {
        AIStrategyScenarioResult& r = results[done]; r = AIStrategyScenarioResult(); r.name = L"Job suspended by pursuit, then resumed";
        AIStrategyManager m(StratGame::StreetThug); m.SetLogging(log);
        StratContext c;
        StratInstruction job = makeIns(StratPriority::High, 10, 0.7f, 0.4f); job.source = StratSource::JobManager;
        StratTaskSpec jobSteps[3] = { makeStep(1, 30), makeStep(2, 10), makeStep(3, 30) };
        const uint32_t jobId = m.SubmitInstruction(job, jobSteps, 3).id;
        StratInstruction flee = makeIns(StratPriority::Critical, 20, 0.9f, 0.9f); flee.source = StratSource::Environment;
        flee.pre.set = StratFlag::InPursuit; flee.done.clear = StratFlag::InPursuit; flee.blockTimeout = 0.0f;
        StratTaskSpec fleeStep = makeStep(4, 20); fleeStep.survivalBenefit = 1.0f; fleeStep.exposure = 0.1f;
        const uint32_t fleeId = m.SubmitInstruction(flee, &fleeStep, 1).id;
        bool ok = jobId != 0 && fleeId != 0;
        ok = ok && run(m, c, 3.0f).objectiveId == jobId;
        m.ReportProgress(jobId, 0.4f);
        c.flags = StratFlag::InPursuit; c.threat = 0.8f;
        StratDecision d = run(m, c, 2.0f);
        StratTaskState js = stateOf(m, jobId);
        ok = ok && d.objectiveId == fleeId && (js == StratTaskState::Interrupted || js == StratTaskState::Suspended);
        c.flags = 0; c.threat = 0.0f;
        d = run(m, c, 3.0f);
        StratTaskState st; StratEnd e; int step = -1; float progress = 0; m.GetObjectiveInfo(jobId, st, e, step, progress);
        ok = ok && stateOf(m, fleeId) == StratTaskState::Completed && d.objectiveId == jobId && step == 0 && progress > 0.39f && progress < 0.41f;
        r.passed = ok; finish(r, m); ++done;
    }
    // 2. Conflicting instructions: duplicates and invalid orders are rejected, a non-interruptible task resists ordinary work but not Critical work.
    if (done < capacity) {
        AIStrategyScenarioResult& r = results[done]; r = AIStrategyScenarioResult(); r.name = L"Conflicting instructions";
        AIStrategyManager m(StratGame::SoldierOn); m.SetLogging(log);
        StratContext c;
        StratInstruction a = makeIns(StratPriority::Medium, 1, 0.5f, 0.3f); a.interruptible = false;
        StratTaskSpec s1 = makeStep(1, 20);
        const uint32_t aId = m.SubmitInstruction(a, &s1, 1).id;
        bool ok = run(m, c, 2.0f).objectiveId == aId;
        ok = ok && m.SubmitInstruction(a, &s1, 1).reason == StratReject::Duplicate;
        StratInstruction b = makeIns(StratPriority::High, 2, 0.9f, 0.9f); StratTaskSpec s2 = makeStep(2, 20);
        const StratVerdict bv = m.SubmitInstruction(b, &s2, 1);
        ok = ok && bv.ack == StratAck::Deferred;
        StratDecision d = run(m, c, 5.0f);
        ok = ok && d.objectiveId == aId && d.hold == StratHold::NonInterruptible;
        StratInstruction k = makeIns(StratPriority::Critical, 3, 0.9f, 0.9f); StratTaskSpec s3 = makeStep(3, 5);
        const StratVerdict kv = m.SubmitInstruction(k, &s3, 1);
        ok = ok && kv.ack == StratAck::Accepted && run(m, c, 1.0f).objectiveId == kv.id;
        ok = ok && m.SubmitInstruction(a, nullptr, 0).reason == StratReject::NoSteps;
        StratInstruction narrow = makeIns(StratPriority::Low, 9, 0.5f, 0.3f); narrow.permittedActions = 1u << 5;
        StratTaskSpec s9 = makeStep(1, 5);
        ok = ok && m.SubmitInstruction(narrow, &s9, 1).reason == StratReject::Unauthorised;
        r.passed = ok; finish(r, m); ++done;
    }
    // 3. Dependencies: B waits for A even though B has the higher priority; a cancelled A fails its dependants.
    if (done < capacity) {
        AIStrategyScenarioResult& r = results[done]; r = AIStrategyScenarioResult(); r.name = L"Dependencies";
        AIStrategyManager m(StratGame::Generic); m.SetLogging(log);
        StratContext c;
        StratInstruction a = makeIns(StratPriority::Low, 1, 0.5f, 0.3f); StratTaskSpec sa = makeStep(1, 10);
        const uint32_t aId = m.SubmitInstruction(a, &sa, 1).id;
        StratInstruction b = makeIns(StratPriority::High, 2, 0.9f, 0.9f); b.dependsOn[0] = aId; b.dependCount = 1; StratTaskSpec sb = makeStep(2, 10);
        const uint32_t bId = m.SubmitInstruction(b, &sb, 1).id;
        bool ok = run(m, c, 3.0f).objectiveId == aId;
        m.ReportTaskResult(aId, true);
        ok = ok && run(m, c, 1.0f).objectiveId == bId && stateOf(m, aId) == StratTaskState::Completed;
        StratInstruction a2 = makeIns(StratPriority::Low, 3, 0.5f, 0.3f); StratTaskSpec sa2 = makeStep(1, 10);
        const uint32_t a2Id = m.SubmitInstruction(a2, &sa2, 1).id;
        StratInstruction b2 = makeIns(StratPriority::High, 4, 0.9f, 0.9f); b2.dependsOn[0] = a2Id; b2.dependCount = 1; StratTaskSpec sb2 = makeStep(2, 10);
        const uint32_t b2Id = m.SubmitInstruction(b2, &sb2, 1).id;
        m.CancelInstruction(a2Id);
        run(m, c, 1.0f);
        ok = ok && stateOf(m, b2Id) == StratTaskState::Failed && endOf(m, b2Id) == StratEnd::DependencyFailed;
        StratInstruction b3 = makeIns(StratPriority::High, 5, 0.9f, 0.9f); b3.dependsOn[0] = 9999; b3.dependCount = 1;
        ok = ok && m.SubmitInstruction(b3, &sb2, 1).reason == StratReject::UnknownDependency;
        r.passed = ok; finish(r, m); ++done;
    }
    // 4. Resume validation: an objective that expires while externally suspended is not resumed; a valid one is.
    if (done < capacity) {
        AIStrategyScenarioResult& r = results[done]; r = AIStrategyScenarioResult(); r.name = L"Expiry while suspended";
        AIStrategyManager m(StratGame::StreetThug); m.SetLogging(log);
        StratContext c;
        StratInstruction shortJob = makeIns(StratPriority::High, 1, 0.8f, 0.5f); shortJob.lifetime = 10.0f; StratTaskSpec ss = makeStep(1, 30);
        const uint32_t shortId = m.SubmitInstruction(shortJob, &ss, 1).id;
        StratInstruction longJob = makeIns(StratPriority::Low, 2, 0.4f, 0.2f); StratTaskSpec ls = makeStep(2, 30);
        const uint32_t longId = m.SubmitInstruction(longJob, &ls, 1).id;
        bool ok = run(m, c, 2.0f).objectiveId == shortId;
        m.SuspendInstruction(shortId); m.SuspendInstruction(longId);
        run(m, c, 12.0f);
        m.ResumeInstruction(shortId); m.ResumeInstruction(longId);
        StratDecision d = run(m, c, 1.0f);
        ok = ok && stateOf(m, shortId) == StratTaskState::Failed && endOf(m, shortId) == StratEnd::Expired && d.objectiveId == longId;
        r.passed = ok; finish(r, m); ++done;
    }
    // 5. Retry limit: failures replan after a cooldown (an alternative runs meanwhile) and the objective finally fails.
    if (done < capacity) {
        AIStrategyScenarioResult& r = results[done]; r = AIStrategyScenarioResult(); r.name = L"Retry limit and replanning";
        AIStrategyManager m(StratGame::Generic); m.SetLogging(log);
        StratContext c;
        StratConfig cfg = m.GetConfig(); const int limit = cfg.retryLimit;
        StratInstruction a = makeIns(StratPriority::High, 1, 0.9f, 0.9f); StratTaskSpec sa = makeStep(1, 10);
        const uint32_t aId = m.SubmitInstruction(a, &sa, 1).id;
        StratInstruction b = makeIns(StratPriority::Low, 2, 0.4f, 0.2f); StratTaskSpec sb = makeStep(2, 10);
        const uint32_t bId = m.SubmitInstruction(b, &sb, 1).id;
        bool ok = run(m, c, 2.0f).objectiveId == aId;
        bool alternativeRan = false;
        for (int attempt = 0; attempt <= limit; ++attempt) {
            m.ReportTaskResult(aId, false);
            if (attempt < limit) {
                ok = ok && stateOf(m, aId) == StratTaskState::Replanning;
                alternativeRan = alternativeRan || run(m, c, 0.5f).objectiveId == bId;
                run(m, c, cfg.retryCooldown + 1.0f);          // cooldown over: A competes again and wins on priority
            }
        }
        run(m, c, 0.5f);
        ok = ok && alternativeRan && stateOf(m, aId) == StratTaskState::Failed && endOf(m, aId) == StratEnd::RetryLimit;
        r.passed = ok; finish(r, m); ++done;
    }
    // 6a. No thrashing: two near-equal objectives under a noisy threat level keep one owner (hysteresis + commitment).
    if (done < capacity) {
        AIStrategyScenarioResult& r = results[done]; r = AIStrategyScenarioResult(); r.name = L"No task thrashing";
        AIStrategyManager m(StratGame::Generic); m.SetLogging(log);
        StratInstruction a = makeIns(StratPriority::Medium, 1, 0.50f, 0.3f); StratTaskSpec sa = makeStep(1, 20); sa.exposure = 0.2f;
        StratInstruction b = makeIns(StratPriority::Medium, 2, 0.62f, 0.3f); StratTaskSpec sb = makeStep(2, 20); sb.exposure = 0.6f;
        m.SubmitInstruction(a, &sa, 1); m.SubmitInstruction(b, &sb, 1);
        StratContext c;
        for (int i = 0; i < 40; ++i) { c.threat = (i / 3) % 2 ? 0.5f : 0.0f; m.Update(c, 0.1f); }   // threat flips every 0.3 s for 4 s
        r.passed = m.GetStats().switches == 1; finish(r, m); ++done;
    }
    // 6b. Anti-starvation: a lower scored objective is not postponed forever behind an endless higher scored one.
    if (done < capacity) {
        AIStrategyScenarioResult& r = results[done]; r = AIStrategyScenarioResult(); r.name = L"Aging prevents starvation";
        AIStrategyManager m(StratGame::Generic); m.SetLogging(log);
        StratInstruction a = makeIns(StratPriority::Medium, 1, 0.9f, 0.3f); StratTaskSpec sa = makeStep(1, 20);
        StratInstruction b = makeIns(StratPriority::Medium, 2, 0.3f, 0.3f); StratTaskSpec sb = makeStep(2, 20);
        const uint32_t aId = m.SubmitInstruction(a, &sa, 1).id; const uint32_t bId = m.SubmitInstruction(b, &sb, 1).id;
        StratContext c;
        bool bRan = false, aFirst = false;
        for (int i = 0; i < 600; ++i) {                     // 60 s
            const StratDecision d = m.Update(c, 0.1f);
            if (i == 20) aFirst = d.objectiveId == aId;
            if (d.objectiveId == bId) bRan = true;
        }
        r.passed = aFirst && bRan; finish(r, m); ++done;
    }
    // ---- Phase 2 scenarios: threat assessment, personality, failure recovery ----
    auto hostile = [](int id, uint8_t hostility, float difficulty, float dist) { StratThreatEntity e; e.id = id; e.hostility = hostility; e.difficulty = difficulty; e.distance = dist; return e; };
    // 7. The target is chosen by threat, not by distance: a far elite that is hitting us beats a near weak enemy; friendlies are never threats.
    if (done < capacity) {
        AIStrategyScenarioResult& r = results[done]; r = AIStrategyScenarioResult(); r.name = L"Threat target is not the nearest";
        StratThreatAssessment ta; const StratThreatConfig tc = StratThreatConfig(); const StratPersonality bal = StratPersonality();
        StratThreatEntity list[3];
        list[0] = hostile(1, 3, 0.2f, 0.1f);
        list[1] = hostile(2, 3, 0.9f, 0.8f); list[1].engaged = true; list[1].elite = true; list[1].recentDamage = 0.6f;
        list[2] = hostile(3, 3, 0.9f, 0.1f); list[2].cls = StratEntityClass::Friendly;
        StratThreatAgent agent;
        const StratThreatReport rep = ta.Assess(list, 3, agent, bal, tc, 0.0f);
        r.passed = rep.targetId == 2 && rep.overallLevel == 4 && rep.hostileCount == 2;
        AIStrategyManager m; finish(r, m); ++done;
    }
    // 8. Target commitment: near-equal scores never flip the target; an invalid target is dropped at once; a much better one waits for the hold time.
    if (done < capacity) {
        AIStrategyScenarioResult& r = results[done]; r = AIStrategyScenarioResult(); r.name = L"Target commitment";
        StratThreatAssessment ta; const StratThreatConfig tc = StratThreatConfig(); const StratPersonality bal = StratPersonality(); StratThreatAgent agent;
        StratThreatEntity list[3];
        int changes = 0; float now = 0.0f; int lastTarget = -2;
        for (int i = 0; i < 20; ++i, now += 0.1f) {
            list[0] = hostile(1, 3, 0.5f, 0.5f); list[0].recentDamage = (i % 2) ? 0.5f : 0.4f;
            list[1] = hostile(2, 3, 0.5f, 0.5f); list[1].recentDamage = (i % 2) ? 0.4f : 0.5f;
            const StratThreatReport rep = ta.Assess(list, 2, agent, bal, tc, now);
            if (rep.targetId != lastTarget) { ++changes; lastTarget = rep.targetId; }
        }
        bool ok = changes == 1;
        const int first = lastTarget, other = first == 1 ? 2 : 1;
        // The current target becomes ineligible: the other one is taken immediately (no hold time applies to an invalid target).
        list[0] = hostile(1, 3, 0.5f, 0.5f); list[1] = hostile(2, 3, 0.5f, 0.5f);
        list[first - 1].eligible = false;
        StratThreatReport rep = ta.Assess(list, 2, agent, bal, tc, now);
        ok = ok && rep.targetId == other;
        const float switched = now;
        // A far stronger challenger appears right away: it must wait for targetMinHold before taking over.
        list[2] = hostile(3, 4, 1.0f, 0.5f); list[2].engaged = true; list[2].elite = true; list[2].recentDamage = 1.0f;
        for (now += 0.1f; now < switched + 1.0f; now += 0.1f) rep = ta.Assess(list, 3, agent, bal, tc, now);
        ok = ok && rep.targetId == other;
        for (; now < switched + 2.3f; now += 0.1f) rep = ta.Assess(list, 3, agent, bal, tc, now);
        ok = ok && rep.targetId == 3;
        r.passed = ok; AIStrategyManager m; finish(r, m); ++done;
    }
    // 9. Responses follow health, personality and the objective: healthy balanced engages, a low-health agent retreats (level 5),
    //    a cautious agent does not take a fight a reckless one takes, and a calm target is ignored while an important objective runs.
    if (done < capacity) {
        AIStrategyScenarioResult& r = results[done]; r = AIStrategyScenarioResult(); r.name = L"Threat response";
        const StratThreatConfig tc = StratThreatConfig();
        StratThreatEntity list[2];
        list[0] = hostile(1, 3, 0.2f, 0.1f);
        list[1] = hostile(2, 3, 0.8f, 0.8f); list[1].engaged = true; list[1].elite = true; list[1].recentDamage = 0.6f;
        StratThreatAgent agent;
        StratThreatAssessment a1; const StratThreatReport balanced = a1.Assess(list, 2, agent, StratPersonality(), tc, 0.0f);
        StratThreatAssessment a2; const StratThreatReport reckless = a2.Assess(list, 2, agent, StratPersonality::Preset(StratArchetype::Reckless), tc, 0.0f);
        StratThreatAssessment a3; const StratThreatReport cautious = a3.Assess(list, 2, agent, StratPersonality::Preset(StratArchetype::Cautious), tc, 0.0f);
        StratThreatAgent hurt = agent; hurt.health = 0.2f;
        StratThreatAssessment a4; const StratThreatReport emergency = a4.Assess(list, 2, hurt, StratPersonality(), tc, 0.0f);
        StratThreatEntity calm[1]; calm[0] = hostile(1, 3, 0.2f, 0.1f);
        StratThreatAgent busy = agent; busy.objectiveImportance = 0.8f;
        StratThreatAssessment a5; const StratThreatReport focused = a5.Assess(calm, 1, busy, StratPersonality(), tc, 0.0f);
        StratThreatAssessment a6; const StratThreatReport unpressed = a6.Assess(calm, 1, agent, StratPersonality(), tc, 0.0f);
        const bool ok = balanced.response == StratResponse::Engage && reckless.response == StratResponse::Engage
            && cautious.response != StratResponse::Engage && cautious.response != StratResponse::ChangeTarget
            && emergency.overallLevel == 5 && emergency.response == StratResponse::Retreat && emergency.suspendObjective
            && focused.response == StratResponse::Defend && unpressed.response == StratResponse::Engage;
        r.passed = ok; AIStrategyManager m; finish(r, m); ++done;
    }
    // 10. No movement: a task that should move but stands still is detected, penalised and retried while an alternative runs.
    if (done < capacity) {
        AIStrategyScenarioResult& r = results[done]; r = AIStrategyScenarioResult(); r.name = L"No movement recovery";
        AIStrategyManager m(StratGame::Generic); m.SetLogging(log);
        StratInstruction a = makeIns(StratPriority::Medium, 1, 0.8f, 0.5f); StratTaskSpec sa = makeStep(1, 30);
        StratInstruction b = makeIns(StratPriority::Low, 2, 0.4f, 0.2f); StratTaskSpec sb = makeStep(2, 30);
        const uint32_t aId = m.SubmitInstruction(a, &sa, 1).id; m.SubmitInstruction(b, &sb, 1);
        StratContext c; c.hasPosition = true; c.expectMoving = true; c.x = 5.0f; c.z = 5.0f;
        bool sawFailure = false, ok = true;
        for (int i = 0; i < 60; ++i) { const StratDecision d = m.Update(c, 0.1f); if (d.failure == StratFailure::NoMovement && d.recovery == StratRecovery::Unstick) sawFailure = true; }
        StratTaskState st; StratEnd e; int step; float p; int retries = 0;
        ok = ok && m.GetObjectiveInfo(aId, st, e, step, p, &retries) && retries >= 1 && m.GetStrategyPenalty(1, 1) > 0.0f;
        r.passed = ok && sawFailure; finish(r, m); ++done;
    }
    // 11. Repeated collisions: the first batch retries (back off), the same category again on the same objective escalates.
    if (done < capacity) {
        AIStrategyScenarioResult& r = results[done]; r = AIStrategyScenarioResult(); r.name = L"Collision escalation";
        AIStrategyManager m(StratGame::Generic); m.SetLogging(log);
        StratInstruction a = makeIns(StratPriority::Medium, 1, 0.8f, 0.5f); StratTaskSpec sa = makeStep(1, 60);
        StratInstruction b = makeIns(StratPriority::Low, 2, 0.4f, 0.2f); StratTaskSpec sb = makeStep(2, 60);
        const uint32_t aId = m.SubmitInstruction(a, &sa, 1).id; m.SubmitInstruction(b, &sb, 1);
        StratContext c;
        bool ok = run(m, c, 2.0f).objectiveId == aId;
        for (int i = 0; i < 6; ++i) m.ReportEvent(StratEventKind::Collision);
        StratDecision d = run(m, c, 1.0f);
        ok = ok && d.failure == StratFailure::RepeatedCollision && d.recovery == StratRecovery::BackOff && !d.escalated && stateOf(m, aId) == StratTaskState::Replanning;
        ok = ok && run(m, c, 5.0f).objectiveId == aId;
        for (int i = 0; i < 6; ++i) m.ReportEvent(StratEventKind::Collision);
        d = run(m, c, 1.0f);
        ok = ok && d.escalated && stateOf(m, aId) == StratTaskState::Failed && endOf(m, aId) == StratEnd::Unrecoverable;
        StratFailureRecord hist[4]; ok = ok && m.GetFailureHistory(hist, 4) == 2 && hist[0].escalated && !hist[1].escalated;
        r.passed = ok; finish(r, m); ++done;
    }
    // 12a. An invalid target is unrecoverable at once and asks for a new target.
    if (done < capacity) {
        AIStrategyScenarioResult& r = results[done]; r = AIStrategyScenarioResult(); r.name = L"Invalid target";
        AIStrategyManager m(StratGame::Generic); m.SetLogging(log);
        StratInstruction a = makeIns(StratPriority::Medium, 1, 0.8f, 0.5f); StratTaskSpec sa = makeStep(1, 30);
        const uint32_t aId = m.SubmitInstruction(a, &sa, 1).id;
        StratContext c;
        bool ok = run(m, c, 1.0f).objectiveId == aId;
        m.ReportEvent(StratEventKind::InvalidTarget);
        const StratDecision d = run(m, c, 1.0f);
        ok = ok && d.failure == StratFailure::InvalidTarget && d.recovery == StratRecovery::ChooseNewTarget && stateOf(m, aId) == StratTaskState::Failed && endOf(m, aId) == StratEnd::Unrecoverable;
        r.passed = ok; finish(r, m); ++done;
    }
    // 12b. A state loop (A,B,A,B,A,B) is recognised and broken.
    if (done < capacity) {
        AIStrategyScenarioResult& r = results[done]; r = AIStrategyScenarioResult(); r.name = L"State loop";
        AIStrategyManager m(StratGame::Generic); m.SetLogging(log);
        StratInstruction a = makeIns(StratPriority::Medium, 1, 0.8f, 0.5f); StratTaskSpec sa = makeStep(1, 30);
        const uint32_t aId = m.SubmitInstruction(a, &sa, 1).id;
        StratContext c;
        bool ok = run(m, c, 1.0f).objectiveId == aId;
        for (int i = 0; i < 6; ++i) m.ReportEvent(StratEventKind::StateTransition, (i % 2) + 1);
        const StratDecision d = run(m, c, 1.0f);
        int retries = 0; StratTaskState st; StratEnd e; int step; float p;
        ok = ok && d.failure == StratFailure::StateLoop && d.recovery == StratRecovery::BreakLoop && m.GetObjectiveInfo(aId, st, e, step, p, &retries) && retries == 1;
        r.passed = ok; finish(r, m); ++done;
    }
    // 13. Personality: traits are clamped; a cautious agent prefers the safe objective, a reckless one the exposed, more important one.
    if (done < capacity) {
        AIStrategyScenarioResult& r = results[done]; r = AIStrategyScenarioResult(); r.name = L"Personality bias";
        auto pick = [&](StratArchetype arch, uint32_t& riskyId, uint32_t& safeId) {
            AIStrategyManager m(StratGame::Generic); m.SetLogging(log);
            m.SetPersonality(StratPersonality::Preset(arch));
            StratInstruction risky = makeIns(StratPriority::Medium, 1, 0.80f, 0.3f); StratTaskSpec sr = makeStep(1, 30); sr.exposure = 0.9f;
            StratInstruction safe = makeIns(StratPriority::Medium, 2, 0.55f, 0.3f); StratTaskSpec ss = makeStep(2, 30); ss.exposure = 0.1f;
            riskyId = m.SubmitInstruction(risky, &sr, 1).id; safeId = m.SubmitInstruction(safe, &ss, 1).id;
            StratContext c; c.threat = 0.6f;
            return m.Update(c, 0.1f).objectiveId;
        };
        uint32_t ri = 0, si = 0;
        const uint32_t cautiousPick = pick(StratArchetype::Cautious, ri, si);
        const bool cautiousSafe = cautiousPick == si;
        const uint32_t recklessPick = pick(StratArchetype::Reckless, ri, si);
        const bool recklessRisky = recklessPick == ri;
        AIStrategyManager bounded; StratPersonality wild; wild.aggression = 5.0f; wild.caution = -3.0f;
        bounded.SetPersonality(wild);
        const StratPersonality got = bounded.GetPersonality();
        r.passed = cautiousSafe && recklessRisky && got.aggression <= 0.95f && got.caution >= 0.05f;
        finish(r, bounded); ++done;
    }
    // ---- Phase 3 scenarios: short-term memory, learning, persistence ----
    // 14. Short-term memory: refresh instead of duplicate, decay by kind, drop weak entries, a full memory forgets the weakest, manager hooks.
    if (done < capacity) {
        AIStrategyScenarioResult& r = results[done]; r = AIStrategyScenarioResult(); r.name = L"Short-term memory";
        StratShortTermMemory mem;
        mem.Remember(StratMemoryKind::Encounter, 7, 1, 0, 2, 0.5f, 1.0f, 1.0f, 0.0f);
        mem.Remember(StratMemoryKind::BlockedRoute, 1, 10, 0, 10, 0, 0.9f, 1.0f, 0.0f);
        mem.Remember(StratMemoryKind::Observation, 3, 4, 0, 4, 0, 0.5f, 1.0f, 0.0f);
        bool ok = mem.Count(StratMemoryKind::Encounter) == 1 && mem.IsBlocked(10.5f, 9.5f, 2.0f, 0.0f) && !mem.IsBlocked(50.0f, 50.0f, 2.0f, 0.0f);
        mem.Remember(StratMemoryKind::Encounter, 7, 1, 0, 2, 0.6f, 1.0f, 1.0f, 10.0f);          // seen again: refreshed, not duplicated
        ok = ok && mem.Count(StratMemoryKind::Encounter) == 1;
        mem.Update(16.0f);                                                                       // observation strength 0.5 * e^-2 = 0.07: still remembered
        ok = ok && mem.Count(StratMemoryKind::Observation) == 1;
        mem.Update(30.0f);                                                                       // 0.5 * e^-3.75 = 0.012: forgotten; the route (lifetime 90 s) and the refreshed encounter remain
        ok = ok && mem.Count(StratMemoryKind::Observation) == 0 && mem.Count(StratMemoryKind::BlockedRoute) == 1 && mem.Count(StratMemoryKind::Encounter) == 1;
        StratMemoryEntry got[2];
        ok = ok && mem.Recall(StratMemoryKind::Encounter, 30.0f, got, 2) == 1 && got[0].id == 7;
        StratShortTermMemory full;
        full.Remember(StratMemoryKind::BlockedRoute, 1, 10, 0, 10, 0, 0.9f, 1.0f, 0.0f);
        for (int i = 0; i < 70; ++i) full.Remember(StratMemoryKind::Visited, i, static_cast<float>(i), 0, 0, 0, 1.0f, 0.3f, 0.0f);
        ok = ok && full.Size() == kStratMemoryCapacity && full.Count(StratMemoryKind::BlockedRoute) == 1;      // the strong route survives the flood of weak places
        // Manager hooks: an unreachable target is remembered as a blocked route and a failed action; a pursuit change is remembered.
        AIStrategyManager m(StratGame::Generic); m.SetLogging(log);
        StratInstruction a = makeIns(StratPriority::Medium, 1, 0.8f, 0.5f); StratTaskSpec sa = makeStep(1, 30);
        m.SubmitInstruction(a, &sa, 1);
        StratContext c; c.hasPosition = true; c.x = 3.0f; c.z = 4.0f;
        run(m, c, 1.0f);
        m.ReportEvent(StratEventKind::Unreachable);
        run(m, c, 1.0f);
        c.flags = StratFlag::InPursuit;
        run(m, c, 0.5f);
        ok = ok && m.IsRouteBlocked(3.0f, 4.0f, 1.0f) && m.MemoryCount(StratMemoryKind::FailedAction) == 1 && m.MemoryCount(StratMemoryKind::Pursuit) == 1 && m.MemoryCount(StratMemoryKind::Instruction) == 1;
        r.passed = ok; finish(r, m); ++done;
    }
    // 15. Learning improves decisions: objective kind 1 always fails, kind 2 succeeds. With learning the agent stops choosing kind 1;
    //     with learning disabled it repeats the failure every episode. (Learning counts as successful only when this difference is measurable.)
    if (done < capacity) {
        AIStrategyScenarioResult& r = results[done]; r = AIStrategyScenarioResult(); r.name = L"Learning improves choices";
        auto episodes = [&](bool learning, StratLearningStore& store) {
            store.SetEnabled(learning);
            int failures = 0;
            for (int ep = 0; ep < 10; ++ep) {
                AIStrategyManager m(StratGame::Generic); m.SetLogging(false); m.AttachLearning(&store);
                StratInstruction x = makeIns(StratPriority::Medium, 1, 0.5f, 0.3f); StratTaskSpec sx = makeStep(1, 20);
                StratInstruction y = makeIns(StratPriority::Medium, 2, 0.5f, 0.3f); StratTaskSpec sy = makeStep(2, 20);
                m.SubmitInstruction(x, &sx, 1); m.SubmitInstruction(y, &sy, 1);
                const StratDecision d = m.Update(StratContext(), 0.1f);
                if (d.objectiveKind == 1) { ++failures; m.ReportTaskResult(d.objectiveId, false); }       // the doomed strategy fails its task
                else m.ReportTaskResult(d.objectiveId, true);                                              // the good strategy completes
            }
            return failures;
        };
        StratScope sc; sc.game = StratGame::Generic;
        StratLearningStore withLearning(sc), without(sc);
        const int learnedFailures = episodes(true, withLearning);
        const int plainFailures = episodes(false, without);
        const int state = StratLearningStore::StateIndex(StratContext());
        const bool ok = learnedFailures <= 2 && plainFailures == 10 && withLearning.GetQ(state, 1) < 0.0f && withLearning.GetQ(state, 2) > 0.0f
            && without.GetQ(state, 1) == 0.0f && withLearning.Summary().updates >= 2;
        AIStrategyManager m; r.passed = ok; finish(r, m); ++done;
    }
    // 16. Persistence: round trip, scope isolation, corruption / truncation / version rejection, file save and load, reset, disable.
    if (done < capacity) {
        AIStrategyScenarioResult& r = results[done]; r = AIStrategyScenarioResult(); r.name = L"Learning persistence";
        StratScope sc; sc.game = StratGame::StreetThug; sc.profile = 7; sc.map = 3; sc.difficulty = 2;
        StratLearningStore a(sc);
        a.Update(32, 1, 1.0f, 32, true); a.Update(32, 2, -0.5f, 32, false);
        StratExperience e; e.action = 1; e.started = true; e.success = true; e.end = StratEnd::Completed; e.recovery = StratRecovery::Unstick; e.actualTime = 3.0f;
        a.RecordOutcome(e);
        const std::string text = a.ExportJson();
        StratLearningStore b(sc);
        bool ok = b.ImportJson(text) == StratLoadResult::Ok && std::fabs(b.GetQ(32, 1) - a.GetQ(32, 1)) < 1.0e-6f && b.GetVisits(32, 1) == 1;
        StratActionStats st; uint32_t tries = 0, wins = 0;
        ok = ok && b.GetActionStats(1, st) && st.attempts == 1 && st.successes == 1 && b.GetRecoveryStats(StratRecovery::Unstick, tries, wins) && tries == 1 && wins == 1;
        StratScope other = sc; other.game = StratGame::SoldierOn;                               // another game must not inherit this behaviour
        StratLearningStore foreign(other); foreign.Update(32, 5, 1.0f, 32, true);
        const float before = foreign.GetQ(32, 5);
        ok = ok && foreign.ImportJson(text) == StratLoadResult::ScopeMismatch && foreign.GetQ(32, 5) == before && foreign.GetQ(32, 1) == 0.0f;
        std::string bad = text; const size_t at = bad.find("\"attempts\":1");
        ok = ok && at != std::string::npos;
        if (at != std::string::npos) { bad.replace(at, 12, "\"attempts\":9"); ok = ok && b.ImportJson(bad) == StratLoadResult::ChecksumMismatch; }
        ok = ok && b.ImportJson(text.substr(0, text.size() / 2)) == StratLoadResult::ParseError;
        std::string future = text; const size_t vat = future.find("\"version\":1");
        if (vat != std::string::npos) { future.replace(vat, 11, "\"version\":2"); ok = ok && b.ImportJson(future) == StratLoadResult::VersionMismatch; } else ok = false;
        ok = ok && b.GetVisits(32, 1) == 1;                                                      // rejected files changed nothing
        std::error_code fec;
        const std::string path = (std::filesystem::temp_directory_path(fec) / "cpge_sials_scenario.json").string();
        StratLearningStore d(sc);
        ok = ok && a.Save(path) && d.Load(path) == StratLoadResult::Ok && std::fabs(d.GetQ(32, 1) - a.GetQ(32, 1)) < 1.0e-6f;
        std::filesystem::remove(path, fec);
        ok = ok && d.Load(path) == StratLoadResult::FileMissing;
        b.SetEnabled(false); b.Update(32, 1, 5.0f, 32, true);
        ok = ok && b.GetVisits(32, 1) == 1;                                                      // disabled: nothing is learned
        b.SetEnabled(true); b.Reset();
        ok = ok && b.GetVisits(32, 1) == 0 && b.Summary().updates == 0;
        r.passed = ok; AIStrategyManager m; finish(r, m); ++done;
    }
    // ---- Phase 4 scenarios: the Street Thug profile ----
    auto thugRun = [](AIStreetThugBrain& b, const StreetThugFacts& f, float seconds) { StreetThugOrder o; for (float t = 0; t < seconds; t += 0.1f) o = b.Step(f, 0.1f); return o; };
    // 17. A job is suspended (not discarded) by a police pursuit, the thug escapes, and the job resumes at the same task.
    if (done < capacity) {
        AIStrategyScenarioResult& r = results[done]; r = AIStrategyScenarioResult(); r.name = L"Street Thug job and pursuit";
        AIStreetThugBrain brain; brain.Strategy().SetLogging(log); brain.Configure(0, 1, 0);
        StreetThugFacts f; f.hasJob = true; f.jobKey = 1; f.jobReward = 800; f.jobActionable = true; f.x = 10.0f; f.z = 10.0f;
        StreetThugOrder o = thugRun(brain, f, 3.0f);
        bool ok = o.goal == AIStreetGoal::Objective && o.pursuit == StreetPursuitState::Normal && !o.jobSuspended;
        f.jobPhase = 1;                                                                           // he reaches the building: the travel task is done, he is working
        o = thugRun(brain, f, 1.0f);
        ok = ok && o.decision.step == 1 && o.goal == AIStreetGoal::Objective;
        f.wanted = 3; f.hunted = true; f.policeSeeT = 0.0f; f.hp01 = 0.9f;                         // a pursuit starts
        o = thugRun(brain, f, 2.0f);
        ok = ok && o.goal == AIStreetGoal::Evade && o.jobSuspended && (o.pursuit == StreetPursuitState::PursuitDetected || o.pursuit == StreetPursuitState::EscapeObjectiveActive);
        f.wanted = 0; f.hunted = false; f.policeSeeT = 99.0f;                                      // he gets away
        o = thugRun(brain, f, 3.0f);
        ok = ok && o.goal == AIStreetGoal::Objective && !o.jobSuspended && o.decision.step == 1
            && (o.pursuit == StreetPursuitState::ResumeJob || o.pursuit == StreetPursuitState::Normal || o.pursuit == StreetPursuitState::Recovery);
        r.passed = ok; finish(r, brain.Strategy()); ++done;
    }
    // 18. Needs: near death a safehouse visit outranks the job, merely hurt the job comes first, shopping beats wandering, nothing to do means wandering.
    if (done < capacity) {
        AIStrategyScenarioResult& r = results[done]; r = AIStrategyScenarioResult(); r.name = L"Street Thug needs";
        bool ok = true;
        {
            AIStreetThugBrain brain; brain.Strategy().SetLogging(false); brain.Configure(0, 1, 0);
            StreetThugFacts f; f.hasJob = true; f.jobKey = 2; f.jobReward = 500; f.jobActionable = true; f.cash = 500; f.safehouseDist = 50.0f;
            f.needsHeal = true; f.hp01 = 0.20f;
            ok = ok && thugRun(brain, f, 3.0f).goal == AIStreetGoal::Safehouse;               // near death
        }
        {
            AIStreetThugBrain brain; brain.Strategy().SetLogging(false); brain.Configure(0, 1, 0);
            StreetThugFacts f; f.hasJob = true; f.jobKey = 3; f.jobReward = 500; f.jobActionable = true; f.cash = 500; f.safehouseDist = 50.0f;
            f.needsHeal = true; f.hp01 = 0.60f;
            ok = ok && thugRun(brain, f, 3.0f).goal == AIStreetGoal::Objective;              // hurt, but the job comes first
            f.hasJob = false;
            ok = ok && thugRun(brain, f, 3.0f).goal == AIStreetGoal::Safehouse;              // no job: heal
        }
        {
            AIStreetThugBrain brain; brain.Strategy().SetLogging(false); brain.Configure(1, 1, 0);
            StreetThugFacts f; f.wantsShop = true;
            ok = ok && thugRun(brain, f, 3.0f).goal == AIStreetGoal::Shopping;
            f.wantsShop = false;
            ok = ok && thugRun(brain, f, 3.0f).goal == AIStreetGoal::Wander;
        }
        r.passed = ok; AIStrategyManager m; finish(r, m); ++done;
    }
    // 19. The pursuit state machine walks through every state.
    if (done < capacity) {
        AIStrategyScenarioResult& r = results[done]; r = AIStrategyScenarioResult(); r.name = L"Street Thug pursuit states";
        AIStreetThugBrain brain; brain.Strategy().SetLogging(false); brain.Configure(2, 1, 0);
        StreetThugFacts f; f.hp01 = 1.0f;
        bool ok = thugRun(brain, f, 1.0f).pursuit == StreetPursuitState::Normal;
        f.wanted = 2; f.policeSeeT = 0.0f; ok = ok && thugRun(brain, f, 0.5f).pursuit == StreetPursuitState::Alert;
        f.hunted = true; ok = ok && thugRun(brain, f, 0.5f).pursuit == StreetPursuitState::PursuitDetected;
        ok = ok && thugRun(brain, f, 2.0f).pursuit == StreetPursuitState::EscapeObjectiveActive;
        f.hunted = false; f.policeSeeT = 3.0f; ok = ok && thugRun(brain, f, 0.5f).pursuit == StreetPursuitState::SearchState;
        f.wanted = 0; f.policeSeeT = 99.0f; f.hp01 = 0.5f; ok = ok && thugRun(brain, f, 0.5f).pursuit == StreetPursuitState::Recovery;
        f.hp01 = 1.0f; ok = ok && thugRun(brain, f, 0.5f).pursuit == StreetPursuitState::Normal;                      // no job to resume
        f.wanted = 1; f.policeSeeT = 0.0f; f.bustProgress01 = 0.7f; ok = ok && thugRun(brain, f, 0.5f).pursuit == StreetPursuitState::Surrendered;
        f.captured = true; ok = ok && thugRun(brain, f, 0.5f).pursuit == StreetPursuitState::Captured;
        r.passed = ok; finish(r, brain.Strategy()); ++done;
    }
    // 20. Personalities differ by thug class, are repeatable and stay inside their bounds.
    if (done < capacity) {
        AIStrategyScenarioResult& r = results[done]; r = AIStrategyScenarioResult(); r.name = L"Street Thug personalities";
        const StratPersonality brawler = AIStreetThugBrain::PersonalityFor(0, 1), ghost = AIStreetThugBrain::PersonalityFor(3, 1), again = AIStreetThugBrain::PersonalityFor(0, 1);
        const StratPersonality cracker = AIStreetThugBrain::PersonalityFor(2, 2);
        bool ok = brawler.aggression > ghost.aggression + 0.3f && brawler.caution + 0.3f < ghost.caution && brawler.aggression == again.aggression && cracker.discipline > brawler.discipline;
        const float* t[3] = { &brawler.aggression, &ghost.caution, &cracker.patience };
        for (const float* v : t) ok = ok && *v >= 0.05f && *v <= 0.95f;
        r.passed = ok; AIStrategyManager m; finish(r, m); ++done;
    }
    // ---- Phase 5 scenarios: the Soldier On profile ----
    auto soldierRun = [](AISoldierBrain& b, const SoldierFacts& f, float seconds) { SoldierOrder o; for (float t = 0; t < seconds; t += 0.1f) o = b.Step(f, 0.1f); return o; };
    // 21. A wave is a mission: assault first, advance to the way out when the objective is met, and a higher wave number finishes (and teaches) the mission.
    if (done < capacity) {
        AIStrategyScenarioResult& r = results[done]; r = AIStrategyScenarioResult(); r.name = L"Soldier On mission";
        AISoldierBrain brain; brain.Strategy().SetLogging(log); brain.Configure(0, 0, 0);
        SoldierFacts f; f.wave = 1; f.x = 5.0f; f.z = 5.0f; f.visibleEnemies = 2; f.holding = true;
        SoldierOrder o = soldierRun(brain, f, 3.0f);
        bool ok = o.missionActive && o.decision.objectiveKind == SoldierOnStrat::kObjMission && o.decision.taskKind == SoldierOnStrat::kTaskAssault && o.focus == SoldierFocus::Free && o.combat == SoldierCombatState::Engaged;
        f.extracting = true; f.visibleEnemies = 0;
        o = soldierRun(brain, f, 1.0f);
        ok = ok && o.decision.taskKind == SoldierOnStrat::kTaskAdvance && o.combat == SoldierCombatState::Extracting;
        f.wave = 2; f.extracting = false;
        o = soldierRun(brain, f, 1.0f);
        ok = ok && o.decision.objectiveKind == SoldierOnStrat::kObjMission && o.decision.taskKind == SoldierOnStrat::kTaskAssault && brain.Strategy().GetLearning()->Summary().completed >= 1;
        const int lives = f.lives; f.lives = lives - 1;                                         // a life is lost: the running mission fails and is restarted
        o = soldierRun(brain, f, 1.5f);
        ok = ok && brain.Strategy().GetLearning()->Summary().failed >= 1 && o.missionActive;
        r.passed = ok; finish(r, brain.Strategy()); ++done;
    }
    // 22. Survival needs: critical healing and dry ammunition outrank the mission; moderate needs and pick-ups do not.
    if (done < capacity) {
        AIStrategyScenarioResult& r = results[done]; r = AIStrategyScenarioResult(); r.name = L"Soldier On needs";
        bool ok = true;
        { AISoldierBrain brain; brain.Strategy().SetLogging(false); brain.Configure(0, 0, 0);
          SoldierFacts f; f.healAvailable = true; f.hp01 = 0.30f; ok = ok && soldierRun(brain, f, 3.0f).focus == SoldierFocus::Heal; }                     // badly hurt
        { AISoldierBrain brain; brain.Strategy().SetLogging(false); brain.Configure(0, 0, 0);
          SoldierFacts f; f.healAvailable = true; f.hp01 = 0.60f; ok = ok && soldierRun(brain, f, 3.0f).focus == SoldierFocus::Free; }                     // hurt, but the mission comes first
        { AISoldierBrain brain; brain.Strategy().SetLogging(false); brain.Configure(0, 0, 0);
          SoldierFacts f; f.resupplyAvailable = true; f.dry = true; f.ammo01 = 0.0f; ok = ok && soldierRun(brain, f, 3.0f).focus == SoldierFocus::Resupply; }  // dry
        { AISoldierBrain brain; brain.Strategy().SetLogging(false); brain.Configure(0, 0, 0);
          SoldierFacts f; f.resupplyAvailable = true; f.ammo01 = 0.2f; ok = ok && soldierRun(brain, f, 3.0f).focus == SoldierFocus::Free; }                // low, not dry
        { AISoldierBrain brain; brain.Strategy().SetLogging(false); brain.Configure(0, 0, 0);
          SoldierFacts f; f.collectAvailable = true; ok = ok && soldierRun(brain, f, 3.0f).focus == SoldierFocus::Free; }                                   // pick-ups are below the mission
        r.passed = ok; AIStrategyManager m; finish(r, m); ++done;
    }
    // 23. A survival emergency (low health under fire) makes the soldier retreat; once it passes the mission resumes.
    if (done < capacity) {
        AIStrategyScenarioResult& r = results[done]; r = AIStrategyScenarioResult(); r.name = L"Soldier On retreat";
        AISoldierBrain brain; brain.Strategy().SetLogging(log); brain.Configure(2, 0, 0);
        SoldierFacts f; f.hp01 = 0.9f;
        bool ok = soldierRun(brain, f, 2.0f).focus == SoldierFocus::Free;
        StratThreatEntity foe[2];
        for (int i = 0; i < 2; ++i) { foe[i].id = i; foe[i].hostility = 3; foe[i].engaged = true; foe[i].difficulty = 0.7f; foe[i].distance = 0.2f; }
        f.hostiles = foe; f.hostileCount = 2; f.visibleEnemies = 2; f.hp01 = 0.20f;
        SoldierOrder o = soldierRun(brain, f, 2.0f);
        ok = ok && o.focus == SoldierFocus::Retreat && o.combat == SoldierCombatState::Retreating && o.threatLevel >= 5;
        f.hostiles = nullptr; f.hostileCount = 0; f.visibleEnemies = 0; f.hp01 = 0.9f;
        o = soldierRun(brain, f, 4.0f);
        ok = ok && o.focus == SoldierFocus::Free && o.decision.objectiveKind == SoldierOnStrat::kObjMission;
        r.passed = ok; finish(r, brain.Strategy()); ++done;
    }
    // 24. Mission orders from any source are validated and prioritised: a Critical order preempts the mission and the mission resumes after it;
    //     duplicates are rejected; soldier classes have different personalities.
    if (done < capacity) {
        AIStrategyScenarioResult& r = results[done]; r = AIStrategyScenarioResult(); r.name = L"Soldier On orders and classes";
        AISoldierBrain brain; brain.Strategy().SetLogging(false); brain.Configure(1, 0, 0);
        SoldierFacts f; f.wave = 3;
        bool ok = soldierRun(brain, f, 3.0f).decision.objectiveKind == SoldierOnStrat::kObjMission;
        SoldierMissionOrder order; order.kind = SoldierOrderKind::Collect; order.source = StratSource::Squad; order.priority = StratPriority::Critical; order.hasTarget = true; order.x = 20.0f; order.z = 30.0f;
        const uint32_t id = brain.IssueOrder(order);
        ok = ok && id != 0 && brain.IssueOrder(order) == 0;                                       // the same order twice is a duplicate
        SoldierOrder o = soldierRun(brain, f, 1.0f);
        ok = ok && o.decision.objectiveKind == SoldierOnStrat::kObjOrder && o.focus == SoldierFocus::Collect;
        ok = ok && brain.CompleteOrder(id, true);
        o = soldierRun(brain, f, 2.0f);
        ok = ok && o.decision.objectiveKind == SoldierOnStrat::kObjMission;
        const StratPersonality heavy = AISoldierBrain::PersonalityFor(2), demo = AISoldierBrain::PersonalityFor(5), again = AISoldierBrain::PersonalityFor(2);
        ok = ok && heavy.caution > demo.caution + 0.3f && demo.aggression > heavy.aggression + 0.3f && heavy.caution == again.caution;
        r.passed = ok; finish(r, brain.Strategy()); ++done;
    }
    // ---- Phase 6 scenarios: prediction, team coordination, Space Explorer, Neon Arena ----
    // 25. Prediction: a remembered blocked route and a poor track record lower the predicted success and steer the choice; a long task only partly fits the horizon.
    if (done < capacity) {
        AIStrategyScenarioResult& r = results[done]; r = AIStrategyScenarioResult(); r.name = L"Prediction";
        bool ok = true;
        {   // route memory
            AIStrategyManager m(StratGame::Generic); m.SetLogging(false);
            StratInstruction a = makeIns(StratPriority::Medium, 1, 0.5f, 0.3f); a.hasTarget = true; a.x = 10.0f; a.z = 10.0f; StratTaskSpec sa = makeStep(1, 20); sa.hasTarget = true; sa.x = 10.0f; sa.z = 10.0f;
            StratInstruction b = makeIns(StratPriority::Medium, 2, 0.5f, 0.3f); b.hasTarget = true; b.x = 200.0f; b.z = 200.0f; StratTaskSpec sb = makeStep(2, 20); sb.hasTarget = true; sb.x = 200.0f; sb.z = 200.0f;
            const uint32_t aId = m.SubmitInstruction(a, &sa, 1).id, bId = m.SubmitInstruction(b, &sb, 1).id;
            m.Remember(StratMemoryKind::BlockedRoute, 1, 10.0f, 0.0f, 10.0f, 0.0f, 0.9f, 1.0f);
            const StratDecision d = m.Update(StratContext(), 0.1f);
            StratPrediction pa, pb; ok = ok && m.PredictObjective(aId, pa) && m.PredictObjective(bId, pb);
            ok = ok && std::fabs(pa.navFeasibility - 0.5f) < 0.01f && pb.navFeasibility > 0.99f && pa.successProb < pb.successProb && d.objectiveId == bId;
            StratPrediction all[4]; ok = ok && m.PredictAll(all, 4) == 2;
        }
        {   // learned track record: five failures of kind 1 against none of kind 2
            StratScope sc; sc.game = StratGame::Generic; StratLearningStore store(sc);
            for (int i = 0; i < 5; ++i) { StratExperience e; e.action = 1; e.started = true; e.success = false; e.end = StratEnd::ConditionFailed; store.RecordOutcome(e); }
            AIStrategyManager m(StratGame::Generic); m.SetLogging(false); m.AttachLearning(&store);
            StratInstruction x = makeIns(StratPriority::Medium, 1, 0.5f, 0.3f); StratTaskSpec sx = makeStep(1, 20);
            StratInstruction y = makeIns(StratPriority::Medium, 2, 0.5f, 0.3f); StratTaskSpec sy = makeStep(2, 20);
            const uint32_t xId = m.SubmitInstruction(x, &sx, 1).id; m.SubmitInstruction(y, &sy, 1);
            const StratDecision d = m.Update(StratContext(), 0.1f);
            StratPrediction px; ok = ok && m.PredictObjective(xId, px) && std::fabs(px.successProb - 0.6f) < 0.02f && d.objectiveKind == 2;
        }
        {   // horizon: a 300 s task fits the 30 s horizon a tenth, a 10 s task fully
            AIStrategyManager m(StratGame::Generic); m.SetLogging(false);
            StratInstruction a = makeIns(StratPriority::Medium, 1, 0.5f, 0.3f); StratTaskSpec sa = makeStep(1, 300);
            StratInstruction b = makeIns(StratPriority::Medium, 2, 0.5f, 0.3f); StratTaskSpec sb = makeStep(2, 10);
            const uint32_t aId = m.SubmitInstruction(a, &sa, 1).id, bId = m.SubmitInstruction(b, &sb, 1).id;
            m.Update(StratContext(), 0.1f);
            StratPrediction pa, pb; ok = ok && m.PredictObjective(aId, pa) && m.PredictObjective(bId, pb);
            ok = ok && std::fabs(pa.withinHorizon - 0.1f) < 0.01f && pb.withinHorizon > 0.99f && pa.completionTime > pb.completionTime;
        }
        r.passed = ok; AIStrategyManager m; finish(r, m); ++done;
    }
    // 26. Team: shared sightings, shared blocked routes, duplicate prevention, assignment to the best placed member, fading confidence.
    if (done < capacity) {
        AIStrategyScenarioResult& r = results[done]; r = AIStrategyScenarioResult(); r.name = L"Team coordination";
        AITeamCoordinator team;
        AIStrategyManager a(StratGame::Generic), b(StratGame::Generic); a.SetLogging(false); b.SetLogging(false);
        a.AttachTeam(&team, 1); b.AttachTeam(&team, 2);
        bool ok = team.MemberCount() == 2;
        // A sees a hostile; B sees nothing but learns of it (trusted less) and counts it as a threat.
        StratThreatEntity foe; foe.id = 7; foe.hostility = 3; foe.x = 10.0f; foe.z = 10.0f; foe.distance = 0.3f;
        a.AssessThreats(&foe, 1, false);
        const StratThreatReport rb = b.AssessThreats(nullptr, 0, false);
        ok = ok && rb.hostileCount == 1 && rb.overallLevel >= 2;
        // Duplicate prevention: one member per piece of work.
        StratInstruction ins = makeIns(StratPriority::Medium, 1, 0.5f, 0.3f); ins.teamKey = 99; StratTaskSpec s = makeStep(1, 20);
        const StratVerdict va = a.SubmitInstruction(ins, &s, 1);
        ins.objectiveKind = 2;                                                                 // (a different objective kind: only the team key can make it a duplicate)
        const StratVerdict vb = b.SubmitInstruction(ins, &s, 1);
        ok = ok && va.ack != StratAck::Rejected && vb.ack == StratAck::Rejected && vb.reason == StratReject::Duplicate;
        a.CancelInstruction(va.id);                                                            // the claim is released with the objective
        ok = ok && b.SubmitInstruction(ins, &s, 1).ack != StratAck::Rejected;
        // Navigation difficulty reported by A becomes B's route memory.
        StratContext ca; ca.hasPosition = true; ca.x = 50.0f; ca.z = 60.0f;
        StratInstruction nav = makeIns(StratPriority::Medium, 5, 0.5f, 0.3f); StratTaskSpec ns = makeStep(5, 20);
        a.SubmitInstruction(nav, &ns, 1);
        for (float t = 0; t < 1.0f; t += 0.1f) a.Update(ca, 0.1f);
        a.ReportEvent(StratEventKind::Unreachable);
        for (float t = 0; t < 1.5f; t += 0.1f) a.Update(ca, 0.1f);
        for (float t = 0; t < 2.5f; t += 0.1f) b.Update(StratContext(), 0.1f);               // B reads the team's messages once a second
        ok = ok && b.IsRouteBlocked(50.0f, 60.0f, 2.0f);
        // Assignment: the closer member gets it; an overloaded one does not.
        team.UpdateMember(1, 0.0f, 0.0f, 1.0f, 0.1f, 5.0f); team.UpdateMember(2, 100.0f, 0.0f, 1.0f, 0.1f, 5.0f);
        TeamTask task; task.key = 500; task.objectiveKind = 3; task.taskKind = 3; task.priority = StratPriority::High; task.hasTarget = true; task.x = 5.0f; task.z = 0.0f;
        ok = ok && team.Assign(task, 5.0f) == 1 && b.ApplyTeamAssignments() == 0 && a.ApplyTeamAssignments() == 1;
        TeamTask second = task; second.key = 501;
        team.UpdateMember(1, 0.0f, 0.0f, 1.0f, 1.0f, 5.0f);                                  // member 1 is now overloaded
        ok = ok && team.Assign(second, 5.0f) == 2 && team.Assign(second, 5.0f) == 0;         // member 2 takes it; a duplicate assignment is refused
        // Shared information fades with age.
        TeamMessage note; note.kind = TeamMessageKind::Observation; note.source = 1; note.time = 0.0f; note.id = 42; note.confidence = 1.0f;
        team.Share(note);
        TeamMessage got[4];
        ok = ok && team.KnownObservations(1.0f, 0.1f, got, 4) >= 1 && team.KnownObservations(100.0f, 0.1f, got, 4) == 0;
        r.passed = ok; finish(r, a); ++done;
    }
    // 27. Space Explorer: work, exploring, jobs, repair and retreat are arbitrated; the focus scales the goal values the pilot's planner sees.
    if (done < capacity) {
        AIStrategyScenarioResult& r = results[done]; r = AIStrategyScenarioResult(); r.name = L"Space Explorer profile";
        auto spaceRun = [](AISpaceBrain& b, const SpaceFacts& f, float seconds) { SpaceOrder o; for (float t = 0; t < seconds; t += 0.1f) o = b.Step(f, 0.1f); return o; };
        bool ok = true;
        { AISpaceBrain b; b.Strategy().SetLogging(false); b.Configure(0, 0, 0);
          SpaceFacts f; f.wantsWork = true; f.canExplore = true; SpaceOrder o = spaceRun(b, f, 3.0f);
          ok = ok && o.focus == SpaceFocus::SeekWork && o.workScale > 1.0f && o.exploreScale < 1.0f; }                                   // work first, exploring second
        { AISpaceBrain b; b.Strategy().SetLogging(false); b.Configure(0, 0, 0);
          SpaceFacts f; f.canExplore = true; SpaceOrder o = spaceRun(b, f, 3.0f); ok = ok && o.focus == SpaceFocus::Explore && o.exploreScale > 1.0f; }
        { AISpaceBrain b; b.Strategy().SetLogging(log); b.Configure(0, 0, 0);
          SpaceFacts f; f.hasJob = true; f.wantsWork = true; f.canExplore = true;
          SpaceOrder o = spaceRun(b, f, 3.0f); ok = ok && o.focus == SpaceFocus::Job && o.jobScale > 1.0f && o.exploreScale < 0.5f;          // an accepted job outranks work seeking and exploring
          f.jobWorkHere = true; o = spaceRun(b, f, 1.0f); ok = ok && o.decision.step == 1 && o.focus == SpaceFocus::Job;                       // its work is here: second task
          f.hasJob = false; f.jobWorkHere = false; f.jobsCompleted = 1; f.wantsWork = false; f.canExplore = false;
          o = spaceRun(b, f, 2.0f); ok = ok && b.Strategy().GetLearning()->Summary().completed >= 1 && o.focus == SpaceFocus::Free; }      // the job was finished and learned from
        { AISpaceBrain b; b.Strategy().SetLogging(false); b.Configure(0, 0, 0);
          SpaceFacts f; f.hasJob = true; f.haveHaven = true; f.hull01 = 0.30f; SpaceOrder o = spaceRun(b, f, 3.0f);
          ok = ok && o.focus == SpaceFocus::Repair && o.havenScale > 1.0f; }                                                                  // badly damaged: a haven before the job
        { AISpaceBrain b; b.Strategy().SetLogging(false); b.Configure(1, 0, 0);
          StratThreatEntity foe[3]; for (int i = 0; i < 3; ++i) { foe[i].id = i; foe[i].hostility = 4; foe[i].engaged = true; foe[i].difficulty = 0.8f; foe[i].distance = 0.2f; }
          SpaceFacts f; f.hostiles = foe; f.hostileCount = 3; f.hull01 = 0.20f; f.shield01 = 0.20f; f.haveHaven = true; f.holding = true;
          SpaceOrder o = spaceRun(b, f, 3.0f); ok = ok && o.focus == SpaceFocus::Retreat && o.threatLevel >= 5; }
        ok = ok && AISpaceBrain::PersonalityFor(1).caution > AISpaceBrain::PersonalityFor(2).caution + 0.3f;
        r.passed = ok; AIStrategyManager m; finish(r, m); ++done;
    }
    // 28. Neon Arena: the objective class sets the focus, pressure and emergencies break away, bombs follow the crowd and have a cooldown, waves are learned.
    if (done < capacity) {
        AIStrategyScenarioResult& r = results[done]; r = AIStrategyScenarioResult(); r.name = L"Neon Arena profile";
        auto arenaRun = [](AIArenaBrain& b, const ArenaFacts& f, float seconds, int* bombs = nullptr) { ArenaOrder o; for (float t = 0; t < seconds; t += 0.1f) { o = b.Step(f, 0.1f); if (bombs && o.bomb) ++*bombs; } return o; };
        AIArenaBrain brain; brain.Strategy().SetLogging(log); brain.Configure(0);
        ArenaFacts f; f.wave = 1; f.lives = 3; f.bombs = 3; f.objectiveClass = 0;
        bool ok = arenaRun(brain, f, 2.0f).focus == ArenaFocus::Hunt;
        f.objectiveClass = 1; ok = ok && arenaRun(brain, f, 2.0f).focus == ArenaFocus::Collect;
        f.objectiveClass = 2; ok = ok && arenaRun(brain, f, 2.0f).focus == ArenaFocus::Survive;
        f.crowd = 6; f.closestFoe = 2.5f; int bombs = 0;
        ArenaOrder o = arenaRun(brain, f, 1.0f, &bombs);
        ok = ok && o.focus == ArenaFocus::Evade && bombs == 1;                                   // pressure: break away, one bomb (then the cooldown holds)
        f.crowd = 0; f.closestFoe = 999.0f;
        ok = ok && arenaRun(brain, f, 3.0f).focus == ArenaFocus::Survive;
        f.wave = 2; f.objectiveClass = 0;
        ok = ok && arenaRun(brain, f, 2.0f).focus == ArenaFocus::Hunt && brain.Strategy().GetLearning()->Summary().completed >= 1;     // a new wave finished the last one
        f.lives = 2;
        arenaRun(brain, f, 1.5f); ok = ok && brain.Strategy().GetLearning()->Summary().failed >= 1;                                     // a lost life failed the running objective
        StratThreatEntity foe[3]; for (int i = 0; i < 3; ++i) { foe[i].id = i; foe[i].hostility = 4; foe[i].engaged = true; foe[i].difficulty = 0.8f; foe[i].distance = 0.1f; }
        f.hostiles = foe; f.hostileCount = 3; f.lives = 1; f.crowd = 5; f.closestFoe = 3.0f; bombs = 0;
        o = arenaRun(brain, f, 2.0f, &bombs); ok = ok && o.focus == ArenaFocus::Evade && o.threatLevel >= 5 && bombs >= 1;             // an emergency
        r.passed = ok; finish(r, brain.Strategy()); ++done;
    }
    // ---- Phase 7 scenarios: planning, behaviour trees, optimisation, observations, configuration, external instructions, stress ----
    // 29. GOAP and HTN planning, alternative plans, and replanning of a running objective.
    if (done < capacity) {
        AIStrategyScenarioResult& r = results[done]; r = AIStrategyScenarioResult(); r.name = L"Planning (GOAP / HTN) and replanning";
        const uint32_t F1 = StratFlag::GameBase << 0, F2 = StratFlag::GameBase << 1, F3 = StratFlag::GameBase << 2, F4 = StratFlag::GameBase << 3;   // key, door open, inside, looted
        StratAction lib[5];
        lib[0].id = 10; lib[0].taskKind = 1; lib[0].effectSet = F1; lib[0].cost = 1.0f;                                  // get the key
        lib[1].id = 11; lib[1].taskKind = 2; lib[1].effectSet = F2; lib[1].cost = 3.0f;                                  // pick the lock
        lib[2].id = 12; lib[2].taskKind = 3; lib[2].pre.set = F1; lib[2].effectSet = F2; lib[2].cost = 1.0f;             // use the key
        lib[3].id = 13; lib[3].taskKind = 4; lib[3].pre.set = F2; lib[3].effectSet = F3; lib[3].cost = 1.0f;             // enter
        lib[4].id = 14; lib[4].taskKind = 5; lib[4].pre.set = F3; lib[4].effectSet = F4; lib[4].cost = 1.0f;             // loot
        AIStrategicPlanner planner; bool ok = planner.SetActions(lib, 5);
        StratCondition goal; goal.set = F4;
        StratPlan p = planner.PlanGoap(0, goal, 0, 6, 96);
        ok = ok && p.found && p.count == 4 && p.actionId[0] == 10 && p.actionId[1] == 12 && p.actionId[2] == 13 && p.actionId[3] == 14;         // the cheapest way (key route, cost 4)
        p = planner.PlanGoap(0, goal, 1u << 0, 6, 96);
        ok = ok && p.found && p.count == 3 && p.actionId[0] == 11;                                                                                // key banned: the lock pick route
        StratCondition impossible; impossible.set = StratFlag::GameBase << 9;
        ok = ok && !planner.PlanGoap(0, impossible, 0, 6, 96).found;
        p = planner.PlanGoap(0, goal, 0, 6, 3); ok = ok && !p.found && p.budgetHit;                                                              // a tiny node budget is respected
        ok = ok && !planner.PlanGoap(0, goal, 0, 2, 96).found;                                                                                    // and so is the depth limit
        StratMethod meth[3];
        meth[0].compound = 1; meth[0].sub[0] = 10; meth[0].sub[1] = 12; meth[0].subCount = 2; meth[0].preference = 1.0f;                          // OpenDoor: key route ...
        meth[1].compound = 1; meth[1].sub[0] = 11; meth[1].subCount = 1; meth[1].preference = 0.5f;                                               // ... or pick the lock
        meth[2].compound = 2; meth[2].sub[0] = -1; meth[2].sub[1] = 13; meth[2].sub[2] = 14; meth[2].subCount = 3;                                // Rob: OpenDoor, enter, loot
        ok = ok && planner.SetMethods(meth, 3);
        p = planner.Decompose(2, 0, 0, 4); ok = ok && p.found && p.count == 4 && p.actionId[0] == 10;
        p = planner.Decompose(2, 0, 1u << 0, 4); ok = ok && p.found && p.count == 3 && p.actionId[0] == 11;                                      // first method fails, the alternative is taken
        ok = ok && !planner.Decompose(2, 0, 0, 1).found;
        {   // a running objective replans after its task keeps failing
            AIStrategyManager m(StratGame::Generic); m.SetLogging(log); m.SetPlanner(&planner);
            StratInstruction ins = makeIns(StratPriority::High, 1, 0.8f, 0.5f);
            const StratVerdict v = m.SubmitGoal(ins, goal);
            ok = ok && v.ack != StratAck::Rejected;
            StratContext c; run(m, c, 1.0f);
            StratTaskState st; StratEnd e; int step = 0; float pr = 0;
            for (int attempt = 0; attempt < 4; ++attempt) { m.ReportTaskResult(v.id, false); run(m, c, 2.5f); }    // the retry limit is passed: the objective looks for another way
            ok = ok && m.GetObjectiveInfo(v.id, st, e, step, pr) && st != StratTaskState::Failed && step == 0;
            ok = ok && m.GetStats().replans == 1;
            for (int k = 0; k < 3; ++k) { m.ReportTaskResult(v.id, true); run(m, c, 0.3f); }                       // the three tasks of the lock pick route
            ok = ok && m.GetObjectiveInfo(v.id, st, e, step, pr) && st == StratTaskState::Completed;
        }
        r.passed = ok; AIStrategyManager m; finish(r, m); ++done;
    }
    // 30. Behaviour trees: node semantics and monitoring of the running objective.
    if (done < capacity) {
        AIStrategyScenarioResult& r = results[done]; r = AIStrategyScenarioResult(); r.name = L"Behaviour tree";
        const uint32_t kBtOk = StratFlag::GameBase << 4;
        auto leaf = [](void* user, int actionId, const StratContext&, const StratDecision&) -> StratBtStatus { ++*static_cast<int*>(user); return actionId == 1 ? StratBtStatus::Succeeded : StratBtStatus::Failure; };
        // Selector( Sequence( Condition(kBtOk), Action 1 ), Action 2 ): with kBtOk set the sequence succeeds, without it the fallback action fails
        StratBtNode cond; cond.type = StratBtType::Condition; cond.cond.set = kBtOk;
        StratBtNode act1; act1.type = StratBtType::Action; act1.actionId = 1;
        StratBtNode act2; act2.type = StratBtType::Action; act2.actionId = 2;
        StratBehaviourTree t2;
        StratBtNode r2; r2.type = StratBtType::Selector; r2.childCount = 2; r2.child[0] = 1; r2.child[1] = 4; t2.AddNode(r2);
        StratBtNode s2; s2.type = StratBtType::Sequence; s2.childCount = 2; s2.child[0] = 2; s2.child[1] = 3; t2.AddNode(s2);
        t2.AddNode(cond); t2.AddNode(act1); t2.AddNode(act2);
        StratContext c; StratDecision d; int calls = 0;
        c.flags = kBtOk;
        bool ok = t2.Tick(c, d, leaf, &calls) == StratBtStatus::Succeeded && calls == 1;               // sequence ran: condition true, action 1 succeeded, fallback never ran
        c.flags = 0; calls = 0;
        ok = ok && t2.Tick(c, d, leaf, &calls) == StratBtStatus::Failure && calls == 1;              // condition false: the selector falls back to action 2, which fails
        StratBehaviourTree inv; StratBtNode iv; iv.type = StratBtType::Inverter; iv.childCount = 1; iv.child[0] = 1; inv.AddNode(iv); inv.AddNode(cond);
        ok = ok && inv.Tick(c, d, leaf, &calls) == StratBtStatus::Succeeded && StratBehaviourTree().Tick(c, d, leaf, &calls) == StratBtStatus::Succeeded;       // inverted failure; empty tree
        {   // monitoring: while the condition holds nothing happens; when it fails the running objective goes through the normal recovery
            StratBehaviourTree mon; StratBtNode mc; mc.type = StratBtType::Condition; mc.cond.set = kBtOk; mon.AddNode(mc);
            AIStrategyManager m(StratGame::Generic); m.SetLogging(log); m.SetBehaviourTree(&mon, leaf, &calls);
            StratInstruction a = makeIns(StratPriority::Medium, 1, 0.7f, 0.4f); StratTaskSpec sa = makeStep(1, 60);
            const uint32_t aId = m.SubmitInstruction(a, &sa, 1).id;
            StratContext ok1; ok1.flags = kBtOk;
            StratDecision dd = run(m, ok1, 2.0f);
            ok = ok && dd.objectiveId == aId && dd.failure == StratFailure::None;
            StratContext bad; bad.flags = 0;
            bool saw = false; for (int i = 0; i < 20; ++i) { dd = m.Update(bad, 0.1f); if (dd.failure == StratFailure::RepeatedAction) saw = true; }
            ok = ok && saw;
        }
        r.passed = ok; AIStrategyManager m; finish(r, m); ++done;
    }
    // 31. Optimisation: level of detail, shared evaluation budget, adaptive worker, memory accounting, debug report.
    if (done < capacity) {
        AIStrategyScenarioResult& r = results[done]; r = AIStrategyScenarioResult(); r.name = L"Optimisation (LOD, budget, worker)";
        bool ok = true;
        auto evaluations = [&](StratLod lod) {
            AIStrategyManager m(StratGame::Generic); m.SetLogging(false); m.SetLod(lod);
            StratInstruction a = makeIns(StratPriority::Medium, 1, 0.5f, 0.3f); StratTaskSpec sa = makeStep(1, 20); m.SubmitInstruction(a, &sa, 1);
            StratContext c; for (int i = 0; i < 200; ++i) m.Update(c, 0.05f);
            return m.GetStats().evaluations;
        };
        const uint32_t fullEvals = evaluations(StratLod::Full), dormantEvals = evaluations(StratLod::Dormant);
        ok = ok && dormantEvals * 3 < fullEvals && StratLodForDistance(10.0f) == StratLod::Full && StratLodForDistance(1000.0f) == StratLod::Dormant;
        {   // a budget with nothing left defers scheduled evaluations but never an event
            StratEvalBudget b; AIStrategyManager m(StratGame::Generic); m.SetLogging(false); m.SetBudget(&b);
            StratInstruction a = makeIns(StratPriority::Medium, 1, 0.5f, 0.3f); StratTaskSpec sa = makeStep(1, 20); m.SubmitInstruction(a, &sa, 1);
            StratContext c; b.BeginFrame(0.0f); m.Update(c, 0.1f);                                   // the first evaluation is an event
            const uint32_t first = m.GetStats().evaluations;
            for (int i = 0; i < 30; ++i) { b.BeginFrame(0.0f); m.Update(c, 0.1f); }
            ok = ok && first == 1 && m.GetStats().evaluations == 1 && m.GetStats().deferred > 0;
            c.flags = StratFlag::InPursuit; b.BeginFrame(0.0f); m.Update(c, 0.1f);                   // an event evaluates in spite of the empty budget
            ok = ok && m.GetStats().evaluations == 2;
        }
        {   StratEvalBudget b; b.BeginFrame(20.0f); ok = ok && b.TryAcquire(10.0f, false) && !b.TryAcquire(10.0f, false) && b.TryAcquire(10.0f, true) && b.Denied() == 1; }
        {   // the worker: inline (deterministic) and threaded with coalescing
            AIStrategyManager m(StratGame::Generic); m.SetLogging(false);
            StratInstruction a = makeIns(StratPriority::Medium, 1, 0.5f, 0.3f); StratTaskSpec sa = makeStep(1, 20); m.SubmitInstruction(a, &sa, 1);
            AIStrategyWorker inlineWorker(true); inlineWorker.Submit(&m, StratContext(), 0.1f);
            ok = ok && inlineWorker.Processed() == 1 && m.GetStats().evaluations >= 1;
            AIStrategyWorker worker; worker.Start();
            for (int i = 0; i < 5; ++i) worker.Submit(&m, StratContext(), 0.05f);
            worker.Flush();
            ok = ok && worker.Processed() + worker.Coalesced() == 5 && worker.Dropped() == 0;
            worker.Stop();
            ok = ok && m.MemoryBytes() > 0 && m.DebugReport().find(L"[MasterAI][Debug]") != std::wstring::npos && m.DebugReport().find(L"Memory:") != std::wstring::npos;
        }
        r.passed = ok; AIStrategyManager m; finish(r, m); ++done;
    }
    // 32. Observations, target selection policies, configuration as JSON, and the external instruction validator.
    if (done < capacity) {
        AIStrategyScenarioResult& r = results[done]; r = AIStrategyScenarioResult(); r.name = L"Observations, policies, config, external validation";
        bool ok = true;
        {   AIStrategyManager m(StratGame::Generic); m.SetLogging(false);
            StratObservation o; o.id = 5; o.cls = StratEntityClass::Neutral; o.x = 3.0f; o.z = 4.0f; o.confidence = 0.8f; o.visible = false; o.events = 4u;
            m.Observe(o); m.Remember(StratMemoryKind::Sound, 1, 0, 0, 0, 0, 1.0f, 1.0f); m.Remember(StratMemoryKind::Hazard, 2, 9.0f, 0, 9.0f, 0, 1.0f, 1.0f);
            StratMemoryEntry got[2];
            ok = ok && m.RecallMemory(StratMemoryKind::Observation, got, 2) == 1 && !got[0].visible && got[0].events == 4u && got[0].classification == static_cast<uint8_t>(StratEntityClass::Neutral);
            ok = ok && m.MemoryCount(StratMemoryKind::Sound) == 1 && m.MemoryCount(StratMemoryKind::Hazard) == 1; }
        {   // target policies: the same two hostiles, a different choice
            StratThreatEntity weak, strong, mission, adjacent;
            weak.id = 1; weak.difficulty = 0.1f; weak.distance = 0.5f; strong.id = 2; strong.difficulty = 0.9f; strong.distance = 0.5f;
            mission.id = 3; mission.difficulty = 0.1f; mission.distance = 0.5f; mission.missionImportance = 1.0f; adjacent.id = 4; adjacent.difficulty = 0.1f; adjacent.distance = 0.05f;
            auto pick = [&](uint8_t policy, const StratThreatEntity* list, int n) { StratThreatConfig tc = StratThreatConfig(); tc.targetPolicy = policy; StratThreatAssessment ta; return ta.Assess(list, n, StratThreatAgent(), StratPersonality(), tc, 0.0f).targetId; };
            const StratThreatEntity two[2] = { weak, strong };
            ok = ok && pick(0, two, 2) == 2 && pick(1, two, 2) == 1 && pick(2, two, 2) == 2;                  // balanced: the more dangerous; weakest first; strongest first
            const StratThreatEntity m2[2] = { strong, mission }; ok = ok && pick(4, m2, 2) == 3;               // mission first
            const StratThreatEntity n2[2] = { strong, adjacent }; ok = ok && pick(3, n2, 2) == 4;                  // closest first
        }
        {   // configuration round trip (values are clamped on the way in)
            AIStrategyManager a(StratGame::Generic), b(StratGame::Generic); a.SetLogging(false); b.SetLogging(false);
            StratConfig c = a.GetConfig(); c.hysteresis = 0.123f; c.planDepth = 4; c.threat.switchMargin = 0.31f; c.threat.targetPolicy = 2; a.Configure(c);
            const std::string text = a.ExportConfigJson();
            ok = ok && b.ImportConfigJson(text) && std::fabs(b.GetConfig().hysteresis - 0.123f) < 0.001f && b.GetConfig().planDepth == 4 && std::fabs(b.GetConfig().threat.switchMargin - 0.31f) < 0.001f && b.GetConfig().threat.targetPolicy == 2;
            ok = ok && !b.ImportConfigJson("{\"schema\":\"other\"}") && !b.ImportConfigJson("not json");
            std::string wild = text; const size_t at = wild.find("\"hysteresis\": 0.123");
            if (at != std::string::npos) { wild.replace(at, 19, "\"hysteresis\": 99.0"); ok = ok && b.ImportConfigJson(wild) && b.GetConfig().hysteresis <= 1.0f; } else ok = false;
        }
        {   // external instructions: strict schema, registry, priority cap, forced low-authority source
            StratActionRegistry reg; reg.objectiveKinds = 1u << 3; reg.taskKinds = 1u << 2; reg.maxPriority = StratPriority::High; reg.maxSteps = 4;
            StratInstruction out; StratTaskSpec steps[kStratMaxSteps]; int n = 0;
            const std::string good = "{\"schema\":\"cpge-sials-instruction/1\",\"kind\":3,\"priority\":\"High\",\"importance\":0.8,\"steps\":[{\"kind\":2,\"estTime\":30}]}";
            ok = ok && AIStrategyManager::ValidateExternalInstruction(good, reg, out, steps, kStratMaxSteps, n) == StratExtResult::Ok && n == 1 && out.source == StratSource::Dialogue && out.priority == StratPriority::High;
            auto check = [&](const std::string& text, StratExtResult want) { int k = 0; return AIStrategyManager::ValidateExternalInstruction(text, reg, out, steps, kStratMaxSteps, k) == want; };
            ok = ok && check("{\"schema\":\"cpge-sials-instruction/1\",\"kind\":3,\"priority\":\"Critical\",\"steps\":[{\"kind\":2}]}", StratExtResult::NotPermitted);       // cannot claim top priority
            ok = ok && check("{\"schema\":\"cpge-sials-instruction/1\",\"kind\":4,\"steps\":[{\"kind\":2}]}", StratExtResult::NotPermitted);                                   // objective kind not in the registry
            ok = ok && check("{\"schema\":\"cpge-sials-instruction/1\",\"kind\":3,\"steps\":[{\"kind\":7}]}", StratExtResult::NotPermitted);                                   // task kind not in the registry
            ok = ok && check("{\"schema\":\"cpge-sials-instruction/1\",\"kind\":3,\"evil\":1,\"steps\":[{\"kind\":2}]}", StratExtResult::SchemaError);                        // unknown key
            ok = ok && check("{\"schema\":\"cpge-sials-instruction/1\",\"kind\":3,\"importance\":5,\"steps\":[{\"kind\":2}]}", StratExtResult::RangeError);                   // out of range
            ok = ok && check("{\"schema\":\"cpge-sials-instruction/1\",\"kind\":3,\"steps\":[{\"kind\":2},{\"kind\":2},{\"kind\":2},{\"kind\":2},{\"kind\":2}]}", StratExtResult::RangeError);
            ok = ok && check("{\"schema\":\"wrong\",\"kind\":3,\"steps\":[{\"kind\":2}]}", StratExtResult::SchemaError) && check("{ nope", StratExtResult::ParseError);
            AIStrategyManager m(StratGame::Generic); m.SetLogging(false);
            StratVerdict v; const StratExtResult sr = m.SubmitExternalInstruction(good, reg, &v);
#if defined(DEFINE_EXT_CMD_SEQUENCE)
            StratAuditRecord audit[2];
            ok = ok && sr == StratExtResult::Ok && v.ack != StratAck::Rejected && m.GetAudit(audit, 2) == 1 && audit[0].objectiveId == v.id;       // dispatched, and audited first
#else
            ok = ok && sr == StratExtResult::Disabled && v.ack == StratAck::Rejected;                                                           // external commands are off unless Includes.h enables them
#endif
        }
        r.passed = ok; AIStrategyManager m; finish(r, m); ++done;
    }
    // 33. Multithreaded stress: four threads hammer one manager, a team and a learning store at once. Pass = no crash, no deadlock, invariants hold.
    if (done < capacity) {
        AIStrategyScenarioResult& r = results[done]; r = AIStrategyScenarioResult(); r.name = L"Multithreaded stress";
        AIStrategyManager m(StratGame::Generic); m.SetLogging(false);
        AITeamCoordinator team; m.AttachTeam(&team, 1);
        StratScope sc; sc.game = StratGame::Generic; StratLearningStore store(sc); m.AttachLearning(&store);
        std::atomic<bool> stop(false); std::atomic<uint32_t> ops(0);
        auto hammer = [&](uint32_t seed) {
            uint32_t s = seed * 2654435761u + 1u;
            while (!stop.load()) {
                MyRandomizer::LcgStep(s);
                switch ((s >> 16) % 7) {
                case 0: { StratInstruction i; i.objectiveKind = static_cast<int>((s >> 8) % 12); i.priority = static_cast<StratPriority>((s >> 4) % 5); StratTaskSpec t; t.kind = 1; m.SubmitInstruction(i, &t, 1); break; }
                case 1: m.CancelInstruction((s >> 8) % 40); break;
                case 2: m.ReportEvent(StratEventKind::Collision); break;
                case 3: { StratThreatEntity e; e.id = static_cast<int>((s >> 8) % 8); e.hostility = 3; m.AssessThreats(&e, 1, false); break; }
                case 4: { StratPrediction p[8]; m.PredictAll(p, 8); break; }
                case 5: m.GetDecision(); m.Explain(); break;
                default: m.ReportTaskResult((s >> 8) % 40, (s & 1u) != 0u); break;
                }
                ops.fetch_add(1);
            }
        };
        std::thread a(hammer, 1u), b(hammer, 2u), c(hammer, 3u);
        std::thread updater([&]() { uint32_t k = 0; while (!stop.load()) { StratContext ctx; ctx.flags = (k++ % 30 < 5) ? StratFlag::InPursuit : 0u; ctx.threat = static_cast<float>(k % 7) * 0.1f; m.Update(ctx, 0.02f); ops.fetch_add(1); } });
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        stop.store(true);
        a.join(); b.join(); c.join(); updater.join();
        r.passed = ops.load() > 100 && m.GetDecision().liveObjectives <= kStratMaxObjectives;
        finish(r, m); ++done;
    }
    // 34. High population and learning effectiveness: a crowd at full detail against the same crowd with level of detail, and learning on against off.
    if (done < capacity) {
        AIStrategyScenarioResult& r = results[done]; r = AIStrategyScenarioResult(); r.name = L"Population performance and learning benchmark";
        AIStrategyBenchmarkResult br;
        r.passed = GamingAI::RunStrategyBenchmark(br, 64, 4.0f, log) && br.bytesPerAgent > 0;
        r.avgEvalMicros = br.avgUpdateMicros; ++done;
    }
    return done;
}

//==============================================================================
// SIALS Phase 2 - personality, threat assessment and failure analysis / recovery
//==============================================================================
namespace {
    // The 13 traits as an array of pointers so Clamp / Varied stay one loop.
    void StratTraits(StratPersonality& p, float* (&out)[13]) {
        out[0] = &p.aggression; out[1] = &p.caution; out[2] = &p.confidence; out[3] = &p.patience; out[4] = &p.riskTolerance; out[5] = &p.loyalty; out[6] = &p.persistence;
        out[7] = &p.curiosity; out[8] = &p.discipline; out[9] = &p.selfPreservation; out[10] = &p.resourceConservation; out[11] = &p.adaptability; out[12] = &p.cooperation;
    }
    inline int StratFailureIndex(StratFailure f) { return static_cast<int>(f) - 1; }      // 0..kStratFailureKinds-1 (None is never indexed)
}

void StratPersonality::Clamp() {
    float* t[13]; StratTraits(*this, t);
    for (float* v : t) { if (!std::isfinite(*v)) *v = 0.5f; *v = (std::min)((std::max)(*v, 0.05f), 0.95f); }
}

StratPersonality StratPersonality::Preset(StratArchetype a) {
    StratPersonality p;
    // Order: aggression, caution, confidence, patience, riskTolerance, loyalty, persistence, curiosity, discipline, selfPreservation, resourceConservation, adaptability, cooperation
    auto set = [&p](float ag, float ca, float co, float pa, float ri, float lo, float pe, float cu, float di, float sp, float rc, float ad, float cp) {
        p.aggression = ag; p.caution = ca; p.confidence = co; p.patience = pa; p.riskTolerance = ri; p.loyalty = lo; p.persistence = pe;
        p.curiosity = cu; p.discipline = di; p.selfPreservation = sp; p.resourceConservation = rc; p.adaptability = ad; p.cooperation = cp;
    };
    switch (a) {
    case StratArchetype::Reckless:       set(0.90f, 0.15f, 0.80f, 0.25f, 0.90f, 0.40f, 0.60f, 0.60f, 0.25f, 0.25f, 0.30f, 0.40f, 0.35f); break;
    case StratArchetype::Cautious:       set(0.25f, 0.90f, 0.40f, 0.70f, 0.25f, 0.50f, 0.50f, 0.30f, 0.60f, 0.85f, 0.70f, 0.50f, 0.60f); break;
    case StratArchetype::Opportunistic:  set(0.55f, 0.40f, 0.60f, 0.35f, 0.65f, 0.25f, 0.40f, 0.80f, 0.35f, 0.50f, 0.45f, 0.70f, 0.30f); break;
    case StratArchetype::Disciplined:    set(0.50f, 0.60f, 0.65f, 0.75f, 0.40f, 0.85f, 0.80f, 0.30f, 0.90f, 0.55f, 0.70f, 0.50f, 0.80f); break;
    case StratArchetype::Defensive:      set(0.30f, 0.75f, 0.50f, 0.70f, 0.30f, 0.70f, 0.65f, 0.30f, 0.70f, 0.70f, 0.65f, 0.50f, 0.70f); break;
    case StratArchetype::Aggressive:     set(0.85f, 0.30f, 0.70f, 0.40f, 0.70f, 0.60f, 0.70f, 0.40f, 0.50f, 0.35f, 0.40f, 0.50f, 0.50f); break;
    case StratArchetype::Inexperienced:  set(0.50f, 0.40f, 0.30f, 0.40f, 0.50f, 0.50f, 0.35f, 0.60f, 0.30f, 0.50f, 0.35f, 0.35f, 0.50f); break;
    case StratArchetype::Adaptive:       set(0.50f, 0.50f, 0.60f, 0.60f, 0.50f, 0.50f, 0.50f, 0.70f, 0.60f, 0.50f, 0.50f, 0.90f, 0.60f); break;
    default: break;                      // Balanced: every trait 0.5
    }
    p.Clamp();
    return p;
}

StratPersonality StratPersonality::Varied(StratArchetype a, uint32_t seed, float amount) {
    StratPersonality p = Preset(a);
    amount = (std::min)((std::max)(std::isfinite(amount) ? amount : 0.0f, 0.0f), 0.2f);
    float* t[13]; StratTraits(p, t);
    uint32_t s = seed * 2654435761u + 12345u;                 // small LCG: deterministic, no <random> cost
    for (float* v : t) {
        MyRandomizer::LcgStep(s);
        const float r = static_cast<float>((s >> 8) & 0xFFFFu) / 65535.0f * 2.0f - 1.0f;   // -1..1
        *v += r * amount;
    }
    p.Clamp();
    return p;
}

void AIStrategyManager::SetPersonality(const StratPersonality& in) {
    StratPersonality p = in; p.Clamp();
    StratMods m;
    // Each modifier is bounded so personality shifts preferences without ever producing irrational scoring.
    m.riskShift = (std::min)((std::max)((p.riskTolerance - 0.5f) * 0.5f + (p.aggression - 0.5f) * 0.2f - (p.caution - 0.5f) * 0.3f, -0.35f), 0.35f);
    m.survivalMul = 0.7f + 0.6f * p.selfPreservation;
    m.costMul = 0.7f + 0.6f * p.resourceConservation;
    m.rewardMul = 0.7f + 0.6f * (0.5f * p.curiosity + 0.5f * (1.0f - p.loyalty));
    m.commitMul = 0.7f + 0.3f * p.persistence + 0.2f * p.discipline + 0.1f * p.patience;
    m.retryBonus = static_cast<int>(std::lround((p.persistence - 0.5f) * 2.0f));
    std::lock_guard<std::mutex> lock(m_mutex);
    m_personality = p; m_mod = m;
    m_replan.store(true);
}

StratPersonality AIStrategyManager::GetPersonality() const { std::lock_guard<std::mutex> lock(m_mutex); return m_personality; }

//------------------------------------------------------------------------------
// Threat assessment
//------------------------------------------------------------------------------
void StratThreatAssessment::Reset() {
    for (int i = 0; i < kStratMaxThreats; ++i) m_records[i] = StratThreatRecord();
    m_count = 0; m_target = -1; m_lastLevel = 0; m_targetSince = -1000.0f; m_responseSince = -1000.0f; m_response = StratResponse::Monitor;
}

// Abstract 0..1 threat score from game-defined attributes, scaled by observation confidence. Friendly and neutral
// entities are protected and always score 0. Distance is only a small factor: the nearest enemy is not automatically the target.
float StratThreatAssessment::ScoreEntity(const StratThreatEntity& e, const StratThreatConfig& c) {
    if (e.cls != StratEntityClass::Hostile) return 0.0f;
    const float total = c.wHostility + c.wEngaged + c.wDifficulty + c.wDamage + c.wElite + c.wMission + c.wVulnerability + c.wProximity;
    if (total <= 0.0001f) return 0.0f;
    const float sum = c.wHostility * (static_cast<float>((std::min)(static_cast<int>(e.hostility), 4)) / 4.0f)
        + c.wEngaged * (e.engaged ? 1.0f : 0.0f) + c.wDifficulty * StratClamp01(StratSane(e.difficulty, 0.3f)) + c.wDamage * StratClamp01(StratSane(e.recentDamage, 0.0f))
        + c.wElite * (e.elite ? 1.0f : 0.0f) + c.wMission * StratClamp01(StratSane(e.missionImportance, 0.0f)) + c.wVulnerability * StratClamp01(StratSane(e.vulnerability, 0.5f))
        + c.wProximity * (1.0f - StratClamp01(StratSane(e.distance, 0.5f)));
    return StratClamp01(sum / total * StratClamp01(StratSane(e.confidence, 1.0f)));
}

StratThreatReport StratThreatAssessment::Assess(const StratThreatEntity* entities, int count, const StratThreatAgent& agent, const StratPersonality& p, const StratThreatConfig& cfg, float now) {
    StratThreatReport r; r.valid = true;
    const int n = (entities && count > 0) ? (std::min)(count, kStratMaxThreats) : 0;
    m_count = n;
    float survive = 1.0f; int maxLevel = 0, bestIdx = -1, curIdx = -1;
    float bestScore = -1.0f; float sel[kStratMaxThreats] = {};                                // sel: the score used to CHOOSE a target (the configured policy), rec.score stays the threat
    const float health = StratClamp01(StratSane(agent.health, 1.0f)), resources = StratClamp01(StratSane(agent.resources, 1.0f));

    // ---- per entity: score, level, eligibility ----
    for (int i = 0; i < n; ++i) {
        const StratThreatEntity& e = entities[i];
        StratThreatRecord& rec = m_records[i];
        rec = StratThreatRecord(); rec.id = e.id;
        rec.score = ScoreEntity(e, cfg);
        const bool hostile = e.cls == StratEntityClass::Hostile;
        const bool certain = StratSane(e.confidence, 1.0f) >= cfg.confidenceMin;
        rec.eligible = hostile && e.eligible && certain && e.hostility >= 1;
        int level = 0;
        if (hostile) {
            const int byHostility = (std::min)(static_cast<int>(e.hostility), 4);
            const int byScore = rec.score >= cfg.levelCut[3] ? 4 : rec.score >= cfg.levelCut[2] ? 3 : rec.score >= cfg.levelCut[1] ? 2 : rec.score >= cfg.levelCut[0] ? 1 : 0;
            level = (std::max)(byHostility, byScore);
            if (e.elite && e.engaged) level = (std::max)(level, 4);          // an engaged boss / elite is always a critical combat threat
            if (!certain) level = (std::min)(level, 2);                      // an uncertain sighting never raises more than suspicion
        }
        rec.level = level;
        if (level > 0) {
            ++r.hostileCount; survive *= 1.0f - 0.8f * rec.score; r.anyEngaged = r.anyEngaged || e.engaged;
            maxLevel = (std::max)(maxLevel, level);
        }
        // Target selection policy (configurable): balanced = highest threat; the others add a bounded preference.
        sel[i] = rec.score;
        switch (cfg.targetPolicy) {
        case 1: sel[i] += (1.0f - StratClamp01(StratSane(e.difficulty, 0.3f))) * 0.30f; break;              // weakest first
        case 2: sel[i] += StratClamp01(StratSane(e.difficulty, 0.3f)) * 0.30f; break;                        // strongest first
        case 3: sel[i] += (1.0f - StratClamp01(StratSane(e.distance, 0.5f))) * 0.30f; break;                 // closest first
        case 4: sel[i] += StratClamp01(StratSane(e.missionImportance, 0.0f)) * 0.50f; break;                 // mission first
        default: break;
        }
        if (rec.eligible) {
            if (sel[i] > bestScore) { bestScore = sel[i]; bestIdx = i; }
            if (e.id == m_target) curIdx = i;
        }
    }
    r.overallThreat = StratClamp01(1.0f - survive);

    // Level 5: low health with an active threat, or a crowd of critical threats against a weakened agent.
    const bool emergency = (health < cfg.emergencyHealth && maxLevel >= 3) || (r.hostileCount >= 3 && maxLevel >= 4 && health < 0.5f);
    r.overallLevel = emergency ? 5 : maxLevel;

    // ---- committed target: keep it unless it became invalid, or a clearly better one has waited out the hold time ----
    int target = -1;
    if (curIdx >= 0) {
        target = m_target;
        if (bestIdx >= 0 && bestIdx != curIdx && now - m_targetSince >= cfg.targetMinHold && sel[bestIdx] - sel[curIdx] >= cfg.switchMargin)
            target = entities[bestIdx].id;
    } else if (bestIdx >= 0) {
        target = entities[bestIdx].id;                     // no valid current target: take the best one immediately
    }
    const bool hadPrevious = m_target != -1;
    const bool changed = target != m_target;
    if (changed) m_targetSince = now;
    m_target = target;
    r.targetId = target; r.targetChanged = changed && target != -1;
    int tIdx = -1;
    for (int i = 0; i < n; ++i) { m_records[i].isTarget = (m_records[i].id == target && target != -1 && m_records[i].eligible); if (m_records[i].isTarget) tIdx = i; }
    if (tIdx >= 0) { r.targetScore = m_records[tIdx].score; r.targetLevel = m_records[tIdx].level; }

    // ---- response: combat is judged against health, resources, personality and the objective, never just "an enemy exists" ----
    const float power = 0.5f * health + 0.3f * resources + 0.2f;
    const float willing = StratClamp01(0.30f * p.aggression + 0.25f * p.confidence + 0.20f * p.riskTolerance + 0.25f * (1.0f - p.caution));
    const bool tEngaged = tIdx >= 0 && entities[tIdx].engaged;
    const float danger = 0.5f * r.targetScore + 0.5f * r.overallThreat;
    const float advantage = power * (0.6f + 0.8f * willing) - danger;
    const bool justified = advantage >= cfg.engageThreshold && resources >= 0.1f;
    // Finishing a mission objective matters more than starting a fight nobody forced: do not engage a calm target below critical level.
    const bool unnecessary = tIdx >= 0 && !tEngaged && agent.objectiveImportance > 0.6f && r.overallLevel < 4;
    const int level = r.overallLevel;
    StratResponse resp = StratResponse::Monitor;
    if (level <= 1) resp = StratResponse::Monitor;
    else if (level == 2) resp = r.anyEngaged ? StratResponse::Defend : StratResponse::Monitor;
    else if (level == 5) { resp = StratResponse::Retreat; r.suspendObjective = true; }
    else if (target != -1 && justified && !unnecessary) resp = StratResponse::Engage;
    else if (level == 4) {
        if (agent.alliesNearby && p.cooperation >= 0.4f) resp = StratResponse::RequestAssistance;
        else if (m_response == StratResponse::Engage && p.caution < 0.5f) resp = StratResponse::Disengage;
        else if (p.caution >= 0.5f) { resp = StratResponse::Retreat; r.suspendObjective = true; }
        else resp = StratResponse::Relocate;
    } else {
        if (agent.objectiveInterruptible && agent.objectiveImportance < 0.4f && !justified) { resp = StratResponse::SuspendObjective; r.suspendObjective = true; }
        else resp = StratResponse::Defend;
    }
    // Response commitment: do not flip every frame unless the situation escalates.
    const bool escalating = level > m_lastLevel || level == 5;
    if (resp != m_response && now - m_responseSince < cfg.responseHold && !escalating) resp = m_response;
    else if (resp != m_response) { m_response = resp; m_responseSince = now; }
    m_lastLevel = level;
    r.suspendObjective = r.suspendObjective && (resp == StratResponse::Retreat || resp == StratResponse::SuspendObjective);
    r.response = (resp == StratResponse::Engage && r.targetChanged && hadPrevious) ? StratResponse::ChangeTarget : resp;   // presentation only
    return r;
}

int StratThreatAssessment::GetRecords(StratThreatRecord* out, int capacity) const {
    if (!out || capacity <= 0) return 0;
    const int n = (std::min)(m_count, capacity);
    for (int i = 0; i < n; ++i) out[i] = m_records[i];
    return n;
}

// Assess the entities the agent currently knows about. Health / resources / objective facts come from the manager's
// own state, so the game only supplies what it perceives. A rising threat level is an event: the strategy is re-evaluated at once.
StratThreatReport AIStrategyManager::AssessThreats(const StratThreatEntity* entities, int count, bool alliesNearby) {
    std::lock_guard<std::mutex> lock(m_mutex);
    // Level of detail: a distant agent reuses its last assessment for a while (a stale report simply stops feeding the strategy, as before).
    if (static_cast<int>(m_lod) >= static_cast<int>(StratLod::Minimal) && m_threatReport.valid && (m_time - m_threatTime) < 0.5f * StratLodGate::Scale(m_lod)) return m_threatReport;
    StratThreatAgent agent;
    agent.health = m_ctx.health; agent.resources = m_ctx.resources; agent.alliesNearby = alliesNearby;
    if (m_active >= 0 && !IsTerminal(m_obj[m_active].state)) { agent.objectiveImportance = m_obj[m_active].ins.importance; agent.objectiveInterruptible = m_obj[m_active].ins.interruptible; }
    // With a team, what this agent sees is shared, and what the others have seen (not already in the list) joins the assessment
    // as a suspicious, less trusted sighting. Everything else works on the merged list exactly as before.
    StratThreatEntity merged[kStratMaxThreats]; const StratThreatEntity* list = entities; int listN = (entities && count > 0) ? (std::min)(count, kStratMaxThreats) : 0;
    if (m_team) {
        int mergedN = 0;
        for (int i = 0; i < listN; ++i) {
            merged[mergedN++] = entities[i];
            if (entities[i].cls == StratEntityClass::Hostile && entities[i].hostility > 0)
                ShareToTeam(TeamMessageKind::Observation, entities[i].id, entities[i].x, entities[i].y, entities[i].z, StratThreatAssessment::ScoreEntity(entities[i], m_cfg.threat), entities[i].confidence);
        }
        TeamMessage obs[kTeamMaxObservations];
        const int on = m_team->KnownObservations(m_time, 0.15f, obs, kTeamMaxObservations);
        for (int i = 0; i < on && mergedN < kStratMaxThreats; ++i) {
            if (obs[i].source == m_memberId) continue;
            bool known = false; for (int k = 0; k < mergedN; ++k) if (merged[k].id == obs[i].id) { known = true; break; }
            if (known) continue;
            StratThreatEntity& e = merged[mergedN++]; e = StratThreatEntity();
            e.id = obs[i].id; e.cls = StratEntityClass::Hostile; e.hostility = 2; e.x = obs[i].x; e.y = obs[i].y; e.z = obs[i].z;
            e.confidence = StratClamp01(obs[i].confidence * m_cfg.teamTrust); e.distance = 0.5f; e.difficulty = StratClamp01(obs[i].value);
        }
        list = merged; listN = mergedN;
    }
    const StratThreatReport rep = m_threat.Assess(list, listN, agent, m_personality, m_cfg.threat, m_time);
    const bool wasValid = m_threatReport.valid && (m_time - m_threatTime) <= m_cfg.threat.staleTime;
    const int before = wasValid ? m_threatReport.overallLevel : 0;
    if (rep.overallLevel > before) { Log(L"Threat", L"Threat level increased to " + std::to_wstring(rep.overallLevel)); m_replan.store(true); }
    else if (rep.overallLevel < before) Log(L"Threat", L"Threat level decreased to " + std::to_wstring(rep.overallLevel));
    if (m_team && rep.response == StratResponse::RequestAssistance && m_threatReport.response != StratResponse::RequestAssistance)
        ShareToTeam(TeamMessageKind::Assistance, 0, m_ctx.x, 0, m_ctx.z, rep.overallThreat, 1.0f);                                // the team is asked for help once per request
    if (rep.response != m_threatReport.response || rep.targetId != m_threatReport.targetId) m_replan.store(true);
    m_threatReport = rep; m_threatTime = m_time;
    // Perceived hostiles, damage and target changes become short-term memories.
    const int seen = (entities && count > 0) ? (std::min)(count, kStratMaxThreats) : 0;
    for (int i = 0; i < seen; ++i) {
        const StratThreatEntity& e = entities[i];
        if (e.cls != StratEntityClass::Hostile || e.hostility == 0) continue;
        m_mem.Remember(StratMemoryKind::Encounter, e.id, e.x, e.y, e.z, StratThreatAssessment::ScoreEntity(e, m_cfg.threat), e.confidence, 1.0f, m_time);
        if (e.recentDamage > 0.3f) m_mem.Remember(StratMemoryKind::Damage, e.id, e.x, e.y, e.z, e.recentDamage, 1.0f, 1.0f, m_time);
    }
    if (rep.targetChanged) m_mem.Remember(StratMemoryKind::Target, rep.targetId, 0, 0, 0, rep.targetScore, 1.0f, 1.0f, m_time);
    return rep;
}

StratThreatReport AIStrategyManager::GetThreatReport() const { std::lock_guard<std::mutex> lock(m_mutex); return m_threatReport; }
int AIStrategyManager::GetThreatRecords(StratThreatRecord* out, int capacity) const { std::lock_guard<std::mutex> lock(m_mutex); return m_threat.GetRecords(out, capacity); }

//------------------------------------------------------------------------------
// Failure analysis and recovery
//------------------------------------------------------------------------------
const wchar_t* AIStrategyManager::FailureName(StratFailure f) {
    static const wchar_t* n[] = { L"none", L"no movement", L"repeated navigation", L"repeated collision", L"repeated action", L"objective timeout", L"invalid target", L"unavailable resources", L"conflicting instructions", L"unreachable", L"excessive interruption", L"state loop" };
    const int i = static_cast<int>(f); return (i >= 0 && i < 12) ? n[i] : L"?";
}
const wchar_t* AIStrategyManager::RecoveryName(StratRecovery r) {
    static const wchar_t* n[] = { L"none", L"repath", L"unstick", L"back off", L"alternative action", L"replan", L"choose new target", L"replenish", L"hold commitment", L"break loop" };
    const int i = static_cast<int>(r); return (i >= 0 && i < 10) ? n[i] : L"?";
}
const wchar_t* AIStrategyManager::ResponseName(StratResponse r) {
    static const wchar_t* n[] = { L"monitor", L"defend", L"engage", L"request assistance", L"change target", L"disengage", L"relocate", L"retreat", L"suspend objective" };
    const int i = static_cast<int>(r); return (i >= 0 && i < 9) ? n[i] : L"?";
}

// Make the failure monitor describe the active objective's current step; counters of another step / objective are dropped.
void AIStrategyManager::SyncMonitor() {
    if (m_active < 0) { if (m_fm.objectiveId != 0) m_fm = FailMon(); return; }
    const StratObjective& o = m_obj[m_active];
    if (m_fm.objectiveId != o.ins.id || m_fm.step != o.current) { m_fm = FailMon(); m_fm.objectiveId = o.ins.id; m_fm.step = o.current; }
}

// Game telemetry: navigation requests, collisions, action results, invalid targets and state changes of the active task.
void AIStrategyManager::ReportEvent(StratEventKind kind, int param) {
    std::lock_guard<std::mutex> lock(m_mutex);
    SyncMonitor();
    if (m_active < 0) return;                                 // nothing is executing, nothing to blame
    switch (kind) {
    case StratEventKind::NavigationRequest: m_fm.nav += 1.0f; break;
    case StratEventKind::Collision: m_fm.collide += 1.0f; break;
    case StratEventKind::ActionFailed: {
        int slot = -1;
        for (int i = 0; i < 3; ++i) if (m_fm.actCount[i] > 0.01f && m_fm.actKind[i] == param) { slot = i; break; }
        if (slot < 0) { slot = 0; for (int i = 0; i < 3; ++i) if (m_fm.actCount[i] < m_fm.actCount[slot]) slot = i; m_fm.actKind[slot] = param; m_fm.actCount[slot] = 0; }
        m_fm.actCount[slot] += 1.0f;
        break; }
    case StratEventKind::ActionSucceeded:
        for (int i = 0; i < 3; ++i) if (m_fm.actKind[i] == param) m_fm.actCount[i] = 0;
        m_fm.nav *= 0.5f;
        break;
    case StratEventKind::InvalidTarget: m_fm.invalidTarget = true; break;
    case StratEventKind::ResourceUnavailable: m_fm.noResource = true; break;
    case StratEventKind::Unreachable: m_fm.unreachable = true; break;
    case StratEventKind::StateTransition:
        if (m_fm.stateCount == 0 || m_fm.stateRing[m_fm.stateCount - 1] != param) {
            if (m_fm.stateCount < 6) m_fm.stateRing[m_fm.stateCount++] = param;
            else { for (int i = 1; i < 6; ++i) m_fm.stateRing[i - 1] = m_fm.stateRing[i]; m_fm.stateRing[5] = param; }
        }
        break;
    }
    m_replan.store(true);                                     // evidence arrived: check it on the next Update()
}

float AIStrategyManager::PenaltyFor(int objectiveKind, int taskKind) const {
    for (int i = 0; i < kStratPenalties; ++i) if (m_pen[i].value > 0.0f && m_pen[i].objectiveKind == objectiveKind && m_pen[i].taskKind == taskKind) return m_pen[i].value;
    return 0.0f;
}
float AIStrategyManager::GetStrategyPenalty(int objectiveKind, int taskKind) const { std::lock_guard<std::mutex> lock(m_mutex); return PenaltyFor(objectiveKind, taskKind); }

// Temporarily lower the preference for a strategy that just failed; it decays back so the AI may try it again later.
void AIStrategyManager::AddPenalty(int objectiveKind, int taskKind) {
    int slot = -1, weakest = 0;
    for (int i = 0; i < kStratPenalties; ++i) {
        if (m_pen[i].value > 0.0f && m_pen[i].objectiveKind == objectiveKind && m_pen[i].taskKind == taskKind) { slot = i; break; }
        if (m_pen[i].value < m_pen[weakest].value) weakest = i;
    }
    if (slot < 0) { slot = weakest; m_pen[slot].objectiveKind = objectiveKind; m_pen[slot].taskKind = taskKind; m_pen[slot].value = 0; }
    m_pen[slot].value = (std::min)(0.6f, m_pen[slot].value + m_cfg.penaltyAmount);
}

int AIStrategyManager::GetFailureHistory(StratFailureRecord* out, int capacity) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!out || capacity <= 0) return 0;
    const int n = (std::min)(m_failCount, capacity);
    for (int i = 0; i < n; ++i) out[i] = m_failHist[(m_failHead - 1 - i + kStratFailureHistory * 2) % kStratFailureHistory];   // newest first
    return n;
}

// Look for a failing strategy on the ACTIVE objective. Hard failures retry (with a penalty and a cooldown during which an
// alternative runs) until escalation; soft failures only produce a recovery hint. Runs at the start of every evaluation.
void AIStrategyManager::DetectFailures(const StratContext& ctx) {
    (void)ctx;
    SyncMonitor();
    if (m_active < 0) return;
    const StratObjective& o = m_obj[m_active];
    if (o.state != StratTaskState::Executing || !o.stepStarted) return;
    const StratTaskSpec& s = o.steps[o.current];
    StratFailure f = StratFailure::None;
    bool actionFailed = false;                                // the same action kind failed too often in the window
    for (int i = 0; i < 3; ++i) if (m_fm.actCount[i] >= static_cast<float>(m_cfg.actionFailLimit)) actionFailed = true;
    bool loop = false;
    if (m_fm.stateCount >= 6 && m_fm.stateRing[0] != m_fm.stateRing[1]) {              // A,B,A,B,A,B: three full cycles
        loop = true;
        for (int i = 2; i < 6; ++i) if (m_fm.stateRing[i] != m_fm.stateRing[i - 2]) loop = false;
    }
    if (m_fm.invalidTarget) f = StratFailure::InvalidTarget;
    else if (m_fm.unreachable) f = StratFailure::Unreachable;
    else if (m_fm.noResource) f = StratFailure::UnavailableResources;
    else if (m_fm.collide >= static_cast<float>(m_cfg.collisionLimit)) f = StratFailure::RepeatedCollision;
    else if (actionFailed) f = StratFailure::RepeatedAction;
    else if (m_fm.nav >= static_cast<float>(m_cfg.navRequestLimit)) f = StratFailure::RepeatedNavigation;
    else if (m_fm.still >= m_cfg.noMoveTime) f = StratFailure::NoMovement;
    else if (loop) f = StratFailure::StateLoop;
    else if (s.estTime > 0.0f && o.stepExecuted > (std::max)(s.estTime * m_cfg.timeoutFactor, 10.0f) && o.progress < 0.95f) f = StratFailure::ObjectiveTimeout;
    else if (o.interruptLeaky >= static_cast<float>(m_cfg.interruptLimit)) f = StratFailure::ExcessiveInterruption;
    else if (m_conflict >= static_cast<float>(m_cfg.conflictLimit)) f = StratFailure::ConflictingInstructions;
    if (f == StratFailure::None) return;
    if (m_time < m_catCooldown[StratFailureIndex(f)]) return;      // this category was just handled
    HandleFailure(m_active, f);
}

// The nine step recovery of the directive: classify, record the context, penalise the failed strategy, let the scoring pick an
// alternative, retry or escalate, and publish a recovery hint the adapter can execute with its existing stall solvers.
void AIStrategyManager::HandleFailure(int index, StratFailure f) {
    StratObjective& o = m_obj[index];
    const int fi = StratFailureIndex(f);
    if (o.failureCount[fi] < 250) ++o.failureCount[fi];
    StratRecovery rec = StratRecovery::Replan;
    bool soft = false, hard = false;
    switch (f) {
    case StratFailure::NoMovement: rec = StratRecovery::Unstick; break;
    case StratFailure::RepeatedNavigation: rec = StratRecovery::Repath; break;
    case StratFailure::RepeatedCollision: rec = StratRecovery::BackOff; break;
    case StratFailure::RepeatedAction: rec = StratRecovery::AlternativeAction; break;
    case StratFailure::ObjectiveTimeout: rec = StratRecovery::Replan; break;
    case StratFailure::InvalidTarget: rec = StratRecovery::ChooseNewTarget; hard = true; break;
    case StratFailure::Unreachable: rec = StratRecovery::ChooseNewTarget; hard = true; break;
    case StratFailure::UnavailableResources: rec = StratRecovery::Replenish; break;
    case StratFailure::StateLoop: rec = StratRecovery::BreakLoop; break;
    case StratFailure::ExcessiveInterruption: rec = StratRecovery::HoldCommitment; soft = true; break;
    case StratFailure::ConflictingInstructions: rec = StratRecovery::Replan; soft = true; break;
    default: break;
    }
    // A repeat of the same category on the same objective, or an unrecoverable one, escalates instead of retrying forever.
    const bool escalate = !soft && (hard || o.failureCount[fi] >= m_cfg.escalationLimit);

    StratFailureRecord& rc = m_failHist[m_failHead];
    rc = StratFailureRecord();
    rc.objectiveId = o.ins.id; rc.kind = f; rc.recovery = rec; rc.objectiveKind = o.ins.objectiveKind; rc.taskKind = o.steps[o.current].kind; rc.step = o.current;
    rc.flags = m_ctx.flags; rc.threat = m_ctx.threat; rc.health = m_ctx.health; rc.time = m_time; rc.escalated = escalate;
    m_failHead = (m_failHead + 1) % kStratFailureHistory; if (m_failCount < kStratFailureHistory) ++m_failCount;
    m_lastFailure = f; m_lastRecovery = rec; m_lastFailObj = o.ins.id; m_lastEscalated = escalate; m_failureUntil = m_time + m_cfg.recoveryHold;
    m_catCooldown[fi] = m_time + m_cfg.categoryCooldown;
    Log(L"Recovery", std::wstring(L"Failure detected on objective ") + std::to_wstring(o.ins.id) + L": " + FailureName(f) + L" -> " + RecoveryName(rec) + (escalate ? L" (escalated)" : L""));
    m_fm = FailMon();                                         // fresh evidence for the next attempt
    // Remember what failed (and where a route proved blocked); the objective's end judges whether the recovery worked.
    o.lastFailureKind = f; if (!soft) o.recoveryUsed = rec;
    m_mem.Remember(StratMemoryKind::FailedAction, o.ins.objectiveKind * 1000 + o.steps[o.current].kind, 0, 0, 0, static_cast<float>(fi), 1.0f, 1.0f, m_time);
    if (m_ctx.hasPosition && (f == StratFailure::Unreachable || f == StratFailure::RepeatedNavigation || f == StratFailure::NoMovement || f == StratFailure::RepeatedCollision)) {
        m_mem.Remember(StratMemoryKind::BlockedRoute, static_cast<int>(o.ins.id * 16u) + fi, m_ctx.x, 0, m_ctx.z, static_cast<float>(fi), 0.9f, 1.0f, m_time);
        ShareToTeam(TeamMessageKind::Navigation, static_cast<int>(o.ins.id & 63u), m_ctx.x, 0, m_ctx.z, static_cast<float>(fi), 0.9f);      // the team learns about the obstacle too
    }

    if (soft) {
        if (f == StratFailure::ExcessiveInterruption) { o.interruptLeaky = 0; m_commitBoostUntil = m_time + 10.0f; }   // commit harder for a while
        else m_conflict = 0;
        return;
    }
    AddPenalty(o.ins.objectiveKind, o.steps[o.current].kind);
    if (escalate) { if (!TryReplan(index)) EndObjective(index, StratTaskState::Failed, StratEnd::Unrecoverable); }       // a planned objective gets an alternative plan first
    else TaskFailed(index);                                   // cooldown + replanning: scoring now prefers alternatives
}

//==============================================================================
// SIALS Phase 3 - short-term memory, learning store, persistence and the manager's learning hooks
//==============================================================================

//------------------------------------------------------------------------------
// Short-term memory
//------------------------------------------------------------------------------
void StratShortTermMemory::Clear() { for (int i = 0; i < kStratMemoryCapacity; ++i) m_e[i] = StratMemoryEntry(); m_size = 0; }

// How long (seconds) each kind of memory stays relevant. Routes and instructions are worth keeping; raw sightings fade fast.
float StratShortTermMemory::Lifetime(StratMemoryKind k) {
    static const float t[static_cast<int>(StratMemoryKind::Count)] = { 8.0f, 60.0f, 12.0f, 45.0f, 90.0f, 15.0f, 30.0f, 120.0f, 40.0f, 5.0f, 60.0f };
    const int i = static_cast<int>(k);
    return (i >= 0 && i < static_cast<int>(StratMemoryKind::Count)) ? t[i] : 10.0f;
}

float StratShortTermMemory::Strength(const StratMemoryEntry& e, float now) {
    const float age = (std::max)(0.0f, now - e.time);
    return StratClamp01(e.confidence) * StratClamp01(e.relevance) * std::exp(-age / Lifetime(e.kind));
}

void StratShortTermMemory::Remember(StratMemoryKind kind, int id, float x, float y, float z, float value, float confidence, float relevance, float now) {
    if (static_cast<int>(kind) >= static_cast<int>(StratMemoryKind::Count) || !std::isfinite(x + y + z + value + now)) return;
    StratMemoryEntry e;
    e.kind = kind; e.id = id; e.x = x; e.y = y; e.z = z; e.value = value;
    e.confidence = StratClamp01(StratSane(confidence, 1.0f)); e.relevance = StratClamp01(StratSane(relevance, 1.0f)); e.time = now;
    for (int i = 0; i < m_size; ++i) if (m_e[i].kind == kind && m_e[i].id == id) { m_e[i] = e; return; }      // same thing seen again: refresh it
    if (m_size < kStratMemoryCapacity) { m_e[m_size++] = e; return; }
    int weakest = 0; float weakestStrength = Strength(m_e[0], now);
    for (int i = 1; i < m_size; ++i) { const float s = Strength(m_e[i], now); if (s < weakestStrength) { weakestStrength = s; weakest = i; } }
    if (Strength(e, now) >= weakestStrength) m_e[weakest] = e;           // a full memory only forgets something weaker than the newcomer
}

void StratShortTermMemory::Update(float now) {
    int keep = 0;
    for (int i = 0; i < m_size; ++i) if (Strength(m_e[i], now) >= 0.05f) m_e[keep++] = m_e[i];
    for (int i = keep; i < m_size; ++i) m_e[i] = StratMemoryEntry();
    m_size = keep;
}

int StratShortTermMemory::Count(StratMemoryKind kind) const {
    int n = 0; for (int i = 0; i < m_size; ++i) if (m_e[i].kind == kind) ++n;
    return n;
}

int StratShortTermMemory::Recall(StratMemoryKind kind, float now, StratMemoryEntry* out, int capacity) const {
    if (!out || capacity <= 0) return 0;
    capacity = (std::min)(capacity, kStratMemoryCapacity);
    int n = 0; float strengths[kStratMemoryCapacity];
    for (int i = 0; i < m_size; ++i) {
        if (m_e[i].kind != kind) continue;
        const float s = Strength(m_e[i], now);
        int p = n;                                           // insertion sort, strongest first
        while (p > 0 && strengths[p - 1] < s) { if (p < capacity) { strengths[p] = strengths[p - 1]; out[p] = out[p - 1]; } --p; }
        if (p < capacity) { strengths[p] = s; out[p] = m_e[i]; if (n < capacity) ++n; }
    }
    return n;
}

bool StratShortTermMemory::Find(StratMemoryKind kind, int id, StratMemoryEntry& out) const {
    for (int i = 0; i < m_size; ++i) if (m_e[i].kind == kind && m_e[i].id == id) { out = m_e[i]; return true; }
    return false;
}

bool StratShortTermMemory::IsBlocked(float x, float z, float radius, float now) const {
    for (int i = 0; i < m_size; ++i) {
        if (m_e[i].kind != StratMemoryKind::BlockedRoute || Strength(m_e[i], now) < 0.05f) continue;
        const float dx = m_e[i].x - x, dz = m_e[i].z - z;
        if (dx * dx + dz * dz <= radius * radius) return true;
    }
    return false;
}

bool StratShortTermMemory::WasVisited(float x, float z, float radius, float now) const {
    for (int i = 0; i < m_size; ++i) {
        if (m_e[i].kind != StratMemoryKind::Visited || Strength(m_e[i], now) < 0.05f) continue;
        const float dx = m_e[i].x - x, dz = m_e[i].z - z;
        if (dx * dx + dz * dz <= radius * radius) return true;
    }
    return false;
}

//------------------------------------------------------------------------------
// Learning store: Q-learning, statistics, experience history
//------------------------------------------------------------------------------
void StratLearningStore::Data::Clear() {
    for (int a = 0; a < kStratQActions; ++a) { kinds[a] = -1; actionVisits[a] = 0; stats[a] = StratActionStats(); }
    for (int s = 0; s < kStratQStates; ++s) for (int a = 0; a < kStratQActions; ++a) { q[s][a] = 0.0f; visits[s][a] = 0; }
    for (int i = 0; i < kStratRecoveryKinds; ++i) { recTries[i] = 0; recWins[i] = 0; }
    for (int i = 0; i < kStratExperienceHistory; ++i) hist[i] = StratExperience();
    histHead = 0; histCount = 0; updates = 0; completed = 0; failed = 0; cancelled = 0;
}

StratLearningStore::StratLearningStore(const StratScope& scope) : m_scope(scope), m_cfg(DefaultConfig(scope.game)) {}

StratLearningStore::~StratLearningStore() { if (m_saver.joinable()) m_saver.join(); }       // never destroy a store under a running save

// Per game reward emphasis. The learning rate and discount are shared; only what a game considers good or bad differs.
StratLearningConfig StratLearningStore::DefaultConfig(StratGame game) {
    StratLearningConfig c;
    switch (game) {
    case StratGame::StreetThug:  c.reward.survivalBonus = 0.20f; c.reward.incapacitated = -2.0f; c.reward.resourcePenalty = 0.10f; break;   // being busted / dropped is the worst outcome
    case StratGame::SoldierOn:   c.reward.survivalBonus = 0.20f; c.reward.incapacitated = -2.0f; c.reward.resourcePenalty = 0.25f; c.reward.stepComplete = 0.20f; break;   // ammunition matters
    default: break;
    }
    return c;
}

// Abstract state of a context: threat (4) x health (3) x resources (3) x combat / pursuit flags (4).
int StratLearningStore::StateIndex(const StratContext& c) {
    const int t = c.threat < 0.15f ? 0 : c.threat < 0.40f ? 1 : c.threat < 0.70f ? 2 : 3;
    const int h = c.health < 0.34f ? 0 : c.health < 0.67f ? 1 : 2;
    const int r = c.resources < 0.34f ? 0 : c.resources < 0.67f ? 1 : 2;
    const int f = ((c.flags & StratFlag::InCombat) ? 1 : 0) | ((c.flags & StratFlag::InPursuit) ? 2 : 0);
    return ((t * 3 + h) * 3 + r) * 4 + f;
}

const wchar_t* StratLearningStore::LoadResultName(StratLoadResult r) {
    static const wchar_t* n[] = { L"ok", L"file missing", L"parse error", L"bad magic", L"version mismatch", L"scope mismatch", L"checksum mismatch", L"invalid data" };
    const int i = static_cast<int>(r); return (i >= 0 && i < 8) ? n[i] : L"?";
}

void StratLearningStore::SetScope(const StratScope& scope) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_scope = scope; m_cfg = DefaultConfig(scope.game); m_d.Clear(); m_dirty.store(false);
}
StratScope StratLearningStore::GetScope() const { std::lock_guard<std::mutex> lock(m_mutex); return m_scope; }

void StratLearningStore::Configure(const StratLearningConfig& in) {
    StratLearningConfig c = in;
    auto lim = [](float v, float lo, float hi, float fallback) { return std::isfinite(v) ? (std::min)((std::max)(v, lo), hi) : fallback; };
    c.alpha = lim(c.alpha, 0.0f, 1.0f, 0.1f); c.gamma = lim(c.gamma, 0.0f, 0.99f, 0.9f); c.qLimit = lim(c.qLimit, 0.5f, 100.0f, 5.0f);
    c.influence = lim(c.influence, 0.0f, 10.0f, 1.0f); c.maxInfluence = lim(c.maxInfluence, 0.0f, 0.24f, 0.15f);      // always below one priority band (0.25)
    c.confidenceVisits = lim(c.confidenceVisits, 1.0f, 1000.0f, 5.0f); c.exploreBonus = lim(c.exploreBonus, 0.0f, 0.1f, 0.04f);
    StratRewardConfig& r = c.reward;
    r.objectiveComplete = lim(r.objectiveComplete, -5.0f, 5.0f, 1.0f); r.stepComplete = lim(r.stepComplete, -5.0f, 5.0f, 0.25f); r.stepFail = lim(r.stepFail, -5.0f, 5.0f, -0.4f);
    r.timeBonus = lim(r.timeBonus, 0.0f, 5.0f, 0.3f); r.resourcePenalty = lim(r.resourcePenalty, 0.0f, 5.0f, 0.2f); r.survivalBonus = lim(r.survivalBonus, 0.0f, 5.0f, 0.1f);
    r.failure = lim(r.failure, -5.0f, 5.0f, -0.8f); r.expired = lim(r.expired, -5.0f, 5.0f, -0.5f); r.retryLimit = lim(r.retryLimit, -5.0f, 5.0f, -1.0f);
    r.unrecoverable = lim(r.unrecoverable, -5.0f, 5.0f, -1.0f); r.incapacitated = lim(r.incapacitated, -5.0f, 5.0f, -1.5f);
    std::lock_guard<std::mutex> lock(m_mutex);
    m_cfg = c;
}
StratLearningConfig StratLearningStore::GetConfig() const { std::lock_guard<std::mutex> lock(m_mutex); return m_cfg; }
void StratLearningStore::SetEnabled(bool enabled) { std::lock_guard<std::mutex> lock(m_mutex); m_cfg.enabled = enabled; }
bool StratLearningStore::Enabled() const { std::lock_guard<std::mutex> lock(m_mutex); return m_cfg.enabled; }

int StratLearningStore::FindSlot(int kind) const {
    for (int i = 0; i < kStratQActions; ++i) if (m_d.kinds[i] == kind) return i;
    return -1;
}

// Slot of an objective kind. A full table recycles the least used kind (its learned column and statistics are cleared).
int StratLearningStore::ActionSlot(int kind, bool create) {
    const int found = FindSlot(kind);
    if (found >= 0 || !create) return found;
    int slot = -1;
    for (int i = 0; i < kStratQActions; ++i) if (m_d.kinds[i] < 0) { slot = i; break; }
    if (slot < 0) {
        slot = 0;
        for (int i = 1; i < kStratQActions; ++i) if (m_d.actionVisits[i] < m_d.actionVisits[slot]) slot = i;
        for (int s = 0; s < kStratQStates; ++s) { m_d.q[s][slot] = 0.0f; m_d.visits[s][slot] = 0; }
        m_d.actionVisits[slot] = 0; m_d.stats[slot] = StratActionStats();
    }
    m_d.kinds[slot] = kind; m_d.stats[slot].kind = kind;
    return slot;
}

// Q(s,a) += alpha * (R + gamma * max Q(s',a') - Q(s,a)); a terminal transition has no future term. Bounded and ignored while disabled.
void StratLearningStore::Update(int state, int actionKind, float reward, int nextState, bool terminal) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_cfg.enabled || actionKind < 0 || state < 0 || state >= kStratQStates || nextState < 0 || nextState >= kStratQStates || !std::isfinite(reward)) return;
    const int slot = ActionSlot(actionKind, true);
    float best = 0.0f;
    if (!terminal) {
        bool any = false;
        for (int i = 0; i < kStratQActions; ++i) {
            if (m_d.kinds[i] < 0 || m_d.visits[nextState][i] == 0) continue;
            if (!any || m_d.q[nextState][i] > best) { best = m_d.q[nextState][i]; any = true; }
        }
    }
    float& q = m_d.q[state][slot];
    q += m_cfg.alpha * (reward + m_cfg.gamma * best - q);
    q = (std::min)((std::max)(q, -m_cfg.qLimit), m_cfg.qLimit);
    if (m_d.visits[state][slot] < 65535) ++m_d.visits[state][slot];
    ++m_d.actionVisits[slot]; ++m_d.updates;
    m_dirty.store(true);
}

bool StratLearningStore::SnapshotRow(int state, StratQRow& out) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    out.valid = false;
    if (!m_cfg.enabled || state < 0 || state >= kStratQStates) return false;
    for (int i = 0; i < kStratQActions; ++i) { out.kinds[i] = m_d.kinds[i]; out.q[i] = m_d.q[state][i]; out.visits[i] = m_d.visits[state][i]; }
    out.influence = m_cfg.influence; out.maxInfluence = m_cfg.maxInfluence; out.confidenceVisits = m_cfg.confidenceVisits; out.exploreBonus = m_cfg.exploreBonus;
    for (int i = 0; i < kStratQActions; ++i) {                                   // the track record of each kind (for the prediction)
        const StratActionStats& st = m_d.stats[i];
        out.attempts[i] = st.attempts;
        out.successRate[i] = st.attempts > 0 ? static_cast<float>(st.successes) / static_cast<float>(st.attempts) : 0.0f;
        out.avgTime[i] = st.attempts > 0 ? st.totalTime / static_cast<float>(st.attempts) : 0.0f;
        out.avgResource[i] = st.attempts > 0 ? st.totalResource / static_cast<float>(st.attempts) : 0.0f;
    }
    out.valid = true;
    return true;
}

float StratLearningStore::GetQ(int state, int kind) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    const int slot = FindSlot(kind);
    return (slot >= 0 && state >= 0 && state < kStratQStates) ? m_d.q[state][slot] : 0.0f;
}
int StratLearningStore::GetVisits(int state, int kind) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    const int slot = FindSlot(kind);
    return (slot >= 0 && state >= 0 && state < kStratQStates) ? m_d.visits[state][slot] : 0;
}

// Statistics, recovery performance and the experience history. Cancelled objectives and objectives that never ran are not
// the strategy's fault and do not count as attempts.
void StratLearningStore::RecordOutcome(const StratExperience& e) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_cfg.enabled) return;
    m_d.hist[m_d.histHead] = e; m_d.histHead = (m_d.histHead + 1) % kStratExperienceHistory;
    if (m_d.histCount < kStratExperienceHistory) ++m_d.histCount;
    if (e.end == StratEnd::Cancelled) ++m_d.cancelled;
    else if (e.success) ++m_d.completed;
    else ++m_d.failed;
    if (e.action >= 0 && e.started && e.end != StratEnd::Cancelled) {
        StratActionStats& st = m_d.stats[ActionSlot(e.action, true)];
        ++st.attempts; if (e.success) ++st.successes; else ++st.failures;
        st.totalTime += (std::max)(0.0f, e.actualTime); st.totalResource += (std::max)(0.0f, e.resourcesUsed);
        if (!e.success && e.failure != StratFailure::None) { uint16_t& c = st.failureByCategory[StratFailureIndex(e.failure)]; if (c < 65535) ++c; }
    }
    const int r = static_cast<int>(e.recovery);
    if (r > 0 && r < kStratRecoveryKinds && e.started && e.end != StratEnd::Cancelled) { ++m_d.recTries[r]; if (e.success) ++m_d.recWins[r]; }
    m_dirty.store(true);
}

bool StratLearningStore::GetActionStats(int kind, StratActionStats& out) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    const int slot = FindSlot(kind);
    if (slot < 0) return false;
    out = m_d.stats[slot]; return true;
}
bool StratLearningStore::GetRecoveryStats(StratRecovery rec, uint32_t& tries, uint32_t& wins) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    const int r = static_cast<int>(rec);
    if (r <= 0 || r >= kStratRecoveryKinds) return false;
    tries = m_d.recTries[r]; wins = m_d.recWins[r]; return true;
}
int StratLearningStore::GetHistory(StratExperience* out, int capacity) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!out || capacity <= 0) return 0;
    const int n = (std::min)(m_d.histCount, capacity);
    for (int i = 0; i < n; ++i) out[i] = m_d.hist[(m_d.histHead - 1 - i + kStratExperienceHistory * 2) % kStratExperienceHistory];
    return n;
}

StratLearningSummary StratLearningStore::Summary() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    StratLearningSummary s;
    s.enabled = m_cfg.enabled; s.dirty = m_dirty.load(); s.scope = m_scope;
    s.updates = m_d.updates; s.completed = m_d.completed; s.failed = m_d.failed; s.cancelled = m_d.cancelled; s.experiences = m_d.histCount;
    bool first = true;
    for (int a = 0; a < kStratQActions; ++a) if (m_d.kinds[a] >= 0) ++s.actionsKnown;
    for (int st = 0; st < kStratQStates; ++st) for (int a = 0; a < kStratQActions; ++a) {
        if (m_d.visits[st][a] == 0) continue;
        const float v = m_d.q[st][a];
        if (first || v < s.qMin) s.qMin = v;
        if (first || v > s.qMax) s.qMax = v;
        first = false;
    }
    return s;
}

std::wstring StratLearningStore::Describe() const {
    const StratLearningSummary s = Summary();
    std::wstring t = std::wstring(L"[MasterAI][Learning] ") + (s.enabled ? L"enabled" : L"disabled") + L", game " + std::to_wstring(static_cast<int>(s.scope.game)) + L" profile " + std::to_wstring(s.scope.profile)
        + L" map " + std::to_wstring(s.scope.map) + L" difficulty " + std::to_wstring(s.scope.difficulty) + L" model v" + std::to_wstring(s.scope.modelVersion)
        + L": " + std::to_wstring(s.updates) + L" updates, " + std::to_wstring(s.actionsKnown) + L" objective kinds, " + std::to_wstring(s.completed) + L" completed / " + std::to_wstring(s.failed)
        + L" failed / " + std::to_wstring(s.cancelled) + L" cancelled, Q " + std::to_wstring(s.qMin) + L" .. " + std::to_wstring(s.qMax) + (s.dirty ? L", unsaved changes" : L"");
    return t;
}

void StratLearningStore::Reset() { std::lock_guard<std::mutex> lock(m_mutex); m_d.Clear(); m_dirty.store(true); }

//------------------------------------------------------------------------------
// Persistence: versioned, scoped, checksummed JSON. Every value is validated before anything is replaced.
//------------------------------------------------------------------------------
namespace {
    constexpr const char* kStratMagic = "CPGE-SIALS";
    uint32_t StratFnv(const std::string& s) { uint32_t h = 2166136261u; for (unsigned char c : s) { h ^= c; h *= 16777619u; } return h; }

    // Atomic write: a crash or a full disk leaves the previous file intact.
    bool StratWriteAtomic(const std::string& path, const std::string& text) {
        std::error_code ec;
        const std::filesystem::path p(path);
        if (p.has_parent_path()) std::filesystem::create_directories(p.parent_path(), ec);
        const std::filesystem::path tmp = path + ".tmp";
        {
            std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
            if (!f) return false;
            f.write(text.data(), static_cast<std::streamsize>(text.size()));
            f.flush();
            if (!f) { f.close(); std::filesystem::remove(tmp, ec); return false; }
        }
        std::filesystem::rename(tmp, p, ec);
        if (ec) { std::filesystem::remove(tmp, ec); return false; }
        return true;
    }
}

std::string StratLearningStore::DefaultFilename() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return "SIALS_g" + std::to_string(static_cast<int>(m_scope.game)) + "_p" + std::to_string(m_scope.profile) + "_m" + std::to_string(m_scope.map)
        + "_d" + std::to_string(m_scope.difficulty) + "_v" + std::to_string(m_scope.modelVersion) + ".json";
}

std::string StratLearningStore::ExportJson() const {
    nlohmann::json payload, scope;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        scope["game"] = static_cast<int>(m_scope.game); scope["profile"] = m_scope.profile; scope["map"] = m_scope.map; scope["difficulty"] = m_scope.difficulty; scope["model"] = m_scope.modelVersion;
        nlohmann::json actions = nlohmann::json::array(), q = nlohmann::json::array(), recovery = nlohmann::json::array(), history = nlohmann::json::array();
        for (int a = 0; a < kStratQActions; ++a) {
            if (m_d.kinds[a] < 0) continue;
            const StratActionStats& st = m_d.stats[a];
            nlohmann::json fail = nlohmann::json::array();
            for (int i = 0; i < kStratFailureKinds; ++i) fail.push_back(st.failureByCategory[i]);
            nlohmann::json o;
            o["slot"] = a; o["kind"] = m_d.kinds[a]; o["attempts"] = st.attempts; o["successes"] = st.successes; o["failures"] = st.failures;
            o["time"] = st.totalTime; o["resource"] = st.totalResource; o["fail"] = fail; o["visits"] = m_d.actionVisits[a];
            actions.push_back(o);
        }
        for (int s = 0; s < kStratQStates; ++s) for (int a = 0; a < kStratQActions; ++a)
            if (m_d.visits[s][a] > 0) q.push_back(nlohmann::json::array({ s, a, m_d.q[s][a], m_d.visits[s][a] }));          // sparse: only visited cells
        for (int i = 0; i < kStratRecoveryKinds; ++i) recovery.push_back(nlohmann::json::array({ m_d.recTries[i], m_d.recWins[i] }));
        for (int i = 0; i < m_d.histCount; ++i) {                                                                            // oldest first, so a reload keeps the order
            const StratExperience& e = m_d.hist[(m_d.histHead - m_d.histCount + i + kStratExperienceHistory * 2) % kStratExperienceHistory];
            nlohmann::json h;
            h["o"] = e.objectiveId; h["s"] = e.state; h["a"] = e.action; h["t"] = e.taskKind; h["es"] = e.expectedSuccess; h["et"] = e.expectedTime;
            h["st"] = e.started; h["ok"] = e.success; h["end"] = static_cast<int>(e.end); h["f"] = static_cast<int>(e.failure); h["r"] = static_cast<int>(e.recovery);
            h["at"] = e.actualTime; h["ru"] = e.resourcesUsed; h["rw"] = e.reward; h["tm"] = e.time; h["p"] = e.profile;
            history.push_back(h);
        }
        payload["actions"] = actions; payload["q"] = q; payload["recovery"] = recovery; payload["history"] = history;
        payload["totals"] = { { "updates", m_d.updates }, { "completed", m_d.completed }, { "failed", m_d.failed }, { "cancelled", m_d.cancelled } };
    }
    nlohmann::json root;
    root["magic"] = kStratMagic; root["version"] = kStratLearningVersion; root["scope"] = scope;
    root["checksum"] = StratFnv(payload.dump()); root["payload"] = payload;
    return root.dump();
}

StratLoadResult StratLearningStore::ImportJson(const std::string& text) {
    nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return StratLoadResult::ParseError;
    auto nonNeg = [](const nlohmann::json& v, double hi) { const double d = v.get<double>(); if (!std::isfinite(d) || d < 0.0 || d > hi) throw std::runtime_error("range"); return d; };
    auto real = [](const nlohmann::json& v, double lim) { const double d = v.get<double>(); if (!std::isfinite(d) || std::fabs(d) > lim) throw std::runtime_error("range"); return d; };
    auto dst = std::make_unique<Data>();
    StratScope want;                                         // the scope the file must match (read under the lock; also re-checked before the swap)
    Data& nd = *dst;
    try {
        if (!j.contains("magic") || !j["magic"].is_string() || j["magic"].get<std::string>() != kStratMagic) return StratLoadResult::BadMagic;
        if (!j.contains("version") || !j["version"].is_number_integer() || j["version"].get<uint32_t>() != kStratLearningVersion) return StratLoadResult::VersionMismatch;
        const nlohmann::json& sc = j.at("scope");
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            want = m_scope;
        }
        if (sc.at("game").get<int>() != static_cast<int>(want.game) || sc.at("profile").get<uint32_t>() != want.profile || sc.at("map").get<uint32_t>() != want.map
            || sc.at("difficulty").get<int>() != want.difficulty || sc.at("model").get<uint32_t>() != want.modelVersion)
            return StratLoadResult::ScopeMismatch;                      // learned behaviour is never transferred between scopes
        const nlohmann::json& payload = j.at("payload");
        if (!payload.is_object() || j.at("checksum").get<uint32_t>() != StratFnv(payload.dump())) return StratLoadResult::ChecksumMismatch;

        const nlohmann::json& actions = payload.at("actions");
        if (!actions.is_array() || actions.size() > static_cast<size_t>(kStratQActions)) return StratLoadResult::Invalid;
        for (const auto& o : actions) {
            const int slot = o.at("slot").get<int>(), kind = o.at("kind").get<int>();
            if (slot < 0 || slot >= kStratQActions || kind < 0 || nd.kinds[slot] >= 0) return StratLoadResult::Invalid;
            for (int i = 0; i < kStratQActions; ++i) if (nd.kinds[i] == kind) return StratLoadResult::Invalid;     // one slot per kind
            nd.kinds[slot] = kind;
            StratActionStats& st = nd.stats[slot];
            st.kind = kind; st.attempts = static_cast<uint32_t>(nonNeg(o.at("attempts"), 4.0e9)); st.successes = static_cast<uint32_t>(nonNeg(o.at("successes"), 4.0e9));
            st.failures = static_cast<uint32_t>(nonNeg(o.at("failures"), 4.0e9)); st.totalTime = static_cast<float>(nonNeg(o.at("time"), 1.0e12)); st.totalResource = static_cast<float>(nonNeg(o.at("resource"), 1.0e12));
            nd.actionVisits[slot] = static_cast<uint32_t>(nonNeg(o.at("visits"), 4.0e9));
            const nlohmann::json& fail = o.at("fail");
            if (!fail.is_array() || fail.size() != static_cast<size_t>(kStratFailureKinds)) return StratLoadResult::Invalid;
            for (int i = 0; i < kStratFailureKinds; ++i) st.failureByCategory[i] = static_cast<uint16_t>(nonNeg(fail[i], 65535.0));
        }
        const float qLimit = [&]() { std::lock_guard<std::mutex> lock(m_mutex); return m_cfg.qLimit; }();
        const nlohmann::json& q = payload.at("q");
        if (!q.is_array() || q.size() > static_cast<size_t>(kStratQStates) * kStratQActions) return StratLoadResult::Invalid;
        for (const auto& cell : q) {
            if (!cell.is_array() || cell.size() != 4) return StratLoadResult::Invalid;
            const int s = cell[0].get<int>(), a = cell[1].get<int>();
            if (s < 0 || s >= kStratQStates || a < 0 || a >= kStratQActions || nd.kinds[a] < 0) return StratLoadResult::Invalid;
            nd.q[s][a] = static_cast<float>((std::min)((std::max)(real(cell[2], 1.0e6), -static_cast<double>(qLimit)), static_cast<double>(qLimit)));
            nd.visits[s][a] = static_cast<uint16_t>(nonNeg(cell[3], 65535.0));
        }
        const nlohmann::json& rec = payload.at("recovery");
        if (!rec.is_array() || rec.size() != static_cast<size_t>(kStratRecoveryKinds)) return StratLoadResult::Invalid;
        for (int i = 0; i < kStratRecoveryKinds; ++i) { nd.recTries[i] = static_cast<uint32_t>(nonNeg(rec[i].at(0), 4.0e9)); nd.recWins[i] = static_cast<uint32_t>(nonNeg(rec[i].at(1), 4.0e9)); }
        const nlohmann::json& hist = payload.at("history");
        if (!hist.is_array() || hist.size() > static_cast<size_t>(kStratExperienceHistory)) return StratLoadResult::Invalid;
        for (const auto& h : hist) {
            StratExperience& e = nd.hist[nd.histCount];
            e.objectiveId = static_cast<uint32_t>(nonNeg(h.at("o"), 4.0e9)); e.state = h.at("s").get<int>(); e.action = h.at("a").get<int>(); e.taskKind = h.at("t").get<int>();
            if (e.state < 0 || e.state >= kStratQStates) return StratLoadResult::Invalid;
            e.expectedSuccess = static_cast<float>(real(h.at("es"), 1.0e6)); e.expectedTime = static_cast<float>(real(h.at("et"), 1.0e9));
            e.started = h.at("st").get<bool>(); e.success = h.at("ok").get<bool>();
            const int end = h.at("end").get<int>(), fail = h.at("f").get<int>(), rc = h.at("r").get<int>();
            if (end < 0 || end > static_cast<int>(StratEnd::Unrecoverable) || fail < 0 || fail > kStratFailureKinds || rc < 0 || rc >= kStratRecoveryKinds) return StratLoadResult::Invalid;
            e.end = static_cast<StratEnd>(end); e.failure = static_cast<StratFailure>(fail); e.recovery = static_cast<StratRecovery>(rc);
            e.actualTime = static_cast<float>(real(h.at("at"), 1.0e9)); e.resourcesUsed = static_cast<float>(real(h.at("ru"), 1.0e9)); e.reward = static_cast<float>(real(h.at("rw"), 1.0e6));
            e.time = static_cast<float>(real(h.at("tm"), 1.0e12)); e.profile = static_cast<uint32_t>(nonNeg(h.at("p"), 4.0e9));
            ++nd.histCount;
        }
        nd.histHead = nd.histCount % kStratExperienceHistory;
        const nlohmann::json& tot = payload.at("totals");
        nd.updates = static_cast<uint32_t>(nonNeg(tot.at("updates"), 4.0e9)); nd.completed = static_cast<uint32_t>(nonNeg(tot.at("completed"), 4.0e9));
        nd.failed = static_cast<uint32_t>(nonNeg(tot.at("failed"), 4.0e9)); nd.cancelled = static_cast<uint32_t>(nonNeg(tot.at("cancelled"), 4.0e9));
    } catch (...) {
        return StratLoadResult::Invalid;                                // any missing / mistyped / out of range field: the file is rejected whole
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_scope != want) return StratLoadResult::ScopeMismatch;             // the scope was changed while the file was being parsed
    m_d = nd; m_dirty.store(false);
    return StratLoadResult::Ok;
}

bool StratLearningStore::Save(const std::string& path) const {
    const std::string text = ExportJson();
    if (!StratWriteAtomic(path, text)) return false;
    m_dirty.store(false);
    return true;
}

StratLoadResult StratLearningStore::Load(const std::string& path) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) return StratLoadResult::FileMissing;
    std::ifstream f(path, std::ios::binary);
    if (!f) return StratLoadResult::FileMissing;
    std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return ImportJson(text);
}

// The snapshot is taken on the calling thread (cheap, fixed size); only the disk write happens on the worker.
bool StratLearningStore::SaveAsync(const std::string& path) {
    std::lock_guard<std::mutex> lock(m_saveMutex);
    if (m_saving.load()) return false;
    if (m_saver.joinable()) m_saver.join();
    const std::string text = ExportJson();
    m_dirty.store(false);                                               // changes made while writing set it again
    m_saving.store(true);
    m_saver = std::thread([this, text, path]() {
        if (!StratWriteAtomic(path, text)) m_dirty.store(true);       // failed write: try again at the next autosave
        m_saving.store(false);
    });
    return true;
}

bool StratLearningStore::AutosaveIfDue(const std::string& path, float now, float interval) {
    {
        std::lock_guard<std::mutex> lock(m_saveMutex);
        if (!m_dirty.load() || now - m_lastSave < interval) return false;
        m_lastSave = now;
    }
    return SaveAsync(path);
}

//------------------------------------------------------------------------------
// Manager side: learning hooks, memory access
//------------------------------------------------------------------------------
void AIStrategyManager::AttachLearning(StratLearningStore* store) { std::lock_guard<std::mutex> lock(m_mutex); m_store = store ? store : &m_ownStore; m_replan.store(true); }
StratLearningStore* AIStrategyManager::GetLearning() const { std::lock_guard<std::mutex> lock(m_mutex); return m_store; }
void AIStrategyManager::SetLearningScope(uint32_t profile, uint32_t map, int difficulty) {
    StratScope sc; sc.game = m_game; sc.profile = profile; sc.map = map; sc.difficulty = difficulty;
    StratLearningStore* store;
    { std::lock_guard<std::mutex> lock(m_mutex); store = m_store; }
    store->SetScope(sc);
}

// Bounded learned preference for the objective kind in the current abstract state. Capped below one priority band, so what has
// been learned can reorder similar objectives but never overrides priorities, mandatory rules or survival (Critical) work.
float AIStrategyManager::LearnedBias(const StratObjective& o, const StratContext& ctx) const {
    if (!m_row.valid || o.ins.objectiveKind < 0) return 0.0f;
    float q = 0.0f; int visits = 0;
    for (int i = 0; i < kStratQActions; ++i) if (m_row.kinds[i] == o.ins.objectiveKind) { q = m_row.q[i]; visits = m_row.visits[i]; break; }
    const float trust = static_cast<float>(visits) / (static_cast<float>(visits) + m_row.confidenceVisits);
    float bias = (std::min)((std::max)(q * m_row.influence, -m_row.maxInfluence), m_row.maxInfluence) * trust;
    if (StratRank(EffectivePriority(o)) < StratRank(StratPriority::Critical) && ctx.threat < 0.6f)
        bias += m_row.exploreBonus / std::sqrt(1.0f + static_cast<float>(visits));          // try rarely used objectives, but never experiment in danger
    return bias;
}

// Reinforce the objective's strategy for one non-final event (a finished or failed step).
void AIStrategyManager::LearnEvent(int index, float reward) {
    const StratObjective& o = m_obj[index];
    if (!o.started) return;
    m_store->Update(o.learnState, o.ins.objectiveKind, reward, StratLearningStore::StateIndex(m_ctx), false);
}

// The objective ended: build the learning event (plan vs outcome), reinforce on the strategy's own successes and failures,
// and record statistics. Cancellation, a missing dependency or a never-satisfied precondition are not the strategy's fault.
void AIStrategyManager::LearnFromEnd(int index, StratTaskState terminal, StratEnd why) {
    StratObjective& o = m_obj[index];
    const StratLearningConfig lc = m_store->GetConfig();
    if (!lc.enabled) return;
    float expectedTime = 0, expectedSuccess = 0;
    for (int i = 0; i < o.stepCount; ++i) { expectedTime += o.steps[i].estTime; expectedSuccess += o.steps[i].successProb; }
    expectedSuccess /= static_cast<float>((std::max)(1, o.stepCount));
    const float used = o.resourceSet ? (std::max)(0.0f, o.resourceStart - m_ctx.resources) : 0.0f;
    float reward = 0.0f; bool reinforce = false;
    if (terminal == StratTaskState::Completed) {
        reinforce = o.started;
        reward = lc.reward.objectiveComplete + lc.reward.timeBonus * StratClamp01((expectedTime - o.executed) / (std::max)(expectedTime, 1.0f))
            - lc.reward.resourcePenalty * StratClamp01(used) + (m_ctx.health > 0.5f ? lc.reward.survivalBonus : 0.0f);
    } else if (terminal == StratTaskState::Failed) {
        switch (why) {
        case StratEnd::Expired: reward = lc.reward.expired; reinforce = o.started; break;
        case StratEnd::ConditionFailed: reward = (m_ctx.flags & StratFlag::Incapacitated) ? lc.reward.incapacitated : lc.reward.failure; reinforce = o.started; break;
        case StratEnd::TimedOut: reward = lc.reward.failure; reinforce = o.started; break;
        case StratEnd::RetryLimit: reward = lc.reward.retryLimit; reinforce = o.started; break;
        case StratEnd::Unrecoverable: reward = lc.reward.unrecoverable; reinforce = o.started; break;
        default: break;
        }
    }
    if (reinforce) m_store->Update(o.learnState, o.ins.objectiveKind, reward, StratLearningStore::StateIndex(m_ctx), true);
    StratExperience e;
    e.objectiveId = o.ins.id; e.state = o.learnState; e.action = o.ins.objectiveKind; e.taskKind = o.steps[o.current].kind;
    e.expectedSuccess = expectedSuccess; e.expectedTime = expectedTime; e.started = o.started; e.success = terminal == StratTaskState::Completed;
    e.end = why; e.failure = o.lastFailureKind; e.recovery = o.recoveryUsed; e.actualTime = o.executed; e.resourcesUsed = used; e.reward = reinforce ? reward : 0.0f;
    e.time = m_time; e.profile = m_store->GetScope().profile;
    m_store->RecordOutcome(e);
    Log(L"Learning", L"Experience recorded for objective " + std::to_wstring(o.ins.id) + (e.success ? L" (success" : L" (failure") + L", reward " + std::to_wstring(e.reward) + L")");
}

void AIStrategyManager::Remember(StratMemoryKind kind, int id, float x, float y, float z, float value, float confidence, float relevance) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_mem.Remember(kind, id, x, y, z, value, confidence, relevance, m_time);
}
int AIStrategyManager::RecallMemory(StratMemoryKind kind, StratMemoryEntry* out, int capacity) const { std::lock_guard<std::mutex> lock(m_mutex); return m_mem.Recall(kind, m_time, out, capacity); }
int AIStrategyManager::MemoryCount(StratMemoryKind kind) const { std::lock_guard<std::mutex> lock(m_mutex); return m_mem.Count(kind); }
bool AIStrategyManager::IsRouteBlocked(float x, float z, float radius) const { std::lock_guard<std::mutex> lock(m_mutex); return m_mem.IsBlocked(x, z, radius, m_time); }
bool AIStrategyManager::WasVisited(float x, float z, float radius) const { std::lock_guard<std::mutex> lock(m_mutex); return m_mem.WasVisited(x, z, radius, m_time); }

//==============================================================================
// SIALS Phase 4 - Street Thug strategic profile (AIStreetThugBrain)
//==============================================================================
AIStreetThugBrain::AIStreetThugBrain() : m_brain(StratGame::StreetThug) {
    // The thug's own stall solvers (SolveGoalStall, SolveMovementStall) already catch short stalls, so the strategic
    // no-movement check is deliberately patient: it only reacts to a task that has gone nowhere for a long time.
    StratConfig cfg = AIStrategyManager::DefaultConfig(StratGame::StreetThug);
    cfg.noMoveTime = 8.0f; cfg.moveEpsilon = 1.5f; cfg.timeoutFactor = 4.0f;
    m_brain.Configure(cfg);
}

AIStreetThugBrain::~AIStreetThugBrain() { Flush(); }

const wchar_t* AIStreetThugBrain::PursuitName(StreetPursuitState s) {
    static const wchar_t* n[] = { L"Normal", L"Alert", L"PursuitDetected", L"EscapeObjectiveActive", L"SearchState", L"Recovery", L"ResumeJob", L"Surrendered", L"Captured" };
    const int i = static_cast<int>(s); return (i >= 0 && i < 9) ? n[i] : L"?";
}

// Thug class -> behavioural archetype (Brawler, Wheelman, Safecracker, Ghost), with a small deterministic variation per class
// and difficulty so two profiles never behave identically. Bounded by StratPersonality::Clamp.
StratPersonality AIStreetThugBrain::PersonalityFor(int thugClass, int difficulty) {
    static const StratArchetype byClass[4] = { StratArchetype::Aggressive, StratArchetype::Opportunistic, StratArchetype::Disciplined, StratArchetype::Cautious };
    const int c = (std::min)((std::max)(thugClass, 0), 3);
    return StratPersonality::Varied(byClass[c], static_cast<uint32_t>(c * 13 + (std::max)(difficulty, 0) * 5 + 1), 0.05f);
}

void AIStreetThugBrain::SetStorageFolder(const std::string& folder) {
    m_dir = folder;
    if (!m_dir.empty() && m_dir.back() != '/' && m_dir.back() != '\\') m_dir += '/';
    m_class = -1;                                            // the next Configure() (re)loads from the new folder
}

void AIStreetThugBrain::Flush() {
    StratLearningStore* store = m_brain.GetLearning();
    if (store && !m_path.empty() && store->IsDirty()) store->Save(m_path);
}

// Learning is scoped by thug class (profile), game mode (map) and difficulty: a Brawler's experience is never loaded for a Ghost.
void AIStreetThugBrain::Configure(int thugClass, int difficulty, int mode) {
    if (thugClass == m_class && difficulty == m_diff && mode == m_mode) return;
    Flush();                                                 // keep what the previous scope learned
    m_class = thugClass; m_diff = difficulty; m_mode = mode;
    m_brain.SetPersonality(PersonalityFor(thugClass, difficulty));
    m_brain.SetLearningScope(static_cast<uint32_t>(thugClass + 1), static_cast<uint32_t>(mode), difficulty);
    m_path.clear();
    if (m_dir.empty()) return;
    StratLearningStore* store = m_brain.GetLearning();
    m_path = m_dir + store->DefaultFilename();
    const StratLoadResult r = store->Load(m_path);
    if (r == StratLoadResult::Ok) debug.logLevelMessage(LogLevel::LOG_DEBUG, L"[MasterAI][Learning] Street Thug learning loaded");
    else if (r != StratLoadResult::FileMissing) {
        // A rejected file changed nothing. Keep it for inspection instead of silently overwriting it with a fresh one.
        debug.logLevelMessage(LogLevel::LOG_WARNING, std::wstring(L"[MasterAI][Learning] Street Thug learning file rejected: ") + StratLearningStore::LoadResultName(r));
        std::error_code ec; std::filesystem::rename(m_path, m_path + ".rejected", ec);
    }
}

void AIStreetThugBrain::OnNewRun() {
    m_brain.Reset();
    for (int i = 0; i < 7; ++i) { m_ids[i] = 0; m_resubmitAt[i] = 0; }
    m_hadJobKey = false; m_jobFinished = false; m_jobRetryAt = 0; m_lastTask = 0; m_jobsDone = -1;
    m_pursuit = StreetPursuitState::Normal; m_stateT = 0; m_jobWasSuspended = false; m_seenFailure = StratFailure::None; m_seenFailObj = 0;
}

bool AIStreetThugBrain::Live(int kind) {
    StratTaskState st; StratEnd end; int step; float progress;
    const uint32_t id = m_ids[kind - 1];
    if (id == 0 || !m_brain.GetObjectiveInfo(id, st, end, step, progress)) return false;
    return st != StratTaskState::Completed && st != StratTaskState::Failed && st != StratTaskState::Cancelled;
}

// Keep exactly one live objective of a kind. A finished one is replaced after a short pause so a completed objective that is
// immediately needed again cannot be re-submitted every frame.
void AIStreetThugBrain::Ensure(int kind, const StratInstruction& ins, const StratTaskSpec* steps, int stepCount) {
    if (Live(kind) || m_clock < m_resubmitAt[kind - 1]) return;
    m_ids[kind - 1] = m_brain.SubmitInstruction(ins, steps, stepCount).id;
    m_resubmitAt[kind - 1] = m_clock + 0.5f;
}

StreetThugOrder AIStreetThugBrain::StepFull(const StreetThugFacts& f, float dt) {
    using namespace StreetThugStrat;
    m_clock += (dt > 0.0f && dt < 0.5f) ? dt : 0.0f;
    auto clamp01 = [](float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); };

    // ---- 1. perception: threats first, so the context below already carries them ----
    const StratThreatReport rep = m_brain.AssessThreats(f.hostiles, f.hostileCount, f.alliesNearby);

    // ---- 2. the context (blackboard snapshot) ----
    StratContext c;
    const bool nearDeath = f.hp01 < 0.30f && f.cash >= 200 && f.safehouseDist < 120.0f && !f.hunted;           // the same rule the original priority policy used
    const bool mild = f.wanted > 0 && f.policeSeeT < 6.0f && !f.hunted;                                          // police about, but not a serious pursuit
    const bool emergency = rep.overallLevel >= 5 && !f.inBuilding;                                                // a survival emergency outdoors behaves like a pursuit
    if (f.hunted || emergency) c.flags |= StratFlag::InPursuit;
    if (f.inVehicle) c.flags |= StratFlag::InVehicle;
    if (f.captured) c.flags |= StratFlag::Incapacitated;
    if (f.needsHeal) c.flags |= kFlagNeedsHeal;
    if (nearDeath) c.flags |= kFlagNearDeath;
    if (f.wantsShop) c.flags |= kFlagWantsShop;
    if (mild) c.flags |= kFlagMildPursuit;
    if (f.hasJob && f.jobActionable) c.flags |= kFlagJobActionable;
    if (f.hasJob && f.jobDone) c.flags |= kFlagJobDone;
    if (f.hasJob && f.jobFailed) c.flags |= kFlagJobFailed;
    const float policeThreat = f.wanted > 0 ? clamp01(0.15f * static_cast<float>(f.wanted) + (f.hunted ? 0.20f : 0.0f)) : 0.0f;
    const float proximity = (f.wanted > 0 && f.nearestCopDist < 40.0f) ? 0.8f * (1.0f - f.nearestCopDist / 40.0f) : 0.0f;
    c.threat = (std::max)(policeThreat, proximity);
    c.health = clamp01(f.hp01);
    c.resources = clamp01(0.7f * f.ammo01 + 0.3f * (std::min)(static_cast<float>(f.cash) / 1000.0f, 1.0f));
    c.hasPosition = true; c.x = f.x; c.z = f.z;
    // Movement is only expected while a task is travelling; waiting at a door, interacting, hiding or fighting is not a stall.
    c.expectMoving = !f.interacting && !f.fighting && !f.captured && (m_lastTask == kTaskTravel || m_lastTask == kTaskLeave || m_lastTask == kTaskSafehouse || m_lastTask == kTaskShop);

    // ---- 3. keep the objectives in step with the game ----
    StratTaskState js = StratTaskState::Pending; StratEnd je = StratEnd::None; int jstep = 0; float jprogress = 0;
    bool jobLive = false;
    if (m_ids[kObjJob - 1] != 0 && m_brain.GetObjectiveInfo(m_ids[kObjJob - 1], js, je, jstep, jprogress))
        jobLive = js != StratTaskState::Completed && js != StratTaskState::Failed && js != StratTaskState::Cancelled;
    if (f.hasJob) {
        if (!m_hadJobKey || f.jobKey != m_jobKey) {                                                           // a different job: drop the old one, start fresh
            if (jobLive) m_brain.CancelInstruction(m_ids[kObjJob - 1]);
            m_jobKey = f.jobKey; m_hadJobKey = true; m_ids[kObjJob - 1] = 0; m_jobFinished = false; m_jobRetryAt = 0; jobLive = false;
        }
        if (!jobLive && m_ids[kObjJob - 1] != 0 && !m_jobFinished) {                                           // it ended: success / game-failure is final, a strategic failure is retried later
            m_jobFinished = true;
            if (je != StratEnd::Completed && je != StratEnd::ConditionFailed && je != StratEnd::Cancelled) { m_jobFinished = false; m_jobRetryAt = m_clock + 20.0f; }
            m_ids[kObjJob - 1] = 0;
        }
        if (!jobLive && !m_jobFinished && m_ids[kObjJob - 1] == 0 && m_clock >= m_jobRetryAt) {
            const float reward01 = static_cast<float>(f.jobReward) / (static_cast<float>(f.jobReward) + 1500.0f);
            StratInstruction ins; ins.source = StratSource::JobManager; ins.priority = StratPriority::High; ins.objectiveKind = kObjJob;
            ins.importance = 0.55f + 0.35f * reward01; ins.reward = reward01;
            ins.urgency = f.jobTimeLeft > 0.0f ? (std::min)((std::max)(1.0f - f.jobTimeLeft / 180.0f, 0.3f), 1.0f) : 0.3f;
            ins.lifetime = f.jobTimeLeft > 0.0f ? f.jobTimeLeft : 0.0f;                                        // a timed heist expires with its clock
            ins.pre.set = kFlagJobActionable; ins.blockTimeout = 0.0f;                                          // not actionable (no route / target yet): wait, never fail
            ins.done.set = kFlagJobDone; ins.fail.set = kFlagJobFailed;
            StratTaskSpec s[3];
            s[0].kind = kTaskTravel; s[0].estTime = 90.0f; s[0].exposure = 0.5f; s[0].successProb = 0.85f; s[0].resourceCost = 0.05f;
            s[1].kind = kTaskWork;   s[1].estTime = 120.0f; s[1].exposure = 0.6f; s[1].successProb = 0.80f; s[1].resourceCost = 0.15f;
            s[2].kind = kTaskLeave;  s[2].estTime = 60.0f; s[2].exposure = 0.5f; s[2].successProb = 0.90f; s[2].resourceCost = 0.05f;
            m_ids[kObjJob - 1] = m_brain.SubmitInstruction(ins, s, 3).id; jobLive = m_ids[kObjJob - 1] != 0;
            js = StratTaskState::Pending; jstep = 0;
        }
        // The game's job phase drives the objective's tasks: arriving at the building completes "travel", the escape objective completes "work".
        for (int guard = 0; jobLive && guard < 2 && jstep < (std::min)(f.jobPhase, 2); ++guard) {
            m_brain.ReportTaskResult(m_ids[kObjJob - 1], true);
            if (!m_brain.GetObjectiveInfo(m_ids[kObjJob - 1], js, je, jstep, jprogress)) break;
        }
    } else if (jobLive) {
        // The job left the game's books: finished (the completed count went up, so the objective completes and is learned from)
        // or dropped for another reason (a time limit, a new level), which is not the strategy's fault, so it is just cancelled.
        if (m_jobsDone >= 0 && f.jobsCompleted > m_jobsDone) { for (int guard = 0; guard < kStratMaxSteps && jobLive; ++guard) { m_brain.ReportTaskResult(m_ids[kObjJob - 1], true); jobLive = m_brain.GetObjectiveInfo(m_ids[kObjJob - 1], js, je, jstep, jprogress) && js != StratTaskState::Completed; } }
        else m_brain.CancelInstruction(m_ids[kObjJob - 1]);
        m_ids[kObjJob - 1] = 0; m_hadJobKey = false; jobLive = false;
    } else m_hadJobKey = false;
    m_jobsDone = f.jobsCompleted;

    {   // a serious pursuit: Critical, cannot be interrupted, waits (never fails) until the police are on him
        StratInstruction ins; ins.source = StratSource::Environment; ins.priority = StratPriority::Critical; ins.objectiveKind = kObjPursuit;
        ins.importance = 0.95f; ins.urgency = 1.0f; ins.reward = 0.2f; ins.interruptible = false; ins.blockTimeout = 0.0f;
        ins.pre.set = StratFlag::InPursuit; ins.done.clear = StratFlag::InPursuit;
        StratTaskSpec s; s.kind = kTaskEscape; s.estTime = 25.0f; s.exposure = 0.2f; s.survivalBenefit = 1.0f; s.successProb = 0.7f; s.minPriority = StratPriority::Critical;
        Ensure(kObjPursuit, ins, &s, 1);
    }
    {   // police about but no serious pursuit: VeryHigh, but an important, urgent job (or a bold personality) can outweigh it
        StratInstruction ins; ins.source = StratSource::Environment; ins.priority = StratPriority::VeryHigh; ins.objectiveKind = kObjMildPursuit;
        ins.importance = 0.60f; ins.urgency = 0.60f; ins.reward = 0.2f; ins.blockTimeout = 0.0f;
        ins.pre.set = kFlagMildPursuit; ins.pre.clear = StratFlag::InPursuit; ins.done.clear = kFlagMildPursuit;
        StratTaskSpec s; s.kind = kTaskEscape; s.estTime = 25.0f; s.exposure = 0.3f; s.survivalBenefit = 0.6f; s.successProb = 0.8f;
        Ensure(kObjMildPursuit, ins, &s, 1);
    }
    {   // near death: a safehouse visit outranks the job (the original policy's "near death" rule)
        StratInstruction ins; ins.source = StratSource::Agent; ins.priority = StratPriority::VeryHigh; ins.objectiveKind = kObjHeal;
        ins.importance = 0.9f; ins.urgency = 0.9f; ins.reward = 0.3f; ins.blockTimeout = 0.0f;
        ins.pre.set = kFlagNeedsHeal | kFlagNearDeath; ins.pre.clear = StratFlag::InPursuit; ins.done.clear = kFlagNeedsHeal;
        StratTaskSpec s; s.kind = kTaskSafehouse; s.estTime = 40.0f; s.exposure = 0.3f; s.survivalBenefit = 1.0f; s.successProb = 0.85f;
        Ensure(kObjHeal, ins, &s, 1);
    }
    {   // an ordinary safehouse visit: below the job, above shopping and wandering
        StratInstruction ins; ins.source = StratSource::Agent; ins.priority = StratPriority::Medium; ins.objectiveKind = kObjSafehouse;
        ins.importance = 0.6f; ins.urgency = 0.5f; ins.reward = 0.3f; ins.blockTimeout = 0.0f;
        ins.pre.set = kFlagNeedsHeal; ins.pre.clear = StratFlag::InPursuit; ins.done.clear = kFlagNeedsHeal;
        StratTaskSpec s; s.kind = kTaskSafehouse; s.estTime = 40.0f; s.exposure = 0.3f; s.survivalBenefit = 0.8f; s.successProb = 0.85f;
        Ensure(kObjSafehouse, ins, &s, 1);
    }
    {   // shopping (ammunition / weapons)
        StratInstruction ins; ins.source = StratSource::Agent; ins.priority = StratPriority::Low; ins.objectiveKind = kObjShopping;
        ins.importance = 0.5f; ins.urgency = 0.3f; ins.reward = 0.3f; ins.blockTimeout = 0.0f;
        ins.pre.set = kFlagWantsShop; ins.pre.clear = StratFlag::InPursuit; ins.done.clear = kFlagWantsShop;
        StratTaskSpec s; s.kind = kTaskShop; s.estTime = 40.0f; s.exposure = 0.4f; s.successProb = 0.9f; s.resourceCost = 0.1f;
        Ensure(kObjShopping, ins, &s, 1);
    }
    {   // free roam: nothing else to do. Open ended (no estimate, so it never "times out").
        StratInstruction ins; ins.source = StratSource::MasterAI; ins.priority = StratPriority::Background; ins.objectiveKind = kObjWander;
        ins.importance = 0.3f; ins.urgency = 0.1f; ins.reward = 0.2f; ins.blockTimeout = 0.0f;
        StratTaskSpec s; s.kind = kTaskWander; s.estTime = 0.0f; s.exposure = 0.4f; s.successProb = 0.9f;
        Ensure(kObjWander, ins, &s, 1);
    }

    // ---- 4. decide ----
    const StratDecision d = m_brain.Update(c, dt);
    m_lastTask = d.objectiveId != 0 ? d.taskKind : 0;

    StreetThugOrder o; o.valid = true; o.decision = d; o.threatLevel = d.threatLevel; o.response = d.response;
    switch (m_lastTask) {
    case kTaskTravel: case kTaskWork: case kTaskLeave: o.goal = AIStreetGoal::Objective; break;
    case kTaskEscape: o.goal = AIStreetGoal::Evade; break;
    case kTaskSafehouse: o.goal = AIStreetGoal::Safehouse; break;
    case kTaskShop: o.goal = AIStreetGoal::Shopping; break;
    default: o.goal = AIStreetGoal::Wander; break;
    }
    if (m_ids[kObjJob - 1] != 0 && m_brain.GetObjectiveInfo(m_ids[kObjJob - 1], js, je, jstep, jprogress))
        o.jobSuspended = js == StratTaskState::Suspended || js == StratTaskState::Interrupted;

    // A newly recognised failure asks the game to forget its route (the game's existing replan hook performs the recovery).
    if (d.failure == StratFailure::None) { m_seenFailure = StratFailure::None; m_seenFailObj = 0; }
    else {
        o.failure = d.failure; o.recovery = d.recovery;
        if (d.failure != m_seenFailure || d.failureObjectiveId != m_seenFailObj) { o.replan = d.recovery != StratRecovery::HoldCommitment && d.recovery != StratRecovery::None; m_seenFailure = d.failure; m_seenFailObj = d.failureObjectiveId; }
    }

    // ---- 5. the pursuit behaviour state machine ----
    m_stateT += dt > 0.0f ? dt : 0.0f;
    auto enter = [&](StreetPursuitState s) {
        if (s == m_pursuit) return;
        debug.logLevelMessage(LogLevel::LOG_DEBUG, std::wstring(L"[MasterAI][Pursuit] ") + PursuitName(m_pursuit) + L" -> " + PursuitName(s));
        m_pursuit = s; m_stateT = 0;
    };
    if (f.captured) enter(StreetPursuitState::Captured);
    else if (f.bustProgress01 >= 0.5f) enter(StreetPursuitState::Surrendered);
    else if (f.wanted == 0) {
        switch (m_pursuit) {
        case StreetPursuitState::Normal: break;
        case StreetPursuitState::Recovery:                                                                  // lay low / heal, then go back to the interrupted job
            if (f.hp01 >= 0.7f || m_stateT > 12.0f) enter(m_jobWasSuspended && jobLive ? StreetPursuitState::ResumeJob : StreetPursuitState::Normal);
            break;
        case StreetPursuitState::ResumeJob: if (m_stateT > 3.0f) enter(StreetPursuitState::Normal); break;
        case StreetPursuitState::Captured: case StreetPursuitState::Surrendered: enter(StreetPursuitState::Normal); break;
        default: enter(StreetPursuitState::Recovery); break;                                                // a pursuit has just ended
        }
    } else if (f.hunted) {
        if (m_pursuit != StreetPursuitState::PursuitDetected && m_pursuit != StreetPursuitState::EscapeObjectiveActive) {
            enter(StreetPursuitState::PursuitDetected);
            m_jobWasSuspended = jobLive;                                                                    // remember whether there is a job to come back to
        } else if (m_pursuit == StreetPursuitState::PursuitDetected && m_stateT > 1.5f) enter(StreetPursuitState::EscapeObjectiveActive);
    } else enter(f.policeSeeT >= 2.5f ? StreetPursuitState::SearchState : StreetPursuitState::Alert);
    o.pursuit = m_pursuit;

    // ---- 6. periodic asynchronous save of what has been learned ----
    if (!m_path.empty()) m_brain.GetLearning()->AutosaveIfDue(m_path, m_clock, 30.0f);
    return o;
}

//==============================================================================
// SIALS Phase 5 - Soldier On strategic profile (AISoldierBrain)
//==============================================================================
AISoldierBrain::AISoldierBrain() : m_brain(StratGame::SoldierOn) {
    // The soldier's own stall watchdog and loiter watch act first; the strategic no-movement check is deliberately patient.
    StratConfig cfg = AIStrategyManager::DefaultConfig(StratGame::SoldierOn);
    cfg.noMoveTime = 10.0f; cfg.moveEpsilon = 1.0f; cfg.timeoutFactor = 4.0f;
    m_brain.Configure(cfg);
}

AISoldierBrain::~AISoldierBrain() { Flush(); }

const wchar_t* AISoldierBrain::CombatName(SoldierCombatState s) {
    static const wchar_t* n[] = { L"Calm", L"Engaged", L"Defending", L"Retreating", L"Extracting" };
    const int i = static_cast<int>(s); return (i >= 0 && i < 5) ? n[i] : L"?";
}

// Soldier class (Rifleman, Assault, Heavy, Recon, Medic, Demolition) -> behavioural archetype.
StratPersonality AISoldierBrain::PersonalityFor(int soldierClass) {
    static const StratArchetype byClass[6] = { StratArchetype::Disciplined, StratArchetype::Aggressive, StratArchetype::Defensive, StratArchetype::Cautious, StratArchetype::Adaptive, StratArchetype::Reckless };
    const int c = (std::min)((std::max)(soldierClass, 0), 5);
    return StratPersonality::Varied(byClass[c], static_cast<uint32_t>(c * 17 + 3), 0.05f);
}

void AISoldierBrain::SetStorageFolder(const std::string& folder) {
    m_dir = folder;
    if (!m_dir.empty() && m_dir.back() != '/' && m_dir.back() != '\\') m_dir += '/';
    m_class = -1;                                            // the next Configure() (re)loads from the new folder
}

void AISoldierBrain::Flush() {
    StratLearningStore* store = m_brain.GetLearning();
    if (store && !m_path.empty() && store->IsDirty()) store->Save(m_path);
}

// Learning is scoped by soldier class (profile), game mode (map) and wave band (difficulty): never shared across scopes.
void AISoldierBrain::Configure(int soldierClass, int mode, int waveBand) {
    if (soldierClass == m_class && mode == m_mode && waveBand == m_band) return;
    Flush();
    m_class = soldierClass; m_mode = mode; m_band = waveBand;
    m_brain.SetPersonality(PersonalityFor(soldierClass));
    m_brain.SetLearningScope(static_cast<uint32_t>(soldierClass + 1), static_cast<uint32_t>(mode), waveBand);
    m_path.clear();
    if (m_dir.empty()) return;
    StratLearningStore* store = m_brain.GetLearning();
    m_path = m_dir + store->DefaultFilename();
    const StratLoadResult r = store->Load(m_path);
    if (r == StratLoadResult::Ok) debug.logLevelMessage(LogLevel::LOG_DEBUG, L"[MasterAI][Learning] Soldier On learning loaded");
    else if (r != StratLoadResult::FileMissing) {
        debug.logLevelMessage(LogLevel::LOG_WARNING, std::wstring(L"[MasterAI][Learning] Soldier On learning file rejected: ") + StratLearningStore::LoadResultName(r));
        std::error_code ec; std::filesystem::rename(m_path, m_path + ".rejected", ec);
    }
}

void AISoldierBrain::OnNewRun() {
    m_brain.Reset();
    for (int i = 0; i < 9; ++i) { m_ids[i] = 0; m_resubmitAt[i] = 0; }
    m_wave = -1; m_lives = -1; m_lastTask = 0; m_seenFailure = StratFailure::None; m_seenFailObj = 0;
}

bool AISoldierBrain::Live(int kind) {
    StratTaskState st; StratEnd end; int step; float progress;
    const uint32_t id = m_ids[kind - 1];
    if (id == 0 || !m_brain.GetObjectiveInfo(id, st, end, step, progress)) return false;
    return st != StratTaskState::Completed && st != StratTaskState::Failed && st != StratTaskState::Cancelled;
}

void AISoldierBrain::Ensure(int kind, const StratInstruction& ins, const StratTaskSpec* steps, int stepCount) {
    if (Live(kind) || m_clock < m_resubmitAt[kind - 1]) return;
    m_ids[kind - 1] = m_brain.SubmitInstruction(ins, steps, stepCount).id;
    m_resubmitAt[kind - 1] = m_clock + 0.5f;
}

// Mission orders (script, squad, player, another agent): validated, prioritised and arbitrated exactly like every other objective.
uint32_t AISoldierBrain::IssueOrder(const SoldierMissionOrder& o) {
    using namespace SoldierOnStrat;
    StratInstruction ins; ins.source = o.source; ins.priority = o.priority; ins.objectiveKind = kObjOrder;
    ins.targetEntity = static_cast<int>(o.kind);                                              // two orders of different kinds are never duplicates of each other
    ins.hasTarget = o.hasTarget; ins.x = o.x; ins.z = o.z; ins.lifetime = o.lifetime; ins.importance = o.importance; ins.urgency = 0.5f; ins.reward = 0.5f; ins.blockTimeout = 0.0f;
    StratTaskSpec s; s.hasTarget = o.hasTarget; s.x = o.x; s.z = o.z; s.estTime = 60.0f; s.exposure = 0.5f; s.successProb = 0.8f;
    switch (o.kind) {
    case SoldierOrderKind::Assault: s.kind = kTaskAssault; s.estTime = 90.0f; break;
    case SoldierOrderKind::Collect: s.kind = kTaskCollect; s.estTime = 40.0f; s.exposure = 0.4f; break;
    case SoldierOrderKind::Extract: s.kind = kTaskAdvance; s.estTime = 60.0f; s.exposure = 0.3f; break;
    case SoldierOrderKind::Defend: s.kind = kTaskDefend; s.estTime = 60.0f; s.exposure = 0.6f; break;
    }
    const StratVerdict v = m_brain.SubmitInstruction(ins, &s, 1);
    return v.ack == StratAck::Rejected ? 0u : v.id;
}
bool AISoldierBrain::CancelOrder(uint32_t id) { return m_brain.CancelInstruction(id); }
bool AISoldierBrain::CompleteOrder(uint32_t id, bool success) { return m_brain.ReportTaskResult(id, success); }

SoldierOrder AISoldierBrain::StepFull(const SoldierFacts& f, float dt) {
    using namespace SoldierOnStrat;
    m_clock += (dt > 0.0f && dt < 0.5f) ? dt : 0.0f;
    auto clamp01 = [](float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); };

    // ---- 1. perception first, so the context already carries the threats ----
    const StratThreatReport rep = m_brain.AssessThreats(f.hostiles, f.hostileCount, f.alliesNearby);

    // ---- 2. the context ----
    const bool died = m_lives >= 0 && f.lives < m_lives;                                                     // a life was lost since the last step
    StratContext c;
    if (rep.overallLevel >= 5) c.flags |= StratFlag::InPursuit;                                              // a survival emergency: retreat (Critical)
    if (died) c.flags |= StratFlag::Incapacitated;                                                           // fails the mission objective once, which teaches it the cost
    if (f.healAvailable && f.hp01 < 0.70f) c.flags |= kFlagHealWanted;
    if (f.healAvailable && f.hp01 < 0.42f) c.flags |= kFlagHealCritical;
    if (f.resupplyAvailable && (f.dry || f.ammo01 < 0.35f)) c.flags |= kFlagResupplyWanted;
    if (f.resupplyAvailable && f.dry) c.flags |= kFlagDry;
    if (f.collectAvailable) c.flags |= kFlagCollectWanted;
    if (f.missionDone) c.flags |= kFlagMissionDone;
    c.threat = clamp01(0.10f * static_cast<float>((std::min)(f.visibleEnemies, 6)) + (f.nearestEnemyDist < 15.0f ? 0.20f : 0.0f));
    c.health = clamp01(f.hp01);
    c.resources = clamp01(0.7f * f.ammo01 + 0.3f * (std::min)(static_cast<float>(f.medkits) / 3.0f, 1.0f));
    c.hasPosition = true; c.x = f.x; c.z = f.z;
    c.expectMoving = !f.holding && (m_lastTask == kTaskAdvance || m_lastTask == kTaskResupply || m_lastTask == kTaskCollect || m_lastTask == kTaskHeal || m_lastTask == kTaskRetreat);

    // ---- 3. the mission (the wave) ----
    StratTaskState ms = StratTaskState::Pending; StratEnd me = StratEnd::None; int mstep = 0; float mprogress = 0;
    bool missionLive = Live(kObjMission) && m_brain.GetObjectiveInfo(m_ids[kObjMission - 1], ms, me, mstep, mprogress);
    if (m_wave != f.wave) {
        // A higher wave number means the previous mission was finished (completed and learned from); anything else just drops it.
        if (missionLive) {
            if (m_wave >= 0 && f.wave > m_wave && !died) { for (int guard = 0; guard < kStratMaxSteps && missionLive; ++guard) { m_brain.ReportTaskResult(m_ids[kObjMission - 1], true); missionLive = m_brain.GetObjectiveInfo(m_ids[kObjMission - 1], ms, me, mstep, mprogress) && ms != StratTaskState::Completed; } }
            else m_brain.CancelInstruction(m_ids[kObjMission - 1]);
        }
        m_ids[kObjMission - 1] = 0; m_resubmitAt[kObjMission - 1] = 0; m_wave = f.wave; missionLive = false;
    }
    {
        StratInstruction ins; ins.source = StratSource::Mission; ins.priority = StratPriority::High; ins.objectiveKind = kObjMission;
        ins.importance = 0.70f; ins.urgency = 0.40f; ins.reward = 0.60f; ins.blockTimeout = 0.0f;
        ins.done.set = kFlagMissionDone; ins.fail.set = StratFlag::Incapacitated;
        StratTaskSpec s[2];
        s[0].kind = kTaskAssault; s[0].estTime = 150.0f; s[0].exposure = 0.7f; s[0].successProb = 0.80f; s[0].resourceCost = 0.30f;
        s[1].kind = kTaskAdvance; s[1].estTime = 45.0f; s[1].exposure = 0.3f; s[1].successProb = 0.90f; s[1].resourceCost = 0.05f;
        Ensure(kObjMission, ins, s, 2);
    }
    missionLive = Live(kObjMission) && m_brain.GetObjectiveInfo(m_ids[kObjMission - 1], ms, me, mstep, mprogress);
    if (missionLive && f.extracting && mstep < 1) m_brain.ReportTaskResult(m_ids[kObjMission - 1], true);     // the objective is met: the way out is the task now

    {   // survival emergency: Critical, cannot be interrupted, waits until the emergency passes
        StratInstruction ins; ins.source = StratSource::Environment; ins.priority = StratPriority::Critical; ins.objectiveKind = kObjRetreat;
        ins.importance = 0.95f; ins.urgency = 1.0f; ins.reward = 0.2f; ins.interruptible = false; ins.blockTimeout = 0.0f;
        ins.pre.set = StratFlag::InPursuit; ins.done.clear = StratFlag::InPursuit;
        StratTaskSpec s; s.kind = kTaskRetreat; s.estTime = 25.0f; s.exposure = 0.2f; s.survivalBenefit = 1.0f; s.successProb = 0.7f; s.minPriority = StratPriority::Critical;
        Ensure(kObjRetreat, ins, &s, 1);
    }
    {   // badly hurt: healing outranks the mission
        StratInstruction ins; ins.source = StratSource::Agent; ins.priority = StratPriority::VeryHigh; ins.objectiveKind = kObjHealCritical;
        ins.importance = 0.9f; ins.urgency = 0.9f; ins.reward = 0.3f; ins.blockTimeout = 0.0f;
        ins.pre.set = kFlagHealCritical; ins.pre.clear = StratFlag::InPursuit; ins.done.clear = kFlagHealCritical;
        StratTaskSpec s; s.kind = kTaskHeal; s.estTime = 30.0f; s.exposure = 0.4f; s.survivalBenefit = 1.0f; s.successProb = 0.85f;
        Ensure(kObjHealCritical, ins, &s, 1);
    }
    {   // dry: no weapon has ammunition, so supplies come before everything but survival
        StratInstruction ins; ins.source = StratSource::Agent; ins.priority = StratPriority::VeryHigh; ins.objectiveKind = kObjResupplyDry;
        ins.importance = 0.85f; ins.urgency = 0.85f; ins.reward = 0.4f; ins.blockTimeout = 0.0f;
        ins.pre.set = kFlagDry; ins.pre.clear = StratFlag::InPursuit; ins.done.clear = kFlagDry;
        StratTaskSpec s; s.kind = kTaskResupply; s.estTime = 40.0f; s.exposure = 0.5f; s.survivalBenefit = 0.7f; s.successProb = 0.8f;
        Ensure(kObjResupplyDry, ins, &s, 1);
    }
    {   // moderately hurt: below the mission, above collecting
        StratInstruction ins; ins.source = StratSource::Agent; ins.priority = StratPriority::Medium; ins.objectiveKind = kObjHeal;
        ins.importance = 0.6f; ins.urgency = 0.5f; ins.reward = 0.3f; ins.blockTimeout = 0.0f;
        ins.pre.set = kFlagHealWanted; ins.pre.clear = StratFlag::InPursuit; ins.done.clear = kFlagHealWanted;
        StratTaskSpec s; s.kind = kTaskHeal; s.estTime = 30.0f; s.exposure = 0.4f; s.survivalBenefit = 0.7f; s.successProb = 0.85f;
        Ensure(kObjHeal, ins, &s, 1);
    }
    {   // running low on ammunition
        StratInstruction ins; ins.source = StratSource::Agent; ins.priority = StratPriority::Medium; ins.objectiveKind = kObjResupply;
        ins.importance = 0.55f; ins.urgency = 0.4f; ins.reward = 0.3f; ins.blockTimeout = 0.0f;
        ins.pre.set = kFlagResupplyWanted; ins.pre.clear = StratFlag::InPursuit; ins.done.clear = kFlagResupplyWanted;
        StratTaskSpec s; s.kind = kTaskResupply; s.estTime = 40.0f; s.exposure = 0.5f; s.successProb = 0.8f;
        Ensure(kObjResupply, ins, &s, 1);
    }
    {   // useful pick-ups (keys, armour, grenades)
        StratInstruction ins; ins.source = StratSource::Agent; ins.priority = StratPriority::Low; ins.objectiveKind = kObjCollect;
        ins.importance = 0.5f; ins.urgency = 0.3f; ins.reward = 0.4f; ins.blockTimeout = 0.0f;
        ins.pre.set = kFlagCollectWanted; ins.pre.clear = StratFlag::InPursuit; ins.done.clear = kFlagCollectWanted;
        StratTaskSpec s; s.kind = kTaskCollect; s.estTime = 40.0f; s.exposure = 0.4f; s.successProb = 0.9f;
        Ensure(kObjCollect, ins, &s, 1);
    }
    {   // nothing else to do: open ended exploration (no estimate, so it never "times out")
        StratInstruction ins; ins.source = StratSource::MasterAI; ins.priority = StratPriority::Background; ins.objectiveKind = kObjExplore;
        ins.importance = 0.3f; ins.urgency = 0.1f; ins.reward = 0.2f; ins.blockTimeout = 0.0f;
        StratTaskSpec s; s.kind = kTaskExplore; s.estTime = 0.0f; s.exposure = 0.4f; s.successProb = 0.9f;
        Ensure(kObjExplore, ins, &s, 1);
    }

    // ---- 4. decide ----
    const StratDecision d = m_brain.Update(c, dt);
    m_lastTask = d.objectiveId != 0 ? d.taskKind : 0;
    m_lives = f.lives;

    SoldierOrder o; o.valid = true; o.decision = d; o.threatLevel = d.threatLevel; o.response = d.response;
    o.missionActive = missionLive;
    switch (m_lastTask) {
    case kTaskHeal: o.focus = SoldierFocus::Heal; break;
    case kTaskResupply: o.focus = SoldierFocus::Resupply; break;
    case kTaskCollect: o.focus = SoldierFocus::Collect; break;
    case kTaskRetreat: o.focus = SoldierFocus::Retreat; break;
    default: o.focus = SoldierFocus::Free; break;                                                            // assault, advance, defend, explore: the game's planner is not restricted
    }
    if (m_lastTask == kTaskRetreat) o.combat = SoldierCombatState::Retreating;
    else if (m_lastTask == kTaskAdvance || f.extracting) o.combat = SoldierCombatState::Extracting;
    else if (d.response == StratResponse::Defend || m_lastTask == kTaskDefend) o.combat = SoldierCombatState::Defending;
    else if (f.visibleEnemies > 0 || rep.anyEngaged) o.combat = SoldierCombatState::Engaged;

    // A newly recognised failure asks the game to drop its current goal.
    if (d.failure == StratFailure::None) { m_seenFailure = StratFailure::None; m_seenFailObj = 0; }
    else {
        o.failure = d.failure; o.recovery = d.recovery;
        if (d.failure != m_seenFailure || d.failureObjectiveId != m_seenFailObj) { o.replan = d.recovery != StratRecovery::HoldCommitment && d.recovery != StratRecovery::None; m_seenFailure = d.failure; m_seenFailObj = d.failureObjectiveId; }
    }
    if (!m_path.empty()) m_brain.GetLearning()->AutosaveIfDue(m_path, m_clock, 30.0f);
    return o;
}

//==============================================================================
// SIALS Phase 6 - predictive intelligence
//==============================================================================
// What to expect if the agent commits to this objective's current task now. With no learned data and no route memory the success
// estimate equals the plan's own figure, so prediction only changes decisions when it has something to add.
StratPrediction AIStrategyManager::Predict(const StratObjective& o, const StratContext& ctx) const {
    const StratTaskSpec& s = o.steps[o.current];
    StratPrediction p; p.valid = true; p.objectiveId = o.ins.id; p.objectiveKind = o.ins.objectiveKind;
    const float rt = StratClamp01(o.ins.riskTolerance + m_mod.riskShift);
    float success = StratClamp01(s.successProb * (1.0f - 0.5f * ctx.threat * (1.0f - rt)));          // danger lowers the odds unless the agent is bold

    // What this agent has learned about this kind of objective (attempts, wins, average time and resources), trusted by experience.
    float learnedTime = 0, learnedRes = 0, trust = 0;
    if (m_row.valid) for (int i = 0; i < kStratQActions; ++i) if (m_row.kinds[i] == o.ins.objectiveKind) {
        const float attempts = static_cast<float>(m_row.attempts[i]);
        if (attempts > 0.0f) {
            trust = attempts / (attempts + 5.0f) * m_cfg.predictionBlend;
            success = success * (1.0f - trust) + m_row.successRate[i] * trust;
            learnedTime = m_row.avgTime[i]; learnedRes = m_row.avgResource[i];
        }
        break;
    }

    // Is the target reachable? A remembered blocked route near it, or repeated failed attempts, make success less likely.
    float tx = 0, tz = 0; bool haveTarget = false;
    if (s.hasTarget) { tx = s.x; tz = s.z; haveTarget = true; } else if (o.ins.hasTarget) { tx = o.ins.x; tz = o.ins.z; haveTarget = true; }
    float nav = 1.0f;
    if (haveTarget && m_mem.IsBlocked(tx, tz, 8.0f, m_time)) nav *= 0.5f;
    nav *= (std::max)(0.3f, 1.0f - 0.15f * static_cast<float>(o.retries));
    p.navFeasibility = nav; p.successProb = StratClamp01(success * nav);

    // Time and resources of the rest of the objective, with the learned averages blended in.
    float later = 0, laterRes = 0;
    for (int i = o.current + 1; i < o.stepCount; ++i) { later += o.steps[i].estTime; laterRes += o.steps[i].resourceCost; }
    p.stepTime = s.estTime * (1.0f - o.progress);
    p.completionTime = p.stepTime + later;
    p.expectedResource = StratClamp01(s.resourceCost * (1.0f - o.progress) + laterRes);
    if (learnedTime > 0.0f) p.completionTime = p.completionTime * (1.0f - trust) + learnedTime * trust;
    if (learnedRes > 0.0f) p.expectedResource = StratClamp01(p.expectedResource * (1.0f - trust) + learnedRes * trust);

    // Damage, interruptions and the cost to everything else that is waiting.
    p.expectedDamage = StratClamp01(ctx.threat * s.exposure * (1.2f - rt));
    int higherPending = 0; float others = 0;
    const int myRank = StratRank(EffectivePriority(o));
    for (int i = 0; i < kStratMaxObjectives; ++i) {
        const StratObjective& q = m_obj[i];
        if (!q.used || q.ins.id == o.ins.id || q.externalHold || !(IsCandidateState(q.state) || q.state == StratTaskState::Blocked)) continue;
        if (IsCandidateState(q.state)) {
            others += q.ins.importance * q.ins.urgency;
            if (StratRank(EffectivePriority(q)) > myRank) ++higherPending;
        }
    }
    const float interruptRate = StratClamp01(o.interruptLeaky / static_cast<float>((std::max)(1, m_cfg.interruptLimit)));
    p.interruptProb = StratClamp01(0.4f * interruptRate + 0.4f * ctx.threat + 0.2f * (std::min)(1.0f, static_cast<float>(higherPending) / 3.0f));
    p.withinHorizon = (std::min)(1.0f, m_cfg.predictionHorizon / (std::max)(1.0f, p.completionTime));
    p.impactOnOthers = StratClamp01(0.5f * others * (std::min)(1.0f, p.completionTime / (std::max)(1.0f, m_cfg.predictionHorizon)));
    p.expectedReward = o.ins.reward * p.successProb;
    p.value = (p.expectedReward - 0.5f * p.expectedDamage - 0.3f * p.expectedResource) * p.withinHorizon;
    return p;
}

bool AIStrategyManager::PredictObjective(uint32_t id, StratPrediction& out) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    const int i = FindSlot(id);
    if (i < 0 || IsTerminal(m_obj[i].state)) return false;
    out = Predict(m_obj[i], m_ctx);
    return true;
}

int AIStrategyManager::PredictAll(StratPrediction* out, int capacity) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!out || capacity <= 0) return 0;
    int n = 0;
    for (int i = 0; i < kStratMaxObjectives && n < capacity; ++i)
        if (m_obj[i].used && !IsTerminal(m_obj[i].state)) out[n++] = Predict(m_obj[i], m_ctx);
    return n;
}

//==============================================================================
// SIALS Phase 6 - team coordination
//==============================================================================
AITeamCoordinator::AITeamCoordinator() {}

bool AITeamCoordinator::AddMember(uint32_t id) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (id == 0) return false;
    for (const MemberRec& m : m_member) if (m.used && m.id == id) return true;
    for (MemberRec& m : m_member) if (!m.used) { m = MemberRec(); m.used = true; m.id = id; m.cursor = m_seq; return true; }       // a new member reads only what is shared from now on
    return false;
}

void AITeamCoordinator::RemoveMember(uint32_t id) {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (MemberRec& m : m_member) if (m.used && m.id == id) m = MemberRec();
    for (ClaimRec& c : m_claim) if (c.used && c.member == id) c = ClaimRec();                     // its claims and assignments go back to the pool
    for (AssignRec& a : m_assign) if (a.used && a.member == id) a = AssignRec();
}

int AITeamCoordinator::MemberCount() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    int n = 0; for (const MemberRec& m : m_member) if (m.used) ++n;
    return n;
}

void AITeamCoordinator::UpdateMember(uint32_t id, float x, float z, float health01, float load01, float now) {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (MemberRec& m : m_member) if (m.used && m.id == id) {
        m.x = x; m.z = z; m.hasPos = std::isfinite(x + z); m.health = StratClamp01(StratSane(health01, 1.0f)); m.load = StratClamp01(StratSane(load01, 0.0f)); m.seen = now;
        return;
    }
}

// How long (seconds) shared information stays useful.
float AITeamCoordinator::Lifetime(TeamMessageKind k) {
    static const float t[] = { 8.0f, 15.0f, 60.0f, 30.0f, 10.0f, 30.0f, 30.0f };
    const int i = static_cast<int>(k); return (i >= 0 && i < 7) ? t[i] : 10.0f;
}

void AITeamCoordinator::Share(const TeamMessage& message) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!std::isfinite(message.x + message.y + message.z + message.value + message.time)) return;
    TeamMessage m = message; m.confidence = StratClamp01(StratSane(m.confidence, 1.0f));
    const int slot = static_cast<int>(m_seq % kTeamMaxMessages);                               // a ring: the oldest message is overwritten
    m_msg[slot] = m; ++m_seq; m_msgSeq[slot] = m_seq; if (m_msgCount < kTeamMaxMessages) ++m_msgCount;
    if (m.kind == TeamMessageKind::Observation || m.kind == TeamMessageKind::Threat) {          // the merged picture: one entry per entity, the newest / most confident wins
        int free = -1, same = -1;
        for (int i = 0; i < kTeamMaxObservations; ++i) { if (!m_obsUsed[i]) { if (free < 0) free = i; } else if (m_obs[i].id == m.id) { same = i; break; } }
        if (same >= 0) { if (m.time >= m_obs[same].time || m.confidence >= m_obs[same].confidence) m_obs[same] = m; }
        else if (free >= 0) { m_obs[free] = m; m_obsUsed[free] = true; }
        else { int weakest = 0; for (int i = 1; i < kTeamMaxObservations; ++i) if (m_obs[i].time < m_obs[weakest].time) weakest = i; m_obs[weakest] = m; }
    }
}

int AITeamCoordinator::Poll(uint32_t member, float now, float minConfidence, TeamMessage* out, int capacity) {
    std::lock_guard<std::mutex> lock(m_mutex);
    MemberRec* me = nullptr; for (MemberRec& m : m_member) if (m.used && m.id == member) me = &m;
    if (!me || !out || capacity <= 0) return 0;
    int n = 0;
    for (int i = 0; i < kTeamMaxMessages && n < capacity; ++i) {                               // slot order is not time order, so pick by sequence
        if (m_msgSeq[i] == 0 || m_msgSeq[i] <= me->cursor || m_msg[i].source == member) continue;
        TeamMessage m = m_msg[i];
        m.confidence *= std::exp(-(std::max)(0.0f, now - m.time) / Lifetime(m.kind));
        if (m.confidence >= minConfidence) out[n++] = m;
    }
    me->cursor = m_seq;
    return n;
}

int AITeamCoordinator::KnownObservations(float now, float minConfidence, TeamMessage* out, int capacity) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!out || capacity <= 0) return 0;
    int n = 0;
    for (int i = 0; i < kTeamMaxObservations && n < capacity; ++i) {
        if (!m_obsUsed[i]) continue;
        TeamMessage m = m_obs[i];
        m.confidence *= std::exp(-(std::max)(0.0f, now - m.time) / Lifetime(m.kind));
        if (m.confidence >= minConfidence) out[n++] = m;
    }
    return n;
}

bool AITeamCoordinator::Claim(uint32_t key, uint32_t member, float now, float ttl) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (key == 0) return true;
    int free = -1;
    for (int i = 0; i < kTeamMaxClaims; ++i) {
        ClaimRec& c = m_claim[i];
        if (c.used && c.key == key) {
            if (c.until > now && c.member != member) return false;                            // somebody else is already on it
            c.member = member; c.until = now + ttl; return true;
        }
        if (free < 0 && (!c.used || c.until <= now)) free = i;
    }
    if (free < 0) return false;
    m_claim[free].used = true; m_claim[free].key = key; m_claim[free].member = member; m_claim[free].until = now + ttl;
    return true;
}

void AITeamCoordinator::Release(uint32_t key, uint32_t member) {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (ClaimRec& c : m_claim) if (c.used && c.key == key && c.member == member) c = ClaimRec();
}

uint32_t AITeamCoordinator::Claimant(uint32_t key, float now) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const ClaimRec& c : m_claim) if (c.used && c.key == key && c.until > now) return c.member;
    return 0;
}

// The best placed member: close to the work, healthy and not overloaded. Distance is only known for members that reported a position.
uint32_t AITeamCoordinator::Assign(const TeamTask& task, float now) {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const ClaimRec& c : m_claim) if (c.used && c.key == task.key && c.until > now) return 0;      // already being done
    const MemberRec* best = nullptr; float bestScore = 1.0e30f;
    for (const MemberRec& m : m_member) {
        if (!m.used || m.load >= 0.95f || m.health < 0.2f) continue;
        const float dist = (task.hasTarget && m.hasPos) ? std::hypot(m.x - task.x, m.z - task.z) : 0.0f;
        const float score = dist / 100.0f + 1.5f * m.load + 0.5f * (1.0f - m.health);
        if (score < bestScore) { bestScore = score; best = &m; }
    }
    if (!best) return 0;
    int slot = -1; for (int i = 0; i < kTeamMaxAssignments; ++i) if (!m_assign[i].used) { slot = i; break; }
    int claim = -1; for (int i = 0; i < kTeamMaxClaims; ++i) if (!m_claim[i].used || m_claim[i].until <= now) { claim = i; break; }
    if (slot < 0 || (claim < 0 && task.key != 0)) return 0;
    m_assign[slot].used = true; m_assign[slot].member = best->id; m_assign[slot].task = task;
    if (task.key != 0) { m_claim[claim].used = true; m_claim[claim].key = task.key; m_claim[claim].member = best->id; m_claim[claim].until = now + 60.0f; }
    return best->id;
}

int AITeamCoordinator::PollAssignments(uint32_t member, TeamTask* out, int capacity) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!out || capacity <= 0) return 0;
    int n = 0;
    for (AssignRec& a : m_assign) if (a.used && a.member == member && n < capacity) { out[n++] = a.task; a = AssignRec(); }
    return n;
}

void AITeamCoordinator::Tick(float now) {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (ClaimRec& c : m_claim) if (c.used && c.until <= now) c = ClaimRec();
    for (int i = 0; i < kTeamMaxObservations; ++i)
        if (m_obsUsed[i] && m_obs[i].confidence * std::exp(-(std::max)(0.0f, now - m_obs[i].time) / Lifetime(m_obs[i].kind)) < 0.05f) m_obsUsed[i] = false;
}

//------------------------------------------------------------------------------
// Manager side of the team
//------------------------------------------------------------------------------
void AIStrategyManager::AttachTeam(AITeamCoordinator* team, uint32_t memberId) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_team = team; m_memberId = memberId;
    if (m_team) m_team->AddMember(memberId);
}
AITeamCoordinator* AIStrategyManager::GetTeam() const { std::lock_guard<std::mutex> lock(m_mutex); return m_team; }

void AIStrategyManager::ShareToTeam(TeamMessageKind kind, int id, float x, float y, float z, float value, float confidence) {
    if (!m_team) return;
    TeamMessage m; m.kind = kind; m.source = m_memberId; m.time = m_time; m.confidence = confidence; m.id = id; m.x = x; m.y = y; m.z = z; m.value = value;
    m_team->Share(m);
}

// Once a second: report this member's state, read what the others shared and fold it into this agent's own memory.
// Information from others is trusted less than own perception (teamTrust) and keeps its fading confidence.
void AIStrategyManager::SyncTeam() {
    if (!m_team) return;
    int live = 0; for (const StratObjective& o : m_obj) if (o.used && !IsTerminal(o.state)) ++live;
    m_team->UpdateMember(m_memberId, m_ctx.x, m_ctx.z, m_ctx.health, static_cast<float>(live) / static_cast<float>(kStratMaxObjectives), m_time);
    m_team->Tick(m_time);
    m_resShareT -= 1.0f;
    if (m_ctx.resources < 0.25f && m_resShareT <= 0.0f) { ShareToTeam(TeamMessageKind::Resource, 0, m_ctx.x, 0, m_ctx.z, m_ctx.resources, 1.0f); m_resShareT = 10.0f; }      // "I am nearly out"
    TeamMessage in[16];
    const int n = m_team->Poll(m_memberId, m_time, 0.1f, in, 16);
    for (int i = 0; i < n; ++i) {
        const TeamMessage& m = in[i]; const float conf = m.confidence * m_cfg.teamTrust;
        switch (m.kind) {
        case TeamMessageKind::Navigation: m_mem.Remember(StratMemoryKind::BlockedRoute, 100000 + static_cast<int>(m.source) * 64 + m.id, m.x, m.y, m.z, m.value, conf, 1.0f, m_time); break;
        case TeamMessageKind::Observation: case TeamMessageKind::Threat: m_mem.Remember(StratMemoryKind::Encounter, m.id, m.x, m.y, m.z, m.value, conf, 0.8f, m_time); break;
        case TeamMessageKind::Assistance: m_mem.Remember(StratMemoryKind::Target, 200000 + static_cast<int>(m.source), m.x, m.y, m.z, m.value, conf, 1.0f, m_time); break;
        default: break;
        }
    }
}

// Turn the tasks the coordinator assigned to this member into ordinary instructions (source Squad): they compete on priority like any
// other objective, so the agent can still react to what is in front of it. Returns how many were accepted.
int AIStrategyManager::ApplyTeamAssignments() {
    AITeamCoordinator* team; uint32_t member;
    { std::lock_guard<std::mutex> lock(m_mutex); team = m_team; member = m_memberId; }
    if (!team) return 0;
    TeamTask tasks[8];
    const int n = team->PollAssignments(member, tasks, 8);
    int accepted = 0;
    for (int i = 0; i < n; ++i) {
        const TeamTask& t = tasks[i];
        StratInstruction ins; ins.source = StratSource::Squad; ins.priority = t.priority; ins.objectiveKind = t.objectiveKind; ins.hasTarget = t.hasTarget; ins.x = t.x; ins.z = t.z;
        ins.lifetime = t.lifetime; ins.importance = t.importance; ins.teamKey = t.key; ins.blockTimeout = 0.0f;
        StratTaskSpec s; s.kind = t.taskKind; s.hasTarget = t.hasTarget; s.x = t.x; s.z = t.z; s.estTime = 60.0f;
        if (SubmitInstruction(ins, &s, 1).ack != StratAck::Rejected) ++accepted;
    }
    return accepted;
}

//==============================================================================
// SIALS Phase 6 - Space Explorer profile (AISpaceBrain)
//==============================================================================
AISpaceBrain::AISpaceBrain() : m_brain(StratGame::SpaceExplorer) {
    // Space is large and ships drift: the no-movement check is very patient and measured in hundreds of metres.
    StratConfig cfg = AIStrategyManager::DefaultConfig(StratGame::SpaceExplorer);
    cfg.noMoveTime = 20.0f; cfg.moveEpsilon = 50.0f; cfg.timeoutFactor = 4.0f;
    m_brain.Configure(cfg);
}
AISpaceBrain::~AISpaceBrain() { Flush(); }

StratPersonality AISpaceBrain::PersonalityFor(int shipProfile) {
    static const StratArchetype byProfile[4] = { StratArchetype::Adaptive, StratArchetype::Cautious, StratArchetype::Aggressive, StratArchetype::Disciplined };
    const int c = (std::min)((std::max)(shipProfile, 0), 3);
    return StratPersonality::Varied(byProfile[c], static_cast<uint32_t>(c * 29 + 7), 0.05f);
}
void AISpaceBrain::SetStorageFolder(const std::string& folder) {
    m_dir = folder; if (!m_dir.empty() && m_dir.back() != '/' && m_dir.back() != '\\') m_dir += '/';
    m_profile = -1;
}
void AISpaceBrain::Flush() { StratLearningStore* st = m_brain.GetLearning(); if (st && !m_path.empty() && st->IsDirty()) st->Save(m_path); }
void AISpaceBrain::Configure(int shipProfile, int faction, int band) {
    if (shipProfile == m_profile && faction == m_faction && band == m_band) return;
    Flush();
    m_profile = shipProfile; m_faction = faction; m_band = band;
    m_brain.SetPersonality(PersonalityFor(shipProfile));
    m_brain.SetLearningScope(static_cast<uint32_t>(shipProfile + 1), static_cast<uint32_t>((std::max)(faction, 0)), band);
    m_path.clear();
    if (m_dir.empty()) return;
    StratLearningStore* st = m_brain.GetLearning();
    m_path = m_dir + st->DefaultFilename();
    const StratLoadResult r = st->Load(m_path);
    if (r != StratLoadResult::Ok && r != StratLoadResult::FileMissing) {
        debug.logLevelMessage(LogLevel::LOG_WARNING, std::wstring(L"[MasterAI][Learning] Space Explorer learning file rejected: ") + StratLearningStore::LoadResultName(r));
        std::error_code ec; std::filesystem::rename(m_path, m_path + ".rejected", ec);
    }
}
void AISpaceBrain::OnNewRun() {
    m_brain.Reset();
    for (int i = 0; i < 6; ++i) { m_ids[i] = 0; m_resubmitAt[i] = 0; }
    m_jobsDone = -1; m_lastTask = 0; m_seenFailure = StratFailure::None; m_seenFailObj = 0;
}
bool AISpaceBrain::Live(int kind) {
    StratTaskState st; StratEnd end; int step; float progress;
    const uint32_t id = m_ids[kind - 1];
    if (id == 0 || !m_brain.GetObjectiveInfo(id, st, end, step, progress)) return false;
    return st != StratTaskState::Completed && st != StratTaskState::Failed && st != StratTaskState::Cancelled;
}
void AISpaceBrain::Ensure(int kind, const StratInstruction& ins, const StratTaskSpec* steps, int stepCount) {
    if (Live(kind) || m_clock < m_resubmitAt[kind - 1]) return;
    m_ids[kind - 1] = m_brain.SubmitInstruction(ins, steps, stepCount).id;
    m_resubmitAt[kind - 1] = m_clock + 0.5f;
}

SpaceOrder AISpaceBrain::StepFull(const SpaceFacts& f, float dt) {
    using namespace SpaceStrat;
    m_clock += (dt > 0.0f && dt < 0.5f) ? dt : 0.0f;
    auto clamp01 = [](float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); };
    const StratThreatReport rep = m_brain.AssessThreats(f.hostiles, f.hostileCount, false);

    StratContext c;
    const float health = clamp01(0.7f * f.hull01 + 0.3f * f.shield01);
    const bool needsRepair = f.haveHaven && (f.hull01 < 0.40f || (f.hull01 < 0.65f && f.shield01 < 0.15f));
    if (rep.overallLevel >= 5) c.flags |= StratFlag::InPursuit;                                  // a survival emergency: retreat (Critical)
    if (f.hasJob) c.flags |= kFlagHasJob;
    if (f.wantsWork) c.flags |= kFlagWantsWork;
    if (f.canExplore) c.flags |= kFlagCanExplore;
    if (needsRepair) c.flags |= kFlagNeedsRepair;
    c.threat = clamp01(0.12f * static_cast<float>((std::min)(f.hostileCount, 6)) + (f.missileInbound ? 0.3f : 0.0f));
    c.health = health; c.resources = clamp01(0.5f * f.energy01 + 0.5f * (std::min)(static_cast<float>(f.missiles) / 6.0f, 1.0f));
    c.hasPosition = true; c.x = f.x; c.z = f.z;
    c.expectMoving = !f.holding && (m_lastTask == kTaskJob || m_lastTask == kTaskSeekWork || m_lastTask == kTaskExplore || m_lastTask == kTaskRepair || m_lastTask == kTaskRetreat);

    // The accepted job: travel, then work once its work is here. A vanished job whose completed count went up is a finished job.
    StratTaskState js = StratTaskState::Pending; StratEnd je = StratEnd::None; int jstep = 0; float jprogress = 0;
    bool jobLive = Live(kObjJob) && m_brain.GetObjectiveInfo(m_ids[kObjJob - 1], js, je, jstep, jprogress);
    if (f.hasJob) {
        StratInstruction ins; ins.source = StratSource::Mission; ins.priority = StratPriority::High; ins.objectiveKind = kObjJob;
        ins.importance = 0.7f; ins.urgency = 0.4f; ins.reward = 0.6f; ins.blockTimeout = 0.0f;
        StratTaskSpec s[2];
        s[0].kind = kTaskJob; s[0].estTime = 240.0f; s[0].exposure = 0.5f; s[0].successProb = 0.85f; s[0].resourceCost = 0.10f;
        s[1].kind = kTaskJob; s[1].estTime = 180.0f; s[1].exposure = 0.6f; s[1].successProb = 0.80f; s[1].resourceCost = 0.20f;
        Ensure(kObjJob, ins, s, 2);
        jobLive = Live(kObjJob) && m_brain.GetObjectiveInfo(m_ids[kObjJob - 1], js, je, jstep, jprogress);
        if (jobLive && f.jobWorkHere && jstep < 1) m_brain.ReportTaskResult(m_ids[kObjJob - 1], true);
    } else if (jobLive) {
        if (m_jobsDone >= 0 && f.jobsCompleted > m_jobsDone) { for (int guard = 0; guard < kStratMaxSteps && jobLive; ++guard) { m_brain.ReportTaskResult(m_ids[kObjJob - 1], true); jobLive = m_brain.GetObjectiveInfo(m_ids[kObjJob - 1], js, je, jstep, jprogress) && js != StratTaskState::Completed; } }
        else m_brain.CancelInstruction(m_ids[kObjJob - 1]);
        m_ids[kObjJob - 1] = 0; m_resubmitAt[kObjJob - 1] = 0; jobLive = false;
    }
    m_jobsDone = f.jobsCompleted;

    {   // survival emergency: Critical, cannot be interrupted
        StratInstruction ins; ins.source = StratSource::Environment; ins.priority = StratPriority::Critical; ins.objectiveKind = kObjRetreat;
        ins.importance = 0.95f; ins.urgency = 1.0f; ins.reward = 0.2f; ins.interruptible = false; ins.blockTimeout = 0.0f;
        ins.pre.set = StratFlag::InPursuit; ins.done.clear = StratFlag::InPursuit;
        StratTaskSpec s; s.kind = kTaskRetreat; s.estTime = 40.0f; s.exposure = 0.2f; s.survivalBenefit = 1.0f; s.successProb = 0.7f; s.minPriority = StratPriority::Critical;
        Ensure(kObjRetreat, ins, &s, 1);
    }
    {   // damaged: a haven (station refit) before anything but survival
        StratInstruction ins; ins.source = StratSource::Agent; ins.priority = StratPriority::VeryHigh; ins.objectiveKind = kObjRepair;
        ins.importance = 0.9f; ins.urgency = 0.8f; ins.reward = 0.3f; ins.blockTimeout = 0.0f;
        ins.pre.set = kFlagNeedsRepair; ins.pre.clear = StratFlag::InPursuit; ins.done.clear = kFlagNeedsRepair;
        StratTaskSpec s; s.kind = kTaskRepair; s.estTime = 120.0f; s.exposure = 0.4f; s.survivalBenefit = 1.0f; s.successProb = 0.85f;
        Ensure(kObjRepair, ins, &s, 1);
    }
    {   // look for work at a station
        StratInstruction ins; ins.source = StratSource::Agent; ins.priority = StratPriority::Medium; ins.objectiveKind = kObjSeekWork;
        ins.importance = 0.55f; ins.urgency = 0.3f; ins.reward = 0.5f; ins.blockTimeout = 0.0f;
        ins.pre.set = kFlagWantsWork; ins.pre.clear = StratFlag::InPursuit; ins.done.clear = kFlagWantsWork;
        StratTaskSpec s; s.kind = kTaskSeekWork; s.estTime = 180.0f; s.exposure = 0.3f; s.successProb = 0.85f;
        Ensure(kObjSeekWork, ins, &s, 1);
    }
    {   // explore unvisited places
        StratInstruction ins; ins.source = StratSource::Agent; ins.priority = StratPriority::Low; ins.objectiveKind = kObjExplore;
        ins.importance = 0.45f; ins.urgency = 0.2f; ins.reward = 0.4f; ins.blockTimeout = 0.0f;
        ins.pre.set = kFlagCanExplore; ins.pre.clear = StratFlag::InPursuit;
        StratTaskSpec s; s.kind = kTaskExplore; s.estTime = 0.0f; s.exposure = 0.4f; s.successProb = 0.9f;
        Ensure(kObjExplore, ins, &s, 1);
    }
    {   // nothing else: patrol (open ended)
        StratInstruction ins; ins.source = StratSource::MasterAI; ins.priority = StratPriority::Background; ins.objectiveKind = kObjPatrol;
        ins.importance = 0.3f; ins.urgency = 0.1f; ins.reward = 0.2f; ins.blockTimeout = 0.0f;
        StratTaskSpec s; s.kind = kTaskPatrol; s.estTime = 0.0f; s.exposure = 0.4f; s.successProb = 0.9f;
        Ensure(kObjPatrol, ins, &s, 1);
    }

    const StratDecision d = m_brain.Update(c, dt);
    m_lastTask = d.objectiveId != 0 ? d.taskKind : 0;
    SpaceOrder o; o.valid = true; o.decision = d; o.threatLevel = d.threatLevel; o.response = d.response;
    switch (m_lastTask) {
    case kTaskJob:      o.focus = SpaceFocus::Job; o.jobScale = 1.5f; o.workScale = 0.4f; o.exploreScale = 0.2f; break;       // a job: stay on it, do not go exploring
    case kTaskSeekWork: o.focus = SpaceFocus::SeekWork; o.jobScale = 1.0f; o.workScale = 1.6f; o.exploreScale = 0.5f; break;
    case kTaskExplore:  o.focus = SpaceFocus::Explore; o.jobScale = 1.0f; o.workScale = 0.6f; o.exploreScale = 1.6f; break;
    case kTaskRepair:   o.focus = SpaceFocus::Repair; o.jobScale = 0.5f; o.workScale = 0.3f; o.exploreScale = 0.0f; o.havenScale = 3.0f; break;
    case kTaskRetreat:  o.focus = SpaceFocus::Retreat; o.jobScale = 0.5f; o.workScale = 0.3f; o.exploreScale = 0.0f; o.havenScale = 3.0f; break;
    default: break;                                                                                                           // patrol: the pilot's own policy, unscaled
    }
    if (d.failure == StratFailure::None) { m_seenFailure = StratFailure::None; m_seenFailObj = 0; }
    else {
        o.failure = d.failure; o.recovery = d.recovery;
        if (d.failure != m_seenFailure || d.failureObjectiveId != m_seenFailObj) { o.replan = d.recovery != StratRecovery::HoldCommitment && d.recovery != StratRecovery::None; m_seenFailure = d.failure; m_seenFailObj = d.failureObjectiveId; }
    }
    if (!m_path.empty()) m_brain.GetLearning()->AutosaveIfDue(m_path, m_clock, 30.0f);
    return o;
}

//==============================================================================
// SIALS Phase 6 - Neon Arena profile (AIArenaBrain)
//==============================================================================
AIArenaBrain::AIArenaBrain() : m_brain(StratGame::NeonArena) {
    // The arena ship never stops for long; a long stall means it is pinned against something.
    StratConfig cfg = AIStrategyManager::DefaultConfig(StratGame::NeonArena);
    cfg.noMoveTime = 6.0f; cfg.moveEpsilon = 1.0f; cfg.timeoutFactor = 4.0f;
    m_brain.Configure(cfg);
    m_brain.SetPersonality(Personality());
}
AIArenaBrain::~AIArenaBrain() { Flush(); }
StratPersonality AIArenaBrain::Personality() { return StratPersonality::Varied(StratArchetype::Adaptive, 5u, 0.03f); }
void AIArenaBrain::SetStorageFolder(const std::string& folder) {
    m_dir = folder; if (!m_dir.empty() && m_dir.back() != '/' && m_dir.back() != '\\') m_dir += '/';
    m_band = -1;
}
void AIArenaBrain::Flush() { StratLearningStore* st = m_brain.GetLearning(); if (st && !m_path.empty() && st->IsDirty()) st->Save(m_path); }
void AIArenaBrain::Configure(int waveBand) {
    if (waveBand == m_band) return;
    Flush();
    m_band = waveBand;
    m_brain.SetLearningScope(1u, 0u, waveBand);
    m_path.clear();
    if (m_dir.empty()) return;
    StratLearningStore* st = m_brain.GetLearning();
    m_path = m_dir + st->DefaultFilename();
    const StratLoadResult r = st->Load(m_path);
    if (r != StratLoadResult::Ok && r != StratLoadResult::FileMissing) {
        debug.logLevelMessage(LogLevel::LOG_WARNING, std::wstring(L"[MasterAI][Learning] Neon Arena learning file rejected: ") + StratLearningStore::LoadResultName(r));
        std::error_code ec; std::filesystem::rename(m_path, m_path + ".rejected", ec);
    }
}
void AIArenaBrain::OnNewRun() {
    m_brain.Reset();
    for (int i = 0; i < 6; ++i) { m_ids[i] = 0; m_resubmitAt[i] = 0; }
    m_waveId = 0; m_wave = -1; m_class = -1; m_lives = -1; m_lastTask = 0; m_bombCool = 0; m_seenFailure = StratFailure::None; m_seenFailObj = 0;
}
bool AIArenaBrain::Live(int kind) {
    StratTaskState st; StratEnd end; int step; float progress;
    const uint32_t id = m_ids[kind - 1];
    if (id == 0 || !m_brain.GetObjectiveInfo(id, st, end, step, progress)) return false;
    return st != StratTaskState::Completed && st != StratTaskState::Failed && st != StratTaskState::Cancelled;
}
void AIArenaBrain::Ensure(int kind, const StratInstruction& ins, const StratTaskSpec* steps, int stepCount) {
    if (Live(kind) || m_clock < m_resubmitAt[kind - 1]) return;
    m_ids[kind - 1] = m_brain.SubmitInstruction(ins, steps, stepCount).id;
    m_resubmitAt[kind - 1] = m_clock + 0.5f;
}

ArenaOrder AIArenaBrain::StepFull(const ArenaFacts& f, float dt) {
    using namespace ArenaStrat;
    m_clock += (dt > 0.0f && dt < 0.5f) ? dt : 0.0f;
    m_bombCool = (std::max)(0.0f, m_bombCool - ((dt > 0.0f && dt < 0.5f) ? dt : 0.0f));
    auto clamp01 = [](float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); };
    const StratThreatReport rep = m_brain.AssessThreats(f.hostiles, f.hostileCount, false);
    const bool died = m_lives >= 0 && f.lives < m_lives;

    StratContext c;
    const float health = clamp01(static_cast<float>(f.lives) / 3.0f);                          // lives are the arena ship's hit points
    const bool pressure = f.crowd >= 3 || f.closestFoe < 3.5f || f.sniperCharging;
    if (rep.overallLevel >= 5) c.flags |= StratFlag::InPursuit;                               // survival emergency
    if (died) c.flags |= StratFlag::Incapacitated;                                            // fails the wave objective once, which teaches its cost
    if (f.geomNear) c.flags |= kFlagGeomNear;
    if (pressure) c.flags |= kFlagPressure;
    if (f.objectiveDone) c.flags |= kFlagObjDone;
    c.threat = clamp01(0.12f * static_cast<float>((std::min)(f.crowd, 6)) + (f.closestFoe < 3.5f ? 0.3f : 0.0f));
    c.health = health; c.resources = clamp01(static_cast<float>(f.bombs) / 3.0f);
    c.hasPosition = true; c.x = f.x; c.z = f.z; c.expectMoving = false;                       // the arena ship hovers and circles: movement is not a progress signal here

    // The wave's objective (hunt / collect / survive). A new wave finishes the last one; losing a life fails it; a changed objective class replaces it.
    StratTaskState ws = StratTaskState::Pending; StratEnd we = StratEnd::None; int wstep = 0; float wprogress = 0;
    bool waveLive = m_waveId != 0 && m_brain.GetObjectiveInfo(m_waveId, ws, we, wstep, wprogress) && ws != StratTaskState::Completed && ws != StratTaskState::Failed && ws != StratTaskState::Cancelled;
    if (m_wave != f.wave || m_class != f.objectiveClass) {
        if (waveLive) {
            if (m_wave >= 0 && f.wave > m_wave && !died) { m_brain.ReportTaskResult(m_waveId, true); }
            else m_brain.CancelInstruction(m_waveId);
        }
        m_waveId = 0; m_wave = f.wave; m_class = f.objectiveClass; waveLive = false;
    }
    if (m_waveId != 0 && !waveLive) m_waveId = 0;                                               // it ended (done flag, a lost life): a fresh one follows
    if (m_waveId == 0 && !f.objectiveDone && m_clock >= m_resubmitAt[0]) {
        const int kind = f.objectiveClass == 1 ? kObjCollect : (f.objectiveClass == 2 ? kObjSurvive : kObjHunt);
        const int task = f.objectiveClass == 1 ? kTaskCollect : (f.objectiveClass == 2 ? kTaskSurvive : kTaskHunt);
        StratInstruction ins; ins.source = StratSource::Mission; ins.priority = StratPriority::High; ins.objectiveKind = kind;
        ins.importance = 0.7f; ins.urgency = 0.4f; ins.reward = 0.6f; ins.blockTimeout = 0.0f;
        ins.done.set = kFlagObjDone; ins.fail.set = StratFlag::Incapacitated;
        StratTaskSpec s; s.kind = task; s.estTime = 120.0f; s.exposure = f.objectiveClass == 2 ? 0.3f : 0.7f; s.successProb = 0.8f;
        m_waveId = m_brain.SubmitInstruction(ins, &s, 1).id; m_resubmitAt[0] = m_clock + 0.5f;
    }
    if (m_waveId != 0) m_brain.ReportProgress(m_waveId, f.objectiveProgress01);

    {   // grab geoms that are close (always worth it)
        StratInstruction ins; ins.source = StratSource::Agent; ins.priority = StratPriority::Medium; ins.objectiveKind = kObjGeoms;
        ins.importance = 0.55f; ins.urgency = 0.4f; ins.reward = 0.4f; ins.blockTimeout = 0.0f;
        ins.pre.set = kFlagGeomNear; ins.pre.clear = kFlagPressure; ins.done.clear = kFlagGeomNear;
        StratTaskSpec s; s.kind = kTaskGeoms; s.estTime = 8.0f; s.exposure = 0.4f; s.successProb = 0.9f;
        Ensure(kObjGeoms, ins, &s, 1);
    }
    {   // pressure: break away before anything else but an emergency
        StratInstruction ins; ins.source = StratSource::Environment; ins.priority = StratPriority::VeryHigh; ins.objectiveKind = kObjEvade;
        ins.importance = 0.85f; ins.urgency = 0.9f; ins.reward = 0.2f; ins.blockTimeout = 0.0f;
        ins.pre.set = kFlagPressure; ins.pre.clear = StratFlag::InPursuit; ins.done.clear = kFlagPressure;
        StratTaskSpec s; s.kind = kTaskEvade; s.estTime = 6.0f; s.exposure = 0.3f; s.survivalBenefit = 0.8f; s.successProb = 0.8f;
        Ensure(kObjEvade, ins, &s, 1);
    }
    {   // emergency: Critical, cannot be interrupted
        StratInstruction ins; ins.source = StratSource::Environment; ins.priority = StratPriority::Critical; ins.objectiveKind = kObjRetreat;
        ins.importance = 0.95f; ins.urgency = 1.0f; ins.reward = 0.2f; ins.interruptible = false; ins.blockTimeout = 0.0f;
        ins.pre.set = StratFlag::InPursuit; ins.done.clear = StratFlag::InPursuit;
        StratTaskSpec s; s.kind = kTaskEvade; s.estTime = 8.0f; s.exposure = 0.2f; s.survivalBenefit = 1.0f; s.successProb = 0.7f; s.minPriority = StratPriority::Critical;
        Ensure(kObjRetreat, ins, &s, 1);
    }

    const StratDecision d = m_brain.Update(c, dt);
    m_lastTask = d.objectiveId != 0 ? d.taskKind : 0;
    m_lives = f.lives;
    ArenaOrder o; o.valid = true; o.decision = d; o.threatLevel = d.threatLevel; o.response = d.response;
    switch (m_lastTask) {
    case kTaskCollect: case kTaskGeoms: o.focus = ArenaFocus::Collect; break;
    case kTaskSurvive: o.focus = ArenaFocus::Survive; break;
    case kTaskEvade: o.focus = ArenaFocus::Evade; break;
    default: o.focus = ArenaFocus::Hunt; break;
    }
    // Bombs: when crowded in beyond what this personality tolerates, or when in a survival emergency with enemies on top of it.
    const StratPersonality p = m_brain.GetPersonality();
    const int crowdLimit = (std::min)((std::max)(static_cast<int>(std::lround(5.0f + (p.aggression - 0.5f) * 4.0f - (p.caution - 0.5f) * 4.0f)), 3), 7);
    if (f.bombs > 0 && m_bombCool <= 0.0f && (f.crowd >= crowdLimit || (rep.overallLevel >= 5 && f.closestFoe < 6.0f))) { o.bomb = true; m_bombCool = 1.5f; }
    if (d.failure == StratFailure::None) { m_seenFailure = StratFailure::None; m_seenFailObj = 0; }
    else {
        o.failure = d.failure; o.recovery = d.recovery;
        if (d.failure != m_seenFailure || d.failureObjectiveId != m_seenFailObj) { o.replan = d.recovery != StratRecovery::HoldCommitment && d.recovery != StratRecovery::None; m_seenFailure = d.failure; m_seenFailObj = d.failureObjectiveId; }
    }
    if (!m_path.empty()) m_brain.GetLearning()->AutosaveIfDue(m_path, m_clock, 30.0f);
    return o;
}

//==============================================================================
// SIALS Phase 7 - hybrid planning: GOAP search, HTN decomposition, behaviour trees
//==============================================================================
bool AIStrategicPlanner::SetActions(const StratAction* actions, int count) {
    if (!actions || count < 0 || count > kPlanMaxActions) return false;
    for (int i = 0; i < count; ++i) for (int j = i + 1; j < count; ++j) if (actions[i].id == actions[j].id) return false;       // ids are unique
    for (int i = 0; i < count; ++i) m_action[i] = actions[i];
    m_nActions = count; return true;
}
bool AIStrategicPlanner::SetMethods(const StratMethod* methods, int count) {
    if (!methods || count < 0 || count > kPlanMaxMethods) return false;
    for (int i = 0; i < count; ++i) if (methods[i].compound < 1 || methods[i].subCount < 0 || methods[i].subCount > kPlanMaxSubtasks) return false;
    for (int i = 0; i < count; ++i) m_method[i] = methods[i];
    m_nMethods = count; return true;
}
int AIStrategicPlanner::IndexOfId(int actionId) const { for (int i = 0; i < m_nActions; ++i) if (m_action[i].id == actionId) return i; return -1; }

// GOAP: uniform cost search over the 32 bit world state. Each node is (state, cost, depth, parent, action); the open list is a plain scan over at
// most `nodeBudget` nodes, so the work is bounded and nothing is allocated. Banned actions (by library index) are never used: that is how an
// alternative plan is found after one has failed.
StratPlan AIStrategicPlanner::PlanGoap(uint32_t flags, const StratCondition& goal, uint32_t bannedMask, int maxDepth, int nodeBudget) const {
    StratPlan plan;
    if (!goal.Defined() || m_nActions == 0) return plan;
    struct Node { uint32_t state; float g; int depth, parent, action; bool closed; };
    Node n[kPlanMaxNodes]; int count = 0;
    maxDepth = (std::min)((std::max)(maxDepth, 1), kPlanMaxDepth); nodeBudget = (std::min)((std::max)(nodeBudget, 1), kPlanMaxNodes);
    n[count++] = { flags, 0.0f, 0, -1, -1, false };
    for (;;) {
        int cur = -1; float best = 1.0e30f;                                                    // the cheapest open node
        for (int i = 0; i < count; ++i) if (!n[i].closed && n[i].g < best) { best = n[i].g; cur = i; }
        if (cur < 0) break;
        n[cur].closed = true;
        if (goal.Met(n[cur].state)) {
            plan.found = true; plan.cost = n[cur].g; plan.nodes = count;
            int chain[kPlanMaxDepth]; int len = 0;
            for (int i = cur; n[i].parent >= 0 && len < kPlanMaxDepth; i = n[i].parent) chain[len++] = n[i].action;
            for (int k = 0; k < len; ++k) { plan.actionIdx[k] = chain[len - 1 - k]; plan.actionId[k] = m_action[plan.actionIdx[k]].id; }
            plan.count = len; return plan;
        }
        if (n[cur].depth >= maxDepth) continue;
        for (int a = 0; a < m_nActions; ++a) {
            if ((bannedMask & (1u << a)) || !m_action[a].pre.Met(n[cur].state)) continue;
            const uint32_t next = (n[cur].state | m_action[a].effectSet) & ~m_action[a].effectClear;
            if (next == n[cur].state) continue;                                                // an action that changes nothing is never useful
            const float g = n[cur].g + (std::max)(0.01f, m_action[a].cost);
            bool known = false;
            for (int i = 0; i < count; ++i) if (n[i].state == next && n[i].g <= g) { known = true; break; }
            if (known) continue;
            if (count >= nodeBudget) { plan.budgetHit = true; continue; }
            n[count++] = { next, g, n[cur].depth + 1, cur, a, false };
        }
    }
    plan.nodes = count;
    return plan;
}

// HTN: expand a compound task by trying its applicable methods in order of preference; a method fails when any subtask cannot be expanded
// (then the next method is tried, restoring the state). Subtasks are primitive actions (id >= 0) or compound tasks (negative).
bool AIStrategicPlanner::Expand(int task, uint32_t& flags, uint32_t banned, int depth, int maxDepth, StratPlan& out) const {
    if (task >= 0) {
        const int a = IndexOfId(task);
        if (a < 0 || (banned & (1u << a)) || !m_action[a].pre.Met(flags) || out.count >= kPlanMaxDepth) return false;
        out.actionIdx[out.count] = a; out.actionId[out.count] = m_action[a].id; ++out.count; out.cost += m_action[a].cost;
        flags = (flags | m_action[a].effectSet) & ~m_action[a].effectClear;
        return true;
    }
    if (depth >= maxDepth) return false;
    int order[kPlanMaxMethods]; int n = 0;
    for (int i = 0; i < m_nMethods; ++i) if (m_method[i].compound == -task) {
        int p = n; while (p > 0 && m_method[order[p - 1]].preference < m_method[i].preference) { order[p] = order[p - 1]; --p; }
        order[p] = i; ++n;
    }
    for (int k = 0; k < n; ++k) {
        const StratMethod& m = m_method[order[k]];
        if (!m.when.Met(flags)) continue;
        const uint32_t savedFlags = flags; const int savedCount = out.count; const float savedCost = out.cost;
        bool ok = true;
        for (int s = 0; s < m.subCount && ok; ++s) ok = Expand(m.sub[s], flags, banned, depth + 1, maxDepth, out);
        if (ok) return true;
        flags = savedFlags; out.count = savedCount; out.cost = savedCost;                          // back out and try the next method
    }
    return false;
}
StratPlan AIStrategicPlanner::Decompose(int compound, uint32_t flags, uint32_t bannedMask, int maxDepth) const {
    StratPlan plan;
    if (compound < 1) return plan;
    uint32_t state = flags;
    plan.found = Expand(-compound, state, bannedMask, 0, (std::max)(maxDepth, 1), plan) && plan.count > 0;
    if (!plan.found) { plan.count = 0; plan.cost = 0; }
    return plan;
}
int AIStrategicPlanner::BuildSteps(const StratPlan& plan, StratTaskSpec* out, int capacity) const {
    const int n = (std::min)(plan.count, capacity);
    for (int i = 0; i < n; ++i) {
        const StratAction& a = m_action[plan.actionIdx[i]];
        out[i] = StratTaskSpec(); out[i].kind = a.taskKind; out[i].estTime = a.estTime; out[i].exposure = a.exposure; out[i].successProb = a.successProb; out[i].resourceCost = a.resourceCost;
    }
    return n;
}

int StratBehaviourTree::AddNode(const StratBtNode& node) {
    if (m_n >= kBtMaxNodes || node.childCount < 0 || node.childCount > kBtMaxChildren) return -1;
    m_node[m_n] = node; return m_n++;
}
StratBtStatus StratBehaviourTree::Tick(const StratContext& c, const StratDecision& d, StratBtAction action, void* user) const {
    if (m_n == 0) return StratBtStatus::Succeeded;                                                  // an empty tree never objects
    return Eval(0, c, d, action, user, 0);
}
StratBtStatus StratBehaviourTree::Eval(int index, const StratContext& c, const StratDecision& d, StratBtAction a, void* user, int depth) const {
    if (index < 0 || index >= m_n || depth > 8) return StratBtStatus::Failure;
    const StratBtNode& nd = m_node[index];
    switch (nd.type) {
    case StratBtType::Condition: return nd.cond.Met(c.flags) ? StratBtStatus::Succeeded : StratBtStatus::Failure;
    case StratBtType::Action: return a ? a(user, nd.actionId, c, d) : StratBtStatus::Succeeded;
    case StratBtType::Inverter: {
        if (nd.childCount < 1) return StratBtStatus::Failure;
        const StratBtStatus s = Eval(nd.child[0], c, d, a, user, depth + 1);
        return s == StratBtStatus::Running ? s : (s == StratBtStatus::Succeeded ? StratBtStatus::Failure : StratBtStatus::Succeeded);
    }
    case StratBtType::Selector:                                                                   // the first child that does not fail
        for (int i = 0; i < nd.childCount; ++i) { const StratBtStatus s = Eval(nd.child[i], c, d, a, user, depth + 1); if (s != StratBtStatus::Failure) return s; }
        return StratBtStatus::Failure;
    default:                                                                                      // Sequence: the first child that does not succeed
        for (int i = 0; i < nd.childCount; ++i) { const StratBtStatus s = Eval(nd.child[i], c, d, a, user, depth + 1); if (s != StratBtStatus::Succeeded) return s; }
        return StratBtStatus::Succeeded;
    }
}

//==============================================================================
// SIALS Phase 7 - manager: planning, replanning, optimisation, observations, config, external instructions, diagnostics
//==============================================================================
void AIStrategyManager::SetPlanner(const AIStrategicPlanner* planner) { std::lock_guard<std::mutex> lock(m_mutex); m_planner = planner; }

// Plan a goal (GOAP) or a compound task (HTN) from the last known world flags and submit the resulting steps. The objective remembers its plan so
// that, when its task keeps failing, it can look for ANOTHER way to the same goal (TryReplan) instead of simply failing.
StratVerdict AIStrategyManager::SubmitGoal(const StratInstruction& in, const StratCondition& goal, int compound, int maxDepth) {
    StratVerdict v;
    const AIStrategicPlanner* planner; uint32_t flags; int depth, nodes;
    { std::lock_guard<std::mutex> lock(m_mutex); planner = m_planner; flags = m_ctx.flags; depth = maxDepth > 0 ? maxDepth : m_cfg.planDepth; nodes = m_cfg.planNodeBudget; }
    if (!planner) { v.reason = StratReject::Invalid; return v; }
    const StratPlan plan = compound > 0 ? planner->Decompose(compound, flags, 0, depth) : planner->PlanGoap(flags, goal, 0, depth, nodes);
    if (!plan.found || plan.count == 0) {
        std::lock_guard<std::mutex> lock(m_mutex); ++m_stats.rejected; Log(L"Planner", L"No plan reaches the goal"); v.reason = StratReject::Invalid; return v;
    }
    StratTaskSpec steps[kPlanMaxDepth]; const int n = planner->BuildSteps(plan, steps, kPlanMaxDepth);
    StratInstruction ins = in; if (goal.Defined()) ins.done = goal;
    v = SubmitInstruction(ins, steps, n);
    if (v.ack != StratAck::Rejected) {
        std::lock_guard<std::mutex> lock(m_mutex);
        const int i = FindSlot(v.id);
        if (i >= 0) { StratObjective& o = m_obj[i]; o.planned = true; o.compound = compound; o.planCount = n; for (int k = 0; k < n; ++k) o.planIdx[k] = static_cast<int8_t>(plan.actionIdx[k]); }
        Log(L"Planner", L"Plan of " + std::to_wstring(n) + L" tasks selected for objective " + std::to_wstring(v.id) + L" (cost " + std::to_wstring(plan.cost) + L")");
    }
    return v;
}

// A planned objective whose task keeps failing: exclude the action that failed and look for an alternative plan within the planning budget.
// A new plan replaces the remaining tasks; no alternative means the objective fails as before.
bool AIStrategyManager::TryReplan(int index) {
    StratObjective& o = m_obj[index];
    if (!o.planned || !m_planner || o.replans >= m_cfg.maxReplans) return false;
    if (o.current < o.planCount && o.planIdx[o.current] >= 0) o.banned |= 1u << o.planIdx[o.current];
    Log(L"Planner", L"Evaluating alternative plans for objective " + std::to_wstring(o.ins.id));
    const StratPlan plan = o.compound > 0 ? m_planner->Decompose(o.compound, m_ctx.flags, o.banned, m_cfg.planDepth)
                                          : m_planner->PlanGoap(m_ctx.flags, o.ins.done, o.banned, m_cfg.planDepth, m_cfg.planNodeBudget);
    if (!plan.found || plan.count == 0) { Log(L"Planner", L"No alternative plan"); return false; }
    StratTaskSpec steps[kPlanMaxDepth]; const int n = m_planner->BuildSteps(plan, steps, kPlanMaxDepth);
    for (int i = 0; i < n; ++i) { o.steps[i] = steps[i]; o.stepState[i] = StratTaskState::Pending; o.planIdx[i] = static_cast<int8_t>(plan.actionIdx[i]); }
    o.stepCount = n; o.planCount = n; o.current = 0; o.progress = 0; o.stepExecuted = 0; o.stepStarted = false; o.retries = 0;
    o.stepState[0] = StratTaskState::Ready; o.state = StratTaskState::Ready; ++o.replans; ++m_stats.replans;
    for (uint8_t& fc : o.failureCount) fc = 0;
    Log(L"Planner", L"Selected replacement plan of " + std::to_wstring(n) + L" tasks");
    m_replan.store(true);
    return true;
}

void AIStrategyManager::SetBehaviourTree(const StratBehaviourTree* tree, StratBtAction action, void* user) {
    std::lock_guard<std::mutex> lock(m_mutex); m_bt = tree; m_btAction = action; m_btUser = user;
}
void AIStrategyManager::SetLod(StratLod lod) { std::lock_guard<std::mutex> lock(m_mutex); m_lod = lod; }
StratLod AIStrategyManager::GetLod() const { std::lock_guard<std::mutex> lock(m_mutex); return m_lod; }
void AIStrategyManager::SetBudget(StratEvalBudget* budget) { std::lock_guard<std::mutex> lock(m_mutex); m_budget = budget; }
size_t AIStrategyManager::MemoryBytes() const { return sizeof(*this); }     // everything is fixed size: objectives, memory, the manager's own learning store

// Observations of the environment (what is known, where, when, how sure, visible or not, what happened around it).
void AIStrategyManager::Observe(const StratObservation& obs) {
    std::lock_guard<std::mutex> lock(m_mutex);
    StratMemoryEntry e; e.kind = StratMemoryKind::Observation; e.id = obs.id; e.x = obs.x; e.y = obs.y; e.z = obs.z;
    e.confidence = obs.confidence; e.relevance = 1.0f; e.time = obs.time < 0.0f ? m_time : obs.time;
    e.classification = static_cast<uint8_t>(obs.cls); e.visible = obs.visible; e.events = obs.events;
    m_mem.RememberEntry(e, m_time);
}

//------------------------------------------------------------------------------
// Configuration as JSON (a profile can be tuned without a rebuild); every value goes through Configure(), which clamps it
//------------------------------------------------------------------------------
namespace {
    template <class F> void StratConfigVisit(StratConfig& c, F&& f) {
        f("wImportance", c.wImportance); f("wUrgency", c.wUrgency); f("wSuccess", c.wSuccess); f("wReward", c.wReward); f("wSurvival", c.wSurvival);
        f("wCost", c.wCost); f("wRisk", c.wRisk); f("wTime", c.wTime); f("wAuthority", c.wAuthority); f("bandWeight", c.bandWeight);
        f("agingRate", c.agingRate); f("agingMax", c.agingMax); f("hysteresis", c.hysteresis); f("minExecute", c.minExecute); f("switchCooldown", c.switchCooldown);
        f("evalInterval", c.evalInterval); f("retryLimit", c.retryLimit); f("retryCooldown", c.retryCooldown); f("blockedTimeout", c.blockedTimeout); f("timeHorizon", c.timeHorizon);
        f("logging", c.logging); f("noMoveTime", c.noMoveTime); f("moveEpsilon", c.moveEpsilon); f("failureWindow", c.failureWindow); f("timeoutFactor", c.timeoutFactor);
        f("navRequestLimit", c.navRequestLimit); f("collisionLimit", c.collisionLimit); f("actionFailLimit", c.actionFailLimit); f("interruptLimit", c.interruptLimit);
        f("conflictLimit", c.conflictLimit); f("escalationLimit", c.escalationLimit); f("categoryCooldown", c.categoryCooldown); f("recoveryHold", c.recoveryHold);
        f("penaltyAmount", c.penaltyAmount); f("penaltyDecayTime", c.penaltyDecayTime); f("predictionBlend", c.predictionBlend); f("predictionHorizon", c.predictionHorizon);
        f("wImpact", c.wImpact); f("wInterrupt", c.wInterrupt); f("teamTrust", c.teamTrust);
        f("planDepth", c.planDepth); f("planNodeBudget", c.planNodeBudget); f("maxReplans", c.maxReplans); f("evalBudgetMicros", c.evalBudgetMicros); f("throttleMax", c.throttleMax);
    }
    template <class F> void StratThreatVisit(StratThreatConfig& t, F&& f) {
        f("wHostility", t.wHostility); f("wEngaged", t.wEngaged); f("wDifficulty", t.wDifficulty); f("wDamage", t.wDamage); f("wElite", t.wElite); f("wMission", t.wMission);
        f("wVulnerability", t.wVulnerability); f("wProximity", t.wProximity); f("targetMinHold", t.targetMinHold); f("switchMargin", t.switchMargin);
        f("emergencyHealth", t.emergencyHealth); f("confidenceMin", t.confidenceMin); f("engageThreshold", t.engageThreshold); f("responseHold", t.responseHold); f("staleTime", t.staleTime);
    }
}

std::string AIStrategyManager::ExportConfigJson() const {
    StratConfig c; { std::lock_guard<std::mutex> lock(m_mutex); c = m_cfg; }
    nlohmann::json j, t;
    j["schema"] = "cpge-sials-config/1";
    StratConfigVisit(c, [&](const char* n, auto& v) { j[n] = v; });
    StratThreatVisit(c.threat, [&](const char* n, auto& v) { t[n] = v; });
    t["levelCut"] = nlohmann::json::array({ c.threat.levelCut[0], c.threat.levelCut[1], c.threat.levelCut[2], c.threat.levelCut[3] });
    t["targetPolicy"] = static_cast<int>(c.threat.targetPolicy);
    j["threat"] = t;
    return j.dump(2);
}

bool AIStrategyManager::ImportConfigJson(const std::string& text) {
    nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object() || !j.contains("schema") || !j["schema"].is_string() || j["schema"].get<std::string>() != "cpge-sials-config/1") return false;
    StratConfig c; { std::lock_guard<std::mutex> lock(m_mutex); c = m_cfg; }                  // keys that are absent keep their current value
    auto apply = [](const nlohmann::json& src, const char* n, auto& v) {
        const auto it = src.find(n); if (it == src.end()) return;
        using T = std::decay_t<decltype(v)>;
        if constexpr (std::is_same_v<T, bool>) { if (it->is_boolean()) v = it->template get<bool>(); }
        else if (it->is_number()) v = static_cast<T>(it->template get<double>());
    };
    StratConfigVisit(c, [&](const char* n, auto& v) { apply(j, n, v); });
    if (j.contains("threat") && j["threat"].is_object()) {
        const nlohmann::json& t = j["threat"];
        StratThreatVisit(c.threat, [&](const char* n, auto& v) { apply(t, n, v); });
        if (t.contains("levelCut") && t["levelCut"].is_array() && t["levelCut"].size() == 4) for (int i = 0; i < 4; ++i) if (t["levelCut"][i].is_number()) c.threat.levelCut[i] = t["levelCut"][i].get<float>();
        if (t.contains("targetPolicy") && t["targetPolicy"].is_number_integer()) c.threat.targetPolicy = static_cast<uint8_t>((std::min)((std::max)(t["targetPolicy"].get<int>(), 0), 4));
    }
    Configure(c);                                                                              // clamps every value
    return true;
}

//------------------------------------------------------------------------------
// External (for example language model) instructions: strict schema, permitted-action registry, audit record before dispatch
//------------------------------------------------------------------------------
StratExtResult AIStrategyManager::ValidateExternalInstruction(const std::string& text, const StratActionRegistry& reg, StratInstruction& out, StratTaskSpec* steps, int capacity, int& stepCount) {
    stepCount = 0;
    nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return StratExtResult::ParseError;
    static const char* const kTop[] = { "schema", "kind", "priority", "importance", "urgency", "reward", "riskTolerance", "x", "z", "hasTarget", "lifetime", "steps" };
    static const char* const kStep[] = { "kind", "estTime", "exposure", "successProb", "resourceCost" };
    auto known = [](const nlohmann::json& o, const char* const* list, int n) { for (auto it = o.begin(); it != o.end(); ++it) { bool ok = false; for (int i = 0; i < n; ++i) if (it.key() == list[i]) ok = true; if (!ok) return false; } return true; };
    if (!known(j, kTop, 12)) return StratExtResult::SchemaError;                               // unknown keys are refused, not ignored
    try {
        if (j.at("schema").get<std::string>() != "cpge-sials-instruction/1") return StratExtResult::SchemaError;
        auto number = [](const nlohmann::json& o, const char* key, double fallback, double lo, double hi) -> double {
            const auto it = o.find(key); if (it == o.end()) return fallback;
            if (!it->is_number()) throw StratExtResult::SchemaError;
            const double v = it->get<double>(); if (!std::isfinite(v) || v < lo || v > hi) throw StratExtResult::RangeError;
            return v;
        };
        const int kind = j.at("kind").get<int>();
        if (kind < 0 || kind > 31) return StratExtResult::RangeError;
        if (!(reg.objectiveKinds & (1u << (static_cast<uint32_t>(kind) & 31u)))) return StratExtResult::NotPermitted;
        static const char* const kPrio[] = { "Background", "Low", "Medium", "High", "VeryHigh", "Critical" };
        int prio = 2;
        if (j.contains("priority")) {
            if (!j["priority"].is_string()) return StratExtResult::SchemaError;
            prio = -1; for (int i = 0; i < 6; ++i) if (j["priority"].get<std::string>() == kPrio[i]) prio = i;
            if (prio < 0) return StratExtResult::SchemaError;
        }
        if (prio > static_cast<int>(reg.maxPriority)) return StratExtResult::NotPermitted;     // an external source can never claim top priority
        StratInstruction ins;
        ins.source = StratSource::Dialogue;                                                    // always the lowest-authority source: the sender cannot choose it
        ins.priority = static_cast<StratPriority>(prio); ins.objectiveKind = kind;
        ins.importance = static_cast<float>(number(j, "importance", 0.5, 0.0, 1.0)); ins.urgency = static_cast<float>(number(j, "urgency", 0.3, 0.0, 1.0));
        ins.reward = static_cast<float>(number(j, "reward", 0.5, 0.0, 1.0)); ins.riskTolerance = static_cast<float>(number(j, "riskTolerance", 0.5, 0.0, 1.0));
        ins.x = static_cast<float>(number(j, "x", 0.0, -1.0e7, 1.0e7)); ins.z = static_cast<float>(number(j, "z", 0.0, -1.0e7, 1.0e7));
        if (j.contains("hasTarget")) { if (!j["hasTarget"].is_boolean()) return StratExtResult::SchemaError; ins.hasTarget = j["hasTarget"].get<bool>(); }
        ins.lifetime = static_cast<float>(number(j, "lifetime", 0.0, 0.0, reg.maxLifetime)); ins.blockTimeout = 30.0f;
        const nlohmann::json& arr = j.at("steps");
        if (!arr.is_array() || arr.empty() || static_cast<int>(arr.size()) > (std::min)(reg.maxSteps, (std::min)(capacity, kStratMaxSteps))) return StratExtResult::RangeError;
        int n = 0;
        for (const auto& s : arr) {
            if (!s.is_object() || !known(s, kStep, 5)) return StratExtResult::SchemaError;
            const int sk = s.at("kind").get<int>();
            if (sk < 0 || sk > 31) return StratExtResult::RangeError;
            if (!(reg.taskKinds & (1u << (static_cast<uint32_t>(sk) & 31u)))) return StratExtResult::NotPermitted;
            StratTaskSpec t; t.kind = sk; t.hasTarget = ins.hasTarget; t.x = ins.x; t.z = ins.z;
            t.estTime = static_cast<float>(number(s, "estTime", 30.0, 0.0, 3600.0)); t.exposure = static_cast<float>(number(s, "exposure", 0.3, 0.0, 1.0));
            t.successProb = static_cast<float>(number(s, "successProb", 0.8, 0.0, 1.0)); t.resourceCost = static_cast<float>(number(s, "resourceCost", 0.0, 0.0, 1.0));
            steps[n++] = t;
        }
        out = ins; stepCount = n;
    } catch (StratExtResult r) { return r; } catch (...) { return StratExtResult::SchemaError; }
    return StratExtResult::Ok;
}

// Dispatch of a validated external instruction. Only compiled in when DEFINE_EXT_CMD_SEQUENCE is defined in Includes.h; the audit record is
// written (and logged) BEFORE the instruction is submitted, whatever the validator says.
StratExtResult AIStrategyManager::SubmitExternalInstruction(const std::string& text, const StratActionRegistry& reg, StratVerdict* verdict) {
#if defined(DEFINE_EXT_CMD_SEQUENCE)
    StratInstruction ins; StratTaskSpec steps[kStratMaxSteps]; int n = 0;
    const StratExtResult r = ValidateExternalInstruction(text, reg, ins, steps, kStratMaxSteps, n);
    int slot;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        slot = m_auditHead; m_audit[slot] = StratAuditRecord(); m_audit[slot].time = m_time; m_audit[slot].hash = StratFnv(text); m_audit[slot].result = r;
        m_auditHead = (m_auditHead + 1) % 16; if (m_auditCount < 16) ++m_auditCount;
        Log(L"Audit", std::wstring(L"External instruction ") + (r == StratExtResult::Ok ? L"validated" : L"rejected") + L" (hash " + std::to_wstring(m_audit[slot].hash) + L")");
    }
    if (verdict) *verdict = StratVerdict();
    if (r != StratExtResult::Ok) return r;
    const StratVerdict v = SubmitInstruction(ins, steps, n);
    { std::lock_guard<std::mutex> lock(m_mutex); m_audit[slot].objectiveId = v.id; }
    if (verdict) *verdict = v;
    return StratExtResult::Ok;
#else
    (void)text; (void)reg;
    if (verdict) *verdict = StratVerdict();
    return StratExtResult::Disabled;                                                           // external commands are off unless Includes.h enables them
#endif
}

int AIStrategyManager::GetAudit(StratAuditRecord* out, int capacity) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!out || capacity <= 0) return 0;
    const int n = (std::min)(m_auditCount, capacity);
    for (int i = 0; i < n; ++i) out[i] = m_audit[(m_auditHead - 1 - i + 32) % 16];
    return n;
}

//------------------------------------------------------------------------------
// Diagnostics: the strategic debugging report of the directive (section 23)
//------------------------------------------------------------------------------
std::wstring AIStrategyManager::DebugReport() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::wstring s;
    auto line = [&](const std::wstring& t) { s += t; s += L"\n"; };
    static const wchar_t* const prio[] = { L"Background", L"Low", L"Medium", L"High", L"VeryHigh", L"Critical" };
    line(L"[MasterAI][Debug] ---- strategy report (clock " + std::to_wstring(m_time) + L" s) ----");
    if (m_decision.objectiveId == 0) line(L"Current objective: none");
    else {
        line(L"Current objective: " + std::to_wstring(m_decision.objectiveId) + L" kind " + std::to_wstring(m_decision.objectiveKind) + L", priority " + prio[(std::min)(static_cast<int>(m_decision.priority), 5)]
            + L", state " + StateName(m_decision.state) + L", progress " + std::to_wstring(m_decision.progress));
        line(L"Current task: step " + std::to_wstring(m_decision.step) + L" (kind " + std::to_wstring(m_decision.taskKind) + L")");
        line(L"Decision confidence " + std::to_wstring(m_decision.confidence) + L", score " + std::to_wstring(m_decision.score) + L"; reason: " + ReasonName(m_decision.reason) + L"; held back by: " + HoldName(m_decision.hold));
    }
    line(L"Pending / live objectives (priority scores, plans, alternatives):");
    for (int i = 0; i < kStratMaxObjectives; ++i) {
        const StratObjective& o = m_obj[i]; if (!o.used) continue;
        std::wstring t = L"  #" + std::to_wstring(o.ins.id) + L" kind " + std::to_wstring(o.ins.objectiveKind) + L" " + prio[(std::min)(static_cast<int>(o.ins.priority), 5)] + L" " + StateName(o.state)
            + L" task " + std::to_wstring(o.current) + L"/" + std::to_wstring(o.stepCount) + L" score " + std::to_wstring(o.score) + L" retries " + std::to_wstring(o.retries);
        if (o.planned) { t += L" plan["; for (int k = 0; k < o.planCount; ++k) t += (k ? L"," : L"") + std::to_wstring(o.steps[k].kind); t += L"] replans " + std::to_wstring(static_cast<int>(o.replans)); }
        if (IsTerminal(o.state)) t += std::wstring(L" (") + EndName(o.end) + L")";
        line(t);
    }
    line(L"Threat level " + std::to_wstring(m_decision.threatLevel) + L", response " + ResponseName(m_decision.response) + L", selected combat target " + std::to_wstring(m_decision.threatTarget));
    line(L"Personality: aggression " + std::to_wstring(m_personality.aggression) + L", caution " + std::to_wstring(m_personality.caution) + L", risk " + std::to_wstring(m_personality.riskTolerance)
        + L", persistence " + std::to_wstring(m_personality.persistence) + L", discipline " + std::to_wstring(m_personality.discipline));
    line(L"Resource state: health " + std::to_wstring(m_ctx.health) + L", resources " + std::to_wstring(m_ctx.resources) + L", threat " + std::to_wstring(m_ctx.threat));
    line(m_store->Describe());
    for (int i = 0; i < (std::min)(m_failCount, 3); ++i) {
        const StratFailureRecord& f = m_failHist[(m_failHead - 1 - i + kStratFailureHistory * 2) % kStratFailureHistory];
        line(L"Previous failure: objective " + std::to_wstring(f.objectiveId) + L" " + FailureName(f.kind) + L" -> " + RecoveryName(f.recovery) + (f.escalated ? L" (escalated)" : L""));
    }
    line(L"Processing: last " + std::to_wstring(m_stats.lastEvalMicros) + L" us, average " + std::to_wstring(m_stats.avgEvalMicros) + L" us, maximum " + std::to_wstring(m_stats.maxEvalMicros)
        + L" us, " + std::to_wstring(m_stats.evaluations) + L" evaluations, " + std::to_wstring(m_stats.deferred) + L" deferred, throttle x" + std::to_wstring(m_throttle) + L", LOD " + std::to_wstring(static_cast<int>(m_lod)));
    line(L"Memory: manager " + std::to_wstring(sizeof(*this)) + L" bytes, short-term memory " + std::to_wstring(m_mem.Size()) + L"/" + std::to_wstring(kStratMemoryCapacity) + L" entries");
    return s;
}
void AIStrategyManager::LogReport() const { debug.logLevelMessage(LogLevel::LOG_INFO, DebugReport()); }

//==============================================================================
// SIALS Phase 7 - worker thread
//==============================================================================
void AIStrategyWorker::Start() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_deterministic || m_thread.joinable()) return;
    m_stop = false;
    m_thread = std::thread([this]() { Run(); });
}
void AIStrategyWorker::Stop() {
    { std::lock_guard<std::mutex> lock(m_mutex); m_stop = true; }
    m_wake.notify_all();
    if (m_thread.joinable()) m_thread.join();                                                   // pending jobs are finished first
}
void AIStrategyWorker::Run() {
    std::unique_lock<std::mutex> lock(m_mutex);
    for (;;) {
        m_wake.wait(lock, [this]() { return m_stop || m_count > 0; });
        if (m_count == 0) break;                                                                // stopping and nothing left
        const Job job = m_job[0];
        for (int i = 1; i < m_count; ++i) m_job[i - 1] = m_job[i];
        --m_count; m_busy = true;
        lock.unlock();
        if (job.manager) job.manager->Update(job.context, job.dt);                              // the heavy part runs without the queue lock
        m_processed.fetch_add(1);
        lock.lock();
        m_busy = false;
        if (m_count == 0) m_idle.notify_all();
    }
    m_idle.notify_all();
}
bool AIStrategyWorker::Submit(AIStrategyManager* manager, const StratContext& snapshot, float dt) {
    if (!manager) return false;
    if (m_deterministic || !m_thread.joinable()) { manager->Update(snapshot, dt); m_processed.fetch_add(1); return true; }       // inline: repeatable tests, or not started
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (int i = 0; i < m_count; ++i) if (m_job[i].manager == manager) {                    // a newer snapshot replaces the older one; the time steps add up
            m_job[i].context = snapshot; m_job[i].dt += dt; m_coalesced.fetch_add(1); m_wake.notify_one(); return true;
        }
        if (m_count >= kCapacity) { m_dropped.fetch_add(1); return false; }
        m_job[m_count].manager = manager; m_job[m_count].context = snapshot; m_job[m_count].dt = dt; ++m_count;
    }
    m_wake.notify_one();
    return true;
}
void AIStrategyWorker::Flush() {
    if (!m_thread.joinable()) return;
    std::unique_lock<std::mutex> lock(m_mutex);
    m_idle.wait(lock, [this]() { return m_count == 0 && !m_busy; });
}

//==============================================================================
// SIALS Phase 7 - level of detail for the profiles. Far agents run their strategic step less often (the skipped time is passed on, capped, so
// their strategic clock runs a little slower) and return their last order in between. Events inside the manager are unaffected.
//==============================================================================
void AIStreetThugBrain::SetLod(StratLod lod) { m_lod = lod; m_brain.SetLod(lod); }
StreetThugOrder AIStreetThugBrain::Step(const StreetThugFacts& f, float dt) {
    m_lodDt += dt;
    if (m_lod != StratLod::Full && m_hasCached && !m_gate.Due(dt, m_lod, 0.1f)) { StreetThugOrder o = m_cached; o.replan = false; return o; }
    const float use = (std::min)(m_lodDt, 0.45f); m_lodDt = 0.0f;
    m_cached = StepFull(f, use); m_hasCached = true;
    return m_cached;
}
void AISoldierBrain::SetLod(StratLod lod) { m_lod = lod; m_brain.SetLod(lod); }
SoldierOrder AISoldierBrain::Step(const SoldierFacts& f, float dt) {
    m_lodDt += dt;
    if (m_lod != StratLod::Full && m_hasCached && !m_gate.Due(dt, m_lod, 0.1f)) { SoldierOrder o = m_cached; o.replan = false; return o; }
    const float use = (std::min)(m_lodDt, 0.45f); m_lodDt = 0.0f;
    m_cached = StepFull(f, use); m_hasCached = true;
    return m_cached;
}
void AISpaceBrain::SetLod(StratLod lod) { m_lod = lod; m_brain.SetLod(lod); }
SpaceOrder AISpaceBrain::Step(const SpaceFacts& f, float dt) {
    m_lodDt += dt;
    if (m_lod != StratLod::Full && m_hasCached && !m_gate.Due(dt, m_lod, 0.1f)) { SpaceOrder o = m_cached; o.replan = false; return o; }
    const float use = (std::min)(m_lodDt, 0.45f); m_lodDt = 0.0f;
    m_cached = StepFull(f, use); m_hasCached = true;
    return m_cached;
}
void AIArenaBrain::SetLod(StratLod lod) { m_lod = lod; m_brain.SetLod(lod); }
ArenaOrder AIArenaBrain::Step(const ArenaFacts& f, float dt) {
    m_lodDt += dt;
    if (m_lod != StratLod::Full && m_hasCached && !m_gate.Due(dt, m_lod, 0.1f)) { ArenaOrder o = m_cached; o.replan = false; o.bomb = false; return o; }
    const float use = (std::min)(m_lodDt, 0.45f); m_lodDt = 0.0f;
    m_cached = StepFull(f, use); m_hasCached = true;
    return m_cached;
}

//==============================================================================
// SIALS Phase 7 - benchmark and self test
//==============================================================================
bool GamingAI::RunStrategyBenchmark(AIStrategyBenchmarkResult& r, int agents, float simSeconds, bool log) {
    r = AIStrategyBenchmarkResult();
    agents = (std::min)((std::max)(agents, 1), 1024); simSeconds = (std::min)((std::max)(simSeconds, 1.0f), 120.0f);
    r.agents = agents; r.simSeconds = simSeconds;

    // ---- 1. a crowd of agents, once at full detail and once with level of detail and a shared budget ----
    struct Pass { uint32_t evals = 0; double micros = 0, maxMicros = 0; long calls = 0; };
    auto crowd = [&](bool lod) {
        std::vector<std::unique_ptr<AIStrategyManager>> pop;
        StratEvalBudget budget;
        for (int i = 0; i < agents; ++i) {
            pop.emplace_back(new AIStrategyManager(StratGame::Generic));
            AIStrategyManager& m = *pop.back(); m.SetLogging(false);
            if (lod) { m.SetLod(static_cast<StratLod>(i % 4)); m.SetBudget(&budget); }
            for (int k = 1; k <= 4; ++k) {
                StratInstruction ins; ins.objectiveKind = k; ins.priority = static_cast<StratPriority>(1 + (k % 3)); ins.importance = 0.4f + 0.1f * static_cast<float>(k);
                StratTaskSpec s; s.kind = k; s.estTime = 20.0f + 10.0f * static_cast<float>(k);
                m.SubmitInstruction(ins, &s, 1);
            }
        }
        Pass p; const float dt = 0.05f; const int steps = static_cast<int>(simSeconds / dt);
        for (int step = 0; step < steps; ++step) {
            budget.BeginFrame(4000.0f);
            for (int i = 0; i < agents; ++i) {
                StratContext c; c.threat = static_cast<float>(((step / 20) + i) % 5) * 0.15f;
                if (((step + i * 7) % 160) < 20) c.flags |= StratFlag::InPursuit;
                const auto t0 = std::chrono::steady_clock::now();
                pop[i]->Update(c, dt);
                const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
                p.micros += us; if (us > p.maxMicros) p.maxMicros = us; ++p.calls;
            }
        }
        for (const auto& m : pop) p.evals += m->GetStats().evaluations;
        r.bytesPerAgent = pop.front()->MemoryBytes();
        return p;
    };
    const Pass full = crowd(false), reduced = crowd(true);
    r.evaluationsFull = full.evals; r.evaluationsLod = reduced.evals;
    r.avgUpdateMicros = static_cast<float>(full.micros / static_cast<double>((std::max)(1L, full.calls))); r.maxUpdateMicros = static_cast<float>(full.maxMicros);

    // ---- 2. learning effectiveness: the same two objective kinds, one rarely succeeds (20 %) and one usually does (80 %) ----
    auto episodes = [&](bool learning) {
        StratScope sc; sc.game = StratGame::Generic; StratLearningStore store(sc); store.SetEnabled(learning);
        uint32_t seed = 12345u; int wins = 0; const int total = 60;
        for (int ep = 0; ep < total; ++ep) {
            AIStrategyManager m(StratGame::Generic); m.SetLogging(false); m.AttachLearning(&store);
            for (int k = 1; k <= 2; ++k) { StratInstruction ins; ins.objectiveKind = k; StratTaskSpec s; s.kind = k; s.estTime = 20.0f; m.SubmitInstruction(ins, &s, 1); }
            const StratDecision d = m.Update(StratContext(), 0.1f);
            MyRandomizer::LcgStep(seed); const float roll = static_cast<float>((seed >> 8) & 0xFFFF) / 65535.0f;
            const bool win = roll < (d.objectiveKind == 2 ? 0.8f : 0.2f);
            if (win) ++wins;
            m.ReportTaskResult(d.objectiveId, win);
        }
        return static_cast<float>(wins) / static_cast<float>(total);
    };
    r.learnedSuccessRate = episodes(true); r.plainSuccessRate = episodes(false);

    r.passed = r.evaluationsLod < static_cast<uint32_t>(0.8f * static_cast<float>(r.evaluationsFull)) && r.learnedSuccessRate > r.plainSuccessRate + 0.1f && r.avgUpdateMicros < 500.0f;
    if (log) debug.logLevelMessage(LogLevel::LOG_INFO, std::wstring(L"[StrategyAI benchmark] ") + (r.passed ? L"PASS" : L"FAIL") + L" agents=" + std::to_wstring(r.agents) + L" avgUpdate=" + std::to_wstring(r.avgUpdateMicros)
        + L"us maxUpdate=" + std::to_wstring(r.maxUpdateMicros) + L"us evalsFull=" + std::to_wstring(r.evaluationsFull) + L" evalsLod=" + std::to_wstring(r.evaluationsLod)
        + L" bytesPerAgent=" + std::to_wstring(r.bytesPerAgent) + L" learned=" + std::to_wstring(r.learnedSuccessRate) + L" plain=" + std::to_wstring(r.plainSuccessRate));
    return r.passed;
}

// Everything in one call: all scenarios plus the benchmark. Returns the number of failures (0 = healthy). Enable the automatic start-up run
// with DEFINE_SIALS_SELFTEST in Includes.h.
int GamingAI::RunStrategySelfTest(bool log) {
    static AIStrategyScenarioResult results[64];
    const int n = RunStrategyScenarios(results, 64, log);
    int failed = 0;
    for (int i = 0; i < n; ++i) if (!results[i].passed) { ++failed; debug.logLevelMessage(LogLevel::LOG_WARNING, std::wstring(L"[StrategyAI self-test] FAILED: ") + results[i].name); }
    AIStrategyBenchmarkResult b;
    if (!RunStrategyBenchmark(b, 128, 8.0f, log)) { ++failed; debug.logLevelMessage(LogLevel::LOG_WARNING, L"[StrategyAI self-test] FAILED: benchmark"); }
    debug.logLevelMessage(failed == 0 ? LogLevel::LOG_INFO : LogLevel::LOG_WARNING, L"[StrategyAI self-test] " + std::to_wstring(n + 1 - failed) + L" of " + std::to_wstring(n + 1) + L" checks passed");
    return failed;
}

// ---- SPACE INVADERS 2026 policy (see AIInvaderFacts in GamingAI.h) ----
// Every wave is faster, fires more often with quicker shots and dives more; the difficulty setting scales all of it.  Limits keep the late game fast but dodgeable.
// THE LONG CLIMB.  The early ramp in each pace function reaches its limits within a few dozen levels; this keeps every level harder than those before it right up to level 1000
// (square root: most noticeable early, never flat).  The start window's difficulty sets how far each limit is pushed.
float GamingAI::LevelPressure(int level)
{
    const float t = (std::clamp)(static_cast<float>(level - 1) / 999.0f, 0.0f, 1.0f);
    return std::sqrt(t);
}
// ENEMY ARMOUR: grows with EVERY level (EASY .. INSANE climb 0.12 .. 0.25 hit points a level up to three), then keeps creeping with the long campaign pressure.  A fraction is not
// rounded away: that share of the enemies carries one more hit point, so each level is a little tougher than the last.
float GamingAI::PlanEnemyArmour(int level, int difficulty)
{
    static const float kRate[4] = { 0.12f, 0.15f, 0.20f, 0.25f };
    const int d = (difficulty < 0) ? 0 : ((difficulty > 3) ? 3 : difficulty);
    return (std::min)(3.0f, kRate[d] * static_cast<float>((std::max)(0, level - 1))) + LevelPressure(level) * static_cast<float>(d + 1);
}

int GamingAI::ArmourShare(float armour, int slot)
{
    if (armour <= 0.0f) return 0;
    const int whole = static_cast<int>(armour);
    // Golden-ratio spacing scatters the tougher enemies evenly through the formation; it is repeatable, with no random numbers.
    const float place = static_cast<float>(slot) * 0.6180340f;
    return whole + ((place - static_cast<float>(static_cast<int>(place)) < armour - static_cast<float>(whole)) ? 1 : 0);
}

AIInvaderPace GamingAI::PlanInvaderPace(int wave, int difficulty, int mods)
{
    static const float kScale[4] = { 0.72f, 1.0f, 1.25f, 1.55f };
    const int level = (difficulty < 0) ? 0 : ((difficulty > 3) ? 3 : difficulty);
    // 500+ levels: the pressure climbs fully to wave 24, then only creeps, so very late waves stay playable.
    const float k = kScale[level], w = (wave <= 1) ? 0.0f : ((wave <= 24) ? static_cast<float>(wave - 1) : 23.0f + 0.03f * static_cast<float>(wave - 24));
    AIInvaderPace p;
    p.speedMul = (std::min)(2.8f, (1.0f + 0.09f * w) * (0.85f + 0.15f * k) * ((level == 0) ? 0.9f : 1.0f));
    p.fireInterval = (std::max)(0.18f, 1.35f / ((1.0f + 0.14f * w) * k));
    p.shotSpeed = (std::min)(15.5f, (6.2f + 0.45f * w) * (0.8f + 0.2f * k));
    p.diveInterval = (std::max)(0.9f, (6.5f - 0.4f * w) / k);
    p.maxShots = static_cast<int>((std::min)(32.0f, (4.0f + w) * k));
    if (p.maxShots < 2) p.maxShots = 2;
    p.armour = PlanEnemyArmour(wave, level);
    // THE ADVANCE: formations come down only at the sides; the difficulty sets how far each of those steps goes.
    static const float kEdge[4] = { 0.8f, 1.0f, 1.2f, 1.45f };
    p.edgeStep = kEdge[level];
    static const float kClimb[4] = { 0.20f, 0.35f, 0.50f, 0.70f };                      // EASY .. INSANE: the extra pressure reached at level 1000
    const float v = LevelPressure(wave), climb = 1.0f + v * kClimb[level];
    p.speedMul *= 1.0f + 0.5f * v * kClimb[level];
    p.shotSpeed *= 1.0f + 0.4f * v * kClimb[level];
    p.fireInterval /= climb; p.diveInterval /= climb;
    p.maxShots = (std::min)(40, p.maxShots + static_cast<int>(v * 4.0f * static_cast<float>(level + 1)));
    p.maxDivers = 1 + (std::min)(5, (std::max)(0, wave) / 4) + static_cast<int>(v * static_cast<float>(level + 1));
    if (mods & kAiIvBlitz)     p.speedMul *= 1.3f;
    if (mods & kAiIvArmoured)  p.armour += 1.0f;
    if (mods & kAiIvFrenzy)    { p.fireInterval *= 0.65f; p.maxShots += 6; }
    if (mods & kAiIvDiveStorm) p.diveInterval *= 0.4f;
    if (mods & kAiIvHotShots)  p.shotSpeed = (std::min)(17.5f, p.shotSpeed * 1.25f);
    return p;
}

// Galaxian / Galaga 2026: each stage dives more often, in greater numbers, faster and with more fire; the difficulty scales all of it.  Limits keep late stages dodgeable.
AIGalaxyPace GamingAI::PlanGalaxyPace(bool galaga, int stage, int difficulty)
{
    static const float kScale[4] = { 0.75f, 1.0f, 1.22f, 1.5f };
    const int level = (difficulty < 0) ? 0 : ((difficulty > 3) ? 3 : difficulty);
    // as for the invaders: full growth to stage 24, then a slow creep
    const float k = kScale[level], s = (stage <= 1) ? 0.0f : ((stage <= 24) ? static_cast<float>(stage - 1) : 23.0f + 0.03f * static_cast<float>(stage - 24));
    AIGalaxyPace p;
    // GALAGA keeps its flying and shot speed gentle up to stage 29 (a slow, even climb) and turns really fast from stage 30: full path speed by about stage 40.
    // Galaxian keeps the shared curve.  Dive timing, numbers and fire rate follow the shared curve in both.
    const float late = static_cast<float>((std::max)(0, stage - 29)), early = static_cast<float>((std::max)(0, (std::min)(stage, 29) - 1));
    const float speedBase = galaga ? 1.0f + 0.0125f * early + 0.05f * late : 1.0f + 0.045f * s;
    const float shotStep = galaga ? (std::min)(s, 0.5f * early + 0.9f * late) : s;
    p.speedMul = (std::min)(1.9f, speedBase * (0.8f + 0.2f * k));
    p.diveInterval = (std::max)(0.7f, (galaga ? 2.9f : 2.5f) / ((1.0f + 0.09f * s) * k));
    p.maxDivers = (std::min)(8, 1 + level + static_cast<int>(s / 3.0f) + (galaga ? 1 : 0));
    p.fireInterval = (std::max)(0.28f, 1.15f / ((1.0f + 0.1f * s) * k));
    p.shotSpeed = (std::min)(14.5f, (6.4f + 0.35f * shotStep) * (0.82f + 0.18f * k));
    p.maxShots = static_cast<int>((std::min)(28.0f, (3.0f + s * 0.8f) * k + 1.0f));
    p.beamChance = (std::min)(0.85f, 0.35f + 0.12f * static_cast<float>(level));
    p.armour = PlanEnemyArmour(stage, level);
    static const float kClimb[4] = { 0.20f, 0.35f, 0.50f, 0.70f };                      // the long climb to level 1000 (see LevelPressure)
    const float v = LevelPressure(stage), climb = 1.0f + v * kClimb[level];
    p.speedMul *= 1.0f + 0.35f * v * kClimb[level];
    p.shotSpeed *= 1.0f + 0.35f * v * kClimb[level];
    p.diveInterval /= climb; p.fireInterval /= climb;
    p.maxDivers += static_cast<int>(v * static_cast<float>(level + 1));
    p.maxShots = (std::min)(40, p.maxShots + static_cast<int>(v * 4.0f * static_cast<float>(level + 1)));
    p.beamChance = (std::min)(0.95f, p.beamChance + 0.1f * v);
    return p;
}

// Each mothership draws a deck of four attacks from eight; the first boss keeps the original four.  Fixed by boss number, so a boss can be learned.
int GamingAI::ChooseBossAttack(int boss, int turn)
{
    const int n = (boss > 1) ? boss - 1 : 0, step = 1 + 2 * ((n / 8) % 4);              // an odd step: four different attacks in every deck
    return (n + ((turn & 3) * step)) % 8;
}

// None for the first waves (EASY waits longest, INSANE starts almost at once); then every other wave, later every wave, and finally two at a time.  The sequence is fixed, so a
// given wave always brings the same challenge and can be learned.
int GamingAI::PlanInvaderMods(int round, int difficulty)
{
    static const int kStart[4] = { 10, 6, 4, 2 };
    const int level = (difficulty < 0) ? 0 : ((difficulty > 3) ? 3 : difficulty), past = round - kStart[level];
    if (past < 0 || (past < 14 && (past & 1))) return 0;
    const int first = (past * 3 + past / 8) % kAiIvModCount;
    int mods = 1 << first;
    if (past >= 28) mods |= 1 << ((first + 3 + past % 3) % kAiIvModCount);
    return mods;
}

// Looks at seven places the ship could be a moment from now and takes the safest, preferring the one nearest the target's column; fires whenever roughly lined up.
AIInvaderOrder GamingAI::PilotInvader(const AIInvaderFacts& f)
{
    float bestX = f.shipX, bestCost = 1.0e9f;
    int imminent = 0;
    bool aboutToHit = false;                                              // something is a moment from the ship: the cue to raise the shield
    for (int i = 0; i < f.threatCount; ++i) {
        const AIInvaderThreat& t = f.threats[i];
        if (t.vy < -0.1f) { const float eta = (t.y - f.shipY) / -t.vy; if (eta > 0.0f && eta < 0.2f && std::fabs(t.x + t.vx * eta - f.shipX) < 1.1f) aboutToHit = true; }
        if (t.vy < -0.1f && t.y > f.shipY && (t.y - f.shipY) / -t.vy < 0.45f && std::fabs(t.x - f.shipX) < 3.0f) ++imminent;
    }
    for (int k = -3; k <= 3; ++k) {
        const float x = std::clamp(f.shipX + 1.25f * static_cast<float>(k), -f.halfWidth, f.halfWidth);
        float cost = f.haveTarget ? 0.12f * std::fabs(x - f.targetX) : 0.03f * std::fabs(x);
        for (int i = 0; i < f.threatCount; ++i) {
            const AIInvaderThreat& t = f.threats[i];
            if (t.vy > -0.1f) continue;
            const float eta = (t.y - f.shipY) / -t.vy;                    // seconds until it reaches the ship's height
            if (eta < -0.05f || eta > 1.2f) continue;
            // where the ship will have got to by then, and where the threat will be
            const float reach = f.shipSpeed * (std::max)(0.0f, eta);
            const float at = f.shipX + std::clamp(x - f.shipX, -reach, reach);
            if (std::fabs(t.x + t.vx * eta - at) < 1.6f) cost += 10.0f * (1.3f - eta);
        }
        if (cost < bestCost) { bestCost = cost; bestX = x; }
    }
    AIInvaderOrder o;
    o.move = std::clamp((bestX - f.shipX) / 0.8f, -1.0f, 1.0f);
    o.fire = f.haveTarget && std::fabs(f.targetX - f.shipX) < 1.8f;
    o.bomb = f.bombs > 0 && imminent >= 4;
    o.shield = f.shieldReady && aboutToHit;
    return o;
}

// ---- INERTIAL ARENA SHOOTER (Scoptiliptic) ---------------------------------------------------------------------------------------------------------------------------------------
// Three questions every frame, in this order:
//   1. TARGET  - which shootable thing matters most?  Anything on a collision course (mines included) outranks everything else; then objective targets, dangerous kinds, nearness and how
//                little the ship must turn.  Aim is led (the shot inherits part of the ship's velocity) and a target behind a solid lane is passed over.
//   2. MOVE    - holding the aim is SIMULATED against every nearby danger.  If that is safe the pilot stays and fights (closing in, braking or leaving a wall only when those are safe
//                too).  If not, sixteen escape burns, a retro burn and a coast are simulated with the ship's real turn rate, inertia, wall / lane bounces and gravity wells, and the
//                safest one is flown, preferring the one that keeps the guns nearest the target.
//   3. FIRE    - independent of the movement: whenever ANY worthwhile thing is lined up along the nose, unless that shot would set off a blast that reaches the ship.
// Cost: at most 19 simulations x 12 steps x 48 bodies a frame; everything is on the stack.
namespace {
    constexpr float kAsDeg = 57.29578f, kAsStep = 0.1f;
    constexpr int kAsSteps = 12, kAsNear = 48;
    constexpr float kAsHorizon = kAsStep * static_cast<float>(kAsSteps);
    float AsTurnTo(float to, float from) { float d = std::fmod(to - from, 360.0f); if (d > 180.0f) d -= 360.0f; else if (d < -180.0f) d += 360.0f; return d; }
    float AsHeading(float x, float z) { return std::atan2(x, z) * kAsDeg; }
    // Distance from (px, pz) to the segment a-b.
    float AsSegmentDistance(float px, float pz, float ax, float az, float bx, float bz)
    {
        const float dx = bx - ax, dz = bz - az, len2 = dx * dx + dz * dz;
        const float u = len2 > 1.0e-6f ? (std::clamp)(((px - ax) * dx + (pz - az) * dz) / len2, 0.0f, 1.0f) : 0.0f;
        return std::hypot(px - ax - dx * u, pz - az - dz * u);
    }
    // True when the straight line from the ship to (x, z) crosses a solid lane (slab test).
    bool AsBlocked(const AIArenaShipFacts& f, float x, float z)
    {
        for (int i = 0; i < f.blockCount; ++i)
        {
            const AIArenaShipBlock& b = f.blocks[i];
            float lo = 0.0f, hi = 1.0f; bool hit = true;
            const float d[2] = { x, z }, mn[2] = { b.x0, b.z0 }, mx[2] = { b.x1, b.z1 };
            for (int a = 0; a < 2 && hit; ++a)
            {
                if (std::fabs(d[a]) < 1.0e-5f) { hit = mn[a] <= 0.0f && mx[a] >= 0.0f; continue; }
                float t0 = mn[a] / d[a], t1 = mx[a] / d[a];
                if (t0 > t1) std::swap(t0, t1);
                lo = (std::max)(lo, t0); hi = (std::min)(hi, t1); hit = lo <= hi;
            }
            if (hit) return true;
        }
        return false;
    }
    struct AsOutcome { float danger = 0.0f, endMargin = 100.0f, endSpeed = 0.0f; };
    // Flies one manoeuvre (turn toward `want`, burning or not) for the horizon and scores how close it comes to each nearby body.
    AsOutcome AsSimulate(const AIArenaShipFacts& f, const int* nearIndex, int nearCount, float want, bool burn)
    {
        float bx[kAsNear], bz[kAsNear], vx[kAsNear], vz[kAsNear], worst[kAsNear], firstHit = kAsHorizon;
        for (int i = 0; i < nearCount; ++i) { const AIArenaShipBody& b = f.bodies[nearIndex[i]]; bx[i] = b.x; bz[i] = b.z; vx[i] = b.vx; vz[i] = b.vz; worst[i] = 0.0f; }
        float px = 0.0f, pz = 0.0f, sx = f.vx, sz = f.vz, heading = f.heading;
        const float soft = 0.9f + 1.2f * f.caution, margin = 0.1f + 0.35f * f.caution, maxTurn = f.turnRate * kAsStep;
        for (int step = 1; step <= kAsSteps; ++step)
        {
            const float t = kAsStep * static_cast<float>(step);
            // The ship: turn, burn (only once roughly facing the way asked), drag, speed limit, wells, move, bounce.
            const float turn = (std::clamp)(AsTurnTo(want, heading), -maxTurn, maxTurn);
            heading += turn;
            if (burn && std::fabs(AsTurnTo(want, heading)) < 75.0f)
            { sx += std::sin(heading / kAsDeg) * f.thrust * kAsStep; sz += std::cos(heading / kAsDeg) * f.thrust * kAsStep; }
            sx *= 1.0f - f.drag * kAsStep; sz *= 1.0f - f.drag * kAsStep;
            const float speed = std::hypot(sx, sz);
            if (speed > f.maxSpeed) { sx *= f.maxSpeed / speed; sz *= f.maxSpeed / speed; }
            px += sx * kAsStep; pz += sz * kAsStep;
            for (int i = 0; i < nearCount; ++i)
            {
                const AIArenaShipBody& b = f.bodies[nearIndex[i]];
                if (b.pull <= 0.0f || t < b.armTime) continue;
                const float dx = bx[i] - px, dz = bz[i] - pz, d = std::hypot(dx, dz);
                if (d < b.pullRange && d > 0.01f) { const float k = b.pull / (d + 1.2f) * kAsStep / d; px += dx * k; pz += dz * k; }
            }
            if (px < f.wallLeft)   { px = f.wallLeft;   sx = std::fabs(sx); }
            if (px > f.wallRight)  { px = f.wallRight;  sx = -std::fabs(sx); }
            if (pz < f.wallBottom) { pz = f.wallBottom; sz = std::fabs(sz); }
            if (pz > f.wallTop)    { pz = f.wallTop;    sz = -std::fabs(sz); }
            for (int i = 0; i < f.blockCount; ++i)
            {
                const AIArenaShipBlock& b = f.blocks[i];
                const float l = px - (b.x0 - f.shipRadius), r = (b.x1 + f.shipRadius) - px, d = pz - (b.z0 - f.shipRadius), u = (b.z1 + f.shipRadius) - pz;
                if (l <= 0.0f || r <= 0.0f || d <= 0.0f || u <= 0.0f) continue;
                const float m = (std::min)((std::min)(l, r), (std::min)(d, u));
                if (m == l)      { px -= l; sx = -std::fabs(sx); }
                else if (m == r) { px += r; sx = std::fabs(sx); }
                else if (m == d) { pz -= d; sz = -std::fabs(sz); }
                else             { pz += u; sz = std::fabs(sz); }
            }
            // The bodies.
            for (int i = 0; i < nearCount; ++i)
            {
                const AIArenaShipBody& b = f.bodies[nearIndex[i]];
                if (t < b.armTime) continue;                                     // still arriving
                const float moved = (std::min)(kAsStep, t - b.armTime);
                if (b.homing > 0.0f)
                {   // swing its velocity toward where the ship now is, keeping its speed
                    const float dx = px - bx[i], dz = pz - bz[i], d = std::hypot(dx, dz), v = std::hypot(vx[i], vz[i]);
                    if (d > 0.01f) { const float k = (std::min)(1.0f, b.homing * kAsStep); vx[i] += (dx / d * v - vx[i]) * k; vz[i] += (dz / d * v - vz[i]) * k; }
                }
                if (b.strikeTime < 0.0f) { bx[i] += vx[i] * moved; bz[i] += vz[i] * moved; }
                if (t < f.invulnerable - kAsStep) continue;                      // nothing can hurt yet
                if (b.strikeTime >= 0.0f && std::fabs(t - b.strikeTime) > 0.15f) continue;
                float clear;
                if (b.segment) clear = AsSegmentDistance(px, pz, bx[i], bz[i], bx[i] + (b.x2 - b.x), bz[i] + (b.z2 - b.z)) - b.killRadius;
                else if (b.ringSpeed > 0.0f)
                {
                    const float d = std::hypot(px - bx[i], pz - bz[i]), radius = b.killRadius + b.ringSpeed * t;
                    if (b.blastRadius > 0.0f) { if (b.killRadius + b.ringSpeed * (t - kAsStep) >= b.blastRadius) continue; clear = d - (std::min)(radius, b.blastRadius); }
                    else clear = std::fabs(d - radius) - 0.7f;
                }
                else clear = std::hypot(px - bx[i], pz - bz[i]) - b.killRadius;
                const float decay = 1.0f - 0.6f * t / kAsHorizon;                // sooner is worse
                float score = 0.0f;
                if (clear < margin) { score = decay; firstHit = (std::min)(firstHit, t); }
                else if (clear < margin + soft) { const float u = 1.0f - (clear - margin) / soft; score = 0.18f * u * u * decay; }
                worst[i] = (std::max)(worst[i], score);
            }
        }
        AsOutcome out;
        for (int i = 0; i < nearCount; ++i) out.danger += worst[i];
        if (firstHit < kAsHorizon) out.danger += 1.5f * (1.0f - firstHit / kAsHorizon);   // a collision that cannot be avoided should at least come as late as possible
        out.endMargin = (std::min)((std::min)(px - f.wallLeft, f.wallRight - px), (std::min)(pz - f.wallBottom, f.wallTop - pz));
        out.endSpeed = std::hypot(sx, sz);
        return out;
    }
}
AIArenaShipOrder GamingAI::PilotArenaShip(AIArenaShipMemory& m, const AIArenaShipFacts& f)
{
    const int bodies = (std::clamp)(f.bodyCount, 0, AIArenaShipFacts::kMaxBodies);
    const float speed = std::hypot(f.vx, f.vz);

    // ---- which bodies can matter within the look-ahead (the nearest kAsNear of them) ----
    int nearIndex[kAsNear]; float nearKey[kAsNear]; int nearCount = 0;
    for (int i = 0; i < bodies; ++i)
    {
        const AIArenaShipBody& b = f.bodies[i];
        float gap = b.segment ? AsSegmentDistance(0.0f, 0.0f, b.x, b.z, b.x2, b.z2) - b.killRadius : std::hypot(b.x, b.z) - b.killRadius;
        if (b.ringSpeed > 0.0f) gap = b.blastRadius > 0.0f ? std::hypot(b.x, b.z) - b.blastRadius : std::fabs(std::hypot(b.x, b.z) - b.killRadius);
        const float reach = (std::hypot(b.vx, b.vz) + b.ringSpeed + speed + 6.0f) * kAsHorizon + 2.0f;
        if (gap > reach) continue;
        int slot = nearCount < kAsNear ? nearCount : kAsNear - 1;
        if (nearCount == kAsNear && gap >= nearKey[slot]) continue;
        while (slot > 0 && nearKey[slot - 1] > gap) { nearKey[slot] = nearKey[slot - 1]; nearIndex[slot] = nearIndex[slot - 1]; --slot; }
        nearKey[slot] = gap; nearIndex[slot] = i;
        if (nearCount < kAsNear) ++nearCount;
    }

    // ---- 1 + 3: targets.  Pick the most important one, and see whether anything is lined up along the nose right now. ----
    float bestScore = -1.0e9f, aim = f.heading, targetDistance = 1.0e9f, huntScore = -1.0e9f, huntHeading = f.heading;
    int target = -1; bool haveTarget = false, haveHunt = false;
    float linedDistance = 1.0e9f, volatileDistance = 1.0e9f;
    for (int i = 0; i < bodies; ++i)
    {
        const AIArenaShipBody& b = f.bodies[i];
        if (!b.shootable && !b.volatileShot) continue;
        const float dist = std::hypot(b.x, b.z);
        // Lead: solve |r + w t| = muzzle + shotSpeed t, with w the target's motion as the shot sees it.
        const float wx = b.vx - f.shotCarry * f.vx, wz = b.vz - f.shotCarry * f.vz;
        const float qa = wx * wx + wz * wz - f.shotSpeed * f.shotSpeed, qb = 2.0f * (b.x * wx + b.z * wz - f.shotSpeed * f.muzzle), qc = dist * dist - f.muzzle * f.muzzle;
        float t = (std::max)(0.0f, dist - f.muzzle) / f.shotSpeed;
        const float disc = qb * qb - 4.0f * qa * qc;
        if (qc > 0.0f && std::fabs(qa) > 1.0e-4f && disc >= 0.0f)
        {
            const float sq = std::sqrt(disc), t1 = (-qb - sq) / (2.0f * qa), t2 = (-qb + sq) / (2.0f * qa);
            const float first = (t1 > 0.0f && t2 > 0.0f) ? (std::min)(t1, t2) : (std::max)(t1, t2);
            if (first > 0.0f) t = first;
        }
        const float ax = b.x + wx * t, az = b.z + wz * t, aimDistance = std::hypot(ax, az), angle = AsHeading(ax, az);
        const float off = AsTurnTo(angle, f.heading), tolerance = std::atan2(b.hitRadius * 0.85f, (std::max)(aimDistance, 0.6f)) * kAsDeg + 0.8f;
        const bool lined = std::fabs(off) < tolerance;
        if (b.volatileShot) { if (lined) volatileDistance = (std::min)(volatileDistance, dist); continue; }
        // How soon this body would reach the ship if both carried on (homing bodies are always coming).
        const float rvx = b.vx - f.vx, rvz = b.vz - f.vz, vv = rvx * rvx + rvz * rvz;
        const float tc = vv > 1.0e-4f ? (std::clamp)(-(b.x * rvx + b.z * rvz) / vv, 0.0f, 2.0f) : 0.0f;
        const float miss = std::hypot(b.x + rvx * tc, b.z + rvz * tc) - b.killRadius;
        float urgency = miss < 2.5f ? (1.0f - tc / 2.5f) * (1.0f - (std::max)(0.0f, miss) / 2.5f) : 0.0f;
        urgency = (std::max)(urgency, (std::clamp)(1.0f - (dist - b.killRadius) / 5.0f, 0.0f, 1.0f));
        if (b.homing > 0.0f) urgency = (std::max)(urgency, 0.6f * (std::clamp)(1.0f - dist / 18.0f, 0.0f, 1.0f));
        const float score = b.value * 0.6f + 8.0f * urgency + (b.objective ? 3.0f : 0.0f) - std::fabs(off) / 90.0f - 0.08f * dist + (b.id == m.target ? 0.6f : 0.0f);
        const bool reachable = t <= f.shotLife * 0.95f && b.armTime <= t && !AsBlocked(f, ax, az);
        if (!reachable)
        {   // out of range, behind a lane or still arriving: somewhere to head for when nothing can be shot
            if (score > huntScore) { huntScore = score; huntHeading = AsHeading(b.x, b.z); haveHunt = true; }
            continue;
        }
        if (lined) linedDistance = (std::min)(linedDistance, dist);
        if (score > bestScore) { bestScore = score; aim = angle; targetDistance = dist; target = b.id; haveTarget = true; }
    }
    m.target = target;

    // ---- 2: movement ----
    const float aimWant = haveTarget ? aim : (haveHunt ? huntHeading : f.heading);
    const float safe = 0.05f + 0.15f * (1.0f - f.caution);
    m.evadeHold = (std::max)(0.0f, m.evadeHold - f.dt);
    const AsOutcome hold = AsSimulate(f, nearIndex, nearCount, aimWant, false);
    float want = aimWant; bool burn = false;
    const bool evade = hold.danger > safe || (m.evadeHold > 0.0f && hold.danger > safe * 0.5f);
    const float retro = speed > 0.5f ? AsHeading(-f.vx, -f.vz) : aimWant;
    if (!evade)
    {   // Safe where we are: fight, and only spend a burn that is safe too.
        const float centre = AsHeading((std::isfinite(f.wallLeft + f.wallRight) && f.wallRight < 1.0e5f) ? (f.wallLeft + f.wallRight) * 0.5f : 0.0f, (f.wallBottom + f.wallTop) * 0.5f);
        const float wallNow = (std::min)((std::min)(-f.wallLeft, f.wallRight), (std::min)(-f.wallBottom, f.wallTop));
        auto tryBurn = [&](float heading) {
            const AsOutcome o = AsSimulate(f, nearIndex, nearCount, heading, true);
            if (o.danger <= safe) { want = heading; burn = true; }
        };
        if (speed > (haveTarget ? 5.0f : 4.0f)) tryBurn(retro);                                   // little drag: spare speed is burnt off before it carries the ship into trouble
        else if (wallNow < 2.2f && std::fabs(AsTurnTo(f.heading, aim)) > 20.0f) tryBurn(centre);  // between shots, come off the wall
        else if ((!haveTarget || targetDistance > 13.0f) && speed < 3.5f && (haveTarget || haveHunt)) tryBurn(aimWant);
        else if (speed < 0.8f && !haveTarget) tryBurn(centre);
    }
    else
    {
        float bestCost = 1.0e9f;
        auto consider = [&](float heading, bool thrust, const AsOutcome& o) {
            float cost = 10.0f * o.danger + 0.3f * std::fabs(AsTurnTo(heading, aimWant)) / 180.0f;
            if (m.evading) cost += 0.2f * std::fabs(AsTurnTo(heading, m.heading)) / 180.0f + (thrust != m.thrust ? 0.05f : 0.0f);      // do not dither between equal escapes
            cost += 0.5f * (std::max)(0.0f, 1.0f - o.endMargin / 3.0f) + 0.04f * (std::max)(0.0f, o.endSpeed - 6.0f);                    // not into a corner, not out of control
            if (cost < bestCost) { bestCost = cost; want = heading; burn = thrust; }
        };
        consider(aimWant, false, hold);
        consider(retro, true, AsSimulate(f, nearIndex, nearCount, retro, true));
        for (int k = 0; k < 16; ++k)
        {
            const float heading = 22.5f * static_cast<float>(k);
            consider(heading, true, AsSimulate(f, nearIndex, nearCount, heading, true));
        }
        if (hold.danger > safe) m.evadeHold = 0.15f;
    }
    m.evading = evade; m.heading = want; m.thrust = burn;

    AIArenaShipOrder o;
    const float diff = AsTurnTo(want, f.heading);
    o.turn = (std::clamp)(diff / 9.0f, -1.0f, 1.0f);
    o.thrust = burn && std::fabs(diff) < 75.0f;
    o.fire = linedDistance < 1.0e8f && !(volatileDistance < linedDistance);
    o.evading = evade; o.target = target;
    return o;
}

// Toadster 2026: a level's pressure.  It climbs without pause over all 2000 levels, quickly at first and ever more gently, so late levels stay playable.
AIToadPace GamingAI::PlanToadPace(int level, int difficulty)
{
    const int lv = level < 1 ? 1 : (level > 2000 ? 2000 : level);
    const int d = difficulty < 0 ? 0 : (difficulty > 3 ? 3 : difficulty);
    const float climb = static_cast<float>(lv - 1);
    const float p = climb / (climb + 160.0f);                          // 0 at level 1, 0.5 at level 161, 0.93 at level 2000
    static const float kSpeed[4] = { 0.78f, 1.0f, 1.18f, 1.34f };
    static const float kTime[4]  = { 60.0f, 45.0f, 36.0f, 30.0f };
    AIToadPace out;
    out.speedMul = kSpeed[d] * (1.0f + 0.75f * p);
    out.crowding = (std::min)(1.0f, 0.12f * static_cast<float>(d) + 0.75f * p);
    out.timeLimit = (std::max)(22.0f, kTime[d] - 10.0f * p);
    out.diveShare = (lv < 3) ? 0.0f : (std::min)(0.66f, 0.18f + 0.08f * static_cast<float>(d) + 0.35f * p);
    out.crocodiles = (lv < 4) ? 0 : ((lv < 30) ? 1 : ((lv < 250) ? 1 + (d >= 2 ? 1 : 0) : 2));
    out.snake = lv >= ((d >= 2) ? 2 : 3);
    out.homeCroc = lv >= ((d >= 2) ? 4 : 6);
    return out;
}

// Toadster 2026 attract mode: a time-aware beam search.  Each layer is one decision period (a hop plus a short settle, or the same time spent
// waiting), so the toad plans whole routes: it waits for a gap or a log, steps back out of a trap, lines up with an open bay and takes the fly
// or the friend when they are on the way.  Only the first move is played; the game asks again at the next decision.  No heap use.
namespace
{
    constexpr int   kToadBeam = 96, kToadDepth = 28;    // 28 periods = 5.6 s, enough to see across the whole board
    constexpr int   kToadXBuckets = 64;
    constexpr float kToadSettle = 0.06f;                // seconds sat after a landing before the next hop starts
    struct ToadNode { float x, cost, score; uint8_t row, first, mate; };

    // Plays one move from `n` starting at time t; false if the toad would die on the way.
    bool ToadSimulate(const AIToadWorld& w, ToadNode& n, int move, float t, float margin)
    {
        static const int kDX[kAiToadMoves] = { 0, 0, 0, -1, 1 }, kDY[kAiToadMoves] = { 0, 1, -1, 0, 0 };
        const float period = w.hopSecs + kToadSettle;
        auto meet = [&w, &n](float at) { if (n.row == w.friendRow && std::fabs(n.x - (w.friendX + w.drift[n.row] * at)) < 0.55f) n.mate = 1; };
        if (move == 0)
        {
            const float x0 = n.x;
            for (int s = 1; s <= 3; ++s)
            {
                const float dt = period * static_cast<float>(s) / 3.0f;
                n.x = x0 + w.drift[n.row] * dt;
                if (w.deadly(w.ctx, n.x, n.row, t + dt, margin, false)) return false;
                meet(t + dt);
            }
            return true;
        }
        const int from = n.row, to = from + kDY[move];
        const float x0 = n.x, x1 = x0 + static_cast<float>(kDX[move]);
        if (to < 0 || to > w.goalRow || (kDX[move] != 0 && std::fabs(x1) > w.half)) return false;
        // in the air: the first half can be clipped in the row being left, the second half in the row being entered
        static const float kU[4] = { 0.2f, 0.4f, 0.6f, 0.8f };
        for (int s = 0; s < 4; ++s)
            if (w.deadly(w.ctx, x0 + (x1 - x0) * kU[s], (s < 2) ? from : to, t + w.hopSecs * kU[s], margin, true)) return false;
        if (w.deadly(w.ctx, x1, to, t + w.hopSecs, margin, false)) return false;
        n.row = static_cast<uint8_t>(to); n.x = x1;
        meet(t + w.hopSecs);
        if (to == w.goalRow) return true;               // home: nothing more happens to this toad
        n.x = x1 + w.drift[to] * kToadSettle;
        return !w.deadly(w.ctx, n.x, to, t + period, margin, false);
    }

    // One search at a given caution.  Returns the first move of the best route, or -1 when every move dies.
    int ToadSearch(const AIToadWorld& w, float margin)
    {
        ToadNode beam[kToadBeam], next[kToadBeam * kAiToadMoves];
        int16_t seen[kAiToadRows][2][kToadXBuckets];    // (row, carrying, x) -> index in `next`
        int count = 1, bestMove = -1, foundAt = -1;
        float bestHome = -1.0e9f;
        beam[0] = { w.x, 0.0f, 0.0f, static_cast<uint8_t>(w.row), 0, 0 };
        const float period = w.hopSecs + kToadSettle;
        for (int depth = 0; depth < kToadDepth && count > 0; ++depth)
        {
            std::memset(seen, 0xFF, sizeof(seen));      // all -1
            int made = 0;
            for (int i = 0; i < count; ++i)
                for (int m = 0; m < kAiToadMoves; ++m)
                {
                    ToadNode n = beam[i];
                    if (!ToadSimulate(w, n, m, period * static_cast<float>(depth), margin)) continue;
                    if (depth == 0) n.first = static_cast<uint8_t>(m);
                    n.cost += (m == 0) ? 0.2f : ((m == 2) ? 1.0f : ((m >= 3) ? 0.5f : 0.0f));
                    // nearest open bay to this column; the fly's bay while it lasts
                    int bay = -1;
                    for (int b = 0; b < kAiToadBays; ++b)
                        if (w.bayOpen[b] && (bay < 0 || std::fabs(n.x - w.bayX[b]) < std::fabs(n.x - w.bayX[bay]))) bay = b;
                    if (n.row == w.goalRow)
                    {
                        const bool fly = bay == w.flyBay && period * static_cast<float>(depth) + w.hopSecs < w.flyLeft;
                        const float score = 1000.0f + (fly ? 60.0f : 0.0f) + (n.mate ? 60.0f : 0.0f) - 8.0f * static_cast<float>(depth) - n.cost;
                        if (score > bestHome) { bestHome = score; bestMove = n.first; }
                        if (foundAt < 0) foundAt = depth;
                        continue;
                    }
                    const float off = (bay < 0) ? 0.0f : std::fabs(n.x - w.bayX[bay]);
                    n.score = 10.0f * static_cast<float>(n.row) - off * ((n.row >= w.goalRow - 3) ? 1.5f : 0.3f) + (n.mate ? 25.0f : 0.0f) - n.cost;
                    if (w.drift[n.row] != 0.0f) n.score -= 3.0f * (std::max)(0.0f, std::fabs(n.x) - (w.half - 2.0f));   // keep off the screen edges
                    const int bucket = (std::clamp)(static_cast<int>((n.x + 10.5f) * 3.0f), 0, kToadXBuckets - 1);
                    int16_t& slot = seen[n.row][n.mate][bucket];
                    if (slot < 0) { slot = static_cast<int16_t>(made); next[made++] = n; }
                    else if (n.score > next[slot].score) next[slot] = n;
                }
            if (foundAt >= 0 && depth >= foundAt + 3) break;    // a few extra periods may find a better bay
            count = (std::min)(made, kToadBeam);
            if (made > kToadBeam) std::nth_element(next, next + kToadBeam, next + made, [](const ToadNode& a, const ToadNode& b) { return a.score > b.score; });
            std::copy(next, next + count, beam);
            // no route home yet: remember the best position among the longest-lived routes
            if (foundAt < 0 && count > 0)
            {
                int top = 0;
                for (int i = 1; i < count; ++i) if (beam[i].score > beam[top].score) top = i;
                bestMove = beam[top].first;
            }
        }
        return bestMove;
    }
}

// A cautious search first; when that leaves no move at all, an exact one; when even that fails, sit still.
int GamingAI::PilotToad(const AIToadWorld& world)
{
    if (!world.deadly || world.row < 0 || world.row >= world.goalRow || world.goalRow >= kAiToadRows) return 0;
    int move = ToadSearch(world, 0.12f);
    if (move < 0) move = ToadSearch(world, 0.0f);
    return (move < 0) ? 0 : move;
}

// Squadron Fighter: an area's pressure.  Like Toadster it climbs without pause over all 2000 areas, quickly at first and ever more gently (p = climb / (climb + 180)),
// so area 2000 is fierce but still survivable.  New attacker kinds join every couple of areas until all 20 are in play (about area 32 on NORMAL).
AICrestaPace GamingAI::PlanCrestaPace(int level, int difficulty)
{
    const int lv = level < 1 ? 1 : (level > 2000 ? 2000 : level);
    const int d = difficulty < 0 ? 0 : (difficulty > 3 ? 3 : difficulty);
    const float climb = static_cast<float>(lv - 1);
    const float p = climb / (climb + 180.0f);                          // 0 at area 1, 0.5 at area 181, 0.92 at area 2000
    static const float kSpeed[4] = { 0.80f, 1.0f, 1.15f, 1.30f };
    static const float kFire[4]  = { 2.4f, 1.9f, 1.5f, 1.2f };
    static const float kShot[4]  = { 4.6f, 5.4f, 6.2f, 7.0f };
    static const float kWave[4]  = { 3.2f, 2.7f, 2.3f, 2.0f };
    static const float kArmour[4] = { 0.6f, 1.0f, 1.4f, 1.8f };
    // Fortress hit points by difficulty (2026-12-04: raised - Normal was far too easy; Easy is only a little tougher than before).
    static const float kBoss[4]  = { 1.2f, 2.4f, 3.2f, 4.2f };
    AICrestaPace out;
    out.scrollSpeed = 2.2f + 0.6f * p;
    out.enemySpeed = kSpeed[d] * (1.0f + 0.6f * p);
    out.fireInterval = (std::max)(0.55f, kFire[d] * (1.0f - 0.45f * p));
    out.shotSpeed = (std::min)(11.0f, kShot[d] * (1.0f + 0.4f * p));
    out.maxShots = (std::min)(200, 18 + 6 * d + static_cast<int>(120.0f * p));
    out.waveGap = (std::max)(0.9f, kWave[d] * (1.0f - 0.45f * p));
    out.waveSize = (std::min)(10, 3 + d + static_cast<int>(6.0f * p));
    out.variety = (std::min)(kAiCrestaAirKinds, 4 + (lv - 1) + d);         // a new attacker kind joins EVERY area: all 36 are flying by about area 33
    out.armour = (std::min)(12.0f, climb * 0.012f * kArmour[d]);
    out.groundDensity = (std::min)(1.0f, 0.35f + 0.1f * static_cast<float>(d) + 0.5f * p);
    // Fortress hit points GROW FAST with the areas (2026-12-04): 1 + 0.12 per area + a gentle square term - about 2.2x at area 10, 5.7x at
    // area 30, 13x at area 60 - capped at 60x (around area 165), on top of the difficulty's kBoss.  So every fortress takes many more hits than the last.
    out.bossArmour = (std::min)(60.0f, 1.0f + 0.12f * climb + 0.0015f * climb * climb) * kBoss[d];
    out.aimedShare = (std::min)(0.9f, 0.3f + 0.12f * static_cast<float>(d) + 0.4f * p);
    out.levelLength = 150.0f + 0.8f * static_cast<float>((std::min)(lv, 100));
    // FASTER AND FASTER after wave 10: from area 10 every area adds speed on top of the gentle curve above (+5 % an area at first, easing to a
    // steady +1.5 % an area: area 50 flies at about 2.6 x, area 110 at 3.5 x, levelling off at 4 x from area 140 so it stays humanly playable);
    // shots speed up with it (to 16 units a second).  Within an area every air wave after the 10th adds 4 - 7 % more (by difficulty), up to double.
    if (lv > 10)
    {
        const float past = static_cast<float>(lv - 10);
        const float rush = (std::min)(4.0f, 1.0f + 0.05f * (std::min)(past, 30.0f) + 0.015f * (std::max)(0.0f, past - 30.0f));
        out.enemySpeed *= rush;
        out.shotSpeed = (std::min)(16.0f, out.shotSpeed * (1.0f + 0.5f * (rush - 1.0f)));
    }
    out.waveRush = 0.04f + 0.01f * static_cast<float>(d);
    out.waveRushCap = 1.0f;
    // THE FORTRESSES by difficulty: they attack more often and fire their bursts faster (bossFire), and their bullets fly faster (bossShot), on top of
    // the area's own shot speed.  Later areas tighten the fire a little more (down to 85 % of the difficulty's figure by area 2000).
    // (2026-12-04: raised for Normal and up - Normal now attacks about a third more often with faster bullets; later areas tighten to 75 %.)
    static const float kBossFire[4] = { 1.10f, 0.75f, 0.58f, 0.45f };
    static const float kBossShot[4] = { 0.95f, 1.20f, 1.38f, 1.55f };
    // ...and they get FIERCER with the areas: the gaps between attacks shrink by 0.8 % an area for the first 50 areas (plus the slow p term), never
    // below half the difficulty's figure; their bullets speed up by 1 % an area for the first 40 areas (up to 1.4x).
    out.bossFire = kBossFire[d] * (std::max)(0.5f, 1.0f - 0.008f * (std::min)(climb, 50.0f) - 0.2f * p);
    out.bossShot = kBossShot[d] * (1.0f + 0.01f * (std::min)(climb, 40.0f));
    return out;
}

// A boss's firing order.  Its patterns are dealt so that every one appears exactly once in each cycle of `slots` turns (an odd stride through the
// slots that shares no factor with the count), starting from a slot and using a stride chosen by the seed, and each new cycle begins one slot further
// on, so the order keeps changing while every pattern is still used.  Pure and deterministic: the same boss in the same level always fights alike.
int GamingAI::ChooseBossPattern(int seed, int turn, int slots)
{
    if (slots <= 1) return 0;
    const unsigned h = static_cast<unsigned>(seed) * 2654435761u ^ 0x9E3779B9u;
    int stride = 1 + static_cast<int>((h >> 8) % static_cast<unsigned>(slots - 1));
    auto gcd = [](int a, int b) { while (b) { const int t = a % b; a = b; b = t; } return a; };
    while (gcd(stride, slots) != 1) stride = stride % (slots - 1) + 1;                 // (slots - 1 >= 1, so this always reaches stride 1 at worst)
    const int t = (turn < 0) ? 0 : turn;
    const int start = static_cast<int>((h >> 20) % static_cast<unsigned>(slots));
    return (start + (t % slots) * stride + t / slots) % slots;
}

// The attract-mode ship.  It tries nine stick directions (and holding still), predicts where every reported danger will be over the next 0.6 s, and keeps
// the move whose closest approach stays widest; among safe moves it prefers lining up under the target (to shoot it), collecting a waiting part, and
// staying in the lower half of the screen where there is time to react.  It splits into FORMATION when parts are docked, the formation is charged and
// danger is close (or a fortress is up).  Fire is held throughout (the game's auto-fire paces it).
AICrestaOrder GamingAI::PilotCresta(const AICrestaFacts& f)
{
    AICrestaOrder out;
    static const float kDX[9] = { 0.0f, 0.0f, 0.0f, -1.0f, 1.0f, -0.7071f, 0.7071f, -0.7071f, 0.7071f };
    static const float kDY[9] = { 0.0f, 1.0f, -1.0f, 0.0f, 0.0f, 0.7071f, 0.7071f, -0.7071f, -0.7071f };
    float best = -1.0e9f; int pick = 0;
    float nearest = 1.0e9f;                                             // the closest danger now (formation trigger)
    for (int m = 0; m < 9; ++m)
    {
        float worst = 1.0e9f;                                           // the tightest predicted clearance along this move
        for (int s = 1; s <= 6; ++s)
        {
            const float t = 0.1f * static_cast<float>(s);
            float x = f.px + kDX[m] * f.speed * t, y = f.py + kDY[m] * f.speed * t;
            x = x < -f.halfW ? -f.halfW : (x > f.halfW ? f.halfW : x);
            y = y < f.minY ? f.minY : (y > f.maxY ? f.maxY : y);
            for (int i = 0; i < f.threats && i < kAiCrestaThreats; ++i)
            {
                const float dx = f.tx[i] + f.tvx[i] * t - x, dy = f.ty[i] + f.tvy[i] * t - y;
                const float clear = std::sqrt(dx * dx + dy * dy) - f.tr[i];
                if (clear < worst) worst = clear;
                if (s == 1 && m == 0 && clear < nearest) nearest = clear;
            }
            if (f.beamW > 0.0f) { const float c = std::fabs(x - f.beamX) - 0.5f * f.beamW - 0.4f; if (c < worst) worst = c; }
        }
        const float ex = f.px + kDX[m] * f.speed * 0.3f, ey = f.py + kDY[m] * f.speed * 0.3f;
        float score = (std::min)(worst, 3.0f) * 6.0f;                   // clearance matters most, up to three units
        if (worst < 0.45f) score -= 40.0f;                              // a predicted hit
        if (f.phoenix) score = 10.0f;                                   // the firebird cannot be hurt: hunt instead
        if (f.hasPod) score -= 0.9f * (std::fabs(ex - f.podX) + 0.6f * std::fabs(ey - f.podY));
        else if (f.hasTarget) score -= 0.7f * std::fabs(ex - f.targetX) + ((f.targetY - ey < 2.5f) ? 2.0f : 0.0f);   // under the target, not on top of it
        score -= 0.35f * std::fabs(ey - (f.bossActive ? 2.6f : 3.4f));  // the comfortable height
        if (m == 0) score += 0.4f;                                      // a little calm
        if (score > best) { best = score; pick = m; }
    }
    out.mx = kDX[pick]; out.my = kDY[pick];
    out.fire = true;
    out.formation = f.formationReady && f.parts >= 1 && !f.phoenix && (nearest < 1.6f || f.bossActive);
    return out;
}

// ================================================================================================
//  TIME AGENT (Alt+F2)
// ================================================================================================
// A level's pressure.  It climbs without pause over all 2000 levels, quickly at first and ever more gently (p = climb / (climb + 150): 0 at level 1,
// 0.5 at level 151, 0.93 at level 2000), so level 2000 is ferocious but still flyable.  Difficulty sets the starting point of every figure.
AITimePace GamingAI::PlanTimePace(int level, int difficulty)
{
    const int lv = level < 1 ? 1 : (level > 2000 ? 2000 : level);
    const int d = difficulty < 0 ? 0 : (difficulty > 3 ? 3 : difficulty);
    const float climb = static_cast<float>(lv - 1);
    const float p = climb / (climb + 150.0f);
    static const float kSpeed[4] = { 4.4f, 5.4f, 6.1f, 6.8f };
    static const float kTurn[4]  = { 52.0f, 66.0f, 80.0f, 96.0f };
    static const float kFire[4]  = { 3.1f, 2.4f, 1.9f, 1.5f };
    static const float kShot[4]  = { 8.0f, 9.5f, 11.0f, 12.5f };
    static const float kGap[4]   = { 1.45f, 1.1f, 0.9f, 0.7f };
    static const int   kQuota[4] = { 36, 48, 56, 64 };
    static const float kBoss[4]  = { 0.7f, 1.0f, 1.35f, 1.7f };
    static const float kBossFire[4] = { 1.30f, 1.0f, 0.78f, 0.60f };
    static const float kBossShot[4] = { 0.85f, 1.0f, 1.18f, 1.36f };
    AITimePace out;
    out.foeSpeed = (std::min)(9.5f, kSpeed[d] * (1.0f + 0.55f * p));
    out.turnRate = kTurn[d] * (1.0f + 0.6f * p);
    out.fireInterval = (std::max)(0.45f, kFire[d] * (1.0f - 0.5f * p));
    out.shotSpeed = (std::min)(17.0f, kShot[d] * (1.0f + 0.5f * p));
    out.lead = (std::min)(0.9f, 0.1f + 0.15f * static_cast<float>(d) + 0.3f * p);
    out.maxFoes = (std::min)(28, 8 + 2 * d + static_cast<int>(16.0f * p));
    out.foeSpeed = (std::min)(out.foeSpeed, 8.5f);                    // fighters never out-run the player's 9.5 cruise (aces fly 1.22 x: the afterburner leaves them too)
    out.maxShots = (std::min)(180, 30 + 10 * d + static_cast<int>(110.0f * p));
    out.spawnGap = (std::max)(0.22f, kGap[d] * (1.0f - 0.5f * p));
    out.killQuota = kQuota[d] + (std::min)(24, (lv - 1) / 10);
    out.armour = (std::min)(6, static_cast<int>(climb * 0.006f * (1.0f + 0.5f * static_cast<float>(d))));
    out.aceShare = (std::min)(0.40f, 0.08f + 0.04f * static_cast<float>(d) + 0.30f * p);
    out.heavyShare = (std::min)(0.25f, 0.06f + 0.02f * static_cast<float>(d) + 0.15f * p);
    out.formationChance = 0.22f + 0.05f * static_cast<float>(d);
    out.missileShare = (std::min)(0.7f, 0.25f + 0.1f * static_cast<float>(d) + 0.2f * p);
    out.bossArmour = (std::min)(30.0f, 1.0f + 0.03f * climb) * kBoss[d];
    out.bossFire = kBossFire[d] * (1.0f - 0.2f * p);
    out.bossShot = kBossShot[d] * (1.0f + 0.25f * p);
    out.bossSpeed = 4.4f + 0.3f * static_cast<float>(d) + 1.5f * p;
    return out;
}

// The attract-mode plane.  It tries sixteen headings.  For each it flies a short path (first along its present heading while it turns, at the plane's
// turn rate, then straight on) and measures, over the next second, how close every reported danger comes; the heading whose closest approach stays
// widest wins, and among safe headings it prefers the one that points the nose at a parachutist, the boss or the nearest enemy (to shoot it).  Fire is
// held throughout.  It drops a time bomb when it is boxed in: no heading keeps it clear, or six dangers are within three units.
AITimeOrder GamingAI::PilotTimeAgent(const AITimeFacts& f)
{
    AITimeOrder out;
    out.heading = f.heading;
    auto wrap = [](float a) { while (a > 180.0f) a -= 360.0f; while (a < -180.0f) a += 360.0f; return a; };
    // the bearing it would like to point at: a parachutist (no danger near), the boss, else the nearest enemy
    bool haveGoal = false; float goalX = 0.0f, goalZ = 0.0f;
    if (f.hasBoss) { haveGoal = true; goalX = f.bossX; goalZ = f.bossZ; }
    else if (f.targets > 0) { haveGoal = true; goalX = f.gx[0]; goalZ = f.gz[0]; }
    if (f.hasChute)
    {
        const float cx = f.chuteX - f.px, cz = f.chuteZ - f.pz;
        if (f.chuteUrgent || cx * cx + cz * cz < 15.0f * 15.0f) { haveGoal = true; goalX = f.chuteX; goalZ = f.chuteZ; }   // (urgent: the level cannot go on without him)
    }
    const float goalBearing = haveGoal ? std::atan2(goalX - f.px, goalZ - f.pz) * 57.29578f : f.heading;
    float bestCost = 1.0e9f, bestH = f.heading, bestClear = 0.0f;
    int crowd = 0;
    for (int i = 0; i < f.threats; ++i) { const float dx = f.tx[i] - f.px, dz = f.tz[i] - f.pz; if (dx * dx + dz * dz < 9.0f) ++crowd; }
    for (int c = 0; c < 16; ++c)
    {
        const float h = 22.5f * static_cast<float>(c);
        const float turn = std::fabs(wrap(h - f.heading));
        const float turnT = turn / (std::max)(1.0f, f.turnRate);
        const float hr = h * 0.0174533f, h0 = f.heading * 0.0174533f;
        float clear = 1.0e9f, danger = 0.0f;
        for (int s = 1; s <= 8; ++s)
        {
            const float t = 0.125f * static_cast<float>(s);
            const float t0 = (std::min)(t, turnT), t1 = t - t0;                                 // on the old heading while turning (half way round on average), then the new one
            const float ox = f.px + f.speed * (std::sin(h0) * t0 * 0.5f + std::sin(hr) * (t0 * 0.5f + t1));
            const float oz = f.pz + f.speed * (std::cos(h0) * t0 * 0.5f + std::cos(hr) * (t0 * 0.5f + t1));
            for (int i = 0; i < f.threats; ++i)
            {
                const float dx = f.tx[i] + f.tvx[i] * t - ox, dz = f.tz[i] + f.tvz[i] * t - oz;
                const float d = std::sqrt(dx * dx + dz * dz) - f.tr[i];
                if (d < clear) clear = d;
                if (d < 1.0f) danger += (1.0f - d) * (1.0f - d) * (1.3f - t);                 // near and soon is worst
            }
        }
        float cost = danger * 40.0f + (clear < 0.6f ? 30.0f : 0.0f);
        cost += 0.8f * std::fabs(wrap(h - goalBearing)) / 180.0f;                                 // nose toward the goal
        cost += 0.15f * turn / 180.0f;                                                            // and no needless turning
        if (cost < bestCost) { bestCost = cost; bestH = h; bestClear = clear; }
    }
    out.heading = bestH;
    out.fire = true;
    out.bomb = f.bombs > 0 && (crowd >= 6 || (bestClear < 0.1f && f.threats > 0));
    // the AFTERBURNER: light it when something is closing from behind within six units, or the best heading still passes close
    int chasers = 0;
    const float hx = std::sin(f.heading * 0.0174533f), hz = std::cos(f.heading * 0.0174533f);
    for (int i = 0; i < f.threats; ++i)
    {
        const float dx = f.tx[i] - f.px, dz = f.tz[i] - f.pz;
        if (dx * dx + dz * dz < 36.0f && dx * hx + dz * hz < 0.0f && (f.tvx[i] * hx + f.tvz[i] * hz) > 0.0f) ++chasers;
    }
    out.boost = f.boostGauge > 0.25f && (chasers > 0 || bestClear < 0.5f);
    return out;
}

// ================================================================================================
//  HIGH RISE AGENT 2027 (Alt+F3)
// ================================================================================================
// A building's pressure.  It climbs without pause through all 2000 buildings (p = climb / (climb + 100): 0 at building 1, 0.5 at 101, 0.95 at 2000),
// so EVERY new building's enemies walk a little faster, aim a little quicker and fire a little more often than the last - and difficulty sets where
// each figure starts.  The new enemy kinds join over the first 25 buildings.
AIRisePace GamingAI::PlanRisePace(int level, int difficulty)
{
    const int lv = level < 1 ? 1 : (level > 2000 ? 2000 : level);
    const int d = difficulty < 0 ? 0 : (difficulty > 3 ? 3 : difficulty);
    const float climb = static_cast<float>(lv - 1);
    const float p = climb / (climb + 100.0f);
    static const float kSpeed[4] = { 1.7f, 2.1f, 2.5f, 2.9f };
    static const float kGap[4]   = { 2.6f, 2.0f, 1.6f, 1.3f };
    static const float kAim[4]   = { 0.85f, 0.65f, 0.50f, 0.40f };
    static const float kShot[4]  = { 7.5f, 9.0f, 10.5f, 12.0f };
    static const float kSpawn[4] = { 4.2f, 3.4f, 2.8f, 2.3f };
    AIRisePace out;
    out.foeSpeed  = (std::min)(4.0f, kSpeed[d] * (1.0f + 1.1f * p));          // faster and faster (never quite the agent's 4.2: he can always break away)
    out.fireGap   = (std::max)(0.3f, kGap[d] * (1.0f - 0.7f * p));
    out.aimTime   = (std::max)(0.16f, kAim[d] * (1.0f - 0.6f * p));
    out.shotSpeed = (std::min)(22.0f, kShot[d] * (1.0f + 0.8f * p));
    out.duckShare = (std::min)(0.5f, 0.12f + 0.06f * static_cast<float>(d) + 0.25f * p);
    out.dodge     = (std::min)(0.6f, 0.10f + 0.08f * static_cast<float>(d) + 0.30f * p);
    out.maxFoes   = (std::min)(11, 3 + d + static_cast<int>(7.0f * p));     // more of them in the building at once
    out.spawnGap  = (std::max)(0.6f, kSpawn[d] * (1.0f - 0.7f * p));       // popping out of the doors ever more often
    out.armour    = (std::min)(4, static_cast<int>(climb * 0.002f * (1.0f + 0.5f * static_cast<float>(d))));      // (extra hits from building 501 on EASY, 334 on NORMAL)
    out.kinds     = (lv >= 25) ? 6 : ((lv >= 15) ? 5 : ((lv >= 10) ? 4 : ((lv >= 6) ? 3 : ((lv >= 3) ? 2 : 1))));
    out.alarmSecs = (std::max)(45.0f, 150.0f - 15.0f * static_cast<float>(d) - 60.0f * p);
    out.squatTime = (std::max)(0.14f, 0.34f - 0.04f * static_cast<float>(d) - 0.12f * p);   // the squat before a low shot: slower early, quicker later (never instant)
    return out;
}

// A repeatable 0 .. 1 "dice roll" for one enemy: it changes twice a second, so a choice (dodge or not, crouch or not) holds for half a second
// instead of flickering every frame, and two enemies never roll alike.  No state, no allocation.
static float RiseRoll(int id, float time, int salt)
{
    uint32_t h = static_cast<uint32_t>(id) * 2654435761u ^ (static_cast<uint32_t>(time * 2.0f) + static_cast<uint32_t>(salt) * 40503u) * 2246822519u;
    h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 13;
    return static_cast<float>(h & 0xFFFFu) / 65535.0f;
}

// One security agent's choice this frame.  THE HUNT: on another floor he heads for the stairs that lead toward the player's floor; on the player's
// floor he turns to face him, closes to (or backs off to) the distance his kind likes, raises his gun, and fires once he has held the player in his
// sights for the aim time (longer in the dark).  He fires LOW from a crouch at a ducking player (and sometimes anyway, so standing still is never
// safe), HIGH at a jumping one, and he ducks / jumps the player's bullets he sees coming with the pace's dodge chance.
AIRiseFoeOrder GamingAI::ChooseRiseFoe(const AIRiseFoeFacts& f, const AIRisePace& pace)
{
    AIRiseFoeOrder o;
    o.face = f.face;
    const float dx = f.playerX - f.x, adx = std::fabs(dx);
    // ---- RIDING A LIFT: he sends the car to the agent's floor (as near as its span allows) and steps out when it stands level there
    if (f.inCar)
    {
        o.rideTo = (std::clamp)(f.playerFloor, f.carLo0, f.carHi0);
        const float level = std::round(f.carFloor);
        if (std::fabs(f.carFloor - level) < 0.03f && static_cast<int>(level) == o.rideTo) { o.exitCar = true; o.move = (dx >= 0.0f) ? 1 : -1; o.face = o.move; }
        return o;
    }
    const bool sameFloor = f.floor == f.playerFloor && !f.playerHidden;
    if (sameFloor)
    {
        o.face = (dx >= 0.0f) ? 1 : -1;
        // dodging the agent's bullets (a choice held for half a second by RiseRoll)
        if (f.incomingHigh && RiseRoll(f.id, f.time, 1) < pace.dodge) o.duck = true;
        else if (f.incomingLow && RiseRoll(f.id, f.time, 2) < pace.dodge) o.jump = true;
        // in the dark (light under 0.3) he only sees the agent within four units
        const bool sees = f.light > 0.3f || adx < 4.0f;
        // keep his kind's favourite distance: close in when far, back off when the agent is in his face
        const float want = f.range;
        if (adx > want + 1.5f) o.move = o.face;
        else if (adx < (std::min)(2.5f, want * 0.6f)) o.move = -o.face;
        if (!sees) { o.move = o.face; return o; }                                   // unseen: walk toward the noise
        o.aiming = adx < 17.0f && f.onScreen;                                       // (never a shot from off screen: he must be in the player's view first)
        const float aimNeed = pace.aimTime * ((f.light < 0.5f) ? 1.6f : 1.0f);
        if (o.aiming && f.aimed >= aimNeed && f.gunReady <= 0.0f && !o.jump)
        {
            o.move = 0;                                                              // a shooter plants his feet
            const bool low = !f.playerAirborne && (f.playerDucking || RiseRoll(f.id, f.time, 3) < pace.duckShare);
            if (low)
            {
                // A LOW SHOT comes from a squat: he drops into it first and may fire only once he has been down pace.squatTime - the
                // visible squat is the agent's warning to jump.
                o.duck = true;
                if (f.crouchedFor >= pace.squatTime) { o.fire = true; o.fireLow = true; }
            }
            else o.fire = true;
        }
        return o;
    }
    // ---- another floor: hunt him down by the stairs OR a lift, whichever gets there sooner
    if (f.playerHidden && f.floor == f.playerFloor) { o.move = (RiseRoll(f.id, f.time * 0.25f, 4) < 0.5f) ? -1 : 1; o.face = o.move; return o; }   // lost him: patrol
    const float sx = (f.playerFloor < f.floor) ? f.stairDownX : f.stairUpX;
    {
        // the cost in seconds: the stairs (walk to the flight, then about 2.4 s a flight plus the walk to the next) against each lift that runs
        // toward his floor (walk to it, wait for the car, ride, then any flights left).  Each enemy weighs the lifts a little differently
        // (a hashed preference held for five seconds), so a squad splits between the stairs and the lifts instead of moving as one.
        const int dirF = (f.playerFloor < f.floor) ? -1 : 1, left = (f.playerFloor > f.floor) ? f.playerFloor - f.floor : f.floor - f.playerFloor;
        const float spd = (std::max)(0.5f, f.walkSpeed), perFlight = 2.4f + 9.0f / spd;
        float best = (sx > 1.0e8f) ? 1.0e9f : std::fabs(sx - f.x) / spd + perFlight * static_cast<float>(left);
        int use = -1, useTo = -1;
        const float liking = 0.75f + 0.5f * RiseRoll(f.id, f.time * 0.2f, 5);
        for (int c = 0; c < f.cars; ++c)
        {
            const int reach = (std::clamp)(f.playerFloor, f.carLo[c], f.carHi[c]);
            const int gain = (reach > f.floor) ? reach - f.floor : f.floor - reach;
            if (gain == 0 || ((reach - f.floor) > 0) != (dirF > 0)) continue;
            const float cost = (std::fabs(f.carX[c] - f.x) / spd + std::fabs(f.carPos[c] - static_cast<float>(f.floor)) * 1.0f + static_cast<float>(gain) * 0.9f + 1.2f) * liking
                             + perFlight * static_cast<float>(left - gain);
            if (cost < best) { best = cost; use = c; useTo = reach; }
        }
        if (use >= 0)
        {
            const float d = f.carX[use] - f.x;
            if (std::fabs(d) > 0.3f) { o.move = (d > 0.0f) ? 1 : -1; o.face = o.move; }
            else if (f.carHere[use]) { o.car = use; o.rideTo = useTo; }                 // the car is here, open: board it
            else o.face = (dx >= 0.0f) ? 1 : -1;                                        // wait for it, watching the agent's side
            return o;
        }
    }
    if (sx > 1.0e8f) { o.move = (dx >= 0.0f) ? 1 : -1; o.face = o.move; return o; }
    const float ds = sx - f.x;
    if (std::fabs(ds) < 0.35f) o.climb = (f.playerFloor < f.floor) ? -1 : 1;
    else { o.move = (ds > 0.0f) ? 1 : -1; o.face = o.move; }
    return o;
}

// The attract-mode agent.  Priorities, highest first:
//   1. DODGE: an enemy bullet reaching him within 0.45 s - duck under a high one, jump over a low one.
//   2. FIGHT: an enemy on his floor within 13 units - turn to face him, DUCK (a crouched shot hits a standing or crouching enemy, and the enemies'
//      high shots pass over) and FIRE; when the enemy stands under a ceiling lamp, jump and shoot the lamp down on him instead.
//   3. OBJECTIVE: walk to the goal the adapter picked (the next secret door, then the getaway car) and press UP to use it; on another floor take the
//      cheaper way there - the stairs, or an elevator whose shaft reaches toward the goal (walk + wait + ride, compared in seconds).
AIRiseOrder GamingAI::PilotRise(const AIRiseFacts& f)
{
    AIRiseOrder o;
    if (f.busy) return o;
    const float walk = (std::max)(0.5f, f.walkSpeed);
    auto sgn = [](float v) { return (v >= 0.0f) ? 1.0f : -1.0f; };
    const bool atStairTop = std::fabs(f.x - f.stairDownX) < 1.25f;                   // (the game takes DOWN within 1.1 of a stair head as "go down")
    // ---- 1. dodge
    float soonest = 1.0e9f; float soonY = 0.0f;
    for (int i = 0; i < f.shots; ++i)
    {
        if (f.shotV[i] <= 0.0f) continue;                                             // flying away from him
        const float t = std::fabs(f.shotDx[i]) / f.shotV[i];
        if (t < soonest) { soonest = t; soonY = f.shotY[i]; }
    }
    bool duck = false;
    if (!f.inCar && soonest < 0.45f)
    {
        if (soonY > 1.3f) duck = true;                                                // a high (standing-height) shot: get under it - the game's shots fly at about 1.56 standing, 1.05 crouched
        else if (!f.airborne) o.jump = true;                                          // a knee-height shot: hop over it
    }
    // ---- 2. fight
    int best = -1; float bestD = 13.0f;
    for (int i = 0; i < f.foes; ++i) if (std::fabs(f.foeDx[i]) < bestD) { bestD = std::fabs(f.foeDx[i]); best = i; }
    if (best >= 0 && !f.inCar)
    {
        const float dir = sgn(f.foeDx[best]);
        if (static_cast<int>(dir) != f.face) { o.mx = dir * 0.5f; o.down = duck && !atStairTop; o.jump = o.jump && !duck; return o; }   // turn to face him first
        if (f.foeUnderLamp[best] && bestD < 7.0f && !f.foeAiming[best] && !duck && !f.airborne) { o.jump = true; o.fire = true; return o; }   // drop the lamp on him
        if (!o.jump) duck = true;                                                     // fight from a crouch
        if (atStairTop) { duck = false; o.mx = -sgn(f.stairDownX - f.x) * 0.6f; }   // (down on the stair head would take the stairs: step off it first)
        o.down = duck; o.fire = true;
        return o;
    }
    if (duck && !atStairTop) { o.down = true; return o; }
    if (o.jump) return o;
    // ---- 3. objective: riding an elevator (the adapter lists the ridden car first)
    if (f.inCar)
    {
        const int lo = (f.cars > 0) ? f.carLo[0] : 0, hi = (f.cars > 0) ? f.carHi[0] : f.floors;
        const int target = (std::clamp)(f.goalFloor, lo, hi);
        const float diff = static_cast<float>(target) - f.carFloor;
        if (std::fabs(diff) > 0.45f) { if (diff > 0.0f) o.up = true; else o.down = true; return o; }   // hold the button until the car nears the floor (it stops at the next one)
        if (std::fabs(f.carFloor - std::round(f.carFloor)) < 0.03f)                   // level with the floor: step out toward the goal (or the stairs onward)
        {
            float tx = f.goalX;
            if (f.goalFloor != f.floor) tx = (f.goalFloor < f.floor) ? f.stairDownX : f.stairUpX;
            o.mx = (tx > 1.0e8f) ? 1.0f : sgn(tx - f.x);
        }
        return o;
    }
    if (f.goalFloor == f.floor)
    {
        const float d = f.goalX - f.x;
        if (std::fabs(d) < 0.3f) o.up = true; else o.mx = sgn(d) * ((std::fabs(d) < 1.0f) ? 0.5f : 1.0f);
        return o;
    }
    // another floor: stairs or an elevator, whichever gets him there sooner
    const int dirF = (f.goalFloor < f.floor) ? -1 : 1, floorsLeft = (f.goalFloor > f.floor) ? f.goalFloor - f.floor : f.floor - f.goalFloor;
    const float perFloorStairs = 2.2f + 9.0f / walk;                                  // a flight of stairs plus the walk to the next flight
    const float sx = (dirF < 0) ? f.stairDownX : f.stairUpX;
    float bestCost = (sx > 1.0e8f) ? 1.0e9f : std::fabs(sx - f.x) / walk + perFloorStairs * static_cast<float>(floorsLeft);
    int useCar = -1;
    for (int c = 0; c < f.cars; ++c)
    {
        const int reach = (std::clamp)(f.goalFloor, f.carLo[c], f.carHi[c]);
        const int gain = (reach > f.floor) ? reach - f.floor : f.floor - reach;
        if (gain == 0 || ((reach - f.floor) > 0) != (dirF > 0)) continue;
        const float cost = std::fabs(f.carX[c] - f.x) / walk + std::fabs(f.carPos[c] - static_cast<float>(f.floor)) * 1.2f + static_cast<float>(gain) * 1.2f + 1.5f
                         + perFloorStairs * static_cast<float>(floorsLeft - gain);
        if (cost < bestCost) { bestCost = cost; useCar = c; }
    }
    if (useCar >= 0)
    {
        const float d = f.carX[useCar] - f.x;
        if (std::fabs(d) > 0.25f) { o.mx = sgn(d) * ((std::fabs(d) < 1.0f) ? 0.5f : 1.0f); return o; }
        if (f.carHere[useCar]) { if (dirF > 0) o.up = true; else o.down = true; }  // the car is here with its doors open: step in
        return o;                                                                    // else wait for it
    }
    if (sx > 1.0e8f) { o.mx = (f.goalX > f.x) ? 1.0f : -1.0f; return o; }
    const float d = sx - f.x;
    if (std::fabs(d) < 0.3f) { if (dirF < 0) o.down = true; else o.up = true; }
    else o.mx = sgn(d) * ((std::fabs(d) < 1.0f) ? 0.5f : 1.0f);
    return o;
}

// ================================================================================================
//  VAULT RUNNER 2026 (Alt+F5)
// ================================================================================================
// A vault's pressure.  It climbs without pause through all 2000 vaults (p = climb / (climb + 120): 0 at vault 1, 0.5 at 121, 0.94 at 2000), so EVERY
// new vault's wardens run a little faster, climb out of holes a little sooner, carry gold longer and chase a little smarter than the last; the
// difficulty sets where each figure starts.  Speed is a share of the runner's: it rises toward 0.95 but never reaches it, so on the flat the runner
// can always break away - the danger is in being cut off.
AIVaultPace GamingAI::PlanVaultPace(int level, int difficulty)
{
    const int lv = level < 1 ? 1 : (level > 2000 ? 2000 : level);
    const int d = difficulty < 0 ? 0 : (difficulty > 3 ? 3 : difficulty);
    const float climb = static_cast<float>(lv - 1);
    const float p = climb / (climb + 120.0f);
    static const float kRatio[4] = { 0.46f, 0.54f, 0.62f, 0.70f };
    static const float kTrap[4]  = { 3.4f, 2.8f, 2.3f, 1.9f };
    static const float kHole[4]  = { 8.0f, 7.0f, 6.2f, 5.6f };
    AIVaultPace out;
    out.speedRatio   = kRatio[d] + (0.95f - kRatio[d]) * p;                                   // strictly rising with the vault
    // THE VAULT GROWS: 16 rows (about 4 storeys) at vault 1, then taller - fast at first, slower later (square root): about 21 rows at vault 50,
    // 26 at 200, 32 at 500, 38 at 1000 and the full 48 (about 13 storeys) at vault 2000.  A bigger field: longer routes, more ladders and gaps.
    out.rows         = (std::min)(kAiVaultRows, 16 + static_cast<int>(32.0f * std::sqrt(climb / 1999.0f) + 0.001f));
    out.guards       = (std::min)(14, 1 + (d + 1) / 2 + static_cast<int>(7.0f * p) + (out.rows - 16) / 8);   // 1 - 2 at vault 1; 11 - 14 at vault 2000 (one more per ~8 extra rows)
    out.trapSecs     = (std::max)(0.9f, kTrap[d] * (1.0f - 0.5f * p));                         // they climb out of holes sooner and sooner
    out.holeSecs     = (std::max)(4.2f, kHole[d] - 2.0f * p);                                  // and the holes close sooner
    out.respawnSecs  = (std::max)(0.8f, 3.2f - 0.35f * static_cast<float>(d) - 1.6f * p);    // a buried warden is back sooner
    out.pickupChance = (std::min)(0.8f, 0.22f + 0.08f * static_cast<float>(d) + 0.35f * p);
    out.carryCells   = 5 + d + static_cast<int>(10.0f * p);
    out.skill        = (std::min)(1.0f, 0.45f + 0.12f * static_cast<float>(d) + 0.5f * p);    // share of moves taken by the full route search
    out.barkGap      = (std::max)(3.0f, 7.0f - 3.0f * p);
    out.kinds        = (lv >= 35) ? 5 : ((lv >= 20) ? 4 : ((lv >= 12) ? 3 : ((lv >= 5) ? 2 : 1)));
    return out;
}

namespace {
// The navigation map seen by the vault policies.  Outside the grid: the side walls and the bedrock are solid, the air above row 0 is open.
struct VaultNav
{
    const uint8_t* n = nullptr;
    uint8_t At(int c, int r) const
    {
        if (c < 0 || c >= kAiVaultCols || r >= kAiVaultRows) return kAiVaultSolid;
        if (r < 0) return 0;
        return n[r * kAiVaultCols + c];
    }
    bool Solid(int c, int r) const { return (At(c, r) & kAiVaultSolid) != 0; }
    // A body at (c, r) is held up by a ladder or bar in its cell, or by something solid, a ladder or a trapped warden's head below it.
    bool Supported(int c, int r) const
    {
        if (At(c, r) & (kAiVaultLadder | kAiVaultBar)) return true;
        return (At(c, r + 1) & (kAiVaultSolid | kAiVaultLadder | kAiVaultHead)) != 0;
    }
    bool OpenHole(int c, int r) const { const uint8_t a = At(c, r); return (a & kAiVaultHole) && !(a & kAiVaultHead); }
    // Where a body entering (c, r) comes to rest.  A warden stops IN the first open hole he drops into (trapped); the runner falls through holes.
    int Land(int c, int r, bool warden, bool& trapped) const
    {
        trapped = false;
        if (warden && OpenHole(c, r)) { trapped = true; return r; }
        while (r < kAiVaultRows - 1 && !Supported(c, r))
        {
            ++r;
            if (warden && OpenHole(c, r)) { trapped = true; return r; }
        }
        return r;
    }
};
constexpr int kVaultCells = kAiVaultCols * kAiVaultRows;
const int kVaultDx[4] = { -1, 1, 0, 0 }, kVaultDy[4] = { 0, 0, -1, 1 };          // the four steps: left, right, up, down

// The resting cell one step from resting cell (c, r) leads to (after any fall); false when the step is not possible.  The same rules as the game's
// (VrCanStep in VaultRunnerPlay.inl): sideways into any non-solid cell; up only on a ladder; down onto a ladder, or off a ladder / bar into open space.
bool VaultStep(const VaultNav& N, int c, int r, int dx, int dy, bool warden, int& oc, int& orow, bool& trapped)
{
    trapped = false;
    if (dx != 0) { if (N.Solid(c + dx, r)) return false; }
    else if (dy < 0) { if (!(N.At(c, r) & kAiVaultLadder) || r <= 0 || N.Solid(c, r - 1)) return false; }
    else if (dy > 0)
    {
        if (r >= kAiVaultRows - 1 || N.Solid(c, r + 1)) return false;
        if (!((N.At(c, r + 1) & kAiVaultLadder) || (N.At(c, r) & (kAiVaultLadder | kAiVaultBar)))) return false;
    }
    else return false;
    oc = c + dx;
    orow = N.Land(oc, r + dy, warden, trapped);
    return true;
}

// Breadth-first search over resting cells from (c, r): dist[] (-1 = not reached) and first[] (the first step, 0 .. 3, of the route to each cell).
// blocked(col, row, fromStart, step) excludes a cell.  Fixed arrays, no allocation: 448 cells, a few hundred steps at most.
template <class Block> void VaultSearch(const VaultNav& N, int c, int r, bool warden, Block blocked, int16_t* dist, int8_t* first)
{
    for (int i = 0; i < kVaultCells; ++i) { dist[i] = -1; first[i] = -1; }
    if (c < 0 || c >= kAiVaultCols || r < 0 || r >= kAiVaultRows) return;
    int16_t queue[kVaultCells]; int head = 0, tail = 0;
    const int s = r * kAiVaultCols + c;
    dist[s] = 0; queue[tail++] = static_cast<int16_t>(s);
    while (head < tail)
    {
        const int cur = queue[head++], cc = cur % kAiVaultCols, cr = cur / kAiVaultCols;
        for (int k = 0; k < 4; ++k)
        {
            int oc = 0, orow = 0; bool trapped = false;
            if (!VaultStep(N, cc, cr, kVaultDx[k], kVaultDy[k], warden, oc, orow, trapped) || trapped) continue;   // (a warden never walks into an open hole on purpose)
            const int to = orow * kAiVaultCols + oc;
            if (dist[to] >= 0 || blocked(oc, orow, cur == s, k)) continue;
            dist[to] = static_cast<int16_t>(dist[cur] + 1);
            first[to] = static_cast<int8_t>((cur == s) ? k : first[cur]);
            queue[tail++] = static_cast<int16_t>(to);
        }
    }
}
// A repeatable 0 .. 1 roll for one warden that holds for 0.7 s (so a choice does not flicker frame to frame).
float VaultRoll(int id, float time, int salt)
{
    uint32_t h = static_cast<uint32_t>(id + 1) * 2654435761u ^ (static_cast<uint32_t>(time / 0.7f) + static_cast<uint32_t>(salt) * 40503u) * 2246822519u;
    h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 13;
    return static_cast<float>(h & 0xFFFFu) / 65535.0f;
}
// The runner may dig the brick below-and-beside him at column x when it is intact brick and the cell above it is open (no ladder, no warden).
bool VaultCanDig(const VaultNav& N, int x, int r)
{
    if (x < 0 || x >= kAiVaultCols || r + 1 >= kAiVaultRows) return false;
    const uint8_t below = N.At(x, r + 1), beside = N.At(x, r);
    return (below & kAiVaultBrick) && (below & kAiVaultSolid) && !(beside & (kAiVaultSolid | kAiVaultLadder | kAiVaultGuard));
}
}   // namespace

// One warden's step.  With the pace's SKILL he follows the shortest route (falls included) to the runner's cell - or, when the runner cannot be
// reached, to the reachable cell nearest him (rows weigh triple: being on the wrong level is what matters).  Otherwise he chases GREEDILY, the old
// way: up or down toward the runner's row when he can, then sideways toward him - which is what lets a careful runner lead him into a hole.
// He never steps into a cell another warden holds.
AIVaultGuardOrder GamingAI::ChooseVaultGuard(const AIVaultGuardFacts& f)
{
    AIVaultGuardOrder o;
    if (!f.nav) return o;
    const VaultNav N{ f.nav };
    auto firstFree = [&](int k) { return !(N.At(f.col + kVaultDx[k], f.row + kVaultDy[k]) & kAiVaultGuard); };
    if (VaultRoll(f.id, f.time, 7) < f.skill)
    {
        int16_t dist[kVaultCells]; int8_t first[kVaultCells];
        VaultSearch(N, f.col, f.row, true, [&](int, int, bool fromStart, int k) { return fromStart && !firstFree(k); }, dist, first);
        int best = f.row * kAiVaultCols + f.col, bestScore = 1 << 30;
        for (int i = 0; i < kVaultCells; ++i)
        {
            if (dist[i] < 0) continue;
            const int dr = std::abs(i / kAiVaultCols - f.playerRow), dc = std::abs(i % kAiVaultCols - f.playerCol);
            const int score = (3 * dr + dc) * 64 + dist[i];
            if (score < bestScore) { bestScore = score; best = i; }
        }
        if (first[best] >= 0) { o.dx = kVaultDx[first[best]]; o.dy = kVaultDy[first[best]]; return o; }
        if (best == f.row * kAiVaultCols + f.col && f.col == f.playerCol && f.row == f.playerRow) return o;   // (on him: nothing to do)
    }
    // the greedy chase
    const int dr = f.playerRow - f.row, dc = f.playerCol - f.col;
    const int side = (dc != 0) ? (dc > 0 ? 1 : -1) : ((VaultRoll(f.id, f.time, 11) < 0.5f) ? -1 : 1);
    const int pref[4][2] = { { 0, dr < 0 ? -1 : (dr > 0 ? 1 : 0) }, { side, 0 }, { 0, 0 }, { -side, 0 } };
    for (const auto& p : pref)
    {
        if (p[0] == 0 && p[1] == 0) continue;
        int k = 0; while (k < 4 && !(kVaultDx[k] == p[0] && kVaultDy[k] == p[1])) ++k;
        int oc = 0, orow = 0; bool trapped = false;
        if (k < 4 && firstFree(k) && VaultStep(N, f.col, f.row, p[0], p[1], true, oc, orow, trapped) && !trapped) { o.dx = p[0]; o.dy = p[1]; return o; }
    }
    return o;
}

// ---- THE RUNNER'S LEARNING (see AIVaultMemory in GamingAI.h) ---------------------------------------------------------------------------------
namespace {
// A repeatable 0 .. 1 value for (seed, salt): the run's tie-breaks and exploration rolls.
float VaultJit(uint32_t seed, int salt)
{
    uint32_t h = seed * 2654435761u ^ (static_cast<uint32_t>(salt) + 0x9E3779B9u) * 2246822519u;
    h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 13;
    return static_cast<float>(h & 0xFFFFu) / 65535.0f;
}
// THE STYLE BANDIT shared by the demo players that learn (Vault Runner's runner, Street Thug's thug): picks the next of n styles - one time in five a
// random one (exploration), otherwise UCB1 over the learned values (exploitation, with a bonus for the little-tried).  `avoid` (-1 none) is never
// chosen: the style that just failed.
int StyleBanditPick(const float* value, const int* tries, int n, uint32_t seed, int avoid)
{
    int total = 0;
    for (int s = 0; s < n; ++s) total += tries[s];
    if (VaultJit(seed, 9001 + total) < 0.2f)
    {
        int s = static_cast<int>(VaultJit(seed, 9101 + total) * static_cast<float>(n)) % n;
        if (s == avoid) s = (s + 1) % n;
        return s;
    }
    int best = (avoid == 0) ? 1 : 0; float bestV = -1.0e9f;
    for (int s = 0; s < n; ++s)
    {
        if (s == avoid) continue;
        const float v = value[s] + 0.45f * std::sqrt(std::log(static_cast<float>(total) + 2.0f) / (static_cast<float>(tries[s]) + 1.0f)) + 0.04f * VaultJit(seed, 9201 + s);
        if (v > bestV) { bestV = v; best = s; }
    }
    return best;
}
int VaultPickStyle(const AIVaultMemory& m, int avoid) { return StyleBanditPick(m.value, m.tries, kAiVaultStyles, m.seed, avoid); }
void VaultSwitchStyle(AIVaultMemory& m, int avoid)
{
    m.style = VaultPickStyle(m, avoid);
    ++m.tries[m.style];
    m.target = -1; m.targetT = 0.0f;
}
// Moves the style in use toward `goal` at the fast learning rate.
void VaultScore(AIVaultMemory& m, float goal) { m.value[m.style] = (std::clamp)(m.value[m.style] + 0.3f * (goal - m.value[m.style]), 0.05f, 1.5f); }
}   // namespace

void GamingAI::BeginVaultRun(AIVaultMemory& m, uint32_t seed, bool newVault)
{
    m.seed = seed ^ (static_cast<uint32_t>(m.runs) * 0x85EBCA6Bu);
    if (newVault) for (float& d : m.danger) d = 0.0f;                              // (a new vault: the old danger map means nothing here)
    for (float& v : m.visit) v = 0.0f;
    m.lastCell = -1; m.target = -1; m.lastTime = 0.0f; m.sinceGain = 0.0f; m.targetT = 0.0f; m.wander = 0.0f;
    ++m.runs;
    VaultSwitchStyle(m, -1);
}

void GamingAI::LearnVault(AIVaultMemory& m, AIVaultEvent ev, int col, int row)
{
    switch (ev)
    {
    case kAiVaultEvGold:  m.value[m.style] = (std::min)(1.5f, m.value[m.style] + 0.04f); m.sinceGain = 0.0f; m.target = -1; m.wander = 0.0f; break;
    case kAiVaultEvTrap:  m.value[m.style] = (std::min)(1.5f, m.value[m.style] + 0.015f); break;
    case kAiVaultEvBury:  m.value[m.style] = (std::min)(1.5f, m.value[m.style] + 0.04f); m.sinceGain = (std::max)(0.0f, m.sinceGain - 4.0f); break;
    case kAiVaultEvCleared: VaultScore(m, 1.5f); break;
    case kAiVaultEvCaught:
    {
        // remember WHERE (this vault): the cell and, at half weight, its neighbours; the style that walked into it pays and is swapped at once
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx)
            {
                const int x = col + dx, y = row + dy;
                if (x < 0 || x >= kAiVaultCols || y < 0 || y >= kAiVaultRows) continue;
                m.danger[y * kAiVaultCols + x] += (dx == 0 && dy == 0) ? 1.0f : 0.5f;
            }
        VaultScore(m, 0.0f);
        m.seed = m.seed * 1664525u + 1013904223u;                                   // a new seed too: the next life takes other routes
        VaultSwitchStyle(m, m.style);
        for (float& v : m.visit) v = 0.0f;
        m.sinceGain = 0.0f; m.wander = 0.0f; m.lastCell = -1;
        break;
    }
    default: break;
    }
}

// The attract-mode runner, now ADAPTIVE (memory: AIVaultMemory, above).  1) A free warden closing in along his row with nothing between: dig the
// brick in front so he drops into the hole (the TRAPPER digs from 2 - 6 cells, the CAUTIOUS only from 2 - 3, the others 2 - 4).  2) Choose a target -
// gold, or once the escape ladder stands a top-row cell - by the style's own scoring plus the danger map, the visit map and the run's seed, and keep
// it for a few seconds (no dithering); route to it avoiding open holes, the cells round the free wardens (two cells for the CAUTIOUS) and the cells
// where it was caught, then - failing that - by any route.  3) Gold carried away with none left lying: go after the nearest carrier.  4) No route
// at all: step away from the wardens (seeded tie-breaks).  A loop or a long time without gold swaps the style and sends it to a random target.
AIVaultOrder GamingAI::PilotVault(const AIVaultFacts& f, AIVaultMemory& m)
{
    AIVaultOrder o;
    if (!f.nav) return o;
    const VaultNav N{ f.nav };
    const int c = f.col, r = f.row, here = r * kAiVaultCols + c;
    // ---- the clock, the visit map and the loop / stall watch
    const float dt = (m.lastTime > 0.0f && f.time > m.lastTime) ? (std::min)(0.5f, f.time - m.lastTime) : 0.0f;
    m.lastTime = f.time; m.sinceGain += dt; m.targetT -= dt; m.wander = (std::max)(0.0f, m.wander - dt);
    if (here >= 0 && here < kVaultCells && here != m.lastCell) { m.visit[here] += 1.0f; m.lastCell = here; }
    if (dt > 0.0f) { const float k = 1.0f - 0.12f * dt; for (float& v : m.visit) v *= k; }
    if (here >= 0 && here < kVaultCells && (m.visit[here] > 5.0f || m.sinceGain > 14.0f))
    {
        m.value[m.style] = (std::max)(0.05f, m.value[m.style] - 0.1f);             // stuck in a loop / getting nowhere: this style pays,
        VaultSwitchStyle(m, m.style);                                                // another takes over
        m.wander = 4.0f; m.sinceGain = 0.0f;                                         // and it heads for a random target for a while
        for (float& v : m.visit) v = 0.0f;
    }
    const int style = m.style;
    // ---- 1) the trap dig
    const int digMax = (style == kAiVaultTrapper) ? 6 : ((style == kAiVaultCautious) ? 3 : 4);
    for (int i = 0; i < f.guards && i < kAiVaultGuards; ++i)
    {
        if (f.guardTrapped[i] || f.guardRow[i] != r) continue;
        const int dc = f.guardCol[i] - c, side = (dc > 0) ? 1 : -1, ad = std::abs(dc);
        if (ad < 2 || ad > digMax) continue;
        bool clear = true;
        for (int x = c + side; x != f.guardCol[i]; x += side) if (N.Solid(x, r)) clear = false;
        if (clear && N.Supported(c, r) && !(N.At(c, r) & kAiVaultBar) && VaultCanDig(N, c + side, r)) { o.dig = side; return o; }
    }
    const int berth = (style == kAiVaultCautious) ? 2 : 1;
    auto gapAt = [&](int x, int y) { int g = 99; for (int i = 0; i < f.guards && i < kAiVaultGuards; ++i) if (!f.guardTrapped[i]) g = (std::min)(g, std::abs(x - f.guardCol[i]) + 2 * std::abs(y - f.guardRow[i])); return g; };
    auto crowded = [&](int x, int y)
    {
        for (int i = 0; i < f.guards && i < kAiVaultGuards; ++i)
            if (!f.guardTrapped[i] && std::abs(x - f.guardCol[i]) <= berth && std::abs(y - f.guardRow[i]) <= berth) return true;
        return false;
    };
    auto pit = [&](int x, int y) { return N.OpenHole(x, y); };
    auto rowHasWarden = [&](int y) { for (int i = 0; i < f.guards && i < kAiVaultGuards; ++i) if (!f.guardTrapped[i] && f.guardRow[i] == y) return true; return false; };
    // a target's score (lower is better) by the style, plus what it has learned
    auto score = [&](int cell, int d) -> float
    {
        const int x = cell % kAiVaultCols, y = cell / kAiVaultCols;
        if (m.wander > 0.0f) return 100.0f * VaultJit(m.seed, cell + 5000) + 0.05f * static_cast<float>(d);   // a random target, to break a loop
        float s = static_cast<float>(d);
        switch (style)
        {
        case kAiVaultCautious: s += 3.0f * static_cast<float>((std::max)(0, 6 - gapAt(x, y))); break;
        case kAiVaultTrapper:  if (rowHasWarden(y)) s -= 3.0f; break;                                   // bait: work the storeys the wardens walk
        case kAiVaultSweeper:  s = 0.5f * static_cast<float>(d) + 4.0f * static_cast<float>(y); break;  // the highest storey first
        default: break;
        }
        return s + 6.0f * m.danger[cell] + 0.8f * m.visit[cell] + 3.0f * VaultJit(m.seed, cell);
    };
    int16_t dist[kVaultCells]; int8_t first[kVaultCells];
    for (int pass = 0; pass < 2; ++pass)
    {
        VaultSearch(N, c, r, false, [&](int x, int y, bool, int) { return pit(x, y) || (pass == 0 && (crowded(x, y) || m.danger[y * kAiVaultCols + x] > 0.6f)); }, dist, first);
        int best = -1; float bs = 1.0e9f;
        if (f.escapeOpen) { for (int x = 0; x < kAiVaultCols; ++x) { const int cell = f.topRow * kAiVaultCols + x; if (cell >= 0 && cell < kVaultCells && dist[cell] > 0) { const float s = score(cell, dist[cell]); if (s < bs) { bs = s; best = cell; } } } }   // the exit: the vault's top row
        else
            for (int i = 0; i < f.golds && i < kAiVaultGold; ++i)
            {
                const int cell = f.goldRow[i] * kAiVaultCols + f.goldCol[i];
                if (cell >= 0 && cell < kVaultCells && dist[cell] > 0) { const float s = score(cell, dist[cell]); if (s < bs) { bs = s; best = cell; } }
            }
        // commitment: keep the target chosen a moment ago while it is still reachable and not much worse (no dithering between two bars)
        if (best >= 0 && m.target >= 0 && m.target < kVaultCells && m.targetT > 0.0f && m.target != best && dist[m.target] > 0)
        {
            bool still = f.escapeOpen ? (m.target / kAiVaultCols == f.topRow) : false;
            for (int i = 0; i < f.golds && i < kAiVaultGold && !still; ++i) if (f.goldRow[i] * kAiVaultCols + f.goldCol[i] == m.target) still = true;
            if (still && score(m.target, dist[m.target]) < bs + 5.0f) best = m.target;
        }
        if (best >= 0 && best != m.target) { m.target = best; m.targetT = 3.0f; }
        if (!f.escapeOpen && best < 0 && f.golds == 0)                                      // every bar is being carried: close in on a carrier
        {
            int bd = 1 << 30;
            for (int i = 0; i < f.guards && i < kAiVaultGuards; ++i)
            {
                if (!f.guardCarry[i]) continue;
                for (int k = 0; k < kVaultCells; ++k)
                    if (dist[k] > 0 && k / kAiVaultCols == f.guardRow[i] && std::abs(k % kAiVaultCols - f.guardCol[i]) >= 3 && dist[k] < bd) { bd = dist[k]; best = k; }
            }
        }
        if (best >= 0 && first[best] >= 0) { o.dx = kVaultDx[first[best]]; o.dy = kVaultDy[first[best]]; return o; }
    }
    // ---- 4) no route: the step that opens the gap most (avoiding where it was caught and where it keeps going; the seed breaks ties)
    int bestK = -1; float bestV = static_cast<float>(gapAt(c, r)) * 10.0f;
    for (int k = 0; k < 4; ++k)
    {
        int oc = 0, orow = 0; bool trapped = false;
        if (!VaultStep(N, c, r, kVaultDx[k], kVaultDy[k], false, oc, orow, trapped) || pit(oc, orow)) continue;
        const int cell = orow * kAiVaultCols + oc;
        const float v = static_cast<float>(gapAt(oc, orow)) * 10.0f - 5.0f * m.danger[cell] - m.visit[cell] + 2.0f * VaultJit(m.seed + static_cast<uint32_t>(here), k);
        if (v > bestV) { bestV = v; bestK = k; }
    }
    if (bestK >= 0) { o.dx = kVaultDx[bestK]; o.dy = kVaultDy[bestK]; }
    return o;
}

// ---- STREET THUG: THE DEMO THUG'S PLAYING STYLES (see AIStreetStyleMemory in GamingAI.h) ------------------------------------------------------
namespace {
void StreetSwitchStyle(AIStreetStyleMemory& m, int avoid)
{
    m.style = StyleBanditPick(m.value, m.tries, kAiStreetStyles, m.seed, avoid);
    ++m.tries[m.style];
}
void StreetScore(AIStreetStyleMemory& m, float goal) { m.value[m.style] = (std::clamp)(m.value[m.style] + 0.3f * (goal - m.value[m.style]), 0.05f, 1.5f); }
// Adds `amount` to the danger cell at (x, z) and half of it to the eight round it.
void StreetMark(AIStreetStyleMemory& m, float x, float z, float amount)
{
    const int cx = static_cast<int>(x / m.cell), cz = static_cast<int>(z / m.cell);
    for (int dz = -1; dz <= 1; ++dz)
        for (int dx = -1; dx <= 1; ++dx)
        {
            const int gx = cx + dx, gz = cz + dz;
            if (gx < 0 || gz < 0 || gx >= kAiStreetDangerGrid || gz >= kAiStreetDangerGrid) continue;
            float& d = m.danger[gz * kAiStreetDangerGrid + gx];
            d = (std::min)(6.0f, d + ((dx == 0 && dz == 0) ? amount : 0.5f * amount));
        }
}
}   // namespace

void GamingAI::BeginStreetRun(AIStreetStyleMemory& m, uint32_t seed, float citySize, bool newCity)
{
    m.seed = seed ^ (static_cast<uint32_t>(m.runs) * 0x85EBCA6Bu);
    m.cell = (std::max)(4.0f, citySize / static_cast<float>(kAiStreetDangerGrid));
    if (newCity) for (float& d : m.danger) d = 0.0f;
    ++m.runs;
    StreetSwitchStyle(m, -1);
}

void GamingAI::LearnStreet(AIStreetStyleMemory& m, AIStreetEvent ev, float x, float z, float amount)
{
    switch (ev)
    {
    case kAiStreetEvJobDone:  StreetScore(m, 1.5f); break;
    case kAiStreetEvScore:    m.value[m.style] = (std::min)(1.5f, m.value[m.style] + (std::min)(0.05f, 0.00004f * amount)); break;   // (amount = points earned)
    case kAiStreetEvHurt:                                                                                                                // (amount = health lost)
        m.value[m.style] = (std::max)(0.05f, m.value[m.style] - (std::min)(0.03f, 0.0006f * amount));
        StreetMark(m, x, z, (std::min)(0.4f, 0.01f * amount));
        break;
    case kAiStreetEvLifeLost:                                                                                                            // killed or busted: remember where, and change
        StreetMark(m, x, z, 1.0f);
        StreetScore(m, 0.0f);
        m.seed = m.seed * 1664525u + 1013904223u;
        StreetSwitchStyle(m, m.style);
        break;
    case kAiStreetEvStuck:
        m.value[m.style] = (std::max)(0.05f, m.value[m.style] - 0.1f);
        StreetSwitchStyle(m, m.style);
        break;
    default: break;
    }
}

AIStreetStyleKnobs GamingAI::StreetStyleKnobs(const AIStreetStyleMemory& m)
{
    AIStreetStyleKnobs k;
    switch (m.style)
    {
    case kAiStreetAggressive: k.fightOnSight = true; k.dpsScale = 1.4f; k.huntSeeT = 4.0f; k.dangerWeight = 0.6f; break;
    case kAiStreetStealthy:   k.dpsScale = 0.8f; k.huntSeeT = 10.0f; k.dangerWeight = 2.0f; k.carDistance = 120.0f; break;
    case kAiStreetDriver:     k.carDistance = 40.0f; break;
    case kAiStreetPrepared:   k.healBelow = 0.6f; k.dangerWeight = 1.3f; break;
    default: break;                                                                                                 // BALANCED: the plain policy
    }
    return k;
}

// What a street move to (x, z) costs on top of the live danger: the danger map, weighted by the style, plus the run's tiny seeded tie-break.
float GamingAI::StreetMovePenalty(const AIStreetStyleMemory& m, float x, float z, int salt)
{
    const int cx = static_cast<int>(x / m.cell), cz = static_cast<int>(z / m.cell);
    float d = 0.0f;
    if (cx >= 0 && cz >= 0 && cx < kAiStreetDangerGrid && cz < kAiStreetDangerGrid) d = (std::min)(4.0f, m.danger[cz * kAiStreetDangerGrid + cx]);
    return StreetStyleKnobs(m).dangerWeight * 0.12f * d + 0.02f * VaultJit(m.seed + static_cast<uint32_t>(cx * 131 + cz), salt);
}

const wchar_t* GamingAI::StreetStyleName(int style)
{
    static const wchar_t* const kName[kAiStreetStyles] = { L"BALANCED", L"AGGRESSIVE", L"STEALTHY", L"DRIVER", L"PREPARED" };
    return kName[(std::clamp)(style, 0, kAiStreetStyles - 1)];
}

// ================================================================================================
//  TERROR LIGHT (Alt+F7)
// ================================================================================================
// A floor's pressure.  p = climb / (climb + 300): 0 at floor 1, 0.5 at floor 301, 0.94 at floor 5000 - so every floor is a little harder than the
// last, fastest early on.  The difficulty (0 EASY, 1 NORMAL, 2 NIGHTMARE, 3 HELL, 4 INFERNO) sets the starting point of every curve.  The demons'
// raw strength comes from the game's monster level; these multipliers only shape it.
AITerrorPace GamingAI::PlanTerrorFloor(int floor, int difficulty)
{
    const int f = floor < 1 ? 1 : (floor > 5000 ? 5000 : floor);
    const int d = difficulty < 0 ? 0 : (difficulty > 4 ? 4 : difficulty);
    const float climb = static_cast<float>(f - 1), p = climb / (climb + 300.0f);
    static const float kHp[5]   = { 0.70f, 1.00f, 1.45f, 2.00f, 2.80f };
    static const float kDmg[5]  = { 0.65f, 1.00f, 1.35f, 1.80f, 2.40f };
    static const float kXp[5]   = { 0.80f, 1.00f, 1.30f, 1.70f, 2.20f };
    static const float kLoot[5] = { 0.90f, 1.00f, 1.20f, 1.40f, 1.70f };
    AITerrorPace out;
    out.hpMul = kHp[d] * (1.0f + 0.35f * p);                    // on top of the per-floor monster level (TlMonHpScale): deeper demons are tougher still
    out.dmgMul = kDmg[d] * (1.0f + 0.25f * p);
    out.speedMul = 0.90f + 0.07f * static_cast<float>(d) + 0.08f * p;
    out.aggression = (std::min)(0.95f, 0.40f + 0.10f * static_cast<float>(d) + 0.20f * p);
    out.champShare = 0.03f + 0.012f * static_cast<float>(d) + 0.06f * p;
    out.castRate = 1.0f + 0.08f * static_cast<float>(d) + 0.25f * p;
    out.xpMul = kXp[d]; out.lootMul = kLoot[d];
    out.trapDmg = kDmg[d] * (0.8f + 0.2f * p);
    // the floor fills up as you descend: +6 demons by floor 10, +26 by 50, +41 by 100, +72 by 500, +80 deep down (the game caps it at its pool)
    const float crowd = climb / (climb + 120.0f);
    out.monsters = (std::min)(150, 22 + 6 * d + static_cast<int>(90.0f * crowd));
    out.packMax = 3 + d + static_cast<int>(4.0f * crowd);
    out.traps = (std::min)(40, 3 + 2 * d + static_cast<int>(14.0f * p));
    out.hazards = 1 + static_cast<int>(3.0f * p);
    out.monsterLevel = 1.0f + climb / 20.0f;
    return out;
}

// One demon's choice.  Melee demons close in (straight at the hero when they can see him and he is near, otherwise down the flow field) and strike
// when in reach.  Ranged and casting demons hold their range: they back off when the hero is too close (bosses never do), side-step while their
// attack recharges, and fire when it is ready and the line is clear.  A badly hurt common demon with no pack left about it may flee.  Bosses use
// their second attack whenever it is ready and in reach; enraged, they always close in.
AITerrorFoeOrder GamingAI::ChooseTerrorFoe(const AITerrorFoeFacts& f)
{
    AITerrorFoeOrder o;
    const float len = f.dist > 1.0e-3f ? f.dist : 1.0e-3f;
    const float tx = f.dx / len, tz = f.dz / len;                                   // straight toward the hero
    const bool haveFlow = (f.flowX != 0.0f || f.flowZ != 0.0f);
    auto chase = [&]()
    {
        o.act = kAiTerrorChase;
        if ((f.sight && f.dist < 5.0f) || !haveFlow) { o.mx = tx; o.mz = tz; }
        else { o.mx = f.flowX; o.mz = f.flowZ; }
    };
    if (f.boss >= 2 && f.ready2 && f.range2 > 0.0f && f.dist <= f.range2 && f.sight) { o.act = kAiTerrorSpecial; return o; }
    if (f.boss == 0 && f.hp < 0.22f && f.allies == 0 && f.aggression < 0.6f && f.dist < 6.0f && f.heroHp > 0.3f)
    {
        o.act = kAiTerrorRetreat; o.mx = -tx; o.mz = -tz; return o;                  // a lone, broken demon runs
    }
    if (!f.ranged || f.enraged)
    {
        if (f.dist <= f.range && f.ready && f.sight) { o.act = kAiTerrorAttack; return o; }
        if (f.dist <= f.range * 0.85f) { o.act = kAiTerrorIdle; return o; }        // in reach, waiting for the attack to recharge
        chase(); return o;
    }
    // ranged / caster
    const float keep = f.range * (0.45f - 0.2f * f.aggression);
    if (f.boss == 0 && f.dist < keep && f.sight) { o.act = kAiTerrorRetreat; o.mx = -tx; o.mz = -tz; return o; }
    if (f.dist <= f.range && f.sight)
    {
        if (f.ready) { o.act = kAiTerrorAttack; return o; }
        // side-step round the hero while reloading (the side depends on the demon, and swaps every few seconds)
        const float side = (((f.id + static_cast<int>(f.time * 0.35f)) & 1) != 0) ? 1.0f : -1.0f;
        o.act = kAiTerrorStrafe; o.mx = -tz * side; o.mz = tx * side;
        if (f.dist > f.range * 0.8f) { o.mx = 0.6f * o.mx + 0.8f * tx; o.mz = 0.6f * o.mz + 0.8f * tz; }
        const float l = std::sqrt(o.mx * o.mx + o.mz * o.mz);
        if (l > 1.0e-4f) { o.mx /= l; o.mz /= l; }
        return o;
    }
    chase(); return o;
}

// THE FLOW FIELD: a breadth-first search out from `goal` over every tile whose flags meet passMask, 8-way, a diagonal step allowed only when both
// tiles it cuts past are passable too (no squeezing through wall corners).  dist[i] = steps from tile i to the goal; 0xFFFF where it cannot be
// reached.  One search (4096 tiles, about 30k operations) serves every demon chasing the hero.
void GamingAI::BuildTerrorFlow(const uint8_t* nav, int w, int h, int goal, uint8_t passMask, AITerrorField& field, int reach, uint8_t avoidMask, const int* block, int blocks)
{
    if (w <= 0 || h <= 0) { field.touched.clear(); return; }
    const int n = w * h;
    // fit the field to the floor (a new size starts clean); otherwise only the tiles the last search reached are reset
    if (field.w != w || field.h != h || static_cast<int>(field.dist.size()) != n)
    {
        field.dist.assign(static_cast<size_t>(n), static_cast<uint16_t>(0xFFFFu));
        field.w = w; field.h = h;
        field.touched.clear(); field.touched.reserve(static_cast<size_t>((std::min)(n, 65536)));
    }
    else for (const int i : field.touched) field.dist[static_cast<size_t>(i)] = 0xFFFFu;
    field.touched.clear();
    if (!nav || goal < 0 || goal >= n) return;
    // the REACH: tiles at the limit are listed (their distance is known) but not expanded further
    const uint16_t limit = static_cast<uint16_t>((reach > 0) ? (std::min)(reach, 0xFFFE) : 0xFFFE);
    field.dist[static_cast<size_t>(goal)] = 0; field.touched.push_back(goal);
    static const int kDx[8] = { 1, -1, 0, 0, 1, 1, -1, -1 }, kDz[8] = { 0, 0, 1, -1, 1, -1, 1, -1 };
    for (size_t head = 0; head < field.touched.size(); ++head)                      // (an index, not an iterator: the list grows as it is walked)
    {
        const int cur = field.touched[head], cx = cur % w, cz = cur / w;
        if (field.dist[static_cast<size_t>(cur)] >= limit) continue;
        const uint16_t nd = static_cast<uint16_t>(field.dist[static_cast<size_t>(cur)] + 1u);
        for (int k = 0; k < 8; ++k)
        {
            const int nx = cx + kDx[k], nz = cz + kDz[k];
            if (nx < 0 || nz < 0 || nx >= w || nz >= h) continue;
            const int ni = nz * w + nx;
            if (field.dist[static_cast<size_t>(ni)] != 0xFFFFu || (nav[ni] & passMask) == 0 || (nav[ni] & avoidMask) != 0) continue;
            if (k >= 4 && ((nav[cz * w + nx] & passMask) == 0 || (nav[nz * w + cx] & passMask) == 0)) continue;   // no cutting a wall's corner
            if (blocks > 0 && block)                                                       // the caller's forbidden tiles (a handful: a linear look)
            {
                bool shut = false;
                for (int b = 0; b < blocks && !shut; ++b) shut = block[b] == ni;
                if (shut) continue;
            }
            field.dist[static_cast<size_t>(ni)] = nd; field.touched.push_back(ni);
        }
    }
}
int GamingAI::TerrorFlowStep(const uint8_t* nav, int w, int h, const AITerrorField& field, int from, uint8_t passMask)
{
    const int n = w * h;
    if (!nav || w <= 0 || h <= 0 || field.w != w || field.h != h || from < 0 || from >= n) return -1;
    const uint16_t here = field.At(from);
    if (here == 0xFFFFu || here == 0u) return -1;
    static const int kDx[8] = { 1, -1, 0, 0, 1, 1, -1, -1 }, kDz[8] = { 0, 0, 1, -1, 1, -1, 1, -1 };
    const int cx = from % w, cz = from / w;
    int best = -1; uint16_t bd = here;
    for (int k = 0; k < 8; ++k)
    {
        const int nx = cx + kDx[k], nz = cz + kDz[k];
        if (nx < 0 || nz < 0 || nx >= w || nz >= h) continue;
        const int ni = nz * w + nx;
        if (field.dist[static_cast<size_t>(ni)] >= bd || (nav[ni] & passMask) == 0) continue;
        if (k >= 4 && ((nav[cz * w + nx] & passMask) == 0 || (nav[nz * w + cx] & passMask) == 0)) continue;
        bd = field.dist[static_cast<size_t>(ni)]; best = ni;
    }
    return best;
}

// THE ATTRACT-MODE HERO.  In order: drink a potion when low (healing under 40 %, mana under 15 %); FIGHT the nearest demon in sight - the best ready
// skill that reaches it (an area skill when three or more are close), melee classes walking in, ranged classes keeping 5 - 9 units away; otherwise
// WALK to a goal chosen over the route search's distances: the game's targets (loot, levers, the next rune plate, chests, shrines, urns), then the
// open stairs, then the nearest edge of the fog.  A goal is kept for a while (no dithering); a hero stuck on one tile for two seconds, or circling
// the same ground (the visit map), drops it and picks another.
// NOT GETTING STUCK: (1) a fight walks straight only when a body-wide lane to the demon is open (sampled every 0.4 units, with the hero's width
// either side), else it follows the route; a demon that cannot be reached and is out of reach (across lava, behind the gate) is left alone.
// (2) THE PUSH WATCH: asked to walk but not moving for 0.35 s (a corner snag, a body), the hero follows the route for 1.5 s and squares up on
// its tile's centre first.  (3) A goal on the hero's own tile counts as reached once he stands at its centre (a target that never goes away -
// loot that will not fit, say - can no longer hold him on the spot).  The searches are bounded (200 steps walking, 60 to a demon), so the
// cost does not grow with the floor (floors reach 2048 x 2048).
// (4) THE BAN LIST: a goal reached but still there, one not getting nearer for 4 s, or one that kept him on a tile for 2 s is put aside for
// 6 - 10 s, so he never ping-pongs between two goals he cannot finish.  (5) SOLID TARGETS (the iron gate with the key in hand) are walked to
// via their nearest reachable neighbour, then pushed into.  (6) FOG EDGES count only beside unexplored ground that can be walked (a dark
// corner of rock is no edge).  (7) THE FAR SEARCH: nothing to do within 200 steps (a big floor explored all round) - the whole floor is
// searched (at most every 1.5 s) and the far goal gets its own field, built once from the goal, which the hero walks down.
// (8) PUZZLES: rune plates out of turn (f.avoidTile) are never stepped on - routes, lanes and escapes all go round them - so the plates are
// pressed in order.  (9) STAYING ALIVE: routes keep off hazard tiles (traps seen, bog, lava edges) unless there is no other way; a demon's
// ground zone (f.danger*) is left at once; and low on life with no potion, the hero RETREATS from the demons near him until he has healed
// (still shooting or striking whatever comes in reach).  Both steer the walk of whatever order is given (the `done` override).
AITerrorOrder GamingAI::PilotTerror(const AITerrorFacts& f, AITerrorMemory& m)
{
    AITerrorOrder o;
    if (!f.nav || f.w <= 0 || f.h <= 0) return o;
    const int W = f.w, Hgt = f.h, n = W * Hgt;
    const float T = f.tile > 0.01f ? f.tile : 2.0f;
    const int hx = (std::clamp)(static_cast<int>(f.x / T), 0, W - 1), hz = (std::clamp)(static_cast<int>(f.z / T), 0, Hgt - 1), here = hz * W + hx;
    const float dt = (f.dt > 0.0f && f.dt < 0.25f) ? f.dt : 0.016f;
    const uint8_t pass = static_cast<uint8_t>(kAiTerrorWalk | kAiTerrorDoor);
    auto vkey = [](int i) { return static_cast<size_t>((static_cast<uint32_t>(i) * 2654435761u) >> 20); };   // a tile's visit bucket (0 .. 4095)
    if (m.lastTime < 0.0f || f.time < m.lastTime - 1.0f)                                // a new run
    {
        m.goal = -1; m.goalT = 0.0f; m.stuckT = 0.0f; m.pushT = 0.0f; m.routeT = 0.0f; m.lastMove = false; m.lastX = f.x; m.lastZ = f.z;
        for (float& v : m.visit) v = 0.0f;
        for (int k = 0; k < 8; ++k) { m.ban[k] = -1; m.banT[k] = 0.0f; }
        m.goalSrc = -1; m.farFor = -1; m.wideT = 0.0f; m.bestSteps = 0xFFFFu; m.progT = 0.0f; m.flee = false; m.hazOk = false;
        m.fleeGoal = -1; m.fleeT = 0.0f; m.rest = false; m.restT = 0.0f;
    }
    m.lastTime = f.time;
    for (int k = 0; k < 8; ++k) if (m.ban[k] >= 0 && (m.banT[k] -= dt) <= 0.0f) m.ban[k] = -1;     // bans run out
    auto banned = [&](int t) { for (int k = 0; k < 8; ++k) if (m.ban[k] == t) return true; return false; };
    auto banTile = [&](int t, float secs)                                               // put a tile aside (its own slot, else the slot nearest running out)
    {
        if (t < 0) return;
        int slot = 0;
        for (int k = 0; k < 8; ++k) { if (m.ban[k] == t) { slot = k; break; } if (m.ban[k] < 0 || m.banT[k] < m.banT[slot]) slot = k; }
        m.banT[slot] = (m.ban[slot] == t) ? (std::max)(m.banT[slot], secs) : secs;            // (a tile banned again keeps the longer time)
        m.ban[slot] = t;
    };
    if (here != m.lastTile) { m.lastTile = here; m.stuckT = 0.0f; m.visit[vkey(here)] += 1.0f; }
    else m.stuckT += dt;
    // ---- the push watch: last frame asked to walk; did the hero move at all?  (slowest walk is well over 0.5 units a second)
    {
        const float mx = f.x - m.lastX, mz = f.z - m.lastZ;
        if (m.lastMove && mx * mx + mz * mz < (0.25f * dt) * (0.25f * dt)) m.pushT += dt;
        else m.pushT = (std::max)(0.0f, m.pushT - 0.5f * dt);
        if (m.pushT > 0.35f) { m.pushT = 0.0f; m.routeT = 1.5f; }
        m.routeT = (std::max)(0.0f, m.routeT - dt);
    }
    // every order leaves through here: remember where the hero stood and whether he was told to walk (the push watch's next look)
    bool steerOn = false; float steerX = 0.0f, steerZ = 0.0f;                         // a walk override (danger escape / retreat), set below
    auto done = [&](AITerrorOrder r) { if (steerOn) { r.mx = steerX; r.mz = steerZ; } m.lastMove = r.mx != 0.0f || r.mz != 0.0f; m.lastX = f.x; m.lastZ = f.z; return r; };
    const int avoidN = (std::clamp)(f.avoids, 0, kAiTerrorAvoids);
    auto avoidAt = [&](int i) { for (int k = 0; k < avoidN; ++k) if (f.avoidTile[k] == i) return true; return false; };
    // walk toward a tile's centre (false when already on it)
    auto toward = [&](int tile, AITerrorOrder& r)
    {
        const float sx = (static_cast<float>(tile % W) + 0.5f) * T - f.x, sz = (static_cast<float>(tile / W) + 0.5f) * T - f.z, sl = std::sqrt(sx * sx + sz * sz);
        if (sl <= 0.15f) return false;
        r.mx = sx / sl; r.mz = sz / sl; return true;
    };
    const float offX = f.x - (static_cast<float>(hx) + 0.5f) * T, offZ = f.z - (static_cast<float>(hz) + 0.5f) * T;
    const bool centred = offX * offX + offZ * offZ < (0.3f * T) * (0.3f * T);
    // a body-wide open lane from the hero along (dx, dz) for `len` units
    auto clearLane = [&](float dx, float dz, float len)
    {
        for (float s = 0.4f; s <= len; s += 0.4f)
            for (int side = -1; side <= 1; ++side)
            {
                const float x = f.x + dx * s - dz * 0.45f * static_cast<float>(side), z = f.z + dz * s + dx * 0.45f * static_cast<float>(side);
                const int tx = static_cast<int>(std::floor(x / T)), tz = static_cast<int>(std::floor(z / T));
                if (tx < 0 || tz < 0 || tx >= W || tz >= Hgt || (f.nav[tz * W + tx] & pass) == 0 || avoidAt(tz * W + tx)) return false;
            }
        return true;
    };
    // ---- THREAT: how dangerous the demons within 9 units are (a lord or herald counts 4, a champion 2, any other 1)
    float threat = 0.0f; bool bossNear = false;
    for (int i = 0; i < f.foes && i < kAiTerrorFoes; ++i)
    {
        const float dx = f.foeX[i] - f.x, dz = f.foeZ[i] - f.z;
        if (dx * dx + dz * dz >= 81.0f) continue;
        threat += (f.foeBoss[i] >= 2) ? 4.0f : ((f.foeBoss[i] == 1) ? 2.0f : 1.0f);
        if (f.foeBoss[i] >= 2) bossNear = true;
    }
    // ---- potions: below 45% life (60% with a boss close or a crowd: those hits come harder), mana below 15%
    m.potionT = (std::max)(0.0f, m.potionT - dt);
    if (m.potionT <= 0.0f)
    {
        const float drinkAt = (bossNear || threat >= 5.0f) ? 0.60f : 0.45f;
        if (f.hp < drinkAt && f.hpPotions > 0) { o.potion = 1; m.potionT = 1.2f; }
        else if (f.mp < 0.15f && f.mpPotions > 0) { o.potion = 2; m.potionT = 1.2f; }
    }
    // ---- STEERING OVERRIDES: they replace the walk of whatever order follows (the hero still fights as he moves)
    // a clear way near (dx, dz): straight on, else turned up to 140 degrees either side (a 2.5-unit body-wide lane)
    auto clearDir = [&](float dx, float dz, float& ox, float& oz) -> bool
    {
        static const float kTurn[9] = { 0.0f, 35.0f, -35.0f, 70.0f, -70.0f, 105.0f, -105.0f, 140.0f, -140.0f };
        for (const float a : kTurn)
        {
            const float r = a * 0.0174533f, c = std::cos(r), sn = std::sin(r);
            const float rx = dx * c - dz * sn, rz = dx * sn + dz * c;
            if (clearLane(rx, rz, 2.5f)) { ox = rx; oz = rz; return true; }
        }
        return false;
    };
    // (1) DANGER UNDERFOOT: inside (or at the rim of) a demon's ground zone - straight out, weighted by how deep in each
    {
        float ex = 0.0f, ez = 0.0f;
        for (int i = 0; i < f.dangers && i < kAiTerrorDangers; ++i)
        {
            float dx = f.x - f.dangerX[i], dz = f.z - f.dangerZ[i], d = std::sqrt(dx * dx + dz * dz);
            const float rim = f.dangerR[i] + 0.6f;
            if (d >= rim) continue;
            if (d < 1.0e-3f) { dx = 1.0f; dz = 0.0f; d = 1.0f; }
            const float k = (rim - d) / rim;
            ex += dx / d * k; ez += dz / d * k;
        }
        const float el = std::sqrt(ex * ex + ez * ez);
        if (el > 1.0e-3f && clearDir(ex / el, ez / el, steerX, steerZ)) steerOn = true;
    }
    // (2) THE RETREAT - when to fall back: under 30% life with no potion to drink; under 45% facing a boss or a crowd (threat 4+) with no potion;
    //     or under 22% whatever (a potion may be on its cooldown).  It ends over 65% life or with no demon within 12 units.  WHERE: a ROUTED
    //     retreat - the reachable tile (24 steps at most, hazards avoided) that stands farthest from the demons for the walk there, walked down
    //     its own field, so the hero follows corridors and doorways instead of backing into a corner; straight away from them only if no route.
    {
        float ax = 0.0f, az = 0.0f; int nClose = 0;
        for (int i = 0; i < f.foes && i < kAiTerrorFoes; ++i)
        {
            const float dx = f.x - f.foeX[i], dz = f.z - f.foeZ[i], d = std::sqrt(dx * dx + dz * dz);
            if (d >= 10.0f) continue;
            const float wgt = 1.0f / (std::max)(0.5f, d * d);
            ax += dx * wgt; az += dz * wgt; ++nClose;
        }
        const bool noPotion = f.hpPotions <= 0 || (m.potionT > 0.0f && o.potion == 0);
        int nFar = 0;
        for (int i = 0; i < f.foes && i < kAiTerrorFoes; ++i) { const float dx = f.x - f.foeX[i], dz = f.z - f.foeZ[i]; if (dx * dx + dz * dz < 144.0f) ++nFar; }
        if (!m.flee && nClose > 0 && ((f.hp < 0.30f && noPotion) || (f.hp < 0.45f && threat >= 4.0f && noPotion) || f.hp < 0.22f)) { m.flee = true; m.fleeT = 0.0f; }
        if (m.flee && (f.hp > 0.65f || nFar == 0)) { m.flee = false; m.fleeGoal = -1; }
        if (m.flee && !steerOn)
        {
            m.fleeT -= dt;
            if (m.fleeT <= 0.0f || m.fleeGoal < 0)
            {
                m.fleeT = 0.75f;
                BuildTerrorFlow(f.nav, W, Hgt, here, pass, m.field, 24, static_cast<uint8_t>(kAiTerrorHazard), f.avoidTile, avoidN);
                int best = -1; float bestS = -1.0e9f;
                for (const int i : m.field.touched)
                {
                    if (i == here) continue;
                    const float cx = (static_cast<float>(i % W) + 0.5f) * T, cz = (static_cast<float>(i / W) + 0.5f) * T;
                    float md = 1.0e9f;
                    for (int k = 0; k < f.foes && k < kAiTerrorFoes; ++k)
                    {
                        const float dx = cx - f.foeX[k], dz = cz - f.foeZ[k];
                        md = (std::min)(md, dx * dx + dz * dz);
                    }
                    const float sc = std::sqrt(md) - 0.35f * T * static_cast<float>(m.field.At(i)) + ((f.nav[i] & kAiTerrorExplored) ? 1.0f : 0.0f);
                    if (sc > bestS) { bestS = sc; best = i; }
                }
                if (best != m.fleeGoal && best >= 0) BuildTerrorFlow(f.nav, W, Hgt, best, pass, m.fleeField, 40, 0, f.avoidTile, avoidN);
                m.fleeGoal = best;
            }
            AITerrorOrder step;
            const int s = (m.fleeGoal >= 0) ? TerrorFlowStep(f.nav, W, Hgt, m.fleeField, here, pass) : -1;
            if (s >= 0 && toward(s, step)) { steerX = step.mx; steerZ = step.mz; steerOn = true; }
            else
            {
                const float al = std::sqrt(ax * ax + az * az);
                if (al > 1.0e-4f && clearDir(ax / al, az / al, steerX, steerZ)) steerOn = true;
            }
        }
    }
    // (3) THE REST: nothing in sight, nothing burning underfoot, NOTHING TO PICK UP OR USE (loot, chests, shrines, puzzle pieces are collected
    //     first - a shrine of life heals outright) and life under 50% (or a caster's mana under 25% with no mana potion) - stand still and
    //     recover to 80% life (and 60% mana) before exploring on, so the hero does not walk into the next pack half dead.  Never on a hazard
    //     tile, never for more than 20 s (a long stand reads as stuck).
    {
        bool danger = false;
        for (int i = 0; i < f.dangers && i < kAiTerrorDangers; ++i)
        {
            const float dx = f.x - f.dangerX[i], dz = f.z - f.dangerZ[i];
            if (dx * dx + dz * dz < (f.dangerR[i] + 2.0f) * (f.dangerR[i] + 2.0f)) danger = true;
        }
        const bool lowMana = f.ranged && f.mp < 0.25f && f.mpPotions <= 0;
        const bool safe = f.foes == 0 && f.targets == 0 && !danger && (f.nav[here] & kAiTerrorHazard) == 0 && !steerOn;
        if (!m.rest && safe && (f.hp < 0.50f || lowMana) && m.restT > -1.0f) { m.rest = true; m.restT = 0.0f; }
        if (!m.rest && m.restT < 0.0f) m.restT += dt;                                   // (after a rest: 15 s before the next may start)
        if (m.rest)
        {
            m.restT += dt;
            if (!safe || m.restT > 20.0f || (f.hp >= 0.80f && (!f.ranged || f.mp >= 0.6f || f.mpPotions > 0))) { m.rest = false; m.restT = -15.0f; }
            else return done(o);                                                       // (a potion order, if any, still goes out)
        }
    }
    // ---- the fight
    int foe = -1; float fd = 1.0e9f; int close = 0;
    for (int i = 0; i < f.foes && i < kAiTerrorFoes; ++i)
    {
        const float dx = f.foeX[i] - f.x, dz = f.foeZ[i] - f.z, d = std::sqrt(dx * dx + dz * dz);
        if (d < 5.0f) ++close;
        const float score = d - (f.foeBoss[i] >= 2 ? 2.0f : 0.0f);                    // bosses a little first
        if (score < fd) { fd = score; foe = i; }
    }
    if (foe >= 0)
    {
        const float dx = f.foeX[foe] - f.x, dz = f.foeZ[foe] - f.z, d = std::sqrt(dx * dx + dz * dz);
        if (d < 15.0f)
        {
            bool fight = true;
            o.foe = foe; o.aimX = f.foeX[foe]; o.aimZ = f.foeZ[foe];
            int best = -1;
            for (int s = kAiTerrorSkills - 1; s >= 1; --s)
            {
                if (!f.skillReady[s] || f.skillRange[s] < d) continue;
                if (f.skillArea[s] && close < 2 && f.foeBoss[foe] < 2) continue;    // area skills wait for a crowd (or a boss)
                best = s; break;
            }
            o.skill = (best >= 0) ? best : 0;
            const float reach = (std::max)(1.2f, f.skillRange[o.skill]);
            const float l = (std::max)(1.0e-3f, d);
            const bool backing = f.ranged && d < 4.5f;
            if (f.ranged)
            {
                if (backing) { o.mx = -dx / l; o.mz = -dz / l; }                      // too close: back off
                else if (d > reach * 0.9f) { o.mx = dx / l; o.mz = dz / l; }
            }
            else if (d > reach * 0.8f) { o.mx = dx / l; o.mz = dz / l; }
            if ((o.mx != 0.0f || o.mz != 0.0f) && (m.routeT > 0.0f || !clearLane(o.mx, o.mz, backing ? 1.2f : (std::min)(d, 2.5f * T))))
            {
                o.mx = 0.0f; o.mz = 0.0f;
                if (!backing)                                                         // (backing into a wall: stand and fight instead)
                {
                    if (m.routeT > 0.0f && !centred) toward(here, o);                 // square up first after a snag
                    else
                    {
                        const int fx = (std::clamp)(static_cast<int>(f.foeX[foe] / T), 0, W - 1), fz = (std::clamp)(static_cast<int>(f.foeZ[foe] / T), 0, Hgt - 1);
                        BuildTerrorFlow(f.nav, W, Hgt, fz * W + fx, pass, m.field, 60, 0, f.avoidTile, avoidN);
                        const int step = TerrorFlowStep(f.nav, W, Hgt, m.field, here, pass);
                        if (step >= 0) toward(step, o);
                        else if (d > reach) fight = false;                            // no way there and out of reach: leave it, walk on
                    }
                }
            }
            if (fight) return done(o);
            const int pot = o.potion; o = AITerrorOrder{}; o.potion = pot;
        }
    }
    // ---- walking: the route search from the hero (bounded), then a goal
    const uint8_t kHaz = static_cast<uint8_t>(kAiTerrorHazard);
    BuildTerrorFlow(f.nav, W, Hgt, here, pass, m.field, 200, m.hazOk ? static_cast<uint8_t>(0) : kHaz, f.avoidTile, avoidN);
    m.goalT -= dt; m.wideT -= dt;
    // the steps to the goal: by the bounded search, or (beyond its reach) by the far goal's own field
    auto goalSteps = [&]() -> uint16_t
    {
        if (m.goal < 0 || m.goal >= n) return 0xFFFFu;
        const uint16_t s = m.field.At(m.goal);
        if (s != 0xFFFFu) return s;
        return (m.farFor == m.goal) ? m.farField.At(here) : static_cast<uint16_t>(0xFFFFu);
    };
    // the tile to stand on for target t: t itself when `fl` reached it, else its nearest reached neighbour (a solid target: the gate); -1 none
    auto approach = [&](const AITerrorField& fl, int t) -> int
    {
        if (fl.At(t) != 0xFFFFu) return t;
        const int tx = t % W, tz = t / W;
        int best = -1; uint16_t bd = 0xFFFFu;
        for (int dz = -1; dz <= 1; ++dz)
            for (int dx = -1; dx <= 1; ++dx)
            {
                const int ax = tx + dx, az = tz + dz;
                if ((dx == 0 && dz == 0) || ax < 0 || az < 0 || ax >= W || az >= Hgt) continue;
                const uint16_t d = fl.At(az * W + ax);
                if (d < bd) { bd = d; best = az * W + ax; }
            }
        return best;
    };
    // GOAL CHOICE over field `fl` (distances from the hero): the game's targets (rune plates and levers first), then the open stairs, then the
    // nearest fog edge (fresh ground preferred).  Banned tiles are skipped.
    auto pickGoal = [&](const AITerrorField& fl)
    {
        float best = 1.0e9f;
        m.goal = -1; m.goalSrc = -1; m.goalKind = -1;
        for (int i = 0; i < f.targets && i < kAiTerrorTargets; ++i)
        {
            const int t = f.targetTile[i];
            if (t < 0 || t >= n || banned(t)) continue;
            const int a = approach(fl, t);
            if (a < 0 || banned(a)) continue;
            const float cost = static_cast<float>(fl.At(a)) - ((f.targetKind[i] == 1 || f.targetKind[i] == 2) ? 12.0f : 0.0f);
            if (cost < best) { best = cost; m.goal = a; m.goalSrc = t; m.goalKind = f.targetKind[i]; }
        }
        if (m.goal < 0 && f.stairs >= 0 && f.stairs < n && !banned(f.stairs))
        {
            const int a = approach(fl, f.stairs);
            if (a >= 0) { m.goal = a; m.goalSrc = f.stairs; m.goalKind = 6; }
        }
        if (m.goal >= 0) return;
        for (const int i : fl.touched)
        {
            if (banned(i) || (f.nav[i] & kAiTerrorExplored) == 0) continue;
            const int x = i % W, z = i / W;
            bool edge = false;
            for (int dz = -1; dz <= 1 && !edge; ++dz)
                for (int dx = -1; dx <= 1 && !edge; ++dx)
                {
                    const int ax = x + dx, az = z + dz;
                    if (ax < 0 || az < 0 || ax >= W || az >= Hgt) continue;
                    const uint8_t nb = f.nav[az * W + ax];
                    if ((nb & kAiTerrorExplored) == 0 && (nb & pass) != 0) edge = true;        // unexplored AND walkable: real fog, not rock
                }
            if (!edge) continue;
            const float jitter = static_cast<float>((m.seed * 2654435761u + static_cast<uint32_t>(i) * 40503u) >> 27) * 0.1f;
            const float cost = static_cast<float>(fl.At(i)) + 3.0f * (std::min)(6.0f, m.visit[vkey(i)]) + jitter;
            if (cost < best) { best = cost; m.goal = i; m.goalSrc = i; m.goalKind = 7; }
        }
    };
    // REACHED: centred on the goal tile (a solid target is reached by pushing into it, below).  If the target is still offered afterwards it
    // was not taken: the ban keeps it from being chosen straight back.
    if (m.goal >= 0 && m.goal == here && centred && m.goalSrc == m.goal) { banTile(m.goal, 8.0f); m.goal = -1; }
    // THE PROGRESS WATCH: no step nearer for 4 s (blocked by a body, a door that will not open, a route that keeps changing) - give it up
    if (m.goal >= 0)
    {
        const uint16_t st = goalSteps();
        if (st < m.bestSteps) { m.bestSteps = st; m.progT = 0.0f; }
        else if ((m.progT += dt) > 4.0f) { banTile(m.goal, 10.0f); banTile(m.goalSrc, 10.0f); m.goal = -1; }
    }
    if (m.goal >= 0 && m.stuckT > 2.0f) { banTile(m.goal, 6.0f); banTile(m.goalSrc, 6.0f); m.goal = -1; }
    if (m.goal < 0 || m.goal >= n || goalSteps() == 0xFFFFu || m.goalT <= 0.0f)
    {
        m.stuckT = 0.0f;
        // first round the hazard tiles; only when nothing can be reached that way, across them
        if (m.hazOk) { m.hazOk = false; BuildTerrorFlow(f.nav, W, Hgt, here, pass, m.field, 200, kHaz, f.avoidTile, avoidN); }
        pickGoal(m.field);
        if (m.goal < 0) { m.hazOk = true; BuildTerrorFlow(f.nav, W, Hgt, here, pass, m.field, 200, 0, f.avoidTile, avoidN); pickGoal(m.field); }
        if (m.goal < 0 && m.wideT <= 0.0f)                                              // nothing near: THE FAR SEARCH (the whole floor)
        {
            m.wideT = 1.5f;
            BuildTerrorFlow(f.nav, W, Hgt, here, pass, m.farField, 0, 0, f.avoidTile, avoidN);
            pickGoal(m.farField);
            m.farFor = -1;
            if (m.goal >= 0) { BuildTerrorFlow(f.nav, W, Hgt, m.goal, pass, m.farField, 0, 0, f.avoidTile, avoidN); m.farFor = m.goal; }   // the goal's own field, walked down
        }
        m.bestSteps = goalSteps(); m.progT = 0.0f;
        // time allowed: 6 s for fog, 12 s for a target, more for a far goal (a quarter second a step); the progress watch catches stalls
        m.goalT = (std::max)((m.goalKind == 7) ? 6.0f : 12.0f, (m.bestSteps != 0xFFFFu) ? 0.25f * static_cast<float>(m.bestSteps) : 0.0f);
        m.seed = m.seed * 1664525u + 1013904223u;
    }
    if (m.goal < 0) return done(o);
    // a solid target: standing on its approach tile, push into it (the gate opens at the touch)
    if (m.goal == here && m.goalSrc >= 0 && m.goalSrc != m.goal) { toward(m.goalSrc, o); return done(o); }
    if (m.routeT > 0.0f && !centred) { toward(here, o); return done(o); }           // after a snag: square up on the tile, then go on
    if (m.field.At(m.goal) == 0xFFFFu)                                                   // a far goal: one step down its own field
    {
        const int step = TerrorFlowStep(f.nav, W, Hgt, m.farField, here, pass);
        if (step >= 0) toward(step, o);
        return done(o);
    }
    // the next tile on the route: walk back from the goal along falling distance until one step from the hero
    int cur = m.goal;
    for (int guard = 0; guard < 65536 && m.field.At(cur) > 1; ++guard)
    {
        const int next = TerrorFlowStep(f.nav, W, Hgt, m.field, cur, pass);
        if (next < 0) break;
        cur = next;
    }
    toward(cur, o);
    return done(o);
}

// =====================================================================================================================================
//  SPEED RAIDER 2026 (Alt+F6)
// =====================================================================================================================================
// THE PACE of track 1 .. 2000 at difficulty 0 EASY .. 3 INSANE.  Every number rises smoothly and saturates (exponential ease) so track 2000 is
// hard but still fair: the cruise speed climbs from 8 to about 26 units a second, the track grows from 260 to over 8,000 units, the wall gaps
// close from 3.4 toward 1.9, the track pinches and swings, the guns fire faster, and a new hazard kind joins every third track.
AISpeedPace GamingAI::PlanSpeedPace(int level, int difficulty)
{
    AISpeedPace p;
    const float lv = static_cast<float>((std::max)(1, level) - 1), d = static_cast<float>((std::clamp)(difficulty, 0, 3));
    auto ease = [lv](float k) { return 1.0f - std::exp(-lv / k); };
    // SPEED climbs hard: a big early rise (most of it inside the first 40 - 80 tracks), a long second rise to track ~600, then a slow creep.
    // Harder settings start faster AND climb more steeply.  NORMAL: track 1 = 10, 10 = 14, 20 = 18, 40 = 24, 80 = 31, 200 = 40 (cap 44).
    // (The raider's top speed is about 2.15x this with full throttle and nitro; the game sub-steps its update so nothing tunnels through walls.)
    p.scroll       = (std::min)(44.0f, 8.0f + 2.0f * d + (16.0f + 3.0f * d) * ease(40.0f) + (10.0f + 2.0f * d) * ease(250.0f) + 0.01f * lv);
    // ...and WITHIN each track the speed keeps rising from the start line to the finish (+12 % .. about +34 %).
    p.scrollRise   = 0.12f + 0.04f * d + 0.10f * ease(100.0f);
    // ENEMY FLEETS come in from track 1 (interceptors), add gunships and bombers within the first few tracks (sooner on harder settings), and
    // then INTENSIFY: more fleets, bigger fleets, faster ships, more shots.  Most of the rise is over by track ~60 - 100.
    p.fleetKinds   = (std::clamp)(1 + static_cast<int>((lv + 3.0f * d) / 3.0f), 1, 5);         // interceptors, gunships, saucers, bombers, kamikazes
    p.fleetChance  = (std::clamp)(0.08f + 0.04f * d + 0.32f * ease(50.0f), 0.0f, 0.55f);
    p.fleetSize    = 1.0f + 1.6f * ease(60.0f) + 0.2f * d;
    p.fleetSpeed   = 1.0f + 0.7f * ease(80.0f) + 0.1f * d;
    p.fleetFire    = (std::clamp)(1.0f - 0.55f * ease(60.0f) - 0.08f * d, 0.3f, 1.0f);
    // REVERSE PADS (a boost pad turned round: ride onto one and the raider is thrown backwards for a moment): rare early, commoner later
    p.reverseChance = (std::clamp)(0.03f + 0.03f * d + 0.12f * ease(80.0f), 0.0f, 0.25f);
    // CAPITAL SHIPS (the big ones): the drone carrier from track 6 on NORMAL (sooner on harder settings), the dreadnought from track 12;
    // then they come more and more often (never more than one up at once - the game checks)
    p.capitalKinds  = (lv + 2.0f * d >= 7.0f) ? ((lv + 2.0f * d >= 13.0f) ? 2 : 1) : 0;
    p.capitalChance = p.capitalKinds ? (std::clamp)(0.03f + 0.02f * d + 0.08f * ease(60.0f), 0.0f, 0.16f) : 0.0f;
    p.trackLength  = 700.0f + 5.0f * lv + 60.0f * d;                                          // LONGER from the start: track 1 = 760 units on NORMAL (about a minute), 10,700+ by track 2000
    p.density      = (std::clamp)(0.32f + 0.45f * ease(250.0f) + 0.06f * d, 0.30f, 0.92f);
    p.gapWidth     = (std::max)(1.9f, 3.4f - 1.2f * ease(400.0f) - 0.12f * d);
    p.narrow       = (std::clamp)(0.8f * (std::min)(1.0f, lv / 600.0f) + 0.05f * d, 0.0f, 1.0f);
    // TWISTIER TRACKS: curve drives how often the track bends, how far it swings and how sharp a bend may be (Speed Raider's ZrBendOffset).
    // It climbs fast now: NORMAL track 1 = 0.7, 20 = 1.5, 50 = 2.2, 100 = 2.7, cap 3; harder settings start twistier.
    p.curve        = (std::min)(3.0f, 0.4f + 0.3f * d + 2.3f * ease(50.0f) + 0.0004f * lv);
    p.fireInterval = (std::max)(0.7f, 2.6f - 1.4f * ease(300.0f) - 0.2f * d);
    p.shotSpeed    = 8.0f + 6.0f * ease(400.0f) + 0.8f * d;
    p.armour       = (std::min)(8.0f, lv / 120.0f + 0.5f * d);
    p.variety      = (std::clamp)(3 + static_cast<int>(lv / 2.0f) + static_cast<int>(d), 3, kAiSpeedKinds);   // a new hazard kind every 2nd track (all 28 by ~track 50 on NORMAL)
    p.rivalSkill   = (std::clamp)(0.35f + lv / 800.0f + 0.1f * d, 0.35f, 1.0f);
    p.laserCycle   = (std::max)(2.0f, 4.0f - lv / 500.0f - 0.3f * d);
    return p;
}

// THE LANE CHOICE shared by the demo raider and the rivals.  kAiSpeedLanes lanes across the track where the raider is now; each lane's cost adds:
//  * the walls and solid things ahead that cover it (much more for a hard wall, and more the nearer it is; a low one in reach of a hop costs little),
//  * the rails: a lane outside the track a little further on,
//  * the shots that will pass through it in the next 1.2 s,
//  * the way there (a lane far across costs its distance; one that cannot be reached before the nearest block costs that block again),
//  * a pull toward the target to shoot, a pickup, and (rivals) the player's lane.
// Returns the chosen lane's z and its cost.
static float SpeedBestLane(const AISpeedFacts& f, float& bestCost)
{
    bestCost = 1.0e9f;
    float best = f.z;
    const float c0 = f.centre[0], h0 = (std::max)(1.0f, f.halfW[0]);
    for (int k = 0; k < kAiSpeedLanes; ++k)
    {
        const float lz = c0 + h0 * (-0.86f + 1.72f * static_cast<float>(k) / static_cast<float>(kAiSpeedLanes - 1));
        float cost = 1.4f * std::fabs(lz - f.z);
        for (int b = 0; b < f.blocks; ++b)
        {
            const float dx = f.bx[b];
            if (dx < -0.6f || dx > 16.0f) continue;
            const float margin = 0.62f;
            if (lz < f.bz0[b] - margin || lz > f.bz1[b] + margin) continue;
            const float nearW = 1.0f / (1.0f + 0.35f * (std::max)(0.0f, dx));
            if (f.bhop[b] && f.hopReady && dx < 6.0f) { cost += 6.0f * nearW; continue; }
            cost += (f.blethal[b] ? 140.0f : 55.0f) * nearW;
            // can the raider even get here before this block?  If not, the lane is as bad as the block itself
            const float tBlock = dx / (std::max)(1.0f, f.speed), tMove = std::fabs(lz - f.z) / (std::max)(1.0f, f.strafe);
            if (tMove > tBlock) cost += (f.blethal[b] ? 90.0f : 30.0f) * nearW;
        }
        for (int i = 1; i < kAiSpeedLook; ++i)                                                  // the rails further on
        {
            const float out = std::fabs(lz - f.centre[i]) - (f.halfW[i] - 0.6f);
            if (out > 0.0f) cost += (12.0f + 18.0f * out) / static_cast<float>(i);
        }
        { const float out = std::fabs(lz - c0) - (h0 - 0.55f); if (out > 0.0f) cost += 30.0f * out; }
        for (int t = 0; t < f.threats; ++t)                                                     // shots: the closest pass over the next 1.2 s
        {
            float worst = 1.0e9f;
            for (int s = 0; s <= 6; ++s)
            {
                const float tt = 0.2f * static_cast<float>(s);
                const float dx = f.tx[t] + f.tvx[t] * tt, dz = f.tz[t] + f.tvz[t] * tt - (lz - f.z);
                worst = (std::min)(worst, dx * dx + dz * dz);
            }
            if (worst < 0.9f) cost += 22.0f * (1.0f - worst / 0.9f) + 4.0f;
        }
        if (f.hasTarget) cost += 0.35f * std::fabs(lz - f.targetZ);
        if (f.hasPickup && f.pickupDx > 0.0f && f.pickupDx < 14.0f) cost += 0.6f * std::fabs(lz - f.pickupZ);
        if (f.aggression > 0.0f) cost += f.aggression * std::fabs(lz - f.chaseZ);
        if (cost < bestCost) { bestCost = cost; best = lz; }
    }
    return best;
}

// THE DEMO RAIDER: steer to the cheapest lane, hop the low walls in its lane, keep the guns busy, back off the throttle when every lane ahead is
// bad (more time to find the gap), and spend the special when energy runs low or the air is full of shots.
AISpeedOrder GamingAI::PilotSpeed(const AISpeedFacts& f)
{
    AISpeedOrder o;
    float cost = 0.0f;
    const float lane = SpeedBestLane(f, cost);
    o.mz = (std::clamp)((lane - f.z) * 2.4f, -1.0f, 1.0f);
    o.throttle = (cost > 60.0f) ? -1.0f : ((cost < 8.0f && f.energy > 0.5f) ? 0.35f : 0.0f);
    if (f.laserLive && f.laserDx > 0.0f && f.laserDx < 8.0f) o.throttle = -1.0f;              // a live laser gate: wait for it to go out
    for (int b = 0; b < f.blocks && f.hopReady; ++b)
        if (f.bhop[b] && f.bx[b] > 0.4f && f.bx[b] < 0.12f * f.speed + 0.9f && f.z > f.bz0[b] - 0.5f && f.z < f.bz1[b] + 0.5f) o.hop = true;
    int close = 0;
    for (int t = 0; t < f.threats; ++t) if (f.tx[t] * f.tx[t] + f.tz[t] * f.tz[t] < 16.0f) ++close;
    o.ability = f.abilityReady && (f.energy < 0.35f || close >= 5 || cost > 120.0f);
    o.fire = true;
    return o;
}

// A RIVAL RAIDER: the same lane choice, pulled toward the player's lane by its aggression (rises with skill); a weaker rival reacts late (its
// stick is damped) so it can be beaten to a gap.  Fire is the game's (its gun timer), the order only steers and sets the throttle.
AISpeedOrder GamingAI::SteerSpeedRival(const AISpeedFacts& f, float skill)
{
    AISpeedOrder o;
    float cost = 0.0f;
    const float lane = SpeedBestLane(f, cost);
    const float k = 1.0f + 2.0f * (std::clamp)(skill, 0.0f, 1.0f);
    o.mz = (std::clamp)((lane - f.z) * k, -1.0f, 1.0f);
    o.throttle = (cost > 60.0f) ? -0.6f : 0.0f;
    o.fire = std::fabs(f.chaseZ - f.z) < 1.2f;
    return o;
}

// ================================================================================================================================================
//  MUSIC MASTER 2027 (Alt+F8) - see GamingAI.h.  PlanMusicChart: the chart's density and strictness per instrument and difficulty.  PilotMusic: the
//  attract-mode musician - presses each lane when its note is due, give or take a timing error that grows as the skill falls (a hash of the note's
//  id, so it is the same every frame), misses a few notes at low skill, holds sustains to their end and spends SURGE where the notes are dense.
// ================================================================================================================================================
AIMusicChart GamingAI::PlanMusicChart(int instrument, int difficulty)
{
    // The difficulties are LAYERS of one part (the same rule in PLAY and PRACTICE): EASY charts only tier 0 - the part's bones, strong notes on
    // the beat, single notes; MEDIUM adds tier 1 (eighths, accents) and two-note chords; HARD adds tier 2 (sixteenths, fills) and full three-note
    // chords; EXPERT is tier 3 too - the whole part as the analysis heard it.  The gap only stops notes piling up faster than the tier allows.
    const int d = (difficulty < 0) ? 0 : (difficulty > 3 ? 3 : difficulty);
    static const float kGap[4]   = { 0.40f, 0.24f, 0.14f, 0.06f };                // EASY: about one note a beat at 150 BPM ... EXPERT: every note the part plays
    static const int   kChord[4] = { 1, 2, 3, 3 };                                // notes struck together at most
    static const float kWin[4]   = { 0.160f, 0.140f, 0.120f, 0.100f };
    static const float kDrain[4] = { 0.035f, 0.050f, 0.065f, 0.080f };
    AIMusicChart c;
    c.minGap = kGap[d]; c.tierMax = d; c.chordMax = kChord[d]; c.window = kWin[d]; c.drain = kDrain[d];
    c.gain = 0.025f; c.sustainMin = 0.55f; c.multMax = 4;
    switch (instrument)
    {
    case 1:  c.lanes = (d == 0) ? 3 : 4; if (d < 3) c.minGap *= 1.2f; c.chordMax = 1; c.sustainMin = 0.45f; c.multMax = 6; break;   // BASS: single notes, the x6 multiplier
    case 2:  { static const int kHits[4] = { 1, 2, 2, 3 }; c.lanes = 5; c.sustainMin = 1.0e9f; c.chordMax = kHits[d]; break; }       // DRUMS: no sustains; up to two sticks + the kick together
    case 3:  c.lanes = (d == 0) ? 3 : (d == 1 ? 4 : 5); break;                    // KEYTAR: like the guitar, from the KEYS part
    case 4:  { static const int kTones[4] = { 1, 2, 3, 4 }; c.lanes = 25; c.whiteKeysOnly = d == 0; c.chordMax = kTones[d]; break; }   // PIANO: real chord tones (EXPERT: the 7th or the melody on top)
    case 5:                                                                       // MICROPHONE (singing): one voice, one note at a time, on one octave of keys.  A voice
    {                                                                             // takes a moment to settle on its pitch, so the windows are wider, held notes count more
        static const float kVGap[4] = { 0.45f, 0.28f, 0.16f, 0.09f }, kVWin[4] = { 0.24f, 0.21f, 0.18f, 0.15f };   // (sustains from 0.3 s) and a miss costs less
        c.lanes = 12; c.chordMax = 1; c.minGap = kVGap[d]; c.window = kVWin[d]; c.sustainMin = 0.30f; c.drain = kDrain[d] * 0.7f; c.gain = 0.03f; break;
    }
    default: c.lanes = (d == 0) ? 3 : (d == 1 ? 4 : 5); break;                    // GUITAR: EASY uses the first three frets, MEDIUM four, HARD / EXPERT all five
    }
    return c;
}

AIMusicOrder GamingAI::PilotMusic(const AIMusicFacts& f)
{
    AIMusicOrder o;
    const float skill = (f.skill < 0.0f) ? 0.0f : (f.skill > 1.0f ? 1.0f : f.skill);
    const float err = 0.012f + (1.0f - skill) * 0.085f;                            // the spread of the timing error (s)
    const float missRate = (1.0f - skill) * 0.20f;                                  // share of notes it simply misses
    const int lanes = (f.lanes < 0) ? 0 : (f.lanes > kAiMusicLanes ? kAiMusicLanes : f.lanes);
    for (int i = 0; i < lanes; ++i)
    {
        if (f.holdLeft[i] > 0.0f) o.hold[i] = true;                                 // a sustain being played: keep holding to its end
        if (f.dueIn[i] > 1.0f) continue;
        uint32_t h = f.noteId[i] * 2654435761u; h ^= h >> 15; h *= 2246822519u; h ^= h >> 13;   // a fixed hash of the note
        const float u = static_cast<float>(h & 0xFFFF) / 65535.0f * 2.0f - 1.0f;    // -1 .. 1: early .. late
        const float miss = static_cast<float>((h >> 16) & 0xFFFF) / 65535.0f;
        if (miss < missRate) continue;                                               // this note is fluffed (it scrolls past)
        if (f.dueIn[i] <= u * err && f.dueIn[i] > -0.2f) { o.press[i] = true; o.hold[i] = f.holdFor[i] > 0.0f; }
    }
    o.surge = !f.surgeActive && f.surge >= 0.5f && f.denseAhead >= 6;               // spend SURGE where the notes are thick
    return o;
}


// ================================================================================================
//  FIVE HUNDRED (Alt+F9, scene 53): the bids, the kitty and the play of the computer players.  Pure functions of their facts: no state, no allocation.
//  Cards: Hearts ids (suit * 13 + rank, rank 0 = two .. 12 = ace) and 52 = the Joker.  Suits 0 clubs, 1 diamonds, 2 spades, 3 hearts, 4 = no-trumps.
// ================================================================================================
namespace
{
    inline int  FhSuitOf(int c) { return c >= 52 ? 4 : c / 13; }
    inline int  FhRankOf(int c) { return c >= 52 ? 13 : c % 13; }
    inline float FhFrac(float v) { return v - std::floor(v); }

    // The 27 bids from lowest to highest: 6 spades (40), 6 clubs (60), 6 diamonds (80), 6 hearts (100), 6 no-trumps (120), 7 spades (140) ... 8 spades (240), MISERE (250),
    // 8 clubs (260) ... 10 hearts (500), OPEN MISERE (500), 10 no-trumps (520).
    struct FhBidTable
    {
        AIFhBid b[kFhBidCount];
        FhBidTable()
        {
            static const int suitOrder[5] = { 2, 0, 1, 3, 4 };                    // spades, clubs, diamonds, hearts, no-trumps
            int k = 0;
            for (int t = 6; t <= 10; ++t)
                for (int s = 0; s < 5; ++s)
                {
                    b[k].tricks = t; b[k].suit = suitOrder[s]; b[k].value = 40 + 100 * (t - 6) + 20 * s; b[k].misere = false; b[k].open = false; ++k;
                    if (t == 8 && s == 0) { b[k].tricks = 0; b[k].suit = 4; b[k].value = 250; b[k].misere = true; b[k].open = false; ++k; }
                    if (t == 10 && s == 3) { b[k].tricks = 0; b[k].suit = 4; b[k].value = 500; b[k].misere = true; b[k].open = true; ++k; }
                }
        }
    };

    // How many tricks a hand is worth with `T` as trumps (0..3) or as no-trumps (4): a rough count of winners, the same idea a strong player uses.
    float FhEstimate(const int* h, int n, int T)
    {
        int cnt[4] = { 0, 0, 0, 0 }; bool joker = false; bool has[4][13] = {};
        for (int i = 0; i < n; ++i) { if (h[i] >= 52) joker = true; else { ++cnt[h[i] / 13]; has[h[i] / 13][h[i] % 13] = true; } }
        float e = 0.0f;
        if (T == 4)
        {
            if (joker) e += 1.0f;
            for (int s = 0; s < 4; ++s)
            {
                if (has[s][12]) e += 0.9f;
                if (has[s][11]) e += (cnt[s] >= 2) ? 0.55f : 0.2f;
                if (has[s][10] && cnt[s] >= 3 && (has[s][12] || has[s][11])) e += 0.35f;
                if (cnt[s] >= 5 && (has[s][12] || has[s][11])) e += 0.7f * static_cast<float>(cnt[s] - 4);
            }
            return e;
        }
        const int L = (T + 2) & 3;                                                // the other suit of the trump's colour: its jack is the left bower
        const bool right = has[T][9], left = has[L][9];
        int trumpN = cnt[T] + (joker ? 1 : 0) + (left ? 1 : 0);
        if (joker) e += 1.0f;
        if (right) e += 0.95f;
        if (left) e += 0.85f;
        if (has[T][12]) e += 0.85f;
        if (has[T][11]) e += 0.70f;
        if (has[T][10]) e += 0.55f;
        if (has[T][8]) e += 0.30f;
        if (has[T][7]) e += 0.20f;
        if (trumpN >= 4) e += 0.65f * static_cast<float>(trumpN - 3);
        for (int s = 0; s < 4; ++s)
        {
            if (s == T) continue;
            const int c = cnt[s] - ((s == L && left) ? 1 : 0);                   // the left bower no longer belongs to its own suit
            if (has[s][12]) e += 0.80f;
            if (has[s][11] && !(s == L && false)) e += (c >= 2) ? 0.40f : 0.15f;
            if (c == 0 && trumpN >= 3) e += 0.50f;                               // a void: trumps ruff it
            else if (c == 1 && trumpN >= 3 && !has[s][12]) e += 0.20f;
        }
        return e;
    }

    // How safe a hand is for a misere (lose every trick): the lower, the better.
    float FhMisereRisk(const int* h, int n)
    {
        float risk = 0.0f; int cnt[4] = { 0, 0, 0, 0 };
        for (int i = 0; i < n; ++i)
        {
            const int c = h[i]; if (c >= 52) { risk += 6.0f; continue; }
            const int r = c % 13; ++cnt[c / 13];
            if (r == 12) risk += 3.0f; else if (r == 11) risk += 2.2f; else if (r == 10) risk += 1.6f; else if (r == 9) risk += 1.1f; else if (r == 8) risk += 0.6f; else if (r == 7) risk += 0.25f;
        }
        for (int s = 0; s < 4; ++s) if (cnt[s] >= 5) risk += 0.8f * static_cast<float>(cnt[s] - 4);     // a long suit has to win sometime
        return risk;
    }
}

const AIFhBid& GamingAI::FiveHundredBidInfo(int index)
{
    static const FhBidTable table;
    return table.b[(index < 0) ? 0 : (index >= kFhBidCount ? kFhBidCount - 1 : index)];
}

int GamingAI::ChooseFiveHundredBid(const AIFhBidFacts& f)
{
    const int level = f.difficulty < 0 ? 0 : (f.difficulty > 3 ? 3 : f.difficulty);
    float e[5]; for (int s = 0; s < 5; ++s) e[s] = FhEstimate(f.hand, f.handN, s);
    static const float margin[4] = { -0.35f, 0.0f, 0.12f, 0.22f };          // EASY is over-optimistic, EXPERT keeps a reserve
    float m = margin[level]; if (f.players == 3) m -= 0.1f;
    float best = -1.0f; for (int s = 0; s < 5; ++s) best = (std::max)(best, e[s]);
    const int partnerSuit = (f.partnerBid >= 0 && f.partnerBid < kFhBidCount) ? FiveHundredBidInfo(f.partnerBid).suit : -1;
    const bool partnerMisere = (f.partnerBid >= 0 && f.partnerBid < kFhBidCount) && FiveHundredBidInfo(f.partnerBid).misere;
    // a misere is bid when the hand has almost nothing to win a trick with
    const float risk = FhMisereRisk(f.handN > 0 ? f.hand : f.hand, f.handN);
    const float misereLimit = (level == 0) ? 4.2f : (level == 1 ? 3.4f : 2.8f);
    for (int idx = f.highBid + 1; idx < kFhBidCount; ++idx)                  // the lowest legal bid the hand can back
    {
        const AIFhBid& b = FiveHundredBidInfo(idx);
        if (b.misere)
        {
            if (b.open) continue;                                            // the computer never bids open misere unless the hand is nearly empty of high cards
            if (risk <= misereLimit && !partnerMisere) return idx;
            continue;
        }
        const bool bestSuit = (e[b.suit] >= best - 0.30f), support = (b.suit == partnerSuit && e[b.suit] >= static_cast<float>(b.tricks) + m - 0.6f);
        if ((bestSuit || support) && e[b.suit] >= static_cast<float>(b.tricks) + m)
        {
            if (level == 0 && f.noise > 0.82f) return kFhPass;               // EASY sometimes loses its nerve
            return idx;
        }
    }
    return kFhPass;
}

void GamingAI::ChooseFiveHundredKitty(const AIFhKittyFacts& f, int out[3])
{
    float keep[13]; int cnt[5] = { 0, 0, 0, 0, 0 };
    const int T = f.trumpSuit;
    auto isTrump = [&](int c) { return c >= 52 || (T < 4 && (c / 13 == T || (c % 13 == 9 && c / 13 == ((T + 2) & 3)))); };
    for (int i = 0; i < f.handN; ++i) if (!isTrump(f.hand[i])) ++cnt[f.hand[i] / 13];
    for (int i = 0; i < f.handN; ++i)
    {
        const int c = f.hand[i], r = FhRankOf(c);
        float k;
        if (f.misere) k = -static_cast<float>(r) * 2.0f + (c >= 52 ? -40.0f : 0.0f);      // misere: throw the HIGH cards away
        else if (isTrump(c)) k = 40.0f + static_cast<float>(r) + (c >= 52 ? 30.0f : 0.0f);
        else
        {
            k = static_cast<float>(r) * 2.0f + ((r == 12) ? 12.0f : 0.0f);               // aces are worth keeping
            const int s = c / 13;
            k += (cnt[s] <= 2 ? -3.0f : 1.5f * static_cast<float>(cnt[s]));             // a short suit is the one to void
        }
        keep[i] = k + 0.8f * FhFrac(f.noise * 97.0f + static_cast<float>(i) * 0.37f);   // (a touch of noise breaks ties)
    }
    bool used[13] = {};
    for (int k = 0; k < 3; ++k)
    {
        int lo = -1; for (int i = 0; i < f.handN; ++i) if (!used[i] && (lo < 0 || keep[i] < keep[lo])) lo = i;
        out[k] = (lo < 0) ? 0 : lo; if (lo >= 0) used[lo] = true;
    }
}

int GamingAI::ChooseFiveHundredCard(const AIFhPlayFacts& f)
{
    int legal[10], ln = 0;
    for (int i = 0; i < f.handN && i < 10; ++i) if ((f.legalMask >> i) & 1u) legal[ln++] = i;
    if (ln == 0) return 0;
    if (ln == 1) return legal[0];
    const int level = f.difficulty < 0 ? 0 : (f.difficulty > 3 ? 3 : f.difficulty);
    if (level == 0 && f.noise > 0.78f) return legal[static_cast<int>(FhFrac(f.noise * 131.0f) * static_cast<float>(ln)) % ln];       // EASY plays a random legal card now and then
    int suitCount[5] = { 0, 0, 0, 0, 0 };
    for (int i = 0; i < f.handN; ++i) ++suitCount[(std::clamp)(f.eff[i], 0, 4)];
    // how cheap a card is to part with: low rank, not a trump, from a short suit (a chance to void it)
    auto junk = [&](int i) { return static_cast<float>(f.rank[i]) + (f.trump[i] ? 30.0f : 0.0f) + (suitCount[(std::clamp)(f.eff[i], 0, 4)] <= 2 ? -2.0f : 0.0f) + 0.01f * static_cast<float>(i); };
    auto lowest = [&]() { int b = legal[0]; for (int k = 1; k < ln; ++k) if (junk(legal[k]) < junk(b)) b = legal[k]; return b; };
    auto highestRank = [&]() { int b = legal[0]; for (int k = 1; k < ln; ++k) if (f.power[legal[k]] > f.power[b]) b = legal[k]; return b; };
    if (f.role == 3) return lowest();                                         // a misere defender keeps the tricks coming to the declarer by playing low
    if (f.role == 2)                                                          // the misere declarer ducks every trick
    {
        if (f.leading) { int b = legal[0]; for (int k = 1; k < ln; ++k) if (f.power[legal[k]] < f.power[b]) b = legal[k]; return b; }
        int duck = -1;                                                        // the highest card that still cannot win the trick
        for (int k = 0; k < ln; ++k) { const int i = legal[k]; if (f.power[i] < f.curBest && (duck < 0 || f.power[i] > f.power[duck])) duck = i; }
        if (duck >= 0) return duck;
        int b = legal[0]; for (int k = 1; k < ln; ++k) if (f.power[legal[k]] < f.power[b]) b = legal[k];
        return b;                                                             // forced to win it: win it as cheaply as possible
    }
    const bool attack = (f.role == 0);
    if (f.leading)
    {
        // an attacker with the master trumps draws the defenders' trumps first
        int bestTrump = -1; for (int k = 0; k < ln; ++k) { const int i = legal[k]; if (f.trump[i] && (bestTrump < 0 || f.power[i] > f.power[bestTrump])) bestTrump = i; }
        if (attack && f.trumpsOut > 0 && bestTrump >= 0 && (f.rank[bestTrump] >= 11 || f.rank[bestTrump] == 9 || level == 0)) return bestTrump;
        // a card that cannot be beaten: an ace, or the top of its suit once everything above it has been seen
        int master = -1;
        for (int k = 0; k < ln; ++k)
        {
            const int i = legal[k]; if (f.trump[i]) continue;
            bool top = true; const int c = f.hand[i];
            if (c < 52) for (int r = f.rank[i] + 1; r < 13; ++r) if (!((f.seenMask >> ((c / 13) * 13 + r)) & 1ull)) { top = false; break; }
            if (top && (master < 0 || f.rank[i] > f.rank[master])) master = i;
        }
        if (master >= 0) return master;
        if (attack && bestTrump >= 0 && f.tricksWonAttack + 1 < f.tricksNeeded) return bestTrump;
        // otherwise lead a low card from a suit we can afford to lose (defenders never lead trumps if they can help it)
        int b = -1; for (int k = 0; k < ln; ++k) { const int i = legal[k]; if (f.trump[i] && !attack && ln > 1) continue; if (b < 0 || junk(i) < junk(b)) b = i; }
        return b < 0 ? lowest() : b;
    }
    if (f.partnerWinning) return lowest();                                    // partner has it: throw something small
    int win = -1;                                                             // the cheapest card that takes the trick
    for (int k = 0; k < ln; ++k) { const int i = legal[k]; if (f.power[i] > f.curBest && (win < 0 || f.power[i] < f.power[win])) win = i; }
    if (win >= 0)
    {
        if (!f.lastToPlay && level >= 2)                                      // somebody can still overtake: go a little higher when a better winner is on hand
        {
            int hi = win; for (int k = 0; k < ln; ++k) { const int i = legal[k]; if (f.power[i] > f.power[hi] && f.trump[i] == f.trump[win]) hi = i; }
            if (f.rank[win] <= 8 && f.rank[hi] >= 11) return hi;
        }
        return win;
    }
    (void)highestRank;
    return lowest();                                                          // cannot win: discard the cheapest
}

// ================================================================================================
//  CRIBBAGE (Alt+F10, scene 54): the counting rules and the policy.
//  Ranks: ace low (1), two .. ten (2 .. 10), jack 11, queen 12, king 13; every face card counts 10 for fifteens.
// ================================================================================================
namespace
{
    inline int CbOrd(int c) { const int r = c % 13; return r == 12 ? 1 : r + 2; }               // 1 .. 13, the rank for pairs and runs
    inline int CbVal(int c) { const int o = CbOrd(c); return o > 10 ? 10 : o; }                  // the pip value for fifteens and the count
    inline int CbSuit(int c) { return c / 13; }
}

AICribShow GamingAI::CribbageScoreShow(const int* hand4, int starter, bool isCrib)
{
    AICribShow r; int cards[5]; for (int i = 0; i < 4; ++i) cards[i] = hand4[i]; cards[4] = starter;
    for (int mask = 1; mask < 32; ++mask)                                                      // fifteens: every subset that adds up to 15 scores 2
    {
        int sum = 0; for (int i = 0; i < 5; ++i) if ((mask >> i) & 1) sum += CbVal(cards[i]);
        if (sum == 15) r.fifteens += 2;
    }
    int cnt[15] = {};                                                                          // pairs and runs
    for (int i = 0; i < 5; ++i) ++cnt[CbOrd(cards[i])];
    for (int o = 1; o <= 13; ++o) r.pairs += cnt[o] * (cnt[o] - 1);                            // each pair is 2 points: n (n - 1) / 2 pairs * 2
    for (int o = 1; o <= 13;)
    {
        if (cnt[o] == 0) { ++o; continue; }
        int e = o, mult = 1; while (e <= 13 && cnt[e] > 0) { mult *= cnt[e]; ++e; }
        const int len = e - o; if (len >= 3) r.runs += len * mult;                            // a run of 3+ scores its length for every way of making it
        o = e;
    }
    const int s0 = CbSuit(cards[0]);                                                           // a flush: four of a suit in the hand (not the crib) or all five
    bool four = true; for (int i = 1; i < 4; ++i) if (CbSuit(cards[i]) != s0) four = false;
    if (four) { if (CbSuit(starter) == s0) r.flush = 5; else if (!isCrib) r.flush = 4; }
    for (int i = 0; i < 4; ++i) if (CbOrd(cards[i]) == 11 && CbSuit(cards[i]) == CbSuit(starter)) { r.nobs = 1; break; }     // his nobs: the jack of the starter's suit
    r.total = r.fifteens + r.pairs + r.runs + r.flush + r.nobs;
    return r;
}

int GamingAI::CribbagePegPoints(const int* pile, int n)
{
    if (n <= 0) return 0;
    int sum = 0; for (int i = 0; i < n; ++i) sum += CbVal(pile[i]);
    int pts = 0;
    if (sum == 15 || sum == 31) pts += 2;
    int same = 1; while (same < n && CbOrd(pile[n - 1 - same]) == CbOrd(pile[n - 1])) ++same;       // pairs royal: the cards of equal rank at the end of the pile
    if (same == 2) pts += 2; else if (same == 3) pts += 6; else if (same >= 4) pts += 12;
    for (int len = (n < 7 ? n : 7); len >= 3; --len)                                           // the longest run at the end, in any order
    {
        int lo = 99, hi = 0; bool seen[16] = {}; bool dup = false;
        for (int i = n - len; i < n; ++i) { const int o = CbOrd(pile[i]); if (seen[o]) dup = true; seen[o] = true; lo = (std::min)(lo, o); hi = (std::max)(hi, o); }
        if (!dup && hi - lo == len - 1) { pts += len; break; }
    }
    return pts;
}

void GamingAI::ChooseCribbageDiscard(const AICribDiscardFacts& f, int out[2])
{
    const int level = f.difficulty < 0 ? 0 : (f.difficulty > 3 ? 3 : f.difficulty);
    bool inHand[52] = {}; for (int i = 0; i < f.handN; ++i) inHand[f.hand[i]] = true;
    float best = -1.0e9f; out[0] = 0; out[1] = 1;
    for (int a = 0; a < f.handN; ++a)
        for (int b = a + 1; b < f.handN; ++b)
        {
            int keep[4], k = 0; for (int i = 0; i < f.handN; ++i) if (i != a && i != b && k < 4) keep[k++] = f.hand[i];
            float avg = 0.0f; int n = 0;
            for (int s = 0; s < 52; ++s) { if (inHand[s]) continue; avg += static_cast<float>(CribbageScoreShow(keep, s, false).total); ++n; }
            avg /= static_cast<float>((std::max)(1, n));
            // a rough value of the two cards in the crib: pairs, fifteens, fives, neighbours
            const int ca = f.hand[a], cb = f.hand[b]; float crib = 0.0f;
            if (CbOrd(ca) == CbOrd(cb)) crib += 2.0f;
            if (CbVal(ca) + CbVal(cb) == 15) crib += 2.0f;
            if (CbOrd(ca) == 5 || CbOrd(cb) == 5) crib += 1.4f;
            if (std::abs(CbOrd(ca) - CbOrd(cb)) == 1) crib += 0.7f; else if (std::abs(CbOrd(ca) - CbOrd(cb)) == 2) crib += 0.35f;
            if (CbSuit(ca) == CbSuit(cb)) crib += 0.15f;
            if (CbVal(ca) == 10 && CbVal(cb) == 10) crib -= 0.3f;
            float score = avg + (level >= 1 ? (f.dealer ? 1.0f : -1.0f) * crib * (level >= 2 ? 0.6f : 0.35f) : 0.0f);
            const float jitter = FhFrac(f.noise * 311.0f + static_cast<float>(a) * 7.3f + static_cast<float>(b) * 13.1f);
            score += (level == 0 ? 2.2f : (level == 1 ? 0.5f : 0.0f)) * jitter;
            if (score > best) { best = score; out[0] = a; out[1] = b; }
        }
}

int GamingAI::ChooseCribbagePeg(const AICribPegFacts& f)
{
    const int level = f.difficulty < 0 ? 0 : (f.difficulty > 3 ? 3 : f.difficulty);
    int best = -1; float bestScore = -1.0e9f;
    for (int i = 0; i < f.handN; ++i)
    {
        const int v = CbVal(f.hand[i]); if (f.count + v > 31) continue;
        int pile[10]; int n = 0; for (int k = 0; k < f.pileN && k < 8; ++k) pile[n++] = f.pile[k]; pile[n++] = f.hand[i];
        const int pts = CribbagePegPoints(pile, n), after = f.count + v;
        float s = static_cast<float>(pts) * 12.0f;
        if (level >= 1 && (after == 5 || after == 21 || after == 10 || after == 26) && pts == 0) s -= (after == 5 || after == 21) ? 5.0f : 2.0f;      // leaves the opponent a ten to score on
        if (level >= 2) { for (int j = 0; j < f.handN; ++j) if (j != i && CbOrd(f.hand[j]) == CbOrd(f.hand[i])) s -= 1.0f; }     // keep pairs together
        if (f.pileN == 0) s += (v <= 4 ? 1.5f : 0.0f) - (CbOrd(f.hand[i]) == 5 ? 3.0f : 0.0f);                                    // a low lead; never lead a five
        s += static_cast<float>(10 - v) * 0.12f;
        s += (level == 0 ? 5.0f : (level == 1 ? 1.2f : 0.0f)) * FhFrac(f.noise * 211.0f + static_cast<float>(i) * 0.61f);
        if (s > bestScore) { bestScore = s; best = i; }
    }
    return best;
}


// ================================================================================================
//  POOL (Alt+F11, scene 55): the computer player's shot planner.  Pure geometry on the facts the game hands over; the speed comes from BilliardTables (the same impulse model the
//  physics steps), the aim from the "ghost ball": the cue ball must arrive where its centre is 2R behind the object ball on the line from the pocket through the object ball.
// ================================================================================================
namespace
{
    // Distance from point P to the segment A-B (and where along it, 0..1).
    float PlSegDist(float px, float pz, float ax, float az, float bx, float bz)
    {
        const float dx = bx - ax, dz = bz - az, l2 = dx * dx + dz * dz;
        float t = (l2 > 1.0e-9f) ? ((px - ax) * dx + (pz - az) * dz) / l2 : 0.0f;
        t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
        const float qx = ax + dx * t - px, qz = az + dz * t - pz;
        return std::sqrt(qx * qx + qz * qz);
    }
    // Is the straight path of a ball centre from A to B clear of every other ball on the table (except `skipA` / `skipB`)?  `gap` = the least centre distance allowed.
    bool PlClear(const AIPoolFacts& f, float ax, float az, float bx, float bz, int skipA, int skipB, float gap)
    {
        for (int i = 0; i < f.n; ++i)
        {
            if (i == skipA || i == skipB || f.ball[i].state != 0) continue;
            if (PlSegDist(f.ball[i].x, f.ball[i].z, ax, az, bx, bz) < gap) return false;
        }
        return true;
    }

    struct PlCand { bool ok = false; float score = -1.0e9f; AIPoolShot shot; };

    // Evaluates one object ball / aim point pair.  (aimX, aimZ) = where the object ball must travel TO (a pocket, or its mirror image for a bank shot); `viaWall` = the shot is a bank
    // (only used to tone its chance down).  Fills `c` when it is a better shot than what it holds.
    void PlTry(const AIPoolFacts& f, int t, int pocket, float aimX, float aimZ, bool bank, float aimCosLimit, PlCand& c, bool jump = false)
    {
        const AIPoolBall& C = f.ball[f.cue]; const AIPoolBall& T = f.ball[t];
        const float R = f.R, D = 2.0f * R;
        float ux = aimX - T.x, uz = aimZ - T.z; const float d2 = std::sqrt(ux * ux + uz * uz);
        if (d2 < 0.03f) return;
        ux /= d2; uz /= d2;
        if (!bank && pocket >= 0)                                               // enters the pocket within the cone its mouth allows
        {
            const float cosIn = ux * f.pocketDirX[pocket] + uz * f.pocketDirZ[pocket];
            if (cosIn < aimCosLimit) return;
        }
        const BilliardTables& tb = FAST_BILLIARD;
        const int level = f.difficulty < 0 ? 0 : (f.difficulty > 3 ? 3 : f.difficulty);
        // the cue ball's heading decides which way a cut shot is thrown; the strong levels aim a touch fuller to allow for it
        float gx = T.x - ux * D, gz = T.z - uz * D;
        float vx = gx - C.x, vz = gz - C.z; float d1 = std::sqrt(vx * vx + vz * vz);
        if (d1 < 0.002f) return;
        vx /= d1; vz /= d1;
        float dot = vx * ux + vz * uz;
        if (dot < 0.14f) return;                                                // a cut of more than about 82 degrees cannot be played
        if (level >= 2)
        {
            const float cutDeg = FAST_ACOS_ACCURATE(dot > 1.0f ? 1.0f : dot) * 57.29578f;
            const float thr = tb.ThrowDegrees(cutDeg, 2.5f) * 0.0174533f;
            float tx = vx - dot * ux, tz = vz - dot * uz; const float tl = std::sqrt(tx * tx + tz * tz);
            if (tl > 1.0e-4f && thr > 0.0f)
            {
                tx /= tl; tz /= tl;                                             // the tangent the cue ball slides along: the object ball is dragged that way, so the line of centres is turned the other
                float nx = ux * std::cos(thr) - tx * std::sin(thr), nz = uz * std::cos(thr) - tz * std::sin(thr); const float nl = std::sqrt(nx * nx + nz * nz);
                nx /= nl; nz /= nl;
                gx = T.x - nx * D; gz = T.z - nz * D;
                vx = gx - C.x; vz = gz - C.z; d1 = std::sqrt(vx * vx + vz * vz); if (d1 < 0.002f) return;
                vx /= d1; vz /= d1; dot = vx * ux + vz * uz; if (dot < 0.14f) return;
            }
        }
        if (std::fabs(gx) > f.hx - f.R * 0.6f || std::fabs(gz) > f.hz - f.R * 0.6f) return;       // the ghost ball would have to sit inside the cushion: tight to the rail
        if (!jump && !PlClear(f, C.x, C.z, gx, gz, f.cue, t, D - 0.004f)) return;      // something is in the way of the cue ball ... (a JUMP shot flies over it)
        float lastX = aimX, lastZ = aimZ;
        if (!PlClear(f, T.x, T.z, lastX, lastZ, t, f.cue, D - 0.004f)) return; // ... or of the object ball's path
        const float cutDeg = FAST_ACOS_ACCURATE(dot > 1.0f ? 1.0f : dot) * 57.29578f;
        const int cloth = f.clothClass;
        const float vObj = tb.SpeedForDistance(d2 + 0.50f + (bank ? 0.5f : 0.0f), cloth);       // (the object ball should arrive at the pocket with some pace, not die at its mouth)
        const float vG = vObj / (dot > 0.3f ? dot : 0.3f) * 1.05f, vD1 = tb.SpeedForDistance(d1, cloth);
        float speed = std::sqrt(vG * vG + vD1 * vD1); if (speed < 1.8f) speed = 1.8f; if (jump) speed *= 1.15f; if (speed > 9.6f) speed = 9.6f;
        // the chance of the pot: long shots, thin cuts, wide approach angles and banks are all harder
        float prob = 1.0f - 0.0105f * cutDeg - 0.19f * (d1 + d2) - (bank ? 0.35f : 0.0f);
        if (!bank && pocket >= 0) prob -= (1.0f - (ux * f.pocketDirX[pocket] + uz * f.pocketDirZ[pocket])) * 0.45f;
        if (jump) prob -= 0.30f;                                                // a jump is a harder shot to play
        if (prob < 0.03f) prob = 0.03f; if (prob > 0.97f) prob = 0.97f;
        const float val = f.value[t] > 0.0f ? f.value[t] : 1.0f;
        float score = prob * (1.0f + 0.10f * (val - 1.0f));
        // a little position play: avoid a follow-through into a pocket (scratch) with draw, keep the cue ball off the rail
        float offB = 0.0f;
        if (cutDeg < 14.0f && d2 > 0.25f) offB = -0.32f * R;                    // a near-straight pot: draw, so the cue ball stays out of the pocket
        else if (cutDeg > 55.0f && level >= 2) offB = 0.20f * R;
        if (level >= 2)
        {
            const float tanX = vx - dot * ux, tanZ = vz - dot * uz;             // where the cue ball goes after contact: along the tangent (stun)
            const float L = 0.25f + 0.08f * speed;
            const float ex = gx + tanX * L, ez = gz + tanZ * L + 0.0f;
            float pos = 0.0f;
            for (int p = 0; p < f.pocketN; ++p) { const float dx = ex - f.pocketX[p], dz = ez - f.pocketZ[p]; if (dx * dx + dz * dz < 0.0225f) pos -= 0.4f; }     // ends in or by a pocket
            if (std::fabs(ex) > f.hx - 0.06f || std::fabs(ez) > f.hz - 0.06f) pos -= 0.06f;
            float bestNext = 1.0e9f; for (int i = 0; i < f.n; ++i) if (i != t && i != f.cue && f.ball[i].state == 0 && ((f.potMask >> i) & 1u)) { const float dx = f.ball[i].x - ex, dz = f.ball[i].z - ez; bestNext = (std::min)(bestNext, dx * dx + dz * dz); }
            if (bestNext < 1.0e8f) pos += 0.12f - 0.10f * (std::min)(1.0f, std::sqrt(bestNext) / 1.2f);
            score += (level == 3 ? 0.45f : 0.25f) * pos;
        }
        if (score <= c.score) return;
        c.ok = true; c.score = score;
        c.shot.valid = true; c.shot.safety = false; c.shot.dirX = vx; c.shot.dirZ = vz; c.shot.speed = speed; c.shot.offA = 0.0f; c.shot.offB = offB;
        c.shot.target = t; c.shot.pocket = pocket; c.shot.quality = prob; c.shot.elev = jump ? 1.0f : 0.07f;
    }
}

AIPoolShot GamingAI::PlanPoolShot(const AIPoolFacts& f)
{
    AIPoolShot out;
    const int level = f.difficulty < 0 ? 0 : (f.difficulty > 3 ? 3 : f.difficulty);
    const AIPoolBall& C = f.ball[f.cue];
    if (C.state != 0) return out;
    const float R = f.R;
    // ---- the break: hit the nearest object ball squarely and hard ----
    if (f.breakShot)
    {
        int tgt = -1; float bd = 1.0e9f;
        for (int i = 0; i < f.n; ++i) if (i != f.cue && f.ball[i].state == 0 && ((f.mustHitMask >> i) & 1u)) { const float dx = f.ball[i].x - C.x, dz = f.ball[i].z - C.z, d = dx * dx + dz * dz; if (d < bd) { bd = d; tgt = i; } }
        if (tgt >= 0)
        {
            float dx = f.ball[tgt].x - C.x, dz = f.ball[tgt].z - C.z; const float l = std::sqrt(dx * dx + dz * dz); dx /= l; dz /= l;
            out.valid = true; out.dirX = dx; out.dirZ = dz; out.speed = (level == 0 ? 6.5f : (level == 1 ? 7.8f : 8.8f)) + 0.6f * f.noise[0]; out.target = tgt; out.quality = 0.5f; out.offB = 0.0f;
            return out;
        }
    }
    PlCand best;
    float cosLimit[2] = { 0.50f, 0.66f };                                       // corner / side pocket entry cone (cos of the largest angle off the pocket's axis)
    if (level >= 3) { cosLimit[0] = 0.42f; cosLimit[1] = 0.60f; }
    for (int t = 0; t < f.n; ++t)
    {
        if (t == f.cue || f.ball[t].state != 0 || !((f.mustHitMask >> t) & 1u)) continue;
        if (!((f.potMask >> t) & 1u)) continue;                                  // (hitting it first is legal but potting it would not count: not a shot to play for a pot)
        for (int p = 0; p < f.pocketN; ++p)
        {
            if (!((f.pocketMask >> p) & 1u)) continue;
            if (f.bank) continue;                                                // bank pool: only cushion shots count (below)
            const bool side = (std::fabs(f.pocketX[p]) < 0.2f);
            // aim at a point just inside the pocket's mouth (the jaws help a ball that is slightly off)
            const float ax = f.pocketX[p] - f.pocketDirX[p] * 0.4f * R, az = f.pocketZ[p] - f.pocketDirZ[p] * 0.4f * R;
            PlTry(f, t, p, ax, az, false, cosLimit[side ? 1 : 0], best);
        }
        if (f.bank || (level >= 3 && !best.ok))                                  // bank shots: the pocket mirrored in each cushion (the ball's centre meets a wall R inside the cushion)
        {
            const float wx[2] = { f.hx - R, -(f.hx - R) }, wz[2] = { f.hz - R, -(f.hz - R) };
            for (int p = 0; p < f.pocketN; ++p)
            {
                if (!((f.pocketMask >> p) & 1u)) continue;
                for (int w = 0; w < 2; ++w)
                {
                    PlTry(f, t, p, 2.0f * wx[w] - f.pocketX[p], f.pocketZ[p], true, -1.0f, best);          // off a short cushion
                    PlTry(f, t, p, f.pocketX[p], 2.0f * wz[w] - f.pocketZ[p], true, -1.0f, best);          // off a long cushion
                }
            }
        }
    }
    const float giveUp = (level == 0) ? 0.10f : (level == 1 ? 0.20f : 0.28f);
    // nothing playable along the floor: at the top level look for a JUMP shot - the cue raised steeply so the cue ball flies over whatever blocks its line to the object ball
    bool jumpPick = false;
    if (level >= 3 && !f.safetyOnly && !f.breakShot && !(best.ok && best.score >= giveUp) && !f.bank)
    {
        PlCand jb;
        for (int t = 0; t < f.n; ++t)
        {
            if (t == f.cue || f.ball[t].state != 0 || !((f.mustHitMask >> t) & 1u) || !((f.potMask >> t) & 1u)) continue;
            for (int p = 0; p < f.pocketN; ++p)
            {
                if (!((f.pocketMask >> p) & 1u)) continue;
                const bool side = (std::fabs(f.pocketX[p]) < 0.2f);
                PlTry(f, t, p, f.pocketX[p] - f.pocketDirX[p] * 0.4f * R, f.pocketZ[p] - f.pocketDirZ[p] * 0.4f * R, false, cosLimit[side ? 1 : 0], jb, true);
            }
        }
        if (jb.ok && jb.score >= giveUp * 0.75f) { best = jb; jumpPick = true; }
    }
    if (best.ok && (best.score >= giveUp || jumpPick) && !f.safetyOnly) out = best.shot;
    else
    {
        // ---- a safety: touch a ball we must hit as softly as the line allows, leaving the cue ball near a cushion ----
        int tgt = -1; float bd = 1.0e9f; bool clear = false;
        for (int i = 0; i < f.n; ++i)
        {
            if (i == f.cue || f.ball[i].state != 0 || !((f.mustHitMask >> i) & 1u)) continue;
            const bool c2 = PlClear(f, C.x, C.z, f.ball[i].x, f.ball[i].z, f.cue, i, 2.0f * R - 0.004f);
            const float dx = f.ball[i].x - C.x, dz = f.ball[i].z - C.z, d = dx * dx + dz * dz;
            if ((c2 && !clear) || (c2 == clear && d < bd)) { bd = d; tgt = i; clear = c2; }
        }
        if (tgt < 0) return out;
        float dx = f.ball[tgt].x - C.x, dz = f.ball[tgt].z - C.z; const float l = std::sqrt(dx * dx + dz * dz); dx /= l; dz /= l;
        out.valid = true; out.safety = true; out.dirX = dx; out.dirZ = dz; out.target = tgt; out.quality = 0.0f;
        out.speed = FAST_BILLIARD.SpeedForDistance(l * 0.5f + 0.45f, f.clothClass); if (out.speed < 1.2f) out.speed = 1.2f; if (out.speed > 3.4f) out.speed = 3.4f;
        out.offB = -0.25f * R;
    }
    // ---- human frailty: aim and speed errors by level, growing with distance ----
    static const float aimErrDeg[4] = { 3.4f, 1.5f, 0.55f, 0.12f }, speedErr[4] = { 0.14f, 0.07f, 0.03f, 0.008f };
    const float g1 = (f.noise[1] + f.noise[2] - 1.0f) * 2.0f;                  // roughly bell shaped, -2 .. 2
    float dist = 0.0f; if (out.target >= 0) { const float dx = f.ball[out.target].x - C.x, dz = f.ball[out.target].z - C.z; dist = std::sqrt(dx * dx + dz * dz); }
    const float err = aimErrDeg[level] * g1 * (0.55f + 0.30f * dist) * 0.0174533f;
    const float ce = std::cos(err), se = std::sin(err);
    const float nx = out.dirX * ce - out.dirZ * se, nz = out.dirX * se + out.dirZ * ce;
    out.dirX = nx; out.dirZ = nz;
    out.speed *= 1.0f + speedErr[level] * (f.noise[3] * 2.0f - 1.0f);
    return out;
}

// The lowest cue angle that works for a shot along (dirX, dirZ): the butt end of the cue points back along -dir, rising at the cue angle from the tip (which touches the ball at height R).
// It must pass above the cushion and rail behind the cue ball (about 0.058 m high, the cushion's outer edge 0.045 m beyond the nose) and above any ball behind the cue ball that is in the cue's
// way (its top is 2R + 5 mm up).  tan(angle) = needed rise / run, as large as any obstacle asks.  Returns 0 when the ordinary low cue clears everything.
float GamingAI::PoolMinCueElevation(const AIPoolFacts& f, float dirX, float dirZ)
{
    const AIPoolBall& C = f.ball[f.cue]; const float R = f.R, bx = -dirX, bz = -dirZ; float tanMin = 0.0f;
    float tw = 1.0e9f;                                                           // distance from the ball's centre back to the cushion nose along the cue
    if (bx > 1.0e-4f) tw = (std::min)(tw, (f.hx - C.x) / bx); else if (bx < -1.0e-4f) tw = (std::min)(tw, (-f.hx - C.x) / bx);
    if (bz > 1.0e-4f) tw = (std::min)(tw, (f.hz - C.z) / bz); else if (bz < -1.0e-4f) tw = (std::min)(tw, (-f.hz - C.z) / bz);
    if (tw < 1.0e8f) { const float run = (std::max)(0.02f, tw + 0.045f - R); tanMin = (std::max)(tanMin, (0.058f - R) / run); }
    for (int i = 0; i < f.n; ++i)
    {
        if (i == f.cue || f.ball[i].state != 0) continue;
        const float dx = f.ball[i].x - C.x, dz = f.ball[i].z - C.z, along = dx * bx + dz * bz;
        if (along < R * 0.5f || along > 0.7f) continue;                          // not behind the cue ball (or too far back to matter)
        const float perp = std::fabs(dx * bz - dz * bx); if (perp > R + 0.008f) continue;       // not under the cue's line
        tanMin = (std::max)(tanMin, (R + 0.005f) / (std::max)(0.01f, along - R));
    }
    const float e = std::atan(tanMin); return e < 0.0f ? 0.0f : (e > 1.25f ? 1.25f : e);
}

// Hardness and line from experiment: the planner's speed comes from a table of how far a ball rolls, which cannot know about cut throw, spin, the cloth's sliding phase or the pocket jaws.
// So the strong levels PLAY the planned shot out on a copy of the table (through `sim`) at several hardnesses, keep the best, and if none sinks it nudge the aim a fraction of a degree
// either way at that hardness.  A successful shot scores a little higher the softer it is (a soft pot has less to go wrong and leaves the cue ball nearer).  About 7 + 4 simulations.
AIPoolShot GamingAI::RefinePoolShot(const AIPoolFacts& f, const AIPoolShot& planned, const AIPoolSim& sim)
{
    const int level = f.difficulty < 0 ? 0 : (f.difficulty > 3 ? 3 : f.difficulty);
    if (!sim.score || !planned.valid || planned.safety || planned.target < 0 || level < 2) return planned;
    static const float speedMul[8] = { 1.0f, 0.82f, 1.20f, 1.50f, 1.90f, 2.40f, 3.00f, 0.66f };      // mostly HARDER: an under-hit ball that stops short is the failure to cure
    static const float aimDeg[4] = { -0.30f, 0.30f, -0.75f, 0.75f };
    // every candidate is first lifted to the lowest cue angle that clears the cushion behind the cue ball and any ball touching the cue's line (the cue cannot go through them)
    auto fix = [&](AIPoolShot& c) { const float m = PoolMinCueElevation(f, c.dirX, c.dirZ); if (c.elev < m) c.elev = m; };
    AIPoolShot base = planned; fix(base);
    AIPoolShot best = base; float bestScore = sim.score(sim.ctx, base);
    for (int k = 1; k < 8; ++k)                                                  // how hard: the same line at other speeds
    {
        AIPoolShot c = base; c.speed = base.speed * speedMul[k]; c.speed = c.speed < 0.8f ? 0.8f : (c.speed > 9.6f ? 9.6f : c.speed); fix(c);
        const float s = sim.score(sim.ctx, c); if (s > bestScore) { bestScore = s; best = c; }
    }
    if (bestScore < 1.0f)                                                        // still not a pot: nudge the line at the best speed
    {
        const AIPoolShot b0 = best;
        for (int k = 0; k < 4; ++k)
        {
            const float a = aimDeg[k] * 0.0174533f, ca = std::cos(a), sa = std::sin(a);
            AIPoolShot c = b0; c.dirX = b0.dirX * ca - b0.dirZ * sa; c.dirZ = b0.dirX * sa + b0.dirZ * ca; fix(c);
            const float s = sim.score(sim.ctx, c); if (s > bestScore) { bestScore = s; best = c; }
        }
    }
    // ---- ENGLISH AND THE CUE'S ANGLE: should the cue ball be struck off-centre, and the cue raised?  Each option is tried on the physics and kept only if it scores better.  Once the ball is sinking,
    //      draw / follow / side spin are tried for a better LEAVE (the test bench scores where the cue ball ends up); when it is NOT sinking, side spin with a raised cue (masse: the cue ball
    //      curves round a blocking ball) and a steep jump stroke (over it) are tried as well.  The game shows the choice in the demo (spin dot, cue angle, caption). ----
    if (level >= 2)
    {
        const float R = f.R, def = 0.07f;
        static const float eA[4] = { 0.0f, 0.0f, -0.35f, 0.35f }, eB[4] = { -0.45f, 0.35f, 0.0f, 0.0f };           // draw, follow, left, right English (fractions of R)
        const AIPoolShot b1 = best; const bool sinking = bestScore >= 0.9f;
        for (int k = 0; k < 4; ++k)
        {
            AIPoolShot c = b1; c.offA = eA[k] * R; c.offB = eB[k] * R; c.elev = def; fix(c);
            const float s = sim.score(sim.ctx, c); if (s > bestScore + (sinking ? 0.004f : 0.0f)) { bestScore = s; best = c; }      // (a plain hit is kept unless the spin is clearly better)
        }
        if (level >= 3 && bestScore < 0.9f)                                      // not sinking yet: curve it or jump it
        {
            static const float mA[5] = { -0.40f, 0.40f, -0.50f, 0.50f, 0.0f }, mE[5] = { 0.55f, 0.55f, 0.85f, 0.85f, 1.05f }, mS[5] = { 1.0f, 1.0f, 1.0f, 1.0f, 1.25f };
            for (int k = 0; k < 5; ++k)
            {
                AIPoolShot c = b1; c.offA = mA[k] * R; c.offB = 0.0f; c.elev = mE[k]; c.speed = (std::min)(9.6f, b1.speed * mS[k]); fix(c);
                const float s = sim.score(sim.ctx, c); if (s > bestScore) { bestScore = s; best = c; }
            }
        }
    }
    return best;
}

void GamingAI::PlanPoolPlacement(const AIPoolFacts& f, float& x, float& z)
{
    const float R = f.R, D = 2.0f * R;
    const float x0 = -f.hx + R * 1.5f, x1 = f.kitchenOnly ? f.kitchenX : f.hx - R * 1.5f, z0 = -f.hz + R * 1.5f, z1 = f.hz - R * 1.5f;
    float bestX = (x0 + x1) * 0.5f, bestZ = 0.0f, bestScore = -1.0e9f;
    AIPoolFacts g = f; g.ballInHand = false; g.breakShot = false; g.safetyOnly = false;
    const int NX = 9, NZ = 5;
    for (int a = 0; a < NX; ++a)
        for (int b = 0; b < NZ; ++b)
        {
            const float cx = x0 + (x1 - x0) * static_cast<float>(a) / static_cast<float>(NX - 1), cz = z0 + (z1 - z0) * static_cast<float>(b) / static_cast<float>(NZ - 1);
            bool free = true; for (int i = 0; i < f.n && free; ++i) if (i != f.cue && f.ball[i].state == 0) { const float dx = f.ball[i].x - cx, dz = f.ball[i].z - cz; if (dx * dx + dz * dz < (D + 0.004f) * (D + 0.004f)) free = false; }
            if (!free) continue;
            g.ball[f.cue].x = cx; g.ball[f.cue].z = cz; g.ball[f.cue].state = 0;
            float score;
            if (f.breakShot) score = -std::fabs(cz) * 0.3f + ((f.noise[0] - 0.5f) * 0.05f) * static_cast<float>(b);     // a break from near the middle of the kitchen
            else { const AIPoolShot s = PlanPoolShot(g); score = (s.valid && !s.safety) ? s.quality : (s.valid ? 0.02f : -0.5f); }
            if (score > bestScore) { bestScore = score; bestX = cx; bestZ = cz; }
        }
    x = bestX; z = bestZ;
}

// ================================================================================================
//  TEXAS HOLD'EM (Alt+F12, scene 56): the hand ranking and the computer players' betting.  Pure functions of their facts: no state, no allocation.
//  Cards: Hearts ids (suit * 13 + rank, rank 0 = two .. 12 = ace).
// ================================================================================================
namespace
{
    // The top rank (0 = two .. 12 = ace) of the highest straight in a 13-bit rank mask, or -1.  The ace also plays low (A-2-3-4-5 has the five on top).
    inline int HdStraightTop(uint32_t m)
    {
        const uint32_t e = (m << 1) | ((m >> 12) & 1u);                      // bit 0 = the low ace, bit r + 1 = rank r
        for (int t = 13; t >= 4; --t) { const uint32_t need = 0x1Fu << (t - 4); if ((e & need) == need) return t - 1; }
        return -1;
    }
    // The k highest set ranks of a mask, highest first, skipping the ranks in `skip` (also a mask); returns how many were found.
    inline int HdTopRanks(uint32_t m, uint32_t skip, int k, int* out)
    {
        int n = 0; for (int r = 12; r >= 0 && n < k; --r) if (((m >> r) & 1u) && !((skip >> r) & 1u)) out[n++] = r;
        return n;
    }
    inline uint32_t HdPack(int cat, const int* k, int n) { uint32_t v = static_cast<uint32_t>(cat) << 20; for (int i = 0; i < 5; ++i) v |= static_cast<uint32_t>(i < n ? k[i] : 0) << (16 - 4 * i); return v; }
    inline uint32_t HdRng(uint32_t& s) { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }          // xorshift32
}

uint32_t GamingAI::HoldemHandRank(const int* cards, int n)
{
    int rc[13] = {}, sc[4] = {}; uint32_t sm[4] = {}, all = 0;
    for (int i = 0; i < n; ++i) { const int c = cards[i], r = c % 13, s = c / 13; ++rc[r]; ++sc[s]; sm[s] |= 1u << r; all |= 1u << r; }
    int k[5]; int cnt;
    for (int s = 0; s < 4; ++s) if (sc[s] >= 5) { const int t = HdStraightTop(sm[s]); if (t >= 0) { k[0] = t; return HdPack(8, k, 1); } }            // straight flush (the royal flush is the ace-high one)
    int quad = -1, trips[2] = { -1, -1 }, pairs[3] = { -1, -1, -1 }, nt = 0, np = 0;
    for (int r = 12; r >= 0; --r)
    {
        if (rc[r] == 4) quad = r;
        else if (rc[r] == 3) { if (nt < 2) trips[nt++] = r; }
        else if (rc[r] == 2) { if (np < 3) pairs[np++] = r; }
    }
    if (quad >= 0) { k[0] = quad; int o[1] = { 0 }; HdTopRanks(all, 1u << quad, 1, o); k[1] = o[0]; return HdPack(7, k, 2); }
    if (nt >= 1 && (nt >= 2 || np >= 1)) { k[0] = trips[0]; k[1] = nt >= 2 ? ((np >= 1 && pairs[0] > trips[1]) ? pairs[0] : trips[1]) : pairs[0]; return HdPack(6, k, 2); }      // full house
    for (int s = 0; s < 4; ++s) if (sc[s] >= 5) { cnt = HdTopRanks(sm[s], 0, 5, k); return HdPack(5, k, cnt); }                                                              // flush
    { const int t = HdStraightTop(all); if (t >= 0) { k[0] = t; return HdPack(4, k, 1); } }                                                                                    // straight
    if (nt >= 1) { k[0] = trips[0]; int o[2] = { 0, 0 }; const int m = HdTopRanks(all, 1u << trips[0], 2, o); k[1] = o[0]; k[2] = m > 1 ? o[1] : 0; return HdPack(3, k, 3); }
    if (np >= 2) { k[0] = pairs[0]; k[1] = pairs[1]; int o[1] = { 0 }; HdTopRanks(all, (1u << pairs[0]) | (1u << pairs[1]), 1, o); k[2] = o[0]; return HdPack(2, k, 3); }
    if (np == 1) { k[0] = pairs[0]; int o[3] = { 0, 0, 0 }; const int m = HdTopRanks(all, 1u << pairs[0], 3, o); for (int i = 0; i < 3; ++i) k[1 + i] = i < m ? o[i] : 0; return HdPack(1, k, 4); }
    cnt = HdTopRanks(all, 0, 5, k); return HdPack(0, k, cnt);
}

const wchar_t* GamingAI::HoldemHandName(uint32_t rank)
{
    static const wchar_t* const nm[9] = { L"HIGH CARD", L"A PAIR", L"TWO PAIR", L"THREE OF A KIND", L"A STRAIGHT", L"A FLUSH", L"A FULL HOUSE", L"FOUR OF A KIND", L"A STRAIGHT FLUSH" };
    const int cat = static_cast<int>(rank >> 20);
    if (cat == 8 && ((rank >> 16) & 15u) == 12u) return L"A ROYAL FLUSH";
    return nm[cat > 8 ? 8 : cat];
}

AIHoldemAction GamingAI::ChooseHoldemAction(const AIHoldemFacts& f)
{
    AIHoldemAction out;
    const int lv = (std::clamp)(f.difficulty, 0, 3);
    // ---- 1. the chance of winning: deal the unknown cards at random and count how often this hand beats every opponent (a tie counts as a share) ----
    uint32_t seed = 0x9E3779B9u ^ static_cast<uint32_t>(f.noise[0] * 4.0e9f) ^ (static_cast<uint32_t>(f.hole[0] * 53 + f.hole[1] * 7 + f.pot) * 2654435761u); if (!seed) seed = 1u;
    int deck[52], dn = 0; bool dead[52] = {};
    dead[f.hole[0]] = dead[f.hole[1]] = true; for (int i = 0; i < f.boardN; ++i) dead[f.board[i]] = true;
    for (int c = 0; c < 52; ++c) if (!dead[c]) deck[dn++] = c;
    const int opp = (std::max)(1, (std::min)(f.opponents, 5)), need = 2 * opp + (5 - f.boardN);
    static const int samples[4] = { 40, 90, 170, 300 };
    const int S = samples[lv];
    float won = 0.0f;
    for (int sIdx = 0; sIdx < S; ++sIdx)
    {
        for (int i = 0; i < need; ++i) { const int j = i + static_cast<int>(HdRng(seed) % static_cast<uint32_t>(dn - i)); std::swap(deck[i], deck[j]); }             // a partial shuffle: the first `need` cards are the draw
        int seven[7], cardsB[5]; for (int i = 0; i < f.boardN; ++i) cardsB[i] = f.board[i];
        for (int i = f.boardN; i < 5; ++i) cardsB[i] = deck[2 * opp + (i - f.boardN)];
        seven[0] = f.hole[0]; seven[1] = f.hole[1]; for (int i = 0; i < 5; ++i) seven[2 + i] = cardsB[i];
        const uint32_t mine = HoldemHandRank(seven, 7);
        float share = 1.0f;
        for (int o = 0; o < opp && share > 0.0f; ++o)
        {
            int sv[7]; sv[0] = deck[2 * o]; sv[1] = deck[2 * o + 1]; for (int i = 0; i < 5; ++i) sv[2 + i] = cardsB[i];
            const uint32_t theirs = HoldemHandRank(sv, 7);
            if (theirs > mine) share = 0.0f; else if (theirs == mine) share *= 0.5f;
        }
        won += share;
    }
    const float eq = won / static_cast<float>(S); out.equity = eq;
    // ---- 2. the play: compare the equity with the pot odds ----
    static const float margin[4]   = { -0.04f, 0.02f, 0.045f, 0.06f };        // how much better than break-even a call must be (easy players call too much)
    static const float bluffFreq[4] = { 0.02f, 0.05f, 0.09f, 0.12f };          // how often a hopeless hand bets anyway
    static const float aggress[4]  = { 0.30f, 0.45f, 0.55f, 0.62f };          // the equity a raise needs above an equal share
    const float share0 = 1.0f / static_cast<float>(opp + 1);
    const float raiseAt = (std::max)(0.52f, share0 + aggress[lv] * (1.0f - share0) * 0.62f + (f.position == 2 ? -0.03f : (f.position == 0 ? 0.02f : 0.0f)));
    const bool canRaise = f.minRaiseTo <= f.maxRaiseTo && f.maxRaiseTo > f.myBet + f.toCall;
    auto raiseTo = [&](float frac) -> int                                       // a raise of `frac` of the pot on top of the call, kept legal
    {
        int to = f.myBet + f.toCall + static_cast<int>(frac * static_cast<float>(f.pot + f.toCall));
        to = (std::max)(to, f.minRaiseTo); to = (std::min)(to, f.maxRaiseTo);
        if (static_cast<float>(to - f.myBet) >= 0.62f * static_cast<float>(f.stack)) to = f.maxRaiseTo;         // committed anyway: shove
        return to;
    };
    const float frac = 0.45f + 0.55f * (std::min)(1.0f, (eq - raiseAt) * 2.5f + 0.35f * f.noise[1]);           // the stronger the hand, the bigger the bet
    if (f.toCall <= 0)                                                            // nothing to call: check or bet
    {
        if (canRaise && eq >= raiseAt && f.noise[2] < 0.55f + 0.4f * eq) { out.kind = 2; out.amount = raiseTo(frac); return out; }
        if (canRaise && eq < share0 * 0.7f && f.noise[3] < bluffFreq[lv] && f.boardN >= 3 && opp <= 2) { out.kind = 2; out.amount = raiseTo(0.55f); return out; }      // a bluff
        out.kind = 1; return out;
    }
    const float odds = static_cast<float>(f.toCall) / static_cast<float>(f.pot + f.toCall);                      // the equity that makes a call break even
    const bool shortStack = f.toCall >= f.stack;                                                                    // calling is all-in
    float needEq = odds + margin[lv] * (shortStack ? 0.5f : 1.0f);
    if (f.boardN < 5) needEq -= 0.03f;                                                                              // cards to come: a hand that can still improve
    if (canRaise && eq >= raiseAt + 0.06f && eq > odds + 0.18f && f.noise[2] < 0.35f + 0.55f * eq) { out.kind = 2; out.amount = raiseTo(frac); return out; }
    if (canRaise && eq < share0 * 0.6f && f.noise[3] < bluffFreq[lv] * 0.5f && f.boardN >= 4 && opp == 1 && f.toCall < f.pot / 2) { out.kind = 2; out.amount = raiseTo(0.8f); return out; }   // a rare bluff-raise
    out.kind = (eq >= needEq || (f.toCall <= f.bigBlind && f.boardN == 0 && eq >= share0 * 0.8f)) ? 1 : 0;       // call, or fold (a cheap blind is always worth a look)
    return out;
}

// ---- CLASSIC PINBALL (scene 57): the attract-mode player.  Pure function of the facts: the game reports the balls and keeps the timers,
// this only decides the three buttons.  Flippers fire on PREDICTION, not on position: the ball falling toward a flipper is projected to the
// pivot line (linear, no gravity - the window is short and attract mode forgives a late flip) and the flipper on that side fires when the
// ball is about to arrive; a hold timer keeps the flipper up briefly so a ball arriving a frame late is still caught, and a ball that is
// barely moving is left alone (no flailing at a cradled ball).  The plunger is held until the charge is full enough to clear the lane,
// then released; the AI never nudges, so attract mode can never tilt. ----
AIPinballAction GamingAI::ChoosePinballAction(const AIPinballFacts& f)
{
    // The hold timers run down past zero: positive = button held, down to -kRest = the bat is returning and may not fire again yet.
    constexpr float kHold = 0.13f, kRest = 0.09f, kGravity = 88.0f;
    AIPinballAction out;
    out.holdLeft = (std::max)(-kRest, f.holdLeft - f.dt);
    out.holdRight = (std::max)(-kRest, f.holdRight - f.dt);
    out.plungeTime = 0.0f;

    // Plunger: a ball in the lane is charged (~0.72, enough to clear the top arch) and released.  Flippers keep working for other balls.
    for (int i = 0; i < f.ballN; ++i)
        if (f.inLane[i])
        {
            if (f.plungeTime < 0.85f) { out.plunge = true; out.plungeTime = f.plungeTime + f.dt; }
            break;
        }

    // Flippers: for every ball and bat, look a few hundredths of a second ahead and strike as the ball arrives on the bat.
    for (int i = 0; i < f.ballN; ++i)
    {
        if (f.inLane[i]) continue;
        for (int k = 0; k < f.flipN; ++k)
        {
            float& hold = f.flipRight[k] ? out.holdRight : out.holdLeft;
            if (hold > -kRest) continue;                                        // already up, or still returning
            const float dx = f.tipX[k] - f.pivotX[k], dy = f.tipY[k] - f.pivotY[k];
            const float len = std::sqrt(dx * dx + dy * dy);
            if (len <= 0.0f) continue;
            const float ux = dx / len, uy = dy / len;                           // along the bat, hinge -> tip
            float nx = uy, ny = -ux;
            if (ny > 0.0f) { nx = -nx; ny = -ny; }                              // the bat's upper face (y grows down the table)
            const float speed = std::sqrt(f.vx[i] * f.vx[i] + f.vy[i] * f.vy[i]);
            if (f.vx[i] * nx + f.vy[i] * ny > 25.0f) continue;                  // already leaving the bat
            if (f.sweep[k] <= 0.0f || f.sweepRate <= 0.0f) continue;
            // "If the button goes down NOW, where on the bat does the ball get hit?"  Step the ball and the rising bat forward together;
            // they meet at the first instant the bat's angle reaches the angle at which it would touch the ball.
            const float rolling = f.vx[i] * ux + f.vy[i] * uy;                  // speed along the bat, toward the tip
            const float swingTime = f.sweep[k] / f.sweepRate;
            float meetAlong = -1.0f;
            bool lastChance = false;                                            // the ball is about to get under the bat
            for (float t = 0.0f; t <= swingTime + 0.006f; t += 0.002f)
            {
                const float px = f.x[i] + f.vx[i] * t - f.pivotX[k];
                const float py = f.y[i] + f.vy[i] * t + 0.5f * kGravity * t * t - f.pivotY[k];
                const float along = px * ux + py * uy, above = px * nx + py * ny;
                const float dist = std::sqrt(along * along + above * above);
                if (along <= 0.0f || dist < f.reach || above < -f.reach) continue;
                // Angle (degrees above the resting bat) at which the bat's face touches the ball.
                const float contact = (std::atan2(above, along) - std::asin(f.reach / dist)) * 57.2957795f;
                if (t <= 0.02f && contact < 2.5f && contact > -9.0f && along / len > 0.15f && along / len < 1.12f && above < f.reach + 0.9f) lastChance = true;
                if (meetAlong < 0.0f && contact <= f.sweepRate * (std::min)(t, swingTime) && contact > -9.0f) meetAlong = along / len;
            }
            // The outer part of the bat gives the hardest, best aimed shot: take it as soon as the swing would connect there.
            bool strike = meetAlong >= 0.56f && meetAlong <= 0.97f;
            // Otherwise flick it before it is lost - unless it is slowly rolling out toward the sweet spot, which is worth waiting for.
            if (!strike && lastChance)
            {
                const float nowAlong = ((f.x[i] - f.pivotX[k]) * ux + (f.y[i] - f.pivotY[k]) * uy) / len;
                strike = !(nowAlong < 0.62f && speed < 45.0f && rolling > 4.0f);
            }
            if (strike) hold = kHold;
        }
    }
    out.left = out.holdLeft > 0.0f;
    out.right = out.holdRight > 0.0f;
    (void)f.noise;                                                 // the policy is deterministic; the noise slot is kept for a future skill level
    return out;
}
