# Master AI Strategic Intelligence and Adaptive Learning System (SIALS)

The reusable strategic layer of the CPGE Master AI. It sits above the existing planners (`PlanStreetTactics`, `PlanMissionMove`, `PlanSpaceMission`, the steering bot) and decides **which objective an agent is pursuing, why, and whether it still makes sense**. The existing planners keep executing individual actions. Everything lives in `GamingAI.h` / `GamingAI.cpp` (project rule 11); the games supply only facts and execution adapters.

Usage and code samples: `Docs/GamingAI-Example-Usage.md` (one section per phase). This document is the architecture reference.

## 1. Architecture

```
 game facts ──► profile brain (Street Thug / Soldier On / Space Explorer / Neon Arena, or your own)
                 │  builds StratContext + objectives, reads the decision, answers with a goal / focus
                 ▼
          AIStrategyManager  ◄── AITeamCoordinator (shared sightings, claims, assignments)
   ┌─────────────┼───────────────────────────────────────────────┐
   │ instruction processing → objectives / tasks (11 states) → utility scoring + commitment
   │ threat engine → target commitment → response     failure analysis → recovery → penalties
   │ prediction (look-ahead)      short-term memory       personality       diagnostics
   │ planner (GOAP / HTN) → alternative plans      behaviour-tree monitor
   └─────────────┬───────────────────────────────────────────────┘
                 ▼
        StratLearningStore (Q-learning, statistics, experience history, versioned JSON, async save)
```

Per agent and per frame the profile brain calls `Step(facts, dt)`. Inside, in order: perception (`AssessThreats`), context, objective synchronisation with the game, `Update` (cheap unless an evaluation is due), then the mapping of the decision to the game's own vocabulary (a goal for Street Thug, a focus for Soldier On, goal value scales for Space Explorer, a steering focus and bomb decision for Neon Arena).

## 2. The directive's 18 subsystems

| # | Subsystem | Where |
|---|---|---|
| 1 | Instruction processing | `AIStrategyManager::SubmitInstruction` (validate, Accepted / Deferred / Rejected, Cancel / Suspend / Resume), `StratInstruction`, `SoldierMissionOrder`, `ValidateExternalInstruction` |
| 2 | Strategic decision engine | utility scoring (`ScoreObjective`) + GOAP / HTN (`AIStrategicPlanner`) + behaviour tree + state machines + bounded learning |
| 3 | Goal management | objectives with ordered tasks, dependencies, expiry, preconditions / done / fail conditions |
| 4 | Dynamic task scheduler | `Evaluate`: eligibility, scoring, commitment (minimum run time, cooldown, hysteresis), aging, events |
| 5 | Environmental intelligence | `StratContext`, `Observe`, short-term memory kinds, team picture |
| 6 | Threat assessment | `StratThreatAssessment`: levels 0-5, target policy, commitment, response |
| 7 | Tactical decision | responses (Monitor ... Retreat, SuspendObjective); the games' own tactics execute them |
| 8 | Evasion and survival | Critical retreat / pursuit objectives, near-death healing |
| 9 | Predictive intelligence | `Predict`, `PredictObjective`, `PredictAll` |
| 10 | Adaptive learning | `StratLearningStore::Update`, learned score bias, bounded exploration |
| 11 | Short-term memory | `StratShortTermMemory` (decaying, 11 kinds) |
| 12 | Long-term memory | store statistics + history + versioned scoped JSON |
| 13 | Resource management | `StratContext::resources`, task resource costs, resource-aware scoring, low-resource notices |
| 14 | Strategic navigation | failure monitor (no movement, repeated navigation), blocked-route memory, recovery hints; routing stays with the games |
| 15 | Team intelligence | `AITeamCoordinator`, `AttachTeam`, `teamKey` claims, `ApplyTeamAssignments` |
| 16 | Failure analysis and recovery | 11 categories, penalties, retries, escalation, alternative plans |
| 17 | Personality | `StratPersonality` (13 traits, archetypes, `Varied`) |
| 18 | Debugging and visualisation | `Explain`, `DebugReport`, `LogReport`, `[MasterAI][...]` log lines, `GetStats` |

Directive class names map to the nested design as follows: `AIStrategyManager` (manager, instruction processor, goal manager, task scheduler, utility evaluator, action executor interface, resource manager, failure recovery, strategy debugger), `StratThreatAssessment` (AIThreatAssessment, AITargetSelector), `StratShortTermMemory` / `StratLearningStore` (AIShortTermMemory, AILongTermMemory, AIAdaptiveLearning, AIExperienceRecorder via `StratExperience`), `StratPersonality`, `AITeamCoordinator`, `AIStrategicPlanner`, and the four game profiles `AIStreetThugBrain`, `AISoldierBrain`, `AISpaceBrain`, `AIArenaBrain` (StreetThugAIProfile, SoldierOnAIProfile, ...). Data structures: `StratInstruction`, `StratObjective`, `StratTaskSpec`, `StratPlan`, `StratObservation`, `StratThreatEntity` / `StratThreatRecord`, `StratExperience`, `StratPrediction`, `StratContext` (the decision context / blackboard).

## 3. Decision cycle

1. Facts and perception arrive (context, hostiles, observations, team messages).
2. Lifecycle: expiry, dependencies, completion and failure conditions, task timeouts, behaviour-tree monitor, failure detection.
3. Eligibility: preconditions and resources make an objective Ready, Blocked or Pending.
4. Scoring: weighted importance, urgency, predicted success, reward, survival, minus cost, risk and time; plus the priority band, authority, aging and the bounded learned bias; minus recent-failure penalties.
5. Selection with commitment: a challenger must beat the active objective by the hysteresis, after the minimum run time and the switch cooldown; a non-interruptible objective yields only to strictly higher Critical work.
6. Transition: the old objective is Suspended / Interrupted (progress, step and time kept), the new one starts or resumes; the decision is published (`revision`, `changed`, reason, hold-back cause, confidence).
7. The game executes the decision with its existing code and reports progress, results and events.
8. Outcomes become experiences; Q-values, statistics and the persistent file are updated; failures take the recovery path (penalty, retry after cooldown, alternative plan, escalation).

Evaluation runs every `evalInterval` (0.2 s by default) and immediately on a flag change, an instruction, a failure or an explicit `RequestReplan()`.

## 4. Configuration and profiles

`StratConfig` (weights, priority band, aging, hysteresis, commitment, intervals, retries, timeouts, failure thresholds, penalties, prediction, team trust, planning depth and budget, throttle) with per-game presets from `AIStrategyManager::DefaultConfig(game)`; `StratThreatConfig` (weights, level cuts, target hold, switch margin, emergency health, engage threshold, target policy); `StratLearningConfig` + `StratRewardConfig` (per game rewards, alpha, gamma, influence cap, exploration). All of it is clamped on entry (`Configure`), and `ExportConfigJson` / `ImportConfigJson` move the whole profile as JSON (schema `cpge-sials-config/1`).

A new game needs: a facts struct, a profile brain modelled on the four existing ones (objectives with preconditions, a mapping of decisions to the game's vocabulary, `Configure`, `OnNewRun`, `SetLod`), a small adapter that fills the facts and applies the answer, and optionally a planner library, a behaviour tree and a team. No change to the core.

## 5. Persistence

One JSON file per scope (game, AI profile, map or mode, difficulty or band, model version) under `Assets/AIHistory/Strategy/`: `SIALS_g<game>_p<profile>_m<map>_d<difficulty>_v<version>.json`. The format is versioned and FNV-checksummed; the whole file is validated (ranges, ids, sizes) before anything is replaced, so a corrupt, truncated, wrong-version or foreign-scope file changes nothing (the profile brains rename it to `.rejected`). Writes are atomic (temporary file + rename) and asynchronous (`SaveAsync`, `AutosaveIfDue`, every 30 s when something changed; synchronous on a scope change and at exit). Reset, import, export, disable and inspect: `Reset`, `ImportJson` / `ExportJson`, `SetEnabled`, `Summary` / `Describe`. Delete a file to reset what a profile has learned.

## 6. Integration points

| Game | Profile | Adapter | What the profile controls |
|---|---|---|---|
| Street Thug | `AIStreetThugBrain` | `BotStreetThug` (StreetThugBot.inl) | the outdoor goal (objective, evade, safehouse, shopping, wander); job suspension / resumption; pursuit states |
| Soldier On | `AISoldierBrain` | `BotSoldierOn` (SoldierOnUI.inl) | a focus that restricts the goal candidates of `PlanDemoGoal`; waves as missions; retreat; mission orders |
| Space Explorer | `AISpaceBrain` | `SxMaiPlan` (SysExpMaster.inl) | scales of the goal values handed to `PlanSpaceMission` |
| Neon Arena | `AIArenaBrain` | `BotNeon` (main.cpp) | the steering focus (hunt, collect, survive, evade) and the bomb decision |

Every adapter keeps the original policy as a fallback where one existed, and only applies a strategic result when its own code can carry it out this frame.

## 7. Threading and performance

Every public method of `AIStrategyManager`, `StratLearningStore` and `AITeamCoordinator` is thread safe. Lock order is manager, then store or team; the store and the team never call back into a manager. Critical sections are bounded by fixed capacities (8 objectives x 8 steps, 64 memory entries, 16 threats) and last microseconds. Nothing allocates in `Update` / `Evaluate`; strings are built only for logging and reports. The disk is touched only by asynchronous saves. Optional scheduling tools: level of detail, a shared frame budget, an adaptive throttle and `AIStrategyWorker` (immutable snapshots, one job per manager, bounded queue, deterministic mode). A manager is about 40 KB including its own learning store; a crowd should share one store per profile. Callbacks (behaviour tree) run under the manager's lock and must not call back into it.

## 8. Diagnostics

Log lines (debug level) tagged `[MasterAI][Strategy|Task|Recovery|Threat|Planner|Learning|Pursuit|Audit]`, changes of state only. `Explain()` gives the reason for the current decision, `DebugReport()` the full picture, `GetStats()` the counters and timing, `PredictAll()` the look-ahead for every live objective.

## 9. Tests and validation

`GamingAI::RunStrategyScenarios(results, capacity, log)` runs 34 headless scenarios: job and pursuit, conflicting instructions, dependencies, expiry while suspended, retry limit and replanning, no thrashing, aging, target choice, target commitment, threat response, no-movement recovery, collision escalation, invalid target, state loop, personality, short-term memory, learning improves choices, persistence (round trip, scope isolation, corruption, truncation, version, file), the four profiles, mission orders, prediction, team coordination, GOAP / HTN planning with replanning, behaviour tree, optimisation (LOD, budget, worker), observations / policies / config / external validation, a multithreaded stress test and a population benchmark. `RunStrategyBenchmark` measures the cost of an `Update` for a crowd, evaluations with and without level of detail, bytes per agent and success rate with learning on against off. `RunStrategySelfTest(log)` runs everything and returns the number of failures; define `DEFINE_SIALS_SELFTEST` in Includes.h to run it at start-up. Learning is only considered successful when the benchmark shows it (success rate with learning clearly above the same agents without it).

## 10. Decisions and limits

- Core decisions never depend on a language model. The external instruction path (`ValidateExternalInstruction`, `SubmitExternalInstruction`) is an authoring aid: strict schema, registry, priority cap, forced low-authority source, audit first, and compiled in only with `DEFINE_EXT_CMD_SEQUENCE`.
- The four adapters use the utility, threat, failure, learning and prediction parts. The GOAP / HTN planner, the behaviour-tree monitor and the team coordinator are complete and tested but are opt-in: no shipped adapter registers an action library, a tree or a team yet (Soldier On has no allies; the other games have one agent per brain). They are there for the next game or squad feature.
- `AIStrategyWorker` is opt-in for the same reason: the inline path costs microseconds per frame.
- Learning is tabular and bounded (at most +-0.15 on a score whose priority bands are 0.25 apart), so it can reorder similar objectives but never override priorities, mandatory rules or survival.
- Far agents' strategic clocks run slower under level of detail (their time step per strategic step is capped at 0.45 s).
