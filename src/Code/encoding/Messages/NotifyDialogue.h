#pragma once

#include "Message.h"
#include <Structs/GameId.h>

struct NotifyDialogue final : ServerMessage
{
    static constexpr ServerOpcode Opcode = kNotifyDialogue;

    NotifyDialogue()
        : ServerMessage(Opcode)
    {
    }

    void SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept override;
    void DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept override;

    bool operator==(const NotifyDialogue& achRhs) const noexcept { return GetOpcode() == achRhs.GetOpcode() && ServerId == achRhs.ServerId && SoundFilename == achRhs.SoundFilename && SceneId == achRhs.SceneId && ScenePhase == achRhs.ScenePhase && Interaction == achRhs.Interaction && ChoiceId == achRhs.ChoiceId && QuestId == achRhs.QuestId && TopicId == achRhs.TopicId && Rank == achRhs.Rank && SpeakerPlayerId==achRhs.SpeakerPlayerId; }

    uint32_t ServerId{};
    TiltedPhoques::String SoundFilename{};
    // The scene the line was spoken in on the sender, if not in the player dialogue menu
    GameId SceneId{};
    // The sender's current phase of that scene when the line started
    uint32_t ScenePhase{};
    // Voice traffic keeps kind zero; choice/outcome are exact native topic observations.
    enum : uint8_t { Voice=0, Choice=1, Outcome=2, Session=3 };
    // Session is HUD only: ScenePhase=event, ChoiceId=live menu id; SoundFilename=reply text on SessionChoice.
    enum : uint32_t { SessionOpen=0, SessionChoice=1, SessionClose=2 };
    uint8_t Interaction{};
    uint32_t ChoiceId{};
    GameId QuestId{},TopicId{};
    uint8_t Rank{};
    uint32_t SpeakerPlayerId{}; // server-supplied, only for Session
};
