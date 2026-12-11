#pragma once

#include <World.h>
#include <Events/EventDispatcher.h>
#include <Games/Events.h>
#include <chrono>

struct NotifyQuestUpdate;
struct DisconnectedEvent;
struct PartyLeftEvent;
struct UpdateEvent;

struct TESQuest;
struct TESObjectREFR;

/**
 * @brief Syncs quest starts, stops and stages across the party
 *
 * Every client runs the party's quests itself (scripts, scenes, dialogue), and only starts, stops and stages are
 * shared. Anything else a quest holds (aliases, script properties) only matches when the stage fragments produce it.
 *
 * Sending: TESQuestStartStopEvent and TESQuestStageEvent go out as RequestQuestUpdate, only in a party (outside one, an
 * update may prompt the overlay to suggest one). Failed starts, quests without stages and those in
 * kNonSyncableQuestIds are never sent, and the server drops None/Miscellaneous ones unless bEnableMiscQuestSync is set.
 *
 * Relaying: actual native events are delivered to the rest of the party. An already observed one-shot stage does
 * not restart its reward round; the receiver skips reached stages. After a reload, a current native report is
 * accepted only for a stage observed in the live pair and a matching incomplete run without stage items.
 *
 * Applying: stages go through ScriptSetStage so their fragments run (and a stopped quest restarts), skipping those
 * already reached. Stops skip scripts. ScopedQuestOverride keeps the events this fires from being sent back.
 *
 * Ordinary stages use STR's immediate native route. Actual waiting
 * scenes and proven latent story-travel fragments reuse the existing
 * queue and native fragment-completion safeguard.
 * Unknown/expired waits abandon that chain, never gate ordinary progression.
 */
class QuestService final : public BSTEventSink<TESQuestStartStopEvent>,
                           BSTEventSink<TESQuestStageEvent>,
                           BSTEventSink<TESQuestStageItemDoneEvent>,
                           BSTEventSink<TESSceneEvent>,
                           BSTEventSink<TESSceneActionEvent>,
                           BSTEventSink<TESScenePhaseEvent>,
                           BSTEventSink<TESTopicInfoEvent>
{
public:
    QuestService(World&, entt::dispatcher&);
    ~QuestService() = default;

    static bool IsNonSyncableQuest(TESQuest* apQuest);
    // Exact local-player trigger and required amulet of the original Saarthal quest.
    // Read native aliases/properties; also exclude this amulet from original-pickup relay.
    // No general door, item or activator filter.
    static bool IsLocalPassageActivation(TESObjectREFR* ref) noexcept;
    static bool SaarthalPassageOpen(TESQuest* quest) noexcept;
    static void DebugDumpQuests();
    static bool StopQuest(uint32_t aformId);
    // Called by the original native Papyrus movement observation.
    static void ObserveStoryTravel(uint32_t quest,uint32_t instance,uint16_t stage) noexcept;
    // Shared stage scope can change in a native home/event handler before
    // the regular quest update. Invalidate the old queue at that boundary.
    void ClearHeldStages() noexcept { m_heldStages.clear(); }

    struct HeldStages
    {
        // In observed network order, not numeric stage order.
        Vector<uint16_t> Stages{};
        // A stage per log entry of the applied stages whose fragment hasn't run yet
        Vector<uint16_t> PendingItems{};
        uint32_t Instance{};
        String Targets{};
        uint64_t WorldTicket{};
        std::chrono::steady_clock::time_point Deadline{};
    };

private:
    void OnConnected(const ConnectedEvent&) noexcept;
    void OnUpdate(const UpdateEvent&) noexcept;
    void OnDisconnected(const DisconnectedEvent&) noexcept;
    void OnPartyLeft(const PartyLeftEvent&) noexcept;

    BSTEventResult OnEvent(const TESQuestStartStopEvent*, const EventDispatcher<TESQuestStartStopEvent>*) override;
    BSTEventResult OnEvent(const TESQuestStageEvent*, const EventDispatcher<TESQuestStageEvent>*) override;
    BSTEventResult OnEvent(const TESQuestStageItemDoneEvent*, const EventDispatcher<TESQuestStageItemDoneEvent>*) override;
    BSTEventResult OnEvent(const TESSceneEvent*, const EventDispatcher<TESSceneEvent>*) override;
    BSTEventResult OnEvent(const TESSceneActionEvent*, const EventDispatcher<TESSceneActionEvent>*) override;
    BSTEventResult OnEvent(const TESScenePhaseEvent*, const EventDispatcher<TESScenePhaseEvent>*) override;
    BSTEventResult OnEvent(const TESTopicInfoEvent*, const EventDispatcher<TESTopicInfoEvent>*) override;

    void OnQuestUpdate(const NotifyQuestUpdate&) noexcept;
    void HoldStage(TESQuest* apQuest, uint16_t aStage) noexcept;
    // The quest's held stages, while it has stages to apply or fragments to wait for. Drops the stages that can't be
    // applied anymore.
    HeldStages* GetHeldStages(uint32_t aQuestFormId, TESQuest* apQuest) noexcept;
    void NotifyOverlayOfQuestUpdate(uint32_t aFormId) noexcept;

    World& m_world;
    // Keyed by quest form ID
    Map<uint32_t, HeldStages> m_heldStages{};

    entt::scoped_connection m_joinedConnection;
    entt::scoped_connection m_updateConnection;
    entt::scoped_connection m_disconnectedConnection;
    entt::scoped_connection m_leftConnection;
    entt::scoped_connection m_questUpdateConnection;
};
