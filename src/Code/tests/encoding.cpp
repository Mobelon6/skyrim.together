#include <TiltedCore/Stl.hpp>
#include <TiltedCore/Allocator.hpp>
#include <TiltedCore/Buffer.hpp>
#include <TiltedCore/Serialization.hpp>

#include <optional>
#include "../common/LeveledGeneration.h"

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include "StringCache.h"
#include "Messages/StringCacheUpdate.h"

#include <catch2/catch.hpp>

#include <Messages/ClientMessageFactory.h>
#include <Messages/RequestInventoryChanges.h>
#include "../common/SharedContainerDelta.h"
#include "../common/STMCoSaveFormat.h"
#include <limits>
#include "../common/GuardReaction.h"
#include <Messages/AssignObjectsResponse.h>
#include <Messages/AssignObjectsRequest.h>
#include <Messages/NotifyInventoryChanges.h>
#include <Messages/RequestTrade.h>
#include <Messages/RequestDiagnosticCapture.h>
#include <Messages/NotifyDiagnosticCapture.h>
#include <Messages/RequestDiagnosticTransfer.h>
#include <Messages/NotifyDiagnosticTransfer.h>
#include "../common/RescuePotionPolicy.h"
#include <Messages/NotifyTrade.h>
#include <Messages/NotifyInventorySnapshot.h>
#include <Messages/NotifyPlayerCellChanged.h>
#include "../common/PeerHudLayout.h"
#include <Messages/ActivateRequest.h>
#include <Messages/NotifyActivate.h>
#include <Messages/AssignCharacterRequest.h>
#include <Messages/AssignCharacterResponse.h>
#include <Messages/ServerMessageFactory.h>
#include <Messages/NotifyOwnershipTransfer.h>
#include <Messages/RequestOwnershipClaim.h>
#include <Messages/DialogueRequest.h>
#include <Messages/NotifyDialogue.h>
#include <Messages/RequestQuestUpdate.h>
#include "../common/CityHouseBinding.h"
#include "../common/LumberSync.h"
#include <Messages/NotifyQuestUpdate.h>
#include <Messages/RequestFollowerState.h>
#include <Messages/NotifyFollowerState.h>
#include <Messages/CharacterSpawnRequest.h>
#include <Messages/NewPackageRequest.h>
#include <Messages/NotifyRemoveCharacter.h>
#include <Messages/RequestHealthChangeBroadcast.h>
#include <Messages/NotifyHealthChangeBroadcast.h>
#include <Messages/PlayerRespawnRequest.h>
#include <Structs/Vector2_NetQuantize.h>

#include <TiltedCore/Math.hpp>
#include <TiltedCore/Platform.hpp>

using namespace TiltedPhoques;

TEST_CASE("Encoding factory", "[encoding.factory]")
{
    Buffer buff(1000);

    {
        AuthenticationRequest request;
        request.Token = "TesSt";

        Buffer::Writer writer(&buff);
        request.Serialize(writer);

        Buffer::Reader reader(&buff);

        const ClientMessageFactory factory;
        auto pMessage = factory.Extract(reader);

        REQUIRE(pMessage);
        REQUIRE(pMessage->GetOpcode() == request.GetOpcode());

        auto pRequest = CastUnique<AuthenticationRequest>(std::move(pMessage));
        REQUIRE(pRequest->Token == request.Token);
    }

    {
        PartyAcceptInviteRequest request;
        request.InviterId = 123456;

        Buffer::Writer writer(&buff);
        request.Serialize(writer);

        Buffer::Reader reader(&buff);

        const ClientMessageFactory factory;
        auto pMessage = factory.Extract(reader);

        REQUIRE(pMessage);
        REQUIRE(pMessage->GetOpcode() == request.GetOpcode());

        auto pRequest = CastUnique<PartyAcceptInviteRequest>(std::move(pMessage));
        REQUIRE(pRequest->InviterId == request.InviterId);
    }
}

TEST_CASE("Static structures", "[encoding.static]")
{
    GIVEN("GameId")
    {
        GameId sendObjects, recvObjects;
        sendObjects.ModId = 1456987;
        sendObjects.BaseId = 0x789654;

        {
            Buffer buff(1000);
            Buffer::Writer writer(&buff);

            sendObjects.Serialize(writer);

            Buffer::Reader reader(&buff);
            recvObjects.Deserialize(reader);

            REQUIRE(sendObjects == recvObjects);
        }
    }

    GIVEN("Vector3_NetQuantize")
    {
        Vector3_NetQuantize sendObjects, recvObjects;
        sendObjects.x = 142.56f;
        sendObjects.y = 45687.7f;
        sendObjects.z = -142.56f;

        {
            Buffer buff(1000);
            Buffer::Writer writer(&buff);

            sendObjects.Serialize(writer);

            Buffer::Reader reader(&buff);
            recvObjects.Deserialize(reader);

            REQUIRE(sendObjects == recvObjects);
        }
    }

    GIVEN("Vector2_NetQuantize")
    {
        Vector2_NetQuantize sendObjects, recvObjects;
        sendObjects.x = 1000.89f;
        sendObjects.y = -485632.75f;

        {
            Buffer buff(1000);
            Buffer::Writer writer(&buff);

            sendObjects.Serialize(writer);

            Buffer::Reader reader(&buff);
            recvObjects.Deserialize(reader);

            REQUIRE(sendObjects == recvObjects);
        }
    }

    GIVEN("Rotator2_NetQuantize")
    {
        Rotator2_NetQuantize sendObjects, recvObjects;
        sendObjects.x = 1.89f;
        sendObjects.y = TiltedPhoques::Pi * 2.0f;

        {
            Buffer buff(1000);
            Buffer::Writer writer(&buff);

            sendObjects.Serialize(writer);

            Buffer::Reader reader(&buff);
            recvObjects.Deserialize(reader);

            REQUIRE(sendObjects == recvObjects);
        }
    }

    GIVEN("Rotator2_NetQuantize needing wrap")
    {
        // This test is a bit dangerous as floating errors can lead to sendObjects != recvObjects but the difference is minuscule so we don't care abut such cases
        Rotator2_NetQuantize sendObjects, recvObjects;
        sendObjects.x = -1.87f;
        sendObjects.y = static_cast<float>(TiltedPhoques::Pi) * 18.0f + 3.6f;

        {
            Buffer buff(1000);
            Buffer::Writer writer(&buff);

            sendObjects.Serialize(writer);

            Buffer::Reader reader(&buff);
            recvObjects.Deserialize(reader);

            REQUIRE(sendObjects == recvObjects);
        }
    }
}

TEST_CASE("Differential structures", "[encoding.differential]")
{
    GIVEN("Full ActionEvent")
    {
        ActionEvent sendAction, recvAction;

        sendAction.ActionId = 42;
        sendAction.State1 = 6547;
        sendAction.Tick = 48;
        sendAction.ActorId = 12345678;
        sendAction.EventName = "test";
        sendAction.IdleId = 87964;
        sendAction.State2 = 8963;
        sendAction.TargetEventName = "toast";
        sendAction.TargetId = 963741;
        sendAction.Type = 4;

        {
            Buffer buff(1000);
            Buffer::Writer writer(&buff);

            sendAction.GenerateDifferential(recvAction, writer);

            Buffer::Reader reader(&buff);
            recvAction.ApplyDifferential(reader);

            REQUIRE(sendAction == recvAction);
        }

        {
            Buffer buff(1000);
            Buffer::Writer writer(&buff);

            sendAction.EventName = "Plot twist !";

            sendAction.GenerateDifferential(recvAction, writer);

            Buffer::Reader reader(&buff);
            recvAction.ApplyDifferential(reader);

            REQUIRE(sendAction == recvAction);
        }
    }

    GIVEN("A single cached event name")
    {
        ActionEvent sendAction, recvAction;

        TP_UNUSED(StringCache::Get().Add("test"))

        sendAction.ActionId = 42;
        sendAction.State1 = 6547;
        sendAction.Tick = 48;
        sendAction.ActorId = 12345678;
        sendAction.EventName = "test";
        sendAction.IdleId = 87964;
        sendAction.State2 = 8963;
        sendAction.TargetEventName = "toast";
        sendAction.TargetId = 963741;
        sendAction.Type = 4;

        {
            Buffer buff(1000);
            Buffer::Writer writer(&buff);

            sendAction.GenerateDifferential(recvAction, writer);

            Buffer::Reader reader(&buff);
            recvAction.ApplyDifferential(reader);

            REQUIRE(sendAction == recvAction);
        }

        {
            Buffer buff(1000);
            Buffer::Writer writer(&buff);

            sendAction.EventName = "Plot twist !";

            sendAction.GenerateDifferential(recvAction, writer);

            Buffer::Reader reader(&buff);
            recvAction.ApplyDifferential(reader);

            REQUIRE(sendAction == recvAction);
        }
    }

    GIVEN("Full Mods")
    {
        Mods sendMods, recvMods;

        Buffer buff(1000);
        Buffer::Writer writer(&buff);

        sendMods.ModList.push_back({"Hello", 42});
        sendMods.ModList.push_back({"Hi", 14});
        sendMods.ModList.push_back({"Test", 8});
        sendMods.ModList.push_back({"Toast", 49});

        sendMods.Serialize(writer);

        Buffer::Reader reader(&buff);
        recvMods.Deserialize(reader);

        REQUIRE(sendMods == recvMods);
    }

    GIVEN("AnimationVariables")
    {
        AnimationVariables vars, recvVars;
 
        vars.Booleans.resize(76);
        String testString("\xDE\xAD\xBE\xEF"
                          "\xDE\xAD\xBE\xEF\x76\xB");
        vars.String_to_VectorBool(testString, vars.Booleans);

        vars.Floats.push_back(1.f);
        vars.Floats.push_back(7.f);
        vars.Floats.push_back(12.f);
        vars.Floats.push_back(0.f);
        vars.Floats.push_back(145.f);
        vars.Floats.push_back(100.f);
        vars.Floats.push_back(-1.f);

        vars.Integers.push_back(0);
        vars.Integers.push_back(12000);
        vars.Integers.push_back(06);
        vars.Integers.push_back(7778);
        vars.Integers.push_back(41104539);

        Buffer buff(1000);
        {
            Buffer::Writer writer(&buff);

            vars.GenerateDiff(recvVars, writer);

            Buffer::Reader reader(&buff);
            recvVars.ApplyDiff(reader);

            REQUIRE(vars.Booleans == recvVars.Booleans);
            REQUIRE(vars.Floats == recvVars.Floats);
            REQUIRE(vars.Integers == recvVars.Integers);
        }

        vars.Booleans.resize(33);
        vars.Booleans[16] = false;
        vars.Booleans[17] = false;
        vars.Booleans[18] = false;
        vars.Booleans[19] = false;
        vars.Floats[3] = 42.f;
        vars.Integers[0] = 18;
        vars.Integers[3] = 0;

        {
            Buffer::Writer writer(&buff);

            vars.GenerateDiff(recvVars, writer);

            Buffer::Reader reader(&buff);
            recvVars.ApplyDiff(reader);

            REQUIRE(vars.Booleans == recvVars.Booleans);
            REQUIRE(vars.Floats == recvVars.Floats);
            REQUIRE(vars.Integers == recvVars.Integers);
        }
    }
}

TEST_CASE("Packets", "[encoding.packets]")
{
    SECTION("AuthenticationRequest")
    {
        Buffer buff(1000);

        AuthenticationRequest sendMessage, recvMessage;
        sendMessage.Token = "TesSt";
        sendMessage.UserMods.ModList.push_back({"Hello", 42});
        sendMessage.UserMods.ModList.push_back({"Hi", 14});
        sendMessage.UserMods.ModList.push_back({"Test", 8});
        sendMessage.UserMods.ModList.push_back({"Toast", 49});

        Buffer::Writer writer(&buff);
        sendMessage.Serialize(writer);

        Buffer::Reader reader(&buff);

        uint64_t trash;
        reader.ReadBits(trash, 8); // pop opcode

        recvMessage.DeserializeRaw(reader);

        REQUIRE(sendMessage == recvMessage);
    }

    SECTION("AuthenticationResponse")
    {
        Buffer buff(1000);

        AuthenticationResponse sendMessage, recvMessage;
        sendMessage.Type = AuthenticationResponse::ResponseType::kAccepted;
        sendMessage.UserMods.ModList.push_back({"Hello", 42});
        sendMessage.UserMods.ModList.push_back({"Hi", 14});
        sendMessage.UserMods.ModList.push_back({"Test", 8});
        sendMessage.UserMods.ModList.push_back({"Toast", 49});

        Buffer::Writer writer(&buff);
        sendMessage.Serialize(writer);

        Buffer::Reader reader(&buff);

        uint64_t trash;
        reader.ReadBits(trash, 8); // pop opcode

        recvMessage.DeserializeRaw(reader);

        REQUIRE(sendMessage == recvMessage);
    }

    SECTION("AssignCharacterRequest")
    {
        Buffer buff(1000);

        ActionEvent sendAction;
        sendAction.ActionId = 42;
        sendAction.State1 = 6547;
        sendAction.Tick = 48;
        sendAction.ActorId = 12345678;
        sendAction.EventName = "test";
        sendAction.IdleId = 87964;
        sendAction.State2 = 8963;
        sendAction.TargetEventName = "toast";
        sendAction.TargetId = 963741;
        sendAction.Type = 4;

        AssignCharacterRequest sendMessage, recvMessage;
        sendMessage.Cookie = 14523698;
        sendMessage.AppearanceBuffer = "toto";
        sendMessage.CellId.BaseId = 45;
        sendMessage.FormId.ModId = 48;
        sendMessage.ReferenceId.BaseId = 456799;
        sendMessage.ReferenceId.ModId = 4079;
        sendMessage.LatestAction = sendAction;
        sendMessage.Position.x = -452.4f;
        sendMessage.Position.y = 452.4f;
        sendMessage.Position.z = 125452.4f;
        sendMessage.Rotation.x = -1.87f;
        sendMessage.Rotation.y = 45.35f;

        Buffer::Writer writer(&buff);
        sendMessage.Serialize(writer);

        Buffer::Reader reader(&buff);

        uint64_t trash;
        reader.ReadBits(trash, 8); // pop opcode

        recvMessage.DeserializeRaw(reader);

        REQUIRE(sendMessage == recvMessage);
    }

    GIVEN("ClientReferencesMoveRequest")
    {
        ClientReferencesMoveRequest sendMessage, recvMessage;
        sendMessage.Tick = 1712345678901;
        auto& move = sendMessage.Updates[1];
        move.OwnershipEpoch = 0x12345678u;
        move.Position.x = 1234.5f;
        move.Direction = 0.75f;
        move.HasLookAt = true;
        move.LookOffset.x = -320.f;
        move.LookOffset.y = 215.f;
        move.LookOffset.z = -48.f;

        AnimationVariables vars;
        vars.Booleans.resize(76);
        String testString("\xDE\xAD\xBE\xEF\x76\xB");
        vars.String_to_VectorBool(testString, vars.Booleans);

        vars.Floats.push_back(1.f);
        vars.Floats.push_back(7.f);
        vars.Floats.push_back(12.f);
        vars.Floats.push_back(0.f);
        vars.Floats.push_back(145.f);
        vars.Floats.push_back(100.f);
        vars.Floats.push_back(-1.f);

        vars.Integers.push_back(0);
        vars.Integers.push_back(12000);
        vars.Integers.push_back(06);
        vars.Integers.push_back(7778);
        vars.Integers.push_back(41104539);

        move.Variables = vars;

        Buffer buff(1000);
        Buffer::Writer writer(&buff);
        sendMessage.Serialize(writer);

        Buffer::Reader reader(&buff);

        uint64_t trash;
        reader.ReadBits(trash, 8); // pop opcode

        recvMessage.DeserializeRaw(reader);

        REQUIRE(recvMessage.Tick == sendMessage.Tick);
        REQUIRE(recvMessage.Updates[1] == sendMessage.Updates[1]);
        REQUIRE(recvMessage.Updates[1].OwnershipEpoch == 0x12345678u);
    }

    GIVEN("RequestActionEvents")
    {
        ActionEvent firstAction;
        firstAction.Tick = 1712345678901;
        firstAction.ActionId = 42;
        firstAction.TargetId = 963741;
        firstAction.State1 = 6547;
        firstAction.EventName = "jumpStandingStart";

        ActionEvent secondAction = firstAction;
        secondAction.Tick += 120;
        secondAction.ActionId = 43;
        secondAction.EventName = "attackStart";
        secondAction.TargetEventName = "toast";

        RequestActionEvents sendMessage, recvMessage;
        sendMessage.Actions[1] = {firstAction, secondAction};
        sendMessage.Actions[7] = {secondAction};
        sendMessage.Epochs[1] = 4;
        sendMessage.Epochs[7] = 19;

        Buffer buff(1000);
        Buffer::Writer writer(&buff);
        sendMessage.Serialize(writer);

        Buffer::Reader reader(&buff);

        uint64_t trash;
        reader.ReadBits(trash, 8); // pop opcode

        recvMessage.DeserializeRaw(reader);

        REQUIRE(sendMessage == recvMessage);
    }

    GIVEN("NotifyActionEvents")
    {
        ActionEvent action;
        action.Tick = 1712345678901;
        action.ActionId = 42;
        action.EventName = "blockStart";

        NotifyActionEvents sendMessage;
        sendMessage.Actions[3] = {action, action};
        sendMessage.Epochs[3] = 42;

        Buffer buff(1000);
        Buffer::Writer writer(&buff);
        sendMessage.Serialize(writer);

        Buffer::Reader reader(&buff);

        const ServerMessageFactory factory;
        auto pMessage = factory.Extract(reader);

        REQUIRE(pMessage);
        REQUIRE(pMessage->GetOpcode() == sendMessage.GetOpcode());
        REQUIRE(*CastUnique<NotifyActionEvents>(std::move(pMessage)) == sendMessage);
    }

    GIVEN("RequestInventorySnapshot")
    {
        Inventory::Entry armor;
        armor.BaseId.BaseId = 0x12E46;
        armor.Count = 1;
        armor.ExtraWorn = true;

        Inventory::Entry gold;
        gold.BaseId.BaseId = 0xF;
        gold.Count = 250;

        RequestInventorySnapshot sendMessage;
        sendMessage.ServerId = 0x10042;
        sendMessage.OwnershipEpoch = 7;
        sendMessage.CurrentInventory.Entries = {armor, gold};
        sendMessage.CurrentInventory.CurrentMagicEquipment.RightHandSpell.BaseId = 0x12FCD;

        Buffer buff(1000);
        Buffer::Writer writer(&buff);
        sendMessage.Serialize(writer);

        Buffer::Reader reader(&buff);

        const ClientMessageFactory factory;
        auto pMessage = factory.Extract(reader);

        REQUIRE(pMessage);
        REQUIRE(pMessage->GetOpcode() == sendMessage.GetOpcode());
        REQUIRE(*CastUnique<RequestInventorySnapshot>(std::move(pMessage)) == sendMessage);
    }

    GIVEN("NotifyInventorySnapshot")
    {
        Inventory::Entry armor;
        armor.BaseId.BaseId = 0x12E46;
        armor.Count = 1;
        armor.ExtraWornLeft = true;

        NotifyInventorySnapshot sendMessage;
        sendMessage.ServerId = 0x10042;
        sendMessage.OwnershipEpoch = 7;
        sendMessage.CurrentInventory.Entries = {armor};
        sendMessage.CurrentInventory.CurrentMagicEquipment.Shout.BaseId = 0x13E07;

        Buffer buff(1000);
        Buffer::Writer writer(&buff);
        sendMessage.Serialize(writer);

        Buffer::Reader reader(&buff);

        const ServerMessageFactory factory;
        auto pMessage = factory.Extract(reader);

        REQUIRE(pMessage);
        REQUIRE(pMessage->GetOpcode() == sendMessage.GetOpcode());
        REQUIRE(*CastUnique<NotifyInventorySnapshot>(std::move(pMessage)) == sendMessage);
    }
}

TEST_CASE("StringCache", "[encoding.string_cache]")
{
    SECTION("Messages")
    {
        StringCacheUpdate update;
        update.Values.push_back("Hello");
        update.Values.push_back("Bye");

        Buffer buff(1000);
        Buffer::Writer writer(&buff);
        update.Serialize(writer);

        Buffer::Reader reader(&buff);

        uint64_t trash;
        reader.ReadBits(trash, 8); // pop opcode

        StringCacheUpdate recvUpdate;
        recvUpdate.DeserializeRaw(reader);

        REQUIRE(update == recvUpdate);
    }
}

TEST_CASE("Inventory deltas cannot create negative stacks or overflow positive stacks", "[encoding.stm.inventory]")
{
    Inventory inventory;
    Inventory::Entry item;
    item.BaseId = {0, 10};
    item.Count = -2;
    REQUIRE(inventory.AddOrRemoveEntry(item) == 0);
    REQUIRE(inventory.Entries.empty());
    item.Count = std::numeric_limits<int32_t>::max();
    REQUIRE(inventory.AddOrRemoveEntry(item) == item.Count);
    item.Count = 8;
    REQUIRE(inventory.AddOrRemoveEntry(item) == 8);
    REQUIRE(inventory.Entries.size() == 2);
    item.Count = std::numeric_limits<int32_t>::min();
    REQUIRE(inventory.AddOrRemoveEntry(item) == item.Count);
    REQUIRE(inventory.Entries.size() == 1);
    REQUIRE(inventory.Entries.front().Count == 7);
}

TEST_CASE("STM actor handoff protocol", "[encoding.stm.npc]")
{
    SECTION("handoff includes factions and optional native location")
    {
        NotifyOwnershipTransfer sent, received;
        sent.ServerId=41;
        sent.OwnerPlayerId=2;
        sent.OwnershipEpoch=9;
        Faction faction{};
        faction.Id.BaseId=0x5C84D;
        faction.Rank=1;
        sent.FactionsContent.NpcFactions.push_back(faction);
        auto& location=sent.FinalPosition.emplace();
        location.CellId.BaseId=0x1234;
        location.WorldSpaceId.BaseId=0x3c;
        location.Position.x=128.f;
        location.Position.y=256.f;
        location.Position.z=64.f;
        Buffer buff(4096);
        Buffer::Writer writer(&buff);
        sent.SerializeRaw(writer);
        Buffer::Reader reader(&buff);
        received.DeserializeRaw(reader);
        REQUIRE(sent==received);
    }
    SECTION("spawn retains worldspace")
    {
        CharacterSpawnRequest sent, received;
        sent.ServerId=51;
        sent.OwnershipEpoch=6;
        sent.CellId.BaseId=0x1234;
        sent.WorldSpaceId.BaseId=0x3c;
        Buffer buff(4096);
        Buffer::Writer writer(&buff);
        sent.SerializeRaw(writer);
        Buffer::Reader reader(&buff);
        received.DeserializeRaw(reader);
        REQUIRE(received.WorldSpaceId==sent.WorldSpaceId);
        REQUIRE(received.CellId==sent.CellId);
        REQUIRE(received.OwnershipEpoch==6);
    }
    SECTION("package only belongs to one generation")
    {
        NewPackageRequest sent, received;
        sent.ActorId=32;
        sent.OwnershipEpoch=17;
        sent.PackageId.BaseId=0x1234;
        Buffer buff(256);
        Buffer::Writer writer(&buff);
        sent.SerializeRaw(writer);
        Buffer::Reader reader(&buff);
        received.DeserializeRaw(reader);
        REQUIRE(sent==received);
    }
    SECTION("area departure is not a canonical actor removal")
    {
        NotifyRemoveCharacter sent, received;
        sent.ServerId=32;
        sent.OutOfRange=true;
        Buffer buff(256);
        Buffer::Writer writer(&buff);
        sent.SerializeRaw(writer);
        Buffer::Reader reader(&buff);
        received.DeserializeRaw(reader);
        REQUIRE(sent==received);
    }
}

TEST_CASE("STM health relay keeps ownership and native nonlethal outcome", "[encoding.stm.npc]")
{
    RequestHealthChangeBroadcast request, readRequest;
    request.Id=1;
    request.OwnershipEpoch=123;
    request.DeltaHealth=-17.5f;
    request.KeepAlive=true;
    Buffer rb(256);
    Buffer::Writer rw(&rb);
    request.SerializeRaw(rw);
    Buffer::Reader rr(&rb);
    readRequest.DeserializeRaw(rr);
    REQUIRE(request==readRequest);

    NotifyHealthChangeBroadcast notify, readNotify;
    notify.Id=request.Id;
    notify.OwnershipEpoch=request.OwnershipEpoch;
    notify.DeltaHealth=request.DeltaHealth;
    notify.KeepAlive=request.KeepAlive;
    Buffer nb(256);
    Buffer::Writer nw(&nb);
    notify.SerializeRaw(nw);
    Buffer::Reader nr(&nb);
    readNotify.DeserializeRaw(nr);
    REQUIRE(notify==readNotify);
}

TEST_CASE("STM native combat observation and in-place recovery", "[encoding.stm.npc]")
{
    SECTION("Movement carries native bleedout and combat without changing death")
    {
        Movement sent, received;
        sent.OwnershipEpoch=17;
        sent.CombatMode=2;
        sent.BleedingOut=true;
        sent.NativeBrawl=true;
        sent.NativeFollower=true;
        Buffer buff(4096);
        Buffer::Writer writer(&buff);
        sent.Serialize(writer);
        Buffer::Reader reader(&buff);
        received.Deserialize(reader);
        REQUIRE(sent==received);
    }
    SECTION("In-place recovery retains the penalty but is not a respawn")
    {
        PlayerRespawnRequest sent, received;
        sent.InPlace=true;
        Buffer buff(256);
        Buffer::Writer writer(&buff);
        sent.SerializeRaw(writer);
        Buffer::Reader reader(&buff);
        received.DeserializeRaw(reader);
        REQUIRE(sent==received);
    }
}

TEST_CASE("STM AssignCharacterRequest native leveled life generation", "[encoding.stm.npc]")
{
    AssignCharacterRequest sent{},received{};
    sent.ResetLeveledGeneration=19;
    sent.HasNativeInventory=true;
    sent.LeveledNpcPickId=GameId(2,0x1234);
    Buffer buff(16384);
    Buffer::Writer writer(&buff);
    sent.SerializeRaw(writer);
    Buffer::Reader reader(&buff);
    received.DeserializeRaw(reader);
    REQUIRE(received.ResetLeveledGeneration==19);
    REQUIRE(received.HasNativeInventory);
    REQUIRE(received.LeveledNpcPickId==sent.LeveledNpcPickId);
}

TEST_CASE("STM AssignCharacterResponse native leveled life generation", "[encoding.stm.npc]")
{
    AssignCharacterResponse sent{},received{};
    sent.LeveledGeneration=19;
    sent.LeveledNpcPickId=GameId(2,0x1234);
    Buffer buff(16384);
    Buffer::Writer writer(&buff);
    sent.SerializeRaw(writer);
    Buffer::Reader reader(&buff);
    received.DeserializeRaw(reader);
    REQUIRE(received.LeveledGeneration==19);
    REQUIRE(received.LeveledNpcPickId==sent.LeveledNpcPickId);
}

TEST_CASE("STM CharacterSpawnRequest native leveled life generation", "[encoding.stm.npc]")
{
    CharacterSpawnRequest sent{},received{};
    sent.LeveledGeneration=19;
    sent.LeveledNpcPickId=GameId(2,0x1234);
    Buffer buff(16384);
    Buffer::Writer writer(&buff);
    sent.SerializeRaw(writer);
    Buffer::Reader reader(&buff);
    received.DeserializeRaw(reader);
    REQUIRE(received.LeveledGeneration==19);
    REQUIRE(received.LeveledNpcPickId==sent.LeveledNpcPickId);
}

TEST_CASE("STM NotifyOwnershipTransfer native leveled life generation", "[encoding.stm.npc]")
{
    NotifyOwnershipTransfer sent{},received{};
    sent.LeveledGeneration=19;
    sent.LeveledNpcPickId=GameId(2,0x1234);
    Buffer buff(16384);
    Buffer::Writer writer(&buff);
    sent.SerializeRaw(writer);
    Buffer::Reader reader(&buff);
    received.DeserializeRaw(reader);
    REQUIRE(received.LeveledGeneration==19);
    REQUIRE(received.LeveledNpcPickId==sent.LeveledNpcPickId);
}

TEST_CASE("STM placed encounter reset is generation scoped", "[encoding.stm.npc]")
{
    REQUIRE(CanAcceptLeveledReset(7,7,true,false));
    const auto next=NextLeveledGeneration(7);
    REQUIRE(next==8);
    REQUIRE_FALSE(CanAcceptLeveledReset(next,7,true,false));
    REQUIRE_FALSE(CanAcceptLeveledReset(0,0,true,false));
    REQUIRE_FALSE(CanAcceptLeveledReset(7,7,false,false));
    REQUIRE_FALSE(CanAcceptLeveledReset(7,7,true,true));
    REQUIRE(NextLeveledGeneration(0xffffffffu)==1);
}

TEST_CASE("STM native follower claim reuses ownership epoch", "[encoding.stm.npc]")
{
    RequestOwnershipClaim sent{},received{};
    sent.ServerId=42;
    sent.ExpectedOwnershipEpoch=11;
    sent.NativeFollower=true;
    Buffer buff(256);
    Buffer::Writer writer(&buff);
    sent.SerializeRaw(writer);
    Buffer::Reader reader(&buff);
    received.DeserializeRaw(reader);
    REQUIRE(sent==received);
}

TEST_CASE("STM dialogue outcomes carry exact choice identity", "[encoding.stm.npc]")
{
    DialogueRequest request{},read{};
    request.ServerId=42;
    request.Interaction=DialogueRequest::Outcome;
    request.ChoiceId=17;
    request.QuestId=GameId(1,0x1234);
    request.TopicId=GameId(1,0x5678);
    request.Rank=1;
    Buffer buff(4096);
    Buffer::Writer writer(&buff);
    request.SerializeRaw(writer);
    Buffer::Reader reader(&buff);
    read.DeserializeRaw(reader);
    REQUIRE(read==request);
    NotifyDialogue sent{},received{};
    sent.ServerId=42;
    sent.Interaction=NotifyDialogue::Outcome;
    sent.ChoiceId=19;
    sent.QuestId=request.QuestId;
    sent.TopicId=request.TopicId;
    sent.Rank=1;
    Buffer nb(4096);
    Buffer::Writer nw(&nb);
    sent.SerializeRaw(nw);
    Buffer::Reader nr(&nb);
    received.DeserializeRaw(nr);
    REQUIRE(received==sent);
}

TEST_CASE("STM follower report and native hire reservation encoding","[encoding.stm.npc]")
{
    RequestFollowerState send{},recv{};
    send.Kind=RequestFollowerState::Reserve; send.Npc=GameId(1,0x1234); send.Token=19;
    Buffer buff(256); Buffer::Writer w(&buff); send.SerializeRaw(w); Buffer::Reader r(&buff); recv.DeserializeRaw(r);
    REQUIRE(recv.Kind==send.Kind); REQUIRE(recv.Npc==send.Npc); REQUIRE(recv.Token==send.Token);
    NotifyFollowerState notice{},read{};
    notice.Kind=NotifyFollowerState::Granted; notice.Npc=send.Npc; notice.Token=send.Token;
    Buffer nb(256); Buffer::Writer nw(&nb); notice.SerializeRaw(nw); Buffer::Reader nr(&nb); read.DeserializeRaw(nr);
    REQUIRE(read.Kind==notice.Kind); REQUIRE(read.Npc==notice.Npc); REQUIRE(read.Token==notice.Token);
}

TEST_CASE("STM quest updates preserve receiver-local run and canonical targets","[encoding.stm.quest]")
{
    RequestQuestUpdate request{},received{};
    request.Id=GameId(1,0x1234);
    request.Stage=30;
    request.Status=RequestQuestUpdate::StageUpdate;
    request.ClientQuestType=6;
    request.JournalQuest=true;
    request.Repeat=true;
    request.Instance=19;
    request.Targets="2:r:1234;4:l:5678;";
    Buffer buff(1024);
    Buffer::Writer w(&buff); request.SerializeRaw(w);
    Buffer::Reader r(&buff); received.DeserializeRaw(r);
    REQUIRE(received==request);
    NotifyQuestUpdate notice{},read{};
    notice.Id=request.Id; notice.Stage=request.Stage;
    notice.Status=NotifyQuestUpdate::StageUpdate;
    notice.ClientQuestType=request.ClientQuestType;
    notice.JournalQuest=true; notice.Repeat=true;
    notice.Instance=73; notice.Targets=request.Targets;
    Buffer nb(1024);
    Buffer::Writer nw(&nb); notice.SerializeRaw(nw);
    Buffer::Reader nr(&nb); read.DeserializeRaw(nr);
    REQUIRE(read==notice);
    REQUIRE(read.Instance!=request.Instance);
}

TEST_CASE("STM exact city purchase identifies a native house instead of stage ten","[encoding.stm.home]")
{
    REQUIRE(CityHouseBinding::Find(91560)->Key==604936);
    REQUIRE(CityHouseBinding::Bit(91560)!=CityHouseBinding::Bit(92678));
    REQUIRE(CityHouseBinding::Find(CityHouseBinding::Quest)==nullptr);
    RequestQuestUpdate request{},received{};
    request.Id=GameId(1,91560); request.Status=RequestQuestUpdate::HomePurchased;
    REQUIRE(request.Stage==0); REQUIRE(request.ClientQuestType==0);
    Buffer rb(256); Buffer::Writer rw(&rb); request.SerializeRaw(rw);
    Buffer::Reader rr(&rb); received.DeserializeRaw(rr); REQUIRE(received==request);
    NotifyQuestUpdate sent{},read{};
    sent.Id=request.Id; sent.Status=NotifyQuestUpdate::HomePurchased;
    REQUIRE(sent.Stage==0); REQUIRE(sent.ClientQuestType==0);
    Buffer nb(256); Buffer::Writer nw(&nb); sent.SerializeRaw(nw);
    Buffer::Reader nr(&nb); read.DeserializeRaw(nr); REQUIRE(read==sent);
    REQUIRE(read.Stage==0); REQUIRE(read.Id.BaseId==91560);
}

TEST_CASE("STM furniture uses exact INFO identity and separate native operation","[encoding.stm.home]")
{
    const auto* base=CityHouseBinding::FindDecoration(0xC6E12,false);
    const auto* dlc=CityHouseBinding::FindDecoration(0x3DA7,true);
    REQUIRE(base); REQUIRE(dlc);
    REQUIRE(base->Parent==91560); REQUIRE(base->Marker==814652);
    REQUIRE(CityHouseBinding::FindDecoration(0x3DA7,false)==nullptr);
    REQUIRE((CityHouseBinding::DecorationBit(base)&CityHouseBinding::Bit(base->Parent))==0);
    REQUIRE(CityHouseBinding::DecorationBit(base)!=CityHouseBinding::DecorationBit(dlc));
    RequestQuestUpdate request{},received{};
    request.Id=GameId(3,0x3DA7); request.Status=RequestQuestUpdate::HomeFurnished;
    Buffer rb(256); Buffer::Writer rw(&rb); request.SerializeRaw(rw);
    Buffer::Reader rr(&rb); received.DeserializeRaw(rr); REQUIRE(received==request);
    NotifyQuestUpdate sent{},read{};
    sent.Id=request.Id; sent.Status=NotifyQuestUpdate::HomeFurnished;
    Buffer nb(256); Buffer::Writer nw(&nb); sent.SerializeRaw(nw);
    Buffer::Reader nr(&nb); read.DeserializeRaw(nr); REQUIRE(read==sent);
}

TEST_CASE("STM paid Hearthfire stage has distinct plot identity","[encoding.stm.home]")
{
    const auto* plot=CityHouseBinding::FindPlot(0x10BEE);
    REQUIRE(plot);
    REQUIRE(CityHouseBinding::PlotPurchaseStage==100);
    REQUIRE(CityHouseBinding::PlotBit(plot)>UINT32_MAX);
    REQUIRE(CityHouseBinding::FindPlot(100)==nullptr);
    RequestQuestUpdate request{},received{};
    request.Id=GameId(3,0x10BEE); request.Status=RequestQuestUpdate::HomePlotPurchased;
    Buffer rb(256); Buffer::Writer rw(&rb); request.SerializeRaw(rw);
    Buffer::Reader rr(&rb); received.DeserializeRaw(rr); REQUIRE(received==request);
    NotifyQuestUpdate sent{},read{};
    sent.Id=request.Id; sent.Status=NotifyQuestUpdate::HomePlotPurchased;
    Buffer nb(256); Buffer::Writer nw(&nb); sent.SerializeRaw(nw);
    Buffer::Reader nr(&nb); read.DeserializeRaw(nr); REQUIRE(read==sent);
    REQUIRE(read.Stage==0);
}

TEST_CASE("STM replaceable rooms preserve native house and chosen room","[encoding.stm.home]")
{
    REQUIRE(CityHouseBinding::ValidRoom(91560,CityHouseBinding::ChildRoom));
    REQUIRE(CityHouseBinding::ValidRoom(93149,CityHouseBinding::AlternativeRoom));
    REQUIRE_FALSE(CityHouseBinding::ValidRoom(91560,3));
    REQUIRE_FALSE(CityHouseBinding::ValidRoom(92678,1));
    RequestQuestUpdate request{},received{};
    request.Id=GameId(1,93690); request.Status=RequestQuestUpdate::HomeRoomChanged;
    request.Stage=CityHouseBinding::AlternativeRoom;
    Buffer rb(256); Buffer::Writer rw(&rb); request.SerializeRaw(rw);
    Buffer::Reader rr(&rb); received.DeserializeRaw(rr); REQUIRE(received==request);
    NotifyQuestUpdate sent{},read{};
    sent.Id=request.Id; sent.Stage=request.Stage; sent.Status=NotifyQuestUpdate::HomeRoomChanged;
    Buffer nb(256); Buffer::Writer nw(&nb); sent.SerializeRaw(nw);
    Buffer::Reader nr(&nb); read.DeserializeRaw(nr); REQUIRE(read==sent);
}

TEST_CASE("STM steward order preserves native plot and RoomDoneFlags index","[encoding.stm.home]")
{
    REQUIRE(CityHouseBinding::ValidStewardOrder(0x305E,1));
    REQUIRE(CityHouseBinding::ValidStewardOrder(0xBE09,12));
    REQUIRE_FALSE(CityHouseBinding::ValidStewardOrder(0x305E,0));
    REQUIRE(CityHouseBinding::ValidStewardOrder(0x305E,13));
    REQUIRE_FALSE(CityHouseBinding::ValidStewardOrder(0x305E,14));
    REQUIRE_FALSE(CityHouseBinding::ValidStewardOrder(91560,1));
    RequestQuestUpdate request{},received{};
    request.Id=GameId(3,0x10BEE); request.Status=RequestQuestUpdate::HomeStewardOrdered; request.Stage=12;
    Buffer rb(256); Buffer::Writer rw(&rb); request.SerializeRaw(rw);
    Buffer::Reader rr(&rb); received.DeserializeRaw(rr); REQUIRE(received==request);
    NotifyQuestUpdate sent{},read{};
    sent.Id=request.Id; sent.Stage=request.Stage; sent.Status=NotifyQuestUpdate::HomeStewardOrdered;
    Buffer nb(256); Buffer::Writer nw(&nb); sent.SerializeRaw(nw);
    Buffer::Reader nr(&nb); read.DeserializeRaw(nr); REQUIRE(read==sent);
}

TEST_CASE("STM gradual furnishing carries exact native room token and index","[encoding.stm.home]")
{
    using namespace CityHouseBinding;
    REQUIRE(ValidStewardPart(0x305E,1,0));
    REQUIRE_FALSE(ValidStewardPart(0x305E,1,128));
    REQUIRE_FALSE(ValidStewardPart(0x305E,0,0));
    REQUIRE(ClassifyStewardPiece(true,true,0)==PieceState::Ready);
    REQUIRE(ClassifyStewardPiece(true,true,1)==PieceState::Ready);
    REQUIRE(ClassifyStewardPiece(false,true,1)==PieceState::Unknown);
    REQUIRE(ClassifyStewardPiece(true,false,0)==PieceState::Unknown);
    REQUIRE(ClassifyStewardPiece(true,false,1)==PieceState::Complete);
    REQUIRE(ClassifyStewardPiece(true,true,2)==PieceState::Unknown);
    RequestQuestUpdate request{},received{};
    request.Id=GameId(3,0x305E); request.Status=RequestQuestUpdate::HomeStewardPiece;
    request.Stage=2; request.HomePart=GameId(3,0x2345); request.HomeIndex=17;
    Buffer rb(256); Buffer::Writer rw(&rb); request.SerializeRaw(rw);
    Buffer::Reader rr(&rb); received.DeserializeRaw(rr); REQUIRE(received==request);
    NotifyQuestUpdate sent{},read{};
    sent.Id=request.Id; sent.Stage=request.Stage; sent.Status=NotifyQuestUpdate::HomeStewardPiece;
    sent.HomePart=request.HomePart; sent.HomeIndex=request.HomeIndex;
    Buffer nb(256); Buffer::Writer nw(&nb); sent.SerializeRaw(nw);
    Buffer::Reader nr(&nb); read.DeserializeRaw(nr); REQUIRE(read==sent);
}

TEST_CASE("STM steward room completion is distinct from an order or item","[encoding.stm.home]")
{
    RequestQuestUpdate request{},received{};
    request.Id=GameId(3,0x305E); request.Status=RequestQuestUpdate::HomeStewardCompleted;
    request.Stage=2;
    Buffer rb(256); Buffer::Writer rw(&rb); request.SerializeRaw(rw);
    Buffer::Reader rr(&rb); received.DeserializeRaw(rr); REQUIRE(received==request);
    NotifyQuestUpdate sent{},read{};
    sent.Id=request.Id; sent.Stage=request.Stage; sent.Status=NotifyQuestUpdate::HomeStewardCompleted;
    Buffer nb(256); Buffer::Writer nw(&nb); sent.SerializeRaw(nw);
    Buffer::Reader nr(&nb); read.DeserializeRaw(nr); REQUIRE(read==sent);
    REQUIRE_FALSE(read.HomePart);
    REQUIRE(read.HomeIndex==0);
}

TEST_CASE("STM trophy result retains exact base and recipe without dynamic reference","[encoding.stm.home]")
{
    using namespace CityHouseBinding;
    REQUIRE(PlotByInteriorCell(0x4849)==0x305E);
    REQUIRE(PlotByInteriorCell(0x15154)==0xBE09);
    REQUIRE(PlotByInteriorCell(0x16A55)==0x10BEE);
    REQUIRE(PlotByInteriorCell(0)==0);
    REQUIRE(ClassifyTrophy(false,false,false,true,0,0)==TrophyState::Deferred);
    REQUIRE(ClassifyTrophy(true,false,false,true,0,0)==TrophyState::Ready);
    REQUIRE(ClassifyTrophy(true,true,true,false,1,0)==TrophyState::Complete);
    REQUIRE(ClassifyTrophy(true,true,true,false,0,0)==TrophyState::Unknown);
    REQUIRE(ClassifyTrophy(true,false,false,true,1,0)==TrophyState::Unknown);
    REQUIRE(ClassifyTrophy(true,true,true,false,0,1)==TrophyState::Conflict);
    REQUIRE(ClassifyTrophy(true,true,true,false,2,0)==TrophyState::Conflict);
    RequestQuestUpdate request{},received{};
    request.Id=GameId(3,0x3456); request.HomePart=GameId(3,0x2345);
    request.Status=RequestQuestUpdate::HomeTrophyBuilt;
    Buffer rb(256); Buffer::Writer rw(&rb); request.SerializeRaw(rw);
    Buffer::Reader rr(&rb); received.DeserializeRaw(rr); REQUIRE(received==request);
    NotifyQuestUpdate sent{},read{};
    sent.Id=request.Id; sent.HomePart=request.HomePart; sent.Status=NotifyQuestUpdate::HomeTrophyBuilt;
    Buffer nb(256); Buffer::Writer nw(&nb); sent.SerializeRaw(nw);
    Buffer::Reader nr(&nb); read.DeserializeRaw(nr); REQUIRE(read==sent);
}

TEST_CASE("STM native resident purchases preserve exact plot and conditional state","[encoding.stm.home]")
{
    using namespace CityHouseBinding;
    REQUIRE(ValidResident(0x305E,1,1));
    REQUIRE_FALSE(ValidResident(0x305E,1,2));
    REQUIRE(ValidResident(0xBE09,4,2));
    REQUIRE_FALSE(ValidResident(0xBE09,4,0));
    REQUIRE(ValidResident(0xBE09,6,1));
    REQUIRE_FALSE(ValidResident(0xBE09,6,2));
    REQUIRE_FALSE(ValidResident(0xBE09,7,1));
    REQUIRE(ClassifyResident(1,2)==ResidentState::Ready);
    REQUIRE(ClassifyResident(2,2)==ResidentState::Complete);
    REQUIRE(ClassifyResident(0,2)==ResidentState::Conflict);
    REQUIRE(ClassifyResident(3,2)==ResidentState::Conflict);
    RequestQuestUpdate request{},received{};
    request.Id=GameId(3,0x305E); request.Status=RequestQuestUpdate::HomeResidentPurchased;
    request.Stage=4;request.HomeIndex=2;
    Buffer rb(256); Buffer::Writer rw(&rb); request.SerializeRaw(rw);
    Buffer::Reader rr(&rb); received.DeserializeRaw(rr); REQUIRE(received==request);
    NotifyQuestUpdate sent{},read{};
    sent.Id=request.Id; sent.Stage=request.Stage; sent.HomeIndex=request.HomeIndex;
    sent.Status=NotifyQuestUpdate::HomeResidentPurchased;
    Buffer nb(256); Buffer::Writer nw(&nb); sent.SerializeRaw(nw);
    Buffer::Reader nr(&nb); read.DeserializeRaw(nr); REQUIRE(read==sent);
}

TEST_CASE("STM live bard dismissal is an exact actor-bound zero, never a saved revocation","[encoding.stm.home]")
{
    using namespace CityHouseBinding;
    const auto plot=Plots[0].Quest;
    REQUIRE(ValidLiveResident(plot,BardResident,0,true));
    REQUIRE_FALSE(ValidLiveResident(plot,BardResident,0,false));
    REQUIRE_FALSE(ValidLiveResident(plot,4,0,true));
    REQUIRE_FALSE(ValidLiveResident(plot,BardResident,1,true));
    REQUIRE_FALSE(ValidSavedResident(plot,BardResident,0));
    REQUIRE(ClassifyLiveResident(BardResident,1,0,true)==ResidentState::Ready);
    REQUIRE(ClassifyLiveResident(BardResident,0,0,true)==ResidentState::Complete);
    REQUIRE(ClassifyLiveResident(BardResident,1,0,false)==ResidentState::Unknown);
    RequestQuestUpdate request{},received{};
    request.Id=GameId(3,plot);request.Status=RequestQuestUpdate::HomeResidentPurchased;
    request.Stage=BardResident;request.HomePart=GameId(3,0x1234);
    Buffer rb(256);Buffer::Writer rw(&rb);request.SerializeRaw(rw);
    Buffer::Reader rr(&rb);received.DeserializeRaw(rr);REQUIRE(received==request);
    NotifyQuestUpdate sent{},read{};
    sent.Id=request.Id;sent.Stage=request.Stage;sent.HomePart=request.HomePart;
    sent.Status=NotifyQuestUpdate::HomeResidentPurchased;
    Buffer nb(256);Buffer::Writer nw(&nb);sent.SerializeRaw(nw);
    Buffer::Reader nr(&nb);read.DeserializeRaw(nr);REQUIRE(read==sent);
}
TEST_CASE("STM steward assignment preserves native alias identity","[encoding.stm.home]")
{
    using namespace CityHouseBinding;
    REQUIRE(ValidStewardChange(0x305E,StewardHire));
    REQUIRE(ValidStewardChange(0xBE09,StewardDismiss));
    REQUIRE_FALSE(ValidStewardChange(0,StewardHire));
    REQUIRE_FALSE(ValidStewardChange(0x305E,0));
    REQUIRE(ClassifySteward(0,false,12,StewardHire)==ResidentState::Ready);
    REQUIRE(ClassifySteward(12,true,12,StewardHire)==ResidentState::Complete);
    REQUIRE(ClassifySteward(13,true,12,StewardHire)==ResidentState::Conflict);
    REQUIRE(ClassifySteward(12,false,12,StewardHire)==ResidentState::Unknown);
    REQUIRE(ClassifySteward(12,true,12,StewardDismiss)==ResidentState::Ready);
    REQUIRE(ClassifySteward(13,true,12,StewardDismiss)==ResidentState::Conflict);
    REQUIRE(ClassifySteward(0,false,12,StewardDismiss)==ResidentState::Complete);
    RequestQuestUpdate request{},received{};
    request.Id=GameId(3,0x305E); request.Status=RequestQuestUpdate::HomeStewardChanged;
    request.Stage=StewardDismiss; request.HomePart=GameId(0,0x2345);
    Buffer rb(256); Buffer::Writer rw(&rb); request.SerializeRaw(rw);
    Buffer::Reader rr(&rb); received.DeserializeRaw(rr); REQUIRE(received==request);
    NotifyQuestUpdate sent{},read{};
    sent.Id=request.Id; sent.Stage=request.Stage; sent.HomePart=request.HomePart;
    sent.Status=NotifyQuestUpdate::HomeStewardChanged;
    Buffer nb(256); Buffer::Writer nw(&nb); sent.SerializeRaw(nw);
    Buffer::Reader nr(&nb); read.DeserializeRaw(nr); REQUIRE(read==sent);
}

TEST_CASE("STM native exterior and interior builds preserve exact native recipe state","[encoding.stm.home]")
{
    using namespace CityHouseBinding;
    REQUIRE(ValidBuildPiece(0x305E,0,8));
    REQUIRE(ValidBuildPiece(0xBE09,13,127));
    REQUIRE(ValidBuildPiece(0x305E,StructureSlot,223));
    REQUIRE_FALSE(ValidBuildPiece(0x305E,StructureSlot,1024));
    REQUIRE(ValidBuildPiece(0x305E,RemodelSlot,24));
    REQUIRE(ValidBuildPiece(0x305E,LayoutSlot,24));
    REQUIRE_FALSE(ValidBuildPiece(0x305E,LayoutSlot,1024));
    REQUIRE(ValidBuildPiece(0x305E,BenchSlot,24));
    REQUIRE_FALSE(ValidBuildPiece(0x305E,18,0));
    REQUIRE(ReversibleBuild(BenchSlot));
    REQUIRE(ClassifyBench(false,0,1)==BuildState::Ready);
    REQUIRE(ClassifyBench(true,0,1)==BuildState::NeedsToken);
    REQUIRE(ClassifyBench(true,1,1)==BuildState::NeedsToken);
    REQUIRE(ClassifyBench(true,1,0)==BuildState::Complete);
    REQUIRE(ClassifyBench(false,0,0)==BuildState::Conflict);
    REQUIRE(ClassifyBench(true,0,-1)==BuildState::Unknown);
    REQUIRE(UsesBuildMaster(LayoutSlot));
    REQUIRE(ClassifyLayout(true,1)==BuildState::Complete);
    REQUIRE(ClassifyLayout(true,0)==BuildState::Ready);
    REQUIRE(ClassifyLayout(false,1)==BuildState::Ready);
    REQUIRE(ClassifyLayout(false,2)==BuildState::Conflict);
    REQUIRE(ClassifyRemodel(false,false,true,0)==BuildState::Ready);
    REQUIRE(ClassifyRemodel(true,false,true,0)==BuildState::Unknown);
    REQUIRE(ClassifyRemodel(true,true,false,0)==BuildState::NeedsToken);
    REQUIRE(ClassifyRemodel(true,true,false,1)==BuildState::Complete);
    REQUIRE(ClassifyRemodel(false,false,true,1)==BuildState::Conflict);
    REQUIRE(NativeEstateStage(100));REQUIRE(StructureStage(120));REQUIRE(StructureStage(130));
    REQUIRE(StructureStage(1120));REQUIRE_FALSE(NativeEstateStage(110));
    REQUIRE_FALSE(StructureStage(1011));REQUIRE_FALSE(StructureStage(1130));
    REQUIRE(ClassifyStructure(true,true,false,true,0)==BuildState::NeedsToken);
    REQUIRE(ClassifyStructure(false,true,true,true,1)==BuildState::Complete);
    REQUIRE(ClassifyStructure(false,true,true,true,0)==BuildState::Conflict);
    REQUIRE(ClassifyStructure(false,false,true,false,0)==BuildState::Ready);
    REQUIRE(ClassifyStructure(true,false,false,false,0)==BuildState::Conflict);
    REQUIRE_FALSE(ValidBuildPiece(0x305E,0,128));
    REQUIRE(ClassifyBuildPiece(true,0)==BuildState::Ready);
    REQUIRE(ClassifyBuildPiece(false,0)==BuildState::NeedsToken);
    REQUIRE(ClassifyBuildPiece(false,1)==BuildState::Complete);
    REQUIRE(ClassifyBuildPiece(true,1)==BuildState::Conflict);
    REQUIRE(ClassifyBuildPiece(false,2)==BuildState::Conflict);
    REQUIRE(ClassifyBuildPiece(false,-1)==BuildState::Unknown);
    RequestQuestUpdate request{},received{};
    request.Id=GameId(3,0x305E);request.Status=RequestQuestUpdate::HomeConstructionPiece;
    request.Stage=13;request.HomeIndex=17;request.HomePart=GameId(3,0x2345);
    Buffer rb(256);Buffer::Writer rw(&rb);request.SerializeRaw(rw);
    Buffer::Reader rr(&rb);received.DeserializeRaw(rr);REQUIRE(received==request);
    NotifyQuestUpdate notice{},read{};
    notice.Id=request.Id;notice.Status=NotifyQuestUpdate::HomeConstructionPiece;
    notice.Stage=request.Stage;notice.HomeIndex=request.HomeIndex;notice.HomePart=request.HomePart;
    Buffer nb(256);Buffer::Writer nw(&nb);notice.SerializeRaw(nw);
    Buffer::Reader nr(&nb);read.DeserializeRaw(nr);REQUIRE(read==notice);
}

TEST_CASE("STM native structural room transitions require the exact room flags","[encoding.stm.home]")
{
    using namespace CityHouseBinding;
    REQUIRE(StructureRoomFlagIndex(1)==0);
    REQUIRE(StructureRoomFlagIndex(2)==2);
    REQUIRE(StructureRoomFlagIndex(12)==12);
    REQUIRE_FALSE(RoomStarted(0.f));
    REQUIRE(RoomStarted(1.f));
    REQUIRE_FALSE(RoomStarted(2.f));
    REQUIRE_FALSE(RoomFinished(0.f));
    REQUIRE(RoomFinished(1.f));
    REQUIRE(RoomFinished(2.f)); // later steward order
    REQUIRE(RoomFinished(3.f)); // later furnishing completion
    REQUIRE_FALSE(RoomFinished(4.f));
    // Geometry can precede the exact room flag. Wait for the original
    // result, not a second craft or an early hidden-token grant.
    REQUIRE(ClassifyStructure(true,false,false,false,0,true)==BuildState::Unknown);
    REQUIRE(ClassifyStructure(true,false,false,true,1,true)==BuildState::Unknown);
    REQUIRE(ClassifyStructure(false,false,true,true,0,true)==BuildState::Unknown);
    REQUIRE(ClassifyStructure(false,false,true,false,0,true)==BuildState::Ready);
    REQUIRE(ClassifyStructure(true,true,false,true,0,true)==BuildState::NeedsToken);
    REQUIRE(ClassifyStructure(false,true,true,true,0,true)==BuildState::Conflict);
    REQUIRE(ClassifyStructure(false,true,true,true,1,true)==BuildState::Complete);
    REQUIRE(ClassifyStructure(true,false,false,true,2,true)==BuildState::Conflict);
}
TEST_CASE("STM native lumber pool complements saved balances and applies actual changes","[encoding.stm.home]")
{
    using namespace LumberSync;
    Pool p;p.SetMembers(2,1);
    REQUIRE(p.Observe(1,7,30));REQUIRE_FALSE(p.Ready());
    REQUIRE(p.Observe(2,8,50));REQUIRE(p.Ready());REQUIRE(p.BothKnown());REQUIRE(p.Balance==50);
    REQUIRE(p.Change(1,7,1,Spend,12));REQUIRE(p.Balance==38);
    REQUIRE(p.Change(1,7,1,Spend,12));REQUIRE(p.Balance==38);
    REQUIRE_FALSE(p.Change(1,7,3,Add,1));REQUIRE_FALSE(p.Change(2,7,1,Add,20));
    REQUIRE(p.Change(2,8,1,Add,20));REQUIRE(p.Balance==58);
    REQUIRE(p.Observe(1,9,99));REQUIRE(p.Balance==58);
    REQUIRE_FALSE(p.Change(1,7,2,Add,20));
    REQUIRE(p.Change(1,9,1,Spend,100));REQUIRE(p.Balance==0);
    REQUIRE(Target(30,5,-12)==23);REQUIRE(Target(4,0,-12)==0);
    p.SetMembers(1,3);REQUIRE_FALSE(p.Balance);
    REQUIRE(p.Observe(1,10,std::nullopt));REQUIRE(p.Observe(3,11,0));
    REQUIRE(p.Ready());REQUIRE(p.Balance==0);REQUIRE_FALSE(p.BothKnown());
    REQUIRE(p.Change(3,11,1,Add,20));
    REQUIRE(p.Observe(1,10,40));REQUIRE(p.Balance==40);REQUIRE(p.BothKnown());
}
TEST_CASE("STM native lumber observation and balance wire","[encoding.stm.home]")
{
    RequestQuestUpdate report{},received{};
    report.Id=GameId(3,LumberSync::Logs);report.Status=RequestQuestUpdate::HomeLumberReport;
    report.Stage=LumberSync::Known;report.HomeTicket=9;report.HomeBalance=70000;
    Buffer rb(256);Buffer::Writer rw(&rb);report.SerializeRaw(rw);
    Buffer::Reader rr(&rb);received.DeserializeRaw(rr);REQUIRE(received==report);
    RequestQuestUpdate change{},readChange{};
    change.Id=report.Id;change.Status=RequestQuestUpdate::HomeLumberDelta;
    change.Stage=LumberSync::Spend;change.HomeTicket=9;change.HomeSequence=4;change.HomeBalance=25;
    Buffer cb(256);Buffer::Writer cw(&cb);change.SerializeRaw(cw);
    Buffer::Reader cr(&cb);readChange.DeserializeRaw(cr);REQUIRE(readChange==change);
    NotifyQuestUpdate notice{},read{};
    notice.Id=report.Id;notice.Status=NotifyQuestUpdate::HomeLumberBalance;
    notice.Stage=2;notice.HomeTicket=9;notice.HomeSequence=4;notice.HomeBalance=69975;
    Buffer nb(256);Buffer::Writer nw(&nb);notice.SerializeRaw(nw);
    Buffer::Reader nr(&nb);read.DeserializeRaw(nr);REQUIRE(read==notice);
}

TEST_CASE("STM unique reward uses a live stage ticket and exact canonical item","[encoding.stm.quest]")
{
    RequestQuestUpdate request{},received{};
    request.Id=GameId(1,0x1234); request.Stage=100;
    request.Status=RequestQuestUpdate::RewardChoose;
    request.RewardToken=19; request.RewardItem=GameId(2,0x4321); request.RewardPlayer=7;
    Buffer rb(1024); Buffer::Writer rw(&rb); request.SerializeRaw(rw);
    Buffer::Reader rr(&rb); received.DeserializeRaw(rr); REQUIRE(received==request);
    NotifyQuestUpdate sent{},read{};
    sent.Id=request.Id; sent.Stage=request.Stage; sent.Status=NotifyQuestUpdate::RewardRemove;
    sent.RewardToken=request.RewardToken; sent.RewardItem=request.RewardItem; sent.RewardPlayer=7;
    Buffer nb(1024); Buffer::Writer nw(&nb); sent.SerializeRaw(nw);
    Buffer::Reader nr(&nb); read.DeserializeRaw(nr); REQUIRE(read==sent);
}

TEST_CASE("STM placed quest original activation carries exact native alias evidence","[encoding.stm.quest]")
{
    ActivateRequest request{},received{};
    request.Id=GameId(1,0x100); request.CellId=GameId(1,0x200);
    request.ActivatorId=42; request.QuestId=GameId(1,0x300);
    request.QuestItem=GameId(2,0x400); request.QuestAlias=0;
    request.QuestStage=20; request.PickupCount=1;
    Buffer rb(1024); Buffer::Writer rw(&rb); request.SerializeRaw(rw);
    Buffer::Reader rr(&rb); received.DeserializeRaw(rr); REQUIRE(received==request);
    NotifyActivate sent{},read{};
    sent.Id=request.Id; sent.ActivatorId=request.ActivatorId; sent.QuestId=request.QuestId;
    sent.QuestItem=request.QuestItem; sent.QuestAlias=request.QuestAlias;
    sent.QuestStage=request.QuestStage; sent.PickupCount=request.PickupCount;
    Buffer nb(1024); Buffer::Writer nw(&nb); sent.SerializeRaw(nw);
    Buffer::Reader nr(&nb); read.DeserializeRaw(nr); REQUIRE(read==sent);
}
TEST_CASE("STM ordinary activation remains free of quest pickup evidence","[encoding.stm.quest]")
{
    ActivateRequest request{},received{};
    request.Id=GameId(1,0x100); request.CellId=GameId(1,0x200); request.ActivatorId=42;
    received.QuestId=GameId(1,0x300); received.QuestItem=GameId(2,0x400);
    received.QuestAlias=5; received.QuestStage=20; received.PickupCount=1;
    Buffer rb(1024); Buffer::Writer rw(&rb); request.SerializeRaw(rw);
    Buffer::Reader rr(&rb); received.DeserializeRaw(rr); REQUIRE(received==request);
}

TEST_CASE("STM local physical stage flag survives the quest relay encoding","[encoding.stm.quest]")
{
    RequestQuestUpdate req{},read{};
    req.Id=GameId(1,0x1234); req.Stage=30; req.Status=RequestQuestUpdate::StageUpdate;
    req.LocalStage=true; req.JournalQuest=true;
    Buffer rb(1024); Buffer::Writer rw(&rb); req.SerializeRaw(rw);
    Buffer::Reader rr(&rb); read.DeserializeRaw(rr); REQUIRE(read==req);
    NotifyQuestUpdate notice{},received{};
    notice.Id=req.Id; notice.Stage=req.Stage; notice.Status=NotifyQuestUpdate::StageUpdate;
    notice.LocalStage=true; notice.JournalQuest=true;
    Buffer nb(1024); Buffer::Writer nw(&nb); notice.SerializeRaw(nw);
    Buffer::Reader nr(&nb); received.DeserializeRaw(nr); REQUIRE(received==notice);
}

TEST_CASE("STM HUD dialogue reply is text only, attributed to the actual peer","[encoding.stm.dialogue]")
{
    DialogueRequest request{},received{};
    request.ChoiceId=19;request.Interaction=DialogueRequest::Session;
    request.ScenePhase=DialogueRequest::SessionChoice;request.SoundFilename="Hello";
    Buffer rb(1024);Buffer::Writer rw(&rb);request.SerializeRaw(rw);
    Buffer::Reader rr(&rb);received.DeserializeRaw(rr);REQUIRE(received==request);
    REQUIRE_FALSE(received.QuestId); REQUIRE_FALSE(received.TopicId); REQUIRE(received.ServerId==0);
    NotifyDialogue notice{},read{};
    notice.ChoiceId=request.ChoiceId;notice.Interaction=NotifyDialogue::Session;
    notice.ScenePhase=NotifyDialogue::SessionChoice;notice.SoundFilename=request.SoundFilename;notice.SpeakerPlayerId=7;
    Buffer nb(1024);Buffer::Writer nw(&nb);notice.SerializeRaw(nw);
    Buffer::Reader nr(&nb);read.DeserializeRaw(nr);REQUIRE(read==notice);
}

TEST_CASE("STM peer locator uses the viewport edge only outside the visible head anchor","[stm.hud]")
{
    using namespace PeerHudLayout;
    const auto center=Place(1920,1080,1,{900,400},true);
    REQUIRE_FALSE(center.Edge);REQUIRE(center.Center.X==900);
    const auto right=Place(1920,1080,1,{2400,540},true);
    REQUIRE(right.Edge); REQUIRE(right.Direction.X>0.f); REQUIRE(right.Center.X<1920);
    const auto behind=Place(1920,1080,1,{960,540},false);
    REQUIRE(behind.Edge); REQUIRE(std::isfinite(behind.Center.Y));
    REQUIRE(ReplyAlpha(0.f)==1.f);REQUIRE(ReplyAlpha(4.f)==1.f);
    REQUIRE(ReplyAlpha(4.75f)==.5f);REQUIRE(ReplyAlpha(5.5f)==0.f);
}

TEST_CASE("STM party locator snapshot is distinct from a normal cell change","[encoding.stm.hud]")
{
    NotifyPlayerCellChanged message{},received{};
    message.PlayerId=7;message.CellId=GameId(1,0x1234);message.WorldSpaceId=GameId(1,0x4567);
    message.HasPosition=true;message.Position=glm::vec3(1234,-4567,120);
    Buffer b(1024);Buffer::Writer w(&b);message.SerializeRaw(w);
    Buffer::Reader r(&b);received.DeserializeRaw(r);REQUIRE(received==message);
    message.HasPosition=false;
    Buffer b2(1024);Buffer::Writer w2(&b2);message.SerializeRaw(w2);
    Buffer::Reader r2(&b2);received.DeserializeRaw(r2);REQUIRE(received==message);
    REQUIRE_FALSE(received.HasPosition);
}

TEST_CASE("STM physical drop token and placement roundtrip independently of base id","[encoding.stm.drop]")
{
    RequestInventoryChanges sent{},received{};
    sent.ServerId=12;sent.OwnershipEpoch=3;sent.Drop=true;
    sent.Item.BaseId=GameId(1,0x1234);sent.Item.Count=-2;sent.Item.ExtraHealth=1.5f;
    sent.Item.ExtraCharge=13.f;
    sent.Ground.Token=(uint64_t{7}<<32)|19;
    sent.Ground.Cell=GameId(1,0x2345);sent.Ground.Position=glm::vec3(100,-240,30);
    sent.Ground.X=.1f;sent.Ground.Y=.5f;sent.Ground.Z=2.f;sent.Ground.Remaining=2;
    REQUIRE(sent.Ground.ValidPlacement());
    Buffer b(1024);Buffer::Writer w(&b);sent.SerializeRaw(w);
    Buffer::Reader r(&b);received.DeserializeRaw(r);REQUIRE(received==sent);
    NotifyInventoryChanges status{},read{};
    status.Ground=sent.Ground;status.Ground.Remaining=0;status.Ground.PreviousRemaining=2;
    Buffer b2(1024);Buffer::Writer w2(&b2);status.SerializeRaw(w2);
    Buffer::Reader r2(&b2);read.DeserializeRaw(r2);REQUIRE(read==status);
    REQUIRE(read.ServerId==0);REQUIRE(read.Item.Count==0);
}

TEST_CASE("STM drop motion carries a current pose without an inventory mutation","[encoding.stm.drop]")
{
    RequestInventoryChanges sent{},read{};
    sent.ServerId=12;sent.OwnershipEpoch=3;
    sent.Item.BaseId=GameId(1,0x1234);
    sent.Ground.Token=17;sent.Ground.Cell=GameId(1,0x2345);
    sent.Ground.Position=glm::vec3(100,200,30);
    sent.Ground.Remaining=2;sent.Ground.Motion=LiveDropWire::Released;
    Buffer b(1024);Buffer::Writer w(&b);sent.SerializeRaw(w);
    Buffer::Reader r(&b);read.DeserializeRaw(r);
    REQUIRE(read==sent);REQUIRE(read.Item.Count==0);REQUIRE_FALSE(read.Drop);
    REQUIRE(read.Ground.Motion==LiveDropWire::Released);
}

TEST_CASE("STM explicit zero charge survives the native inventory wire","[encoding.stm.drop]")
{
    Inventory::Entry absent{}, exhausted{};
    absent.BaseId=exhausted.BaseId=GameId(1,0x1234);
    absent.Count=exhausted.Count=1;
    exhausted.ExtraChargePresent=true;
    REQUIRE_FALSE(absent.HasChargeData());
    REQUIRE(exhausted.ContainsExtraData());
    REQUIRE_FALSE(absent.CanBeMerged(exhausted));
    Buffer b(1024);Buffer::Writer w(&b);exhausted.Serialize(w);
    Inventory::Entry received{};Buffer::Reader r(&b);received.Deserialize(r);
    REQUIRE(received==exhausted);REQUIRE(received.ExtraChargePresent);
    REQUIRE(received.ExtraCharge==0.f);
}

TEST_CASE("STM custom enchantment matching uses resolved effects not temporary FormIDs","[encoding.stm.drop]")
{
    Inventory::Entry a{}, b{};
    a.BaseId=b.BaseId=GameId(1,0x1234);a.Count=b.Count=1;
    a.ExtraEnchantId=GameId(0xffffffffu,0x100);b.ExtraEnchantId=GameId(0xffffffffu,0x200);
    Inventory::EffectItem effect{};effect.EffectId=GameId(1,0x1235);effect.Magnitude=10.f;
    effect.Area=4;effect.Duration=6;effect.RawCost=2.f;
    a.EnchantData.Effects.push_back(effect);b.EnchantData.Effects.push_back(effect);
    a.EnchantData.IsWeapon=b.EnchantData.IsWeapon=true;
    REQUIRE(a.CanBeMerged(b));
    b.EnchantData.Effects.front().Magnitude=11.f;
    REQUIRE_FALSE(a.CanBeMerged(b));
    b.EnchantData.Effects.front()=effect;b.EnchantData.IsWeapon=false;
    REQUIRE_FALSE(a.CanBeMerged(b));
    b.EnchantData.IsWeapon=true;b.EnchantData.Effects.clear();
    REQUIRE_FALSE(a.CanBeMerged(b));
    REQUIRE_FALSE(b.CanBeMerged(b));
}

TEST_CASE("STM container snapshot distinguishes unknown and known empty in a native cycle","[encoding.stm.world]")
{
    AssignObjectsResponse sent{},read{};
    ObjectData known{},unknown{};
    known.Id=GameId(1,0x100);known.CellId=GameId(1,0x200);
    known.HasInventory=true;known.InventoryGeneration=4;known.InventoryOnly=true;
    unknown.Id=GameId(1,0x101);unknown.CellId=known.CellId;
    sent.Objects.push_back(known);sent.Objects.push_back(unknown);
    Buffer b(1024);Buffer::Writer w(&b);sent.SerializeRaw(w);
    Buffer::Reader r(&b);read.DeserializeRaw(r);
    REQUIRE(read==sent);REQUIRE(read.Objects[0].HasInventory);
    REQUIRE(read.Objects[0].CurrentInventory.Entries.empty());
    REQUIRE_FALSE(read.Objects[1].HasInventory);
    AssignObjectsRequest reset{},decoded{};
    known.InventoryOnly=false;known.NativeReset=true;reset.Objects.push_back(known);
    Buffer b2(1024);Buffer::Writer w2(&b2);reset.SerializeRaw(w2);
    Buffer::Reader r2(&b2);decoded.DeserializeRaw(r2);
    REQUIRE(decoded==reset);REQUIRE(decoded.Objects[0].NativeReset);
    REQUIRE(decoded.Objects[0].InventoryGeneration==4);
}

TEST_CASE("STM retained corpse inventory is not a new local assignment echo","[encoding.stm.world]")
{
    AssignCharacterResponse sent{},read{};
    sent.Owner=true;sent.IsDead=true;sent.RestoredCorpseInventory=true;
    sent.LeveledGeneration=8;
    Buffer b(16384);Buffer::Writer w(&b);sent.SerializeRaw(w);
    Buffer::Reader r(&b);read.DeserializeRaw(r);
    REQUIRE(read==sent);
    REQUIRE(read.RestoredCorpseInventory);
    REQUIRE(read.CurrentInventory.Entries.empty());
    REQUIRE(CanRestoreCorpseInventory(true,true,true,0));
    REQUIRE_FALSE(CanRestoreCorpseInventory(false,true,true,0));
    REQUIRE_FALSE(CanRestoreCorpseInventory(true,false,true,0));
    REQUIRE_FALSE(CanRestoreCorpseInventory(true,true,false,0));
    REQUIRE_FALSE(CanRestoreCorpseInventory(true,true,true,8));
}

TEST_CASE("STM native owner inventory snapshot carries initialization evidence","[encoding.stm.world]")
{
    RequestInventorySnapshot sent{},read{};
    sent.ServerId=12;sent.OwnershipEpoch=3;sent.HasNativeInventory=true;
    Buffer b(1024);Buffer::Writer w(&b);sent.SerializeRaw(w);
    Buffer::Reader r(&b);read.DeserializeRaw(r);
    REQUIRE(read==sent);
    REQUIRE(read.HasNativeInventory);
}

TEST_CASE("STM placed container delta addresses native reference independently of ECS id","[encoding.stm.world]")
{
    RequestInventoryChanges sent{},received{};
    sent.ContainerId=GameId(1,0x1234);
    sent.Item.BaseId=GameId(1,0x2345);sent.Item.Count=-2;
    Buffer b(1024);Buffer::Writer w(&b);sent.SerializeRaw(w);
    Buffer::Reader r(&b);received.DeserializeRaw(r);
    REQUIRE(received==sent);
    REQUIRE(received.ContainerId==sent.ContainerId);
    REQUIRE(received.ServerId==0);
}
TEST_CASE("STM shared container remainder cannot become negative or consume different properties","[stm.world]")
{
    Inventory inventory{};
    Inventory::Entry item{};item.BaseId=GameId(1,0x1234);item.Count=-3;
    REQUIRE(ApplySharedContainerDelta(inventory,item)==0);
    REQUIRE(inventory.Entries.empty());
    item.Count=2;REQUIRE(ApplySharedContainerDelta(inventory,item)==2);
    auto tempered=item;tempered.ExtraHealth=1.5f;
    REQUIRE(ApplySharedContainerDelta(inventory,tempered)==2);
    item.Count=-3;REQUIRE(ApplySharedContainerDelta(inventory,item)==-2);
    REQUIRE(inventory.Entries.size()==1);
    REQUIRE(inventory.Entries.front()==tempered);
    REQUIRE(ApplySharedContainerDelta(inventory,item)==0);
    tempered.Count=-2;REQUIRE(ApplySharedContainerDelta(inventory,tempered)==-2);
    REQUIRE(inventory.Entries.empty());
}

TEST_CASE("STM assignment distinguishes known unlocked from unavailable lock state","[encoding.stm.world]")
{
    AssignObjectsResponse sent{},received{};
    ObjectData known{},unknown{};
    known.Id=GameId(1,0x1234);
    known.HasLockState=true; // unlocked at level zero is valid
    unknown.Id=GameId(1,0x1235);
    sent.Objects.push_back(known);
    sent.Objects.push_back(unknown);
    Buffer b(1024);Buffer::Writer w(&b);sent.SerializeRaw(w);
    Buffer::Reader r(&b);received.DeserializeRaw(r);
    REQUIRE(received==sent);
    REQUIRE(received.Objects[0].HasLockState);
    REQUIRE_FALSE(received.Objects[0].CurrentLockData.IsLocked);
    REQUIRE_FALSE(received.Objects[1].HasLockState);
}

TEST_CASE("STM ordinary workbench reservation is distinct from an activation","[encoding.stm.world]")
{
    ActivateRequest request{},received{};
    request.Id=GameId(1,0x1234);request.CellId=GameId(1,0x5678);
    request.WorkbenchOp=ActivateRequest::ReserveWorkbench;request.WorkbenchNonce=7;
    Buffer b(1024);Buffer::Writer w(&b);request.SerializeRaw(w);
    Buffer::Reader r(&b);received.DeserializeRaw(r);
    REQUIRE(received==request);
    REQUIRE(received.WorkbenchOp==ActivateRequest::ReserveWorkbench);
    NotifyActivate reply{},read{};
    reply.Id=request.Id;reply.WorkbenchOp=NotifyActivate::WorkbenchBusy;reply.WorkbenchNonce=7;
    Buffer b2(1024);Buffer::Writer w2(&b2);reply.SerializeRaw(w2);
    Buffer::Reader r2(&b2);read.DeserializeRaw(r2);
    REQUIRE(read==reply);
    REQUIRE(read.WorkbenchNonce==7);
}

TEST_CASE("STM Hearthfire reservation conflicts across the group but not ordinary crafting","[encoding.stm.home]")
{
    REQUIRE(ActivateRequest::WorkbenchConflict(true,false,false,false));
    REQUIRE(ActivateRequest::WorkbenchConflict(false,true,true,true));
    REQUIRE_FALSE(ActivateRequest::WorkbenchConflict(false,true,true,false));
    REQUIRE_FALSE(ActivateRequest::WorkbenchConflict(false,true,false,true));
    REQUIRE_FALSE(ActivateRequest::WorkbenchConflict(false,false,true,true));
    REQUIRE_FALSE(ActivateRequest::WorkbenchConflict(false,false,false,true));
    ActivateRequest request{},received{};
    request.Id=GameId(1,0x1234);request.CellId=GameId(1,0x5678);
    request.WorkbenchOp=ActivateRequest::ReserveConstructionWorkbench;request.WorkbenchNonce=9;
    Buffer b(1024);Buffer::Writer w(&b);request.SerializeRaw(w);
    Buffer::Reader r(&b);received.DeserializeRaw(r);REQUIRE(received==request);
    REQUIRE(received.WorkbenchOp==ActivateRequest::ReserveConstructionWorkbench);
}

TEST_CASE("STM native merchant container uses canonical inventory snapshot","[encoding.stm.world]")
{
    AssignObjectsResponse sent{},received{};
    ObjectData stock{};
    stock.Id=GameId(1,0x1234);stock.CellId=GameId(1,0x4321);
    stock.VendorInventory=true;stock.HasInventory=true;
    stock.InventoryOnly=true;stock.InventoryGeneration=2;
    sent.Objects.push_back(stock);
    Buffer b(1024);Buffer::Writer w(&b);sent.SerializeRaw(w);
    Buffer::Reader r(&b);received.DeserializeRaw(r);
    REQUIRE(received==sent);
    REQUIRE(received.Objects[0].VendorInventory);
    REQUIRE(received.Objects[0].CurrentInventory.Entries.empty());
}

TEST_CASE("STM container delta carries a canonical reference and native cycle","[encoding.stm.world]")
{
    NotifyInventoryChanges sent{},received{};
    sent.ContainerId=GameId(1,0x1234);sent.ContainerGeneration=3;
    sent.Item.BaseId=GameId(1,0x2345);sent.Item.Count=-2;
    Buffer b(1024);Buffer::Writer w(&b);sent.SerializeRaw(w);
    Buffer::Reader r(&b);received.DeserializeRaw(r);
    REQUIRE(received==sent);
    REQUIRE(received.ContainerGeneration==3);
    REQUIRE(received.ContainerId==sent.ContainerId);
}
TEST_CASE("STM shared snapshot diff matches split stacks and retains distinct extras","[stm.world]")
{
    Inventory left{},right{};
    Inventory::Entry plain{};plain.BaseId=GameId(1,0x1234);plain.Count=2;
    auto tempered=plain;tempered.ExtraHealth=1.5f;
    left.Entries={plain,plain,tempered};
    plain.Count=3;right.Entries={plain,tempered};
    MatchSharedStacks(left,right);
    REQUIRE(left.Entries[0].Count==0);
    REQUIRE(left.Entries[1].Count==1);
    REQUIRE(left.Entries[2].Count==0);
    REQUIRE(right.Entries[0].Count==0);
    REQUIRE_FALSE(SharedStacksMatched(left,right));
    left.Entries[1].Count=0;
    REQUIRE(SharedStacksMatched(left,right));
}

TEST_CASE("STM destructive reconciliation requires all original stacks and additions first","[stm.world]")
{
    Inventory original{},credited{},actual{};
    Inventory::Entry plain{};plain.BaseId=GameId(1,0x1234);plain.Count=2;
    auto tempered=plain;tempered.ExtraHealth=1.5f;tempered.Count=1;
    auto added=plain;added.BaseId=GameId(1,0x5678);added.Count=3;
    original.Entries={plain,tempered};credited=original;
    credited.Entries.push_back(added);
    REQUIRE_FALSE(SharedCreditConfirmed(original,credited)); // add failed
    actual=credited;actual.Entries.back().Count=2;
    REQUIRE_FALSE(SharedCreditConfirmed(actual,credited)); // partial add
    actual=credited;actual.Entries.erase(actual.Entries.begin()+1);
    REQUIRE_FALSE(SharedCreditConfirmed(actual,credited)); // missing original
    REQUIRE(SharedCreditConfirmed(credited,credited));
    actual=credited;actual.Entries.front().Count=1;
    plain.Count=1;actual.Entries.push_back(plain);
    REQUIRE(SharedCreditConfirmed(actual,credited)); // native split stacks
}
TEST_CASE("STM shared stock admission distinguishes known empty from invalid rows","[stm.world]")
{
    Inventory stock{};
    REQUIRE(KnownSharedStock(stock));
    Inventory::Entry row{};row.BaseId=GameId(1,0x1234);row.Count=2;
    stock.Entries={row};
    REQUIRE(KnownSharedStock(stock));
    stock.Entries[0].BaseId={};
    REQUIRE_FALSE(KnownSharedStock(stock)); // unmapped light plugin form
    stock.Entries[0]=row;stock.Entries[0].BaseId=GameId(0xffffffffu,1);
    REQUIRE_FALSE(KnownSharedStock(stock)); // local temporary base
    stock.Entries[0]=row;stock.Entries[0].Count=-1;
    REQUIRE_FALSE(KnownSharedStock(stock));
    stock.Entries[0]=row;stock.Entries[0].ExtraNameUnresolved=true;
    REQUIRE_FALSE(KnownSharedStock(stock));
    stock.Entries[0]=row;stock.Entries[0].ExtraEnchantId=GameId(0xffffffffu,1);
    REQUIRE_FALSE(KnownSharedStock(stock));
    Inventory::EffectItem effect{};effect.EffectId=GameId(1,0x4321);
    stock.Entries[0].EnchantData.Effects.push_back(effect);
    REQUIRE(KnownSharedStock(stock));
    auto& nativeEffect=stock.Entries[0].EnchantData.Effects[0];
    nativeEffect.Magnitude=std::numeric_limits<float>::quiet_NaN();
    REQUIRE_FALSE(KnownSharedStock(stock));
    nativeEffect=effect;nativeEffect.RawCost=std::numeric_limits<float>::infinity();
    REQUIRE_FALSE(KnownSharedStock(stock));
    nativeEffect=effect;nativeEffect.EffectId=GameId(0xffffffffu,1);
    REQUIRE_FALSE(KnownSharedStock(stock));
    nativeEffect=effect;nativeEffect.EffectId={};
    REQUIRE_FALSE(KnownSharedStock(stock));
    nativeEffect=effect;
    REQUIRE(KnownSharedStock(stock));
    stock.Entries[0]=row;stock.Entries[0].ExtraCharge=std::numeric_limits<float>::infinity();
    REQUIRE_FALSE(KnownSharedStock(stock));
    stock.Entries[0]=row;stock.Entries[0].ExtraWorn=true;
    REQUIRE_FALSE(KnownSharedStock(stock));
    stock.Entries[0].IsQuestItem=true;
    REQUIRE(KnownSharedStock(stock)); // preserve local native originals
}
TEST_CASE("STM invalid shared deltas and saved candidates preserve known stock","[stm.world]")
{
    Inventory known{};
    Inventory::Entry row{};row.BaseId=GameId(1,0x1234);row.Count=3;
    known.Entries={row};
    const auto original=known;
    auto invalid=row;
    invalid.ExtraCharge=std::numeric_limits<float>::quiet_NaN();
    REQUIRE(ApplySharedContainerDelta(known,invalid)==0);
    invalid.Count=-2;
    REQUIRE(ApplySharedContainerDelta(known,invalid)==0);
    REQUIRE(known==original);
    invalid=row;invalid.ExtraEnchantId=GameId(0xffffffffu,1);
    REQUIRE(ApplySharedContainerDelta(known,invalid)==0);
    invalid=row;invalid.BaseId=GameId(0xffffffffu,1);
    REQUIRE(ApplySharedContainerDelta(known,invalid)==0);
    invalid=row;invalid.ExtraWorn=true;
    REQUIRE(ApplySharedContainerDelta(known,invalid)==0);
    invalid=row;invalid.IsQuestItem=true;
    REQUIRE(ApplySharedContainerDelta(known,invalid)==0);
    REQUIRE(known==original);
    Inventory candidate{};auto valid=row;valid.Count=5;
    invalid=row;invalid.ExtraSoulLevel=6;candidate.Entries={valid,invalid};
    REQUIRE_FALSE(MergeSavedInventory(known,candidate));
    REQUIRE(known==original);
    REQUIRE_FALSE(PendingInventoryCovered(known,candidate));
    REQUIRE_FALSE(PendingInventoryCovered(candidate,known));
    candidate.Entries={valid};candidate.Entries[0].ExtraWorn=true;
    REQUIRE(MergeSavedCorpseInventory(known,candidate));
    REQUIRE(known.Entries.size()==1);
    REQUIRE(known.Entries[0].Count==5);
    REQUIRE_FALSE(known.Entries[0].IsWorn());
}
TEST_CASE("STM placed corpse stock needs native readiness and comparable rows","[stm.world]")
{
    Inventory stock{};
    REQUIRE_FALSE(KnownCorpseStock(stock,false));
    REQUIRE(KnownCorpseStock(stock,true)); // known empty
    Inventory::Entry item{};item.BaseId=GameId(1,0x1234);item.Count=2;item.ExtraWorn=true;
    stock.Entries={item};
    REQUIRE(KnownCorpseStock(stock));
    REQUIRE_FALSE(KnownSharedStock(stock)); // no worn marker in ordinary container
    REQUIRE(stock.Entries[0].ExtraWorn);
    stock.Entries[0].BaseId={};
    REQUIRE_FALSE(KnownCorpseStock(stock));
    stock.Entries[0]=item;stock.Entries[0].ExtraHealth=std::numeric_limits<float>::quiet_NaN();
    REQUIRE_FALSE(KnownCorpseStock(stock));
    stock.Entries[0]=item;stock.Entries[0].Count=-1;
    REQUIRE_FALSE(KnownCorpseStock(stock));
    stock.Entries[0]=item;stock.Entries[0].ExtraNameUnresolved=true;
    REQUIRE_FALSE(KnownCorpseStock(stock));
    stock.Entries[0].IsQuestItem=true;
    REQUIRE(KnownCorpseStock(stock)); // native quest original remains local
}
TEST_CASE("STM D-12 saved conflict keeps maximum counts and different instances","[stm.world]")
{
    Inventory a{},b{};
    Inventory::Entry plain{};plain.BaseId=GameId(1,0x1234);plain.Count=2;
    auto tempered=plain;tempered.ExtraHealth=1.5f;
    a.Entries={plain,plain};
    plain.Count=3;b.Entries={plain,tempered};
    REQUIRE(MergeSavedInventory(a,b));
    REQUIRE(a.Entries.size()==3);
    REQUIRE(a.Entries[0].Count+a.Entries[1].Count==4);
    REQUIRE(a.Entries[2]==tempered);
    auto merged=a;
    REQUIRE(MergeSavedInventory(a,b));
    REQUIRE(a==merged);
    Inventory empty{};
    REQUIRE(MergeSavedInventory(a,empty));
    REQUIRE(a==merged);
    REQUIRE(MergeSavedInventory(empty,b));
    REQUIRE(empty==b);
    auto invalid=b;
    invalid.Entries[0].ExtraEnchantId=GameId(0xffffffffu,1);
    REQUIRE_FALSE(MergeSavedInventory(a,invalid));
    REQUIRE(a==merged);
}
TEST_CASE("STM saved provenance and known empty inventory are independent","[encoding.stm.world]")
{
    AssignObjectsRequest sent{},received{};
    ObjectData known{},unknown{};
    known.Id=GameId(1,0x1234);known.HasInventory=true;
    known.InventoryBasis=ObjectData::SavedInventory;
    unknown.Id=GameId(1,0x4321);
    sent.Objects={known,unknown};
    Buffer b(1024);Buffer::Writer w(&b);sent.SerializeRaw(w);
    Buffer::Reader r(&b);received.DeserializeRaw(r);
    REQUIRE(received==sent);
    REQUIRE(received.Objects[0].HasInventory);
    REQUIRE(received.Objects[0].InventoryBasis==ObjectData::SavedInventory);
    REQUIRE_FALSE(received.Objects[1].HasInventory);
}


TEST_CASE("STM saved corpse fallback matches physical loot independent of worn flags","[stm.world]")
{
    Inventory a{},b{};
    Inventory::Entry item{};item.BaseId=GameId(1,0x1234);item.Count=2;item.ExtraWorn=true;
    a.Entries.push_back(item);
    item.ExtraWorn=false;item.Count=1;b.Entries.push_back(item);
    item.ExtraHealth=1.5f;b.Entries.push_back(item);
    REQUIRE(MergeSavedCorpseInventory(a,b));
    REQUIRE(a.Entries.size()==2);
    REQUIRE(a.Entries[0].Count==2);
    REQUIRE_FALSE(a.Entries[0].ExtraWorn);
    REQUIRE(a.Entries[1].ExtraHealth==1.5f);
    const auto prior=a;
    REQUIRE(MergeSavedCorpseInventory(a,b));
    REQUIRE(a==prior);
}
TEST_CASE("STM saved corpse evidence and recovery notification roundtrip","[encoding.stm.world]")
{
    AssignCharacterRequest sent{},received{};
    sent.ReferenceId=GameId(1,0x1234);sent.HasNativeInventory=true;
    sent.HasSavedCorpseInventory=true;sent.CurrentActorData.IsDead=true;
    Buffer b(4096);Buffer::Writer w(&b);sent.SerializeRaw(w);
    Buffer::Reader r(&b);received.DeserializeRaw(r);
    REQUIRE(received==sent);
    REQUIRE(received.HasSavedCorpseInventory);
    NotifyInventorySnapshot recovery{},read{};
    recovery.ServerId=1;recovery.OwnershipEpoch=2;recovery.CorpseRecovery=true;
    Buffer b2(1024);Buffer::Writer w2(&b2);recovery.SerializeRaw(w2);
    Buffer::Reader r2(&b2);read.DeserializeRaw(r2);
    REQUIRE(read==recovery);
}


TEST_CASE("STM trade wire preserves exact item and short-lived transfer ID","[encoding.stm.trade]")
{
    RequestTrade sent{},received{};
    sent.Trade.Op=TradeWire::Deposit;sent.Trade.Session=12;sent.Trade.Nonce=7;
    sent.Trade.Item.BaseId=GameId(1,0x1234);sent.Trade.Item.Count=3;
    sent.Trade.Item.ExtraChargePresent=true;sent.Trade.Item.ExtraHealth=1.5f;
    Buffer b(4096);Buffer::Writer w(&b);sent.SerializeRaw(w);
    Buffer::Reader r(&b);received.DeserializeRaw(r);REQUIRE(received==sent);
    REQUIRE(TradeWire::Supported(sent.Trade.Item));
    auto protectedItem=sent.Trade.Item;protectedItem.IsQuestItem=true;
    REQUIRE_FALSE(TradeWire::Supported(protectedItem));
    NotifyTrade stock{},read{};stock.Trade.Op=TradeWire::Stock;stock.Trade.Session=12;
    stock.Trade.Nonce=7;stock.Contents.Entries.push_back(sent.Trade.Item);
    Buffer b2(4096);Buffer::Writer w2(&b2);stock.SerializeRaw(w2);
    Buffer::Reader r2(&b2);read.DeserializeRaw(r2);REQUIRE(read==stock);
}


TEST_CASE("STM rescue filter identifies actual positive restore health effects","[stm.rescue]")
{
    using RescuePotionPolicy::RestoresHealth;
    REQUIRE(RestoresHealth(true,true,0,20.f));
    REQUIRE_FALSE(RestoresHealth(false,true,0,20.f));
    REQUIRE_FALSE(RestoresHealth(true,false,0,20.f));
    REQUIRE_FALSE(RestoresHealth(true,true,2,20.f)); // fortify
    REQUIRE_FALSE(RestoresHealth(true,true,4,20.f)); // detrimental
    REQUIRE_FALSE(RestoresHealth(true,true,0,-20.f));
    REQUIRE_FALSE(RestoresHealth(true,true,0,0.f));
}
TEST_CASE("STM rescue row filter is scoped to the native exchange display","[stm.rescue]")
{
    using RescuePotionPolicy::FilterTarget;
    REQUIRE(FilterTarget(true,false,false)); // initial native row construction
    REQUIRE(FilterTarget(true,true,true));
    REQUIRE_FALSE(FilterTarget(true,true,false)); // stale handle after close
    REQUIRE_FALSE(FilterTarget(false,false,false));
    REQUIRE_FALSE(FilterTarget(false,true,true)); // ordinary container
}
TEST_CASE("STM rescue observes a real native health increase, not merely positive HP","[stm.rescue]")
{
    using RescuePotionPolicy::ObservedRestore;
    REQUIRE(ObservedRestore(0.f,20.f));
    REQUIRE(ObservedRestore(-5.f,0.f)); // a later native tick can complete recovery
    REQUIRE_FALSE(ObservedRestore(20.f,20.f));
    REQUIRE_FALSE(ObservedRestore(20.f,10.f));
    REQUIRE_FALSE(ObservedRestore(0.f,0.f));
}
TEST_CASE("STM rescue reuses trade wire with distinct patient role","[encoding.stm.trade]")
{
    NotifyTrade sent{},received{};
    sent.Trade.Op=TradeWire::RescueOpen;sent.Trade.Session=12;
    sent.Trade.Peer=3;sent.Trade.Nonce=1;
    Buffer b(4096);Buffer::Writer w(&b);sent.SerializeRaw(w);
    Buffer::Reader r(&b);received.DeserializeRaw(r);REQUIRE(received==sent);
}

#include "../common/PersonalStorageHud.h"
TEST_CASE("STM personal chest HUD only captures its own complete click","[stm.home]")
{
    using namespace PersonalStorageHud;
    const uint64_t common=(uint64_t(1)<<32)|Common;
    const uint64_t personal=(uint64_t(2)<<32)|Personal;
    const Point inside{.54f,.9375f},outside{.5f,.5f};
    REQUIRE_FALSE(Hit({.9f,.95f}));
    Press press;bool toggle=false;
    REQUIRE_FALSE(press.Down(common,outside));
    REQUIRE_FALSE(press.Up(common,inside,toggle));
    REQUIRE_FALSE(toggle);
    REQUIRE(press.Down(common,inside));
    REQUIRE(press.Up(common,outside,toggle));
    REQUIRE_FALSE(toggle);
    REQUIRE(press.Down(common,inside));
    REQUIRE(press.Up(personal,inside,toggle));
    REQUIRE_FALSE(toggle);
    REQUIRE(press.Down(personal,inside));
    REQUIRE(press.Up(personal,inside,toggle));
    REQUIRE(toggle);
    REQUIRE_FALSE(press.Down(0,inside));
}

TEST_CASE("STM personal chest switches only after native close and confirms new target","[stm.home]")
{
    using namespace PersonalStorageHud;
    using P=SwitchPhase;using A=SwitchAction;
    REQUIRE(DecideSwitch(P::Closing,true,true,10,10,20,false,false)==A::Wait);
    REQUIRE(DecideSwitch(P::Closing,true,false,0,10,20,false,false)==A::Wait);
    REQUIRE(DecideSwitch(P::Closing,true,false,0,10,20,true,false)==A::Open);
    REQUIRE(DecideSwitch(P::Closing,true,true,30,10,20,false,false)==A::Cancel);
    REQUIRE(DecideSwitch(P::Closing,false,false,0,10,20,true,false)==A::Cancel);
    REQUIRE(DecideSwitch(P::Closing,true,true,10,10,20,false,true)==A::Cancel);
    REQUIRE(DecideSwitch(P::Opening,true,false,0,10,20,true,false)==A::Wait);
    REQUIRE(DecideSwitch(P::Opening,true,true,20,10,20,false,false)==A::Complete);
    REQUIRE(DecideSwitch(P::Opening,true,true,30,10,20,false,false)==A::Cancel);
    REQUIRE(DecideSwitch(P::Opening,true,false,0,10,20,true,true)==A::Cancel);
}

TEST_CASE("STM personal point operations do not alias workbench operations","[stm.home]")
{
    REQUIRE(ActivateRequest::PersonalClaim>ActivateRequest::ReserveConstructionWorkbench);
    REQUIRE(ActivateRequest::PersonalClaim!=ActivateRequest::PersonalRelease);
    REQUIRE(ActivateRequest::PersonalReset!=ActivateRequest::PersonalRelease);
    REQUIRE(NotifyActivate::PersonalOwner>NotifyActivate::WorkbenchBusy);
}

TEST_CASE("STM saved personal access requires the live claim while connected","[stm.home]")
{
    using namespace PersonalStorageHud;
    REQUIRE(DecideAccess(true,true,0,1,false)==AccessAction::Wait);
    REQUIRE(DecideAccess(true,true,1,1,false)==AccessAction::Open);
    REQUIRE(DecideAccess(true,true,2,1,false)==AccessAction::Busy);
    REQUIRE(DecideAccess(false,true,1,1,false)==AccessAction::Cancel);
    REQUIRE(DecideAccess(true,true,0,1,true)==AccessAction::Cancel);
    REQUIRE(DecideAccess(true,false,0,0,false)==AccessAction::Open);
}

TEST_CASE("STM rental storage uses the native grant rather than a manual claim","[stm.home]")
{
    using namespace PersonalStorageHud;
    REQUIRE(MenuAccess(true,true,false)==MenuAccessAction::Rental);
    REQUIRE(MenuAccess(true,true,true)==MenuAccessAction::Rental);
    REQUIRE(MenuAccess(true,false,false)==MenuAccessAction::Expired);
    REQUIRE(MenuAccess(true,false,true)==MenuAccessAction::Expired);
    REQUIRE(MenuAccess(false,false,true)==MenuAccessAction::Busy);
    REQUIRE(MenuAccess(false,false,false)==MenuAccessAction::Normal);
}

TEST_CASE("STM retained party travel wire round trip","[encoding.stm.travel]")
{
    PartyTravelRequest sent{},received{};
    sent.Action=ArriveByMarker;sent.Rider=7;sent.Trip=19;
    sent.Cell=GameId(0,0x1234);sent.World=GameId(0,0x3c);
    Buffer b(4096);Buffer::Writer w(&b);sent.SerializeRaw(w);
    Buffer::Reader r(&b);received.DeserializeRaw(r);REQUIRE(received==sent);
    NotifyPartyTravel notice{},decoded{};
    notice.Kind=TransportPassenger;notice.Rider=sent.Rider;notice.Trip=sent.Trip;
    notice.Cell=sent.Cell;notice.World=sent.World;
    Buffer b2(4096);Buffer::Writer w2(&b2);notice.SerializeRaw(w2);
    Buffer::Reader r2(&b2);decoded.DeserializeRaw(r2);REQUIRE(decoded==notice);
}

#include "../common/StoryTravel.h"
TEST_CASE("STM story travel waits only on proven latent native fragments","[stm.quest]")
{
    using StoryTravel::EarlyFallback;
    REQUIRE(EarlyFallback(0x4E4E1,200));
    REQUIRE(EarlyFallback(0x4E4E1,300));
    REQUIRE(EarlyFallback(0x4E4E1,450));
    REQUIRE(EarlyFallback(0x4E4E1,500));
    REQUIRE_FALSE(EarlyFallback(0x4E4E1,410));
    REQUIRE(EarlyFallback(0x242AF,145)); // Torpor QF yields before entering the dream
    REQUIRE_FALSE(EarlyFallback(0x242AF,140)); // ordinary preceding objective
    REQUIRE_FALSE(EarlyFallback(0x242AF,160)); // no speculative wake-up stage mapping
    REQUIRE_FALSE(EarlyFallback(0x1234,145));
    REQUIRE_FALSE(EarlyFallback(0x50F2E,30)); // Astrid sleep registration
    REQUIRE_FALSE(EarlyFallback(0x1EA51,200));
    REQUIRE_FALSE(EarlyFallback(0x1234,200));
}

TEST_CASE("STM generic native story travel admission is not a quest allowlist","[stm.quest]")
{
    using namespace StoryTravel;
    REQUIRE(NativeMove("ObjectReference","MoveTo")==Move::MoveTo);
    REQUIRE(NativeMove("objectreference","translateto")==Move::TranslateTo);
    REQUIRE(NativeMove("Game","FastTravel")==Move::FastTravel);
    REQUIRE(NativeMove("Game","DisablePlayerControls")==Move::None);
    REQUIRE(NativeMove("ObjectReference","GetPositionX")==Move::None);
    REQUIRE(GeneratedQuestFragment("QF_AnyModQuest_08001234","Fragment_99",0));
    REQUIRE_FALSE(GeneratedQuestFragment("pDBEntranceQuestScript","OnSleepStart",2));
    REQUIRE_FALSE(GeneratedQuestFragment("TIF_00012345","Fragment_0",1));
    REQUIRE(CanObserve(Move::MoveTo,true,true,true));
    REQUIRE_FALSE(CanObserve(Move::MoveTo,false,true,true));
    REQUIRE_FALSE(CanObserve(Move::MoveTo,true,false,true));
    REQUIRE_FALSE(CanObserve(Move::MoveTo,true,true,false));
    REQUIRE(CanObserve(Move::TranslateTo,true,false,true));
    REQUIRE(CanObserve(Move::FastTravel,false,true,true));
}

#include "../common/RestClock.h"
TEST_CASE("STM rest clock uses actual latest arrival, not summed concurrent waits","[stm.time]")
{
    const auto days=[](uint32_t month){
        constexpr uint32_t lengths[]={31,28,31,30,31,30,31,31,30,31,30,31};
        return lengths[month];
    };
    TimeModel start{},current{},arrival{};
    start.Year=current.Year=201;start.Month=current.Month=11;
    start.Day=current.Day=31;start.Time=22.f;current.Time=22.01f;
    arrival=start;arrival.Year=202;arrival.Month=0;arrival.Day=1;arrival.Time=6.f;
    REQUIRE(RestClock::HoursBetween(start,arrival,days)==8.);
    auto april=start,may=arrival;
    april.Year=may.Year=201;april.Month=3;april.Day=30;
    may.Month=4;may.Day=1;
    REQUIRE(RestClock::HoursBetween(april,may,days)==8.);
    april.Day=31;
    REQUIRE_FALSE(RestClock::Valid(april,days));
    REQUIRE(RestClock::Accept(start,arrival,current,days));
    current=arrival;
    REQUIRE_FALSE(RestClock::Accept(start,arrival,current,days)); // replay/same arrival
    arrival.Time=8.f;
    REQUIRE(RestClock::Accept(start,arrival,current,days)); // longer overlapping rest
    arrival.Day=3;
    REQUIRE_FALSE(RestClock::Accept(start,arrival,current,days));
    REQUIRE_FALSE(RestClock::ActualDuration(0.f));
    REQUIRE_FALSE(RestClock::ActualDuration(25.f));
    arrival.Month=12;
    REQUIRE_FALSE(RestClock::Valid(arrival,days));
}
TEST_CASE("STM calendar uses valid native days and fractional hours","[stm.time]")
{
    const auto days=[](uint32_t month){
        constexpr uint32_t lengths[]={31,28,31,30,31,30,31,31,30,31,30,31};
        return lengths[month];
    };
    for(uint32_t month=0;month<12;++month)
    {
        REQUIRE(RestClock::ValidDate(1,month,days));
        REQUIRE(RestClock::ValidDate(days(month),month,days));
        REQUIRE_FALSE(RestClock::ValidDate(0,month,days));
        REQUIRE_FALSE(RestClock::ValidDate(days(month)+1,month,days));
    }
    REQUIRE_FALSE(RestClock::ValidDate(1,12,days));
    for(int hour=0;hour<24;++hour)
        for(int minute=0;minute<60;++minute)
        {
            float time=-1.f;
            REQUIRE(RestClock::SetTimeOfDay(time,hour,minute));
            REQUIRE(RestClock::MinuteOfDay(time)==hour*60+minute);
        }
    float time=12.f;
    REQUIRE_FALSE(RestClock::SetTimeOfDay(time,24,0));
    REQUIRE_FALSE(RestClock::SetTimeOfDay(time,23,60));
    REQUIRE(time==12.f);
    REQUIRE(RestClock::MinuteOfDay(std::nextafter(24.f,0.f))==1439);
}

TEST_CASE("STM rest clock messages round trip","[encoding.stm.time]")
{
    RequestRestTime req{},read{};
    req.Start.Time=1.f;req.Arrival.Time=9.f;req.Revision=3;
    Buffer b(4096);Buffer::Writer w(&b);req.SerializeRaw(w);
    Buffer::Reader r(&b);read.DeserializeRaw(r);REQUIRE(read==req);
    ServerTimeSettings sent{},decoded{};sent.timeModel=req.Arrival;sent.Revision=3;sent.RestAdvance=true;
    Buffer b2(4096);Buffer::Writer w2(&b2);sent.SerializeRaw(w2);
    Buffer::Reader r2(&b2);decoded.DeserializeRaw(r2);REQUIRE(decoded==sent);
}

#include "../common/GameplaySetting.h"
#include <Messages/RequestGameplaySetting.h>
#include <Messages/NotifySettingsChange.h>
TEST_CASE("STM gameplay settings are a closed validated range","[stm.settings]")
{
    using namespace GameplaySetting;
    REQUIRE(Valid(Difficulty,5)); REQUIRE_FALSE(Valid(Difficulty,6));
    REQUIRE(Valid(TimeScale,1000)); REQUIRE_FALSE(Valid(TimeScale,1001));
    REQUIRE(Valid(Calendar,0)); REQUIRE_FALSE(Valid(Calendar,2));
    REQUIRE_FALSE(Valid(0,0)); REQUIRE(Valid(PeriodicSaveMinutes,0)); REQUIRE(Valid(PeriodicSaveMinutes,120));
    REQUIRE_FALSE(Valid(PeriodicSaveMinutes,121)); REQUIRE(Valid(PairQuickSaves,1)); REQUIRE_FALSE(Valid(PairQuickSaves,2)); REQUIRE(Valid(QuickSaveInitiator,0)); REQUIRE(Valid(QuickSaveInitiator,123)); REQUIRE_FALSE(Valid(11,1));
    RequestGameplaySetting request{},decoded{};
    request.Key=TimeScale;request.Value=1000;
    Buffer b(4096);Buffer::Writer w(&b);request.SerializeRaw(w);
    Buffer::Reader r(&b);decoded.DeserializeRaw(r);REQUIRE(decoded==request);
    NotifySettingsChange settings{},copy{};
    settings.Settings.SyncPlayerCalendar=true;
    settings.Settings.TimeScale=37;settings.Settings.PeriodicSaveMinutes=10;settings.Settings.CanEditGameplay=true;
    settings.Settings.PairQuickSaves=true;settings.Settings.CanStartPairedQuick=true;
    settings.Settings.QuickSavePeer=19;settings.Settings.QuickSaveChoice=1;
    Buffer b2(4096);Buffer::Writer w2(&b2);settings.SerializeRaw(w2);
    Buffer::Reader r2(&b2);copy.DeserializeRaw(r2);REQUIRE(copy==settings);
    copy.Settings.CanEditGameplay=false;REQUIRE_FALSE(copy==settings);
    copy=settings;copy.Settings.SyncPlayerCalendar=false;REQUIRE_FALSE(copy==settings);
    copy=settings;copy.Settings.PairQuickSaves=false;REQUIRE_FALSE(copy==settings);
    copy=settings;copy.Settings.CanStartPairedQuick=false;REQUIRE_FALSE(copy==settings);
    copy=settings;copy.Settings.QuickSavePeer=20;REQUIRE_FALSE(copy==settings);
    copy=settings;copy.Settings.QuickSaveChoice=2;REQUIRE_FALSE(copy==settings);
}

#include "../common/PairedSave.h"
#include <Messages/RequestPairedSave.h>
#include <Messages/NotifyPairedSave.h>
TEST_CASE("STM quick initiator uses exact pair membership, not leader or admin","[stm.saves]")
{
    using PairedSave::QuickInitiator;
    REQUIRE(QuickInitiator(0,7,9,true,false)==7);
    REQUIRE(QuickInitiator(0,7,9,false,true)==9);
    REQUIRE(QuickInitiator(0,7,9,true,true)==0);
    REQUIRE(QuickInitiator(0,7,9,false,false)==0);
    REQUIRE(QuickInitiator(9,7,9,true,false)==9);
    REQUIRE(QuickInitiator(7,7,9,false,false)==7);
    REQUIRE(QuickInitiator(13,7,9,true,false)==0);
    REQUIRE(QuickInitiator(7,7,0,true,false)==0);
}
TEST_CASE("STM paired periodic saves require two distinct ready clients and two confirmed writes","[stm.saves]")
{
    using namespace PairedSave;
    Round r;r.Start(100,7,9,500);
    REQUIRE(r.Reply(99,7,Prepare,true,501)==Idle);
    REQUIRE(r.Reply(100,8,Prepare,true,501)==Idle);
    REQUIRE(r.Reply(100,7,Prepare,true,501)==Idle);
    REQUIRE(r.Reply(100,7,Prepare,true,502)==Idle);
    REQUIRE(r.Reply(100,9,Prepare,true,503)==Write);
    REQUIRE(r.Reply(100,7,Prepare,true,504)==Idle);
    REQUIRE(r.Reply(100,7,Write,true,504)==Idle);
    REQUIRE(r.Reply(100,9,Write,true,505)==Complete);
    r.Start(101,7,9,600);
    REQUIRE(r.Reply(101,9,Prepare,false,601)==Cancelled);
    r.Start(102,7,9,600);
    REQUIRE(r.Expired(5600)==Cancelled);
    r.Start(103,7,9,600);
    REQUIRE(r.Reply(103,7,Prepare,true,601)==Idle);
    REQUIRE(r.Reply(103,9,Prepare,true,602)==Write);
    REQUIRE(r.Reply(103,7,Write,true,603)==Idle);
    REQUIRE(r.Reply(103,9,Write,false,604)==Partial);
    r.Start(104,7,9,600);
    REQUIRE(r.Reply(104,7,Prepare,true,601)==Idle);
    REQUIRE(r.Reply(104,9,Prepare,true,602)==Write);
    REQUIRE(r.Expired(30602)==Partial);
    REQUIRE(r.SameMembers(9,7)); REQUIRE_FALSE(r.SameMembers(7,8));
    RequestPairedSave req{},decoded{};req.Token=0x123456789abULL;req.Phase=Write;req.Success=true;
    Buffer b(4096);Buffer::Writer w(&b);req.SerializeRaw(w);Buffer::Reader rd(&b);decoded.DeserializeRaw(rd);
    REQUIRE(decoded.Token==req.Token); REQUIRE(decoded.Phase==req.Phase); REQUIRE(decoded.Success);
    NotifyPairedSave msg{},copy{};msg.Token=req.Token;msg.Phase=Complete;msg.Quick=true;msg.Initiator=7;
    Buffer b2(4096);Buffer::Writer w2(&b2);msg.SerializeRaw(w2);Buffer::Reader rd2(&b2);copy.DeserializeRaw(rd2);
    REQUIRE(copy.Token==msg.Token); REQUIRE(copy.Phase==msg.Phase); REQUIRE(copy.Quick); REQUIRE(copy.Initiator==7);
}

#include "../common/SavePool.h"
TEST_CASE("STM save retention matches only its own character and pool names","[stm.saves]")
{
    using namespace SavePool;
    constexpr auto owner="A1234567_0_4E616D65";
    const auto periodic=Parse("Save9_A1234567_0_4E616D65_STMPeriodic-1796680800000_000000_20261207212000_21_1",owner,Kind::Periodic);
    REQUIRE(periodic);REQUIRE(periodic->Number==9);REQUIRE(periodic->Token==1796680800000ULL);
    REQUIRE_FALSE(Parse("Save9_A1234567_0_4E616D65_STMPeriodic-1796680800000_000000_20261207212000_21_1",owner,Kind::Quick));
    REQUIRE_FALSE(Parse("Save9_A1234568_0_4E616D65_STMPeriodic-1796680800000_000000_20261207212000_21_1",owner,Kind::Periodic));
    REQUIRE_FALSE(Parse("Save9_A1234567_0_4E616D66_STMPeriodic-1796680800000_000000_20261207212000_21_1",owner,Kind::Periodic));
    REQUIRE_FALSE(Parse("Quicksave0_A1234567_0_4E616D65_STMPeriodic-1796680800000_000000_20261207212000_21_1",owner,Kind::Periodic));
    REQUIRE_FALSE(Parse("Save9_A1234567_0_4E616D65_Whiterun_000000_20261207212000_21_1",owner,Kind::Periodic));
    REQUIRE_FALSE(Parse("Save9_A1234567_0_4E616D65_STMPeriodic-0_000000_20261207212000_21_1",owner,Kind::Periodic));
    REQUIRE_FALSE(Parse("Save9_A1234567_0_4E616D65_STMPeriodic-1796680800000_000000_20261207212000_21_1-extra",owner,Kind::Periodic));
    REQUIRE_FALSE(Parse("Save9_A1234567_0_4E616D65_STMPeriodic-1796680800000_000000_bad_21_1",owner,Kind::Periodic));
    REQUIRE(RemovalBudget(3,3)==0);REQUIRE(RemovalBudget(4,3)==1);REQUIRE(RemovalBudget(20,3)==2);
}

TEST_CASE("STM F9 selects latest usable local quicksave by native save number","[stm.saves]")
{
    using namespace SavePool;
    LatestQuick latest;
    REQUIRE_FALSE(latest.Ready());
    REQUIRE(latest.Consider({9,10000}));
    REQUIRE(latest.Consider({10,9000})); // remote clock or clock correction
    REQUIRE_FALSE(latest.Consider({8,20000}));
    REQUIRE(latest.Ready());REQUIRE(latest.Number==10);
    REQUIRE_FALSE(latest.Consider({10,11000}));
    REQUIRE_FALSE(latest.Ready()); // ambiguous latest local number
    REQUIRE(latest.Consider({11,8000}));
    REQUIRE(latest.Ready());REQUIRE(latest.Number==11);
}
TEST_CASE("STM quick pair shares the current round without requiring a second host write","[stm.saves]")
{
    using namespace PairedSave;
    REQUIRE(ValidQuickToken(1001,1000,1001));
    REQUIRE_FALSE(ValidQuickToken(1000,1000,1001));
    REQUIRE_FALSE(ValidQuickToken(10000000,1000,1001));
    REQUIRE_FALSE(ValidQuickToken(1000,0,10000000));
    Round r;r.Start(1001,9,7,500,true);
    REQUIRE(r.Quick);REQUIRE(r.First==9);
    REQUIRE(r.Reply(1001,9,Prepare,true,501)==Idle);
    REQUIRE(r.Reply(1001,7,Prepare,false,502)==Cancelled);
    r.Start(1002,9,7,503,true);
    REQUIRE(r.Reply(1002,9,Prepare,true,504)==Idle);
    REQUIRE(r.Reply(1002,7,Prepare,true,505)==Write);
    REQUIRE(r.Reply(1002,9,Write,true,506)==Idle);
    REQUIRE(r.Reply(1002,7,Write,false,507)==Partial);
    const auto quick=SavePool::Parse("Save9_A1234567_0_4E616D65_STMQuick-1796680800000_000000_20261207212000_21_1",
        "A1234567_0_4E616D65",SavePool::Kind::Quick);
    REQUIRE(quick);REQUIRE(quick->Token==1796680800000ULL);
    REQUIRE_FALSE(SavePool::Parse("Save9_A1234567_0_4E616D65_STMQuick-1796680800000_000000_20261207212000_21_1",
        "A1234567_0_4E616D65",SavePool::Kind::Periodic));
}

#include <Messages/RequestWorldReload.h>
#include <Messages/NotifyWorldReload.h>
TEST_CASE("STM world reload barrier round trips full connection-local token","[stm.saves]")
{
    RequestWorldReload req{},decoded{};req.Token=0x123456789abULL;
    Buffer b(4096);Buffer::Writer w(&b);req.SerializeRaw(w);Buffer::Reader rd(&b);decoded.DeserializeRaw(rd);
    REQUIRE(decoded.Token==req.Token);
    NotifyWorldReload msg{},copy{};msg.Token=req.Token;
    Buffer b2(4096);Buffer::Writer w2(&b2);msg.SerializeRaw(w2);Buffer::Reader rd2(&b2);copy.DeserializeRaw(rd2);
    REQUIRE(copy.Token==msg.Token);
}

TEST_CASE("STM home recovery requests and current ownership facts have distinct wire statuses","[encoding.stm.home]")
{
    using namespace CityHouseBinding;
    REQUIRE(ValidHomeFact(Houses[0].Cell,OwnedCity));
    REQUIRE(ValidHomeFact(Furniture[0].Info,OwnedDecoration));
    REQUIRE(ValidHomeFact(Plots[0].Quest,OwnedPlot));
    REQUIRE_FALSE(ValidHomeFact(Houses[0].Cell,OwnedPlot));
    REQUIRE_FALSE(ValidHomeFact(0,OwnedCity));
    REQUIRE_FALSE(ValidHomeFact(Houses[0].Cell,0));
    for (bool report:{false,true})
    {
        RequestQuestUpdate request{},received{};
        request.Status=report?RequestQuestUpdate::HomeStateReport:RequestQuestUpdate::HomeStateRequest;
        if (report) {request.Id=GameId(1,Houses[0].Cell);request.Stage=OwnedCity;}
        Buffer rb(256);Buffer::Writer rw(&rb);request.SerializeRaw(rw);
        Buffer::Reader rr(&rb);received.DeserializeRaw(rr);REQUIRE(received==request);
        NotifyQuestUpdate sent{},read{};
        sent.Status=report?NotifyQuestUpdate::HomeStateReport:NotifyQuestUpdate::HomeStateRequest;
        sent.Id=request.Id;sent.Stage=request.Stage;
        Buffer nb(256);Buffer::Writer nw(&nb);sent.SerializeRaw(nw);
        Buffer::Reader nr(&nb);read.DeserializeRaw(nr);REQUIRE(read==sent);
    }
}

TEST_CASE("STM saved interior evidence requires an actual marker and exactly one native token","[encoding.stm.home]")
{
    using namespace CityHouseBinding;
    REQUIRE(ConfirmedSavedFurniture(false,1));
    REQUIRE_FALSE(ConfirmedSavedFurniture(true,1));
    REQUIRE_FALSE(ConfirmedSavedFurniture(false,0));
    REQUIRE_FALSE(ConfirmedSavedFurniture(false,-1));
    REQUIRE_FALSE(ConfirmedSavedFurniture(false,2));
    REQUIRE(ClassifyBuildPiece(false,1)==BuildState::Complete);
    REQUIRE(ClassifyStewardPiece(true,false,1)==PieceState::Complete);
    REQUIRE_FALSE(ValidStewardPart(Plots[0].Quest,0,0));
    REQUIRE_FALSE(ValidStewardPart(Plots[0].Quest,StewardRoomCount+1,0));
    REQUIRE_FALSE(ValidStewardPart(Plots[0].Quest,1,StewardPartLimit));
}

TEST_CASE("STM saved construction cannot replace an existing layout or invent structural prerequisites","[encoding.stm.home]")
{
    using namespace CityHouseBinding;
    const auto plot=Plots[0].Quest;
    REQUIRE(ValidSavedBuildPiece(plot,0,1));
    REQUIRE(ValidSavedBuildPiece(plot,StructureSlot,1));
    REQUIRE(ValidSavedBuildPiece(plot,LayoutSlot,1));
    REQUIRE_FALSE(ValidSavedBuildPiece(plot,RemodelSlot,1));
    REQUIRE_FALSE(ValidSavedBuildPiece(plot,BenchSlot,1));
    REQUIRE(ClassifySavedStructure(BuildState::Ready,false)==BuildState::Conflict);
    REQUIRE(ClassifySavedStructure(BuildState::Ready,true)==BuildState::Ready);
    REQUIRE(ClassifySavedStructure(BuildState::NeedsToken,false)==BuildState::NeedsToken);
    REQUIRE(ClassifySavedStructure(BuildState::Complete,false)==BuildState::Complete);
    REQUIRE(ClassifySavedLayout(BuildState::Ready,false)==BuildState::Conflict);
    REQUIRE(ClassifySavedLayout(BuildState::Ready,true)==BuildState::Ready);
    REQUIRE(ClassifySavedLayout(BuildState::Complete,false)==BuildState::Complete);
    REQUIRE(ClassifySavedLayout(BuildState::Unknown,true)==BuildState::Unknown);
    RequestQuestUpdate request{},received{};
    request.Id=GameId(3,plot);request.Status=RequestQuestUpdate::HomeSavedConstructionPiece;
    request.Stage=LayoutSlot;request.HomeIndex=17;request.HomePart=GameId(3,0x2345);
    Buffer rb(256);Buffer::Writer rw(&rb);request.SerializeRaw(rw);
    Buffer::Reader rr(&rb);received.DeserializeRaw(rr);REQUIRE(received==request);
    NotifyQuestUpdate notice{},read{};
    notice.Id=request.Id;notice.Status=NotifyQuestUpdate::HomeSavedConstructionPiece;
    notice.Stage=request.Stage;notice.HomeIndex=request.HomeIndex;notice.HomePart=request.HomePart;
    Buffer nb(256);Buffer::Writer nw(&nb);notice.SerializeRaw(nw);
    Buffer::Reader nr(&nb);read.DeserializeRaw(nr);REQUIRE(read==notice);
}

TEST_CASE("STM saved permanent purchases exclude reversible resident states","[encoding.stm.home]")
{
    using namespace CityHouseBinding;
    const auto plot=Plots[0].Quest;
    REQUIRE(ValidSavedResident(plot,1,1));
    REQUIRE(ValidSavedResident(plot,6,1));
    for (uint16_t kind=2;kind<=5;++kind) REQUIRE_FALSE(ValidSavedResident(plot,kind,1));
    REQUIRE_FALSE(ValidSavedResident(plot,6,0));
    REQUIRE_FALSE(ValidSavedResident(plot,6,2));
    REQUIRE_FALSE(ValidSavedResident(0,6,1));
    REQUIRE(ClassifyResident(0,1)==ResidentState::Ready);
    REQUIRE(ClassifyResident(1,1)==ResidentState::Complete);
    REQUIRE(ClassifyTrophy(true,true,true,false,1,0)==TrophyState::Complete);
    REQUIRE(ClassifyTrophy(true,true,true,false,1,1)==TrophyState::Conflict);
    RequestQuestUpdate req{},copy{};
    req.Id=GameId(3,plot);req.Status=RequestQuestUpdate::HomeResidentPurchased;req.Stage=6;req.HomeIndex=1;
    Buffer buf(256);Buffer::Writer w(&buf);req.SerializeRaw(w);Buffer::Reader rd(&buf);copy.DeserializeRaw(rd);
    REQUIRE(req==copy);
}

#include "../common/QuestRecovery.h"
#include "../common/QuestInventory.h"
TEST_CASE("STM quest recovery is a distinct present native fact, not a start or reward", "[stm.quests]")
{
    using namespace QuestRecovery;
    REQUIRE(ValidReport(40,"10;20;|1:r:123;",false,false,false));
    REQUIRE_FALSE(ValidReport(0,"10;|1:r:123;",false,false,false));
    REQUIRE_FALSE(ValidReport(40,"",false,false,false));
    REQUIRE_FALSE(ValidReport(40,"10;|1:r:123;",true,false,false));
    REQUIRE_FALSE(ValidReport(40,"10;|1:r:123;",false,true,false));
    REQUIRE_FALSE(ValidReport(40,"10;|1:r:123;",false,false,true));
    REQUIRE(CanRestore(true,false,false,true,false));
    REQUIRE_FALSE(CanRestore(false,false,false,true,false));
    REQUIRE_FALSE(CanRestore(true,true,false,true,false));
    REQUIRE_FALSE(CanRestore(true,false,true,true,false));
    REQUIRE_FALSE(CanRestore(true,false,false,false,false));
    REQUIRE_FALSE(CanRestore(true,false,false,true,true));
    REQUIRE(StartRewardRound(true,false,true,40));
    REQUIRE_FALSE(StartRewardRound(false,false,true,40));
    REQUIRE_FALSE(StartRewardRound(true,true,true,40));
    REQUIRE_FALSE(StartRewardRound(true,false,false,40));
    RequestQuestUpdate req{},copy{};
    req.Id=GameId(1,0x1234);req.Stage=40;req.ClientQuestType=8;req.JournalQuest=true;
    req.Status=RequestQuestUpdate::QuestStateReport;req.Targets="10;20;|1:r:123;";
    Buffer buf(4096);Buffer::Writer w(&buf);req.SerializeRaw(w);Buffer::Reader rd(&buf);copy.DeserializeRaw(rd);
    REQUIRE(copy==req);
    NotifyQuestUpdate msg{},read{};
    msg.Id=req.Id;msg.Stage=req.Stage;msg.ClientQuestType=req.ClientQuestType;msg.JournalQuest=true;
    msg.Status=NotifyQuestUpdate::QuestStateReport;msg.Targets=req.Targets;
    Buffer b2(4096);Buffer::Writer w2(&b2);msg.SerializeRaw(w2);Buffer::Reader rd2(&b2);read.DeserializeRaw(rd2);
    REQUIRE(read==msg);
}

TEST_CASE("STM late repeat targets refresh only the registered native run", "[stm.quests]")
{
    using namespace QuestRecovery;
    REQUIRE(RefreshRepeatTargets(7,7,""));
    REQUIRE(RefreshRepeatTargets(7,7,"2:r:123;"));
    REQUIRE_FALSE(RefreshRepeatTargets(7,8,"2:r:123;"));
    REQUIRE_FALSE(RefreshRepeatTargets(7,7,std::string(MaxTargets+1,'x')));
    REQUIRE_FALSE(MatchingRepeatTargets("",""));
    REQUIRE_FALSE(MatchingRepeatTargets("2:r:123;",""));
    REQUIRE_FALSE(MatchingRepeatTargets("2:r:123;","2:r:124;"));
    REQUIRE(MatchingRepeatTargets("2:r:123;","2:r:123;"));
    // Unknown-target native registration has a real local instance,
    // not a synthesized remote quest or a replayed stage.
    RequestQuestUpdate req{},copy{};
    req.Id=GameId(1,0x1234);req.Status=RequestQuestUpdate::Started;
    req.Repeat=true;req.Instance=7;
    Buffer buf(256);Buffer::Writer w(&buf);req.SerializeRaw(w);Buffer::Reader rd(&buf);copy.DeserializeRaw(rd);
    REQUIRE(copy==req);
}

TEST_CASE("STM local passage waiting is not a native fragment timeout", "[stm.quests]")
{
    using namespace QuestRecovery;
    for(uint16_t stage:{60,70,200})
    {
        REQUIRE(AwaitingLocalPassage(Saarthal,stage,false,false,false,false));
        REQUIRE(AwaitingLocalPassage(Saarthal,stage,false,false,true,false));
        REQUIRE_FALSE(AwaitingLocalPassage(Saarthal,stage,false,false,true,true));
        REQUIRE_FALSE(AwaitingLocalPassage(Saarthal,stage,true,false,false,false));
        REQUIRE_FALSE(AwaitingLocalPassage(Saarthal,stage,false,true,false,false));
    }
    REQUIRE_FALSE(AwaitingLocalPassage(Saarthal,30,false,false,false,false));
    REQUIRE_FALSE(AwaitingLocalPassage(0x1234,60,false,false,false,false));
}

TEST_CASE("STM Saarthal local trap and vision are not ordinary mirrored stages", "[stm.quests]")
{
    using namespace QuestRecovery;
    REQUIRE(LocalPassageStage(Saarthal,40));
    REQUIRE(LocalPassageStage(Saarthal,50));
    REQUIRE_FALSE(LocalPassageStage(Saarthal,30));
    REQUIRE_FALSE(LocalPassageStage(0x1234,40));
    REQUIRE_FALSE(CanMirrorPassage(Saarthal,40,true));
    REQUIRE_FALSE(CanMirrorPassage(Saarthal,50,true));
    REQUIRE(CanMirrorPassage(Saarthal,30,false));
    REQUIRE(CanMirrorPassage(0x1234,40,false));
    for (uint16_t stage:{60,70,200})
    {
        REQUIRE(RequiresLocalPassage(Saarthal,stage));
        REQUIRE_FALSE(CanMirrorPassage(Saarthal,stage,false));
        REQUIRE(CanMirrorPassage(Saarthal,stage,true));
    }
    REQUIRE_FALSE(PassageReady(false,true,true,true,true));
    REQUIRE_FALSE(PassageReady(true,false,true,true,true));
    REQUIRE_FALSE(PassageReady(true,true,false,true,true));
    REQUIRE_FALSE(PassageReady(true,true,true,false,true));
    REQUIRE_FALSE(PassageReady(true,true,true,true,false));
    REQUIRE(PassageReady(true,true,true,true,true));
    REQUIRE_FALSE(StartRewardRound(true,true,true,40));
}

TEST_CASE("STM explicit item names survive wire and distinguish shared instances", "[stm.inventory]")
{
    Inventory::Entry a{},b{},plain{};
    a.BaseId=b.BaseId=plain.BaseId=GameId(1,0x1234);
    a.Count=b.Count=plain.Count=2;
    a.ExtraName="Named blade";b.ExtraName="Another blade";
    REQUIRE(a.ContainsExtraData());
    REQUIRE_FALSE(a.CanBeMerged(b));
    REQUIRE_FALSE(a.CanBeMerged(plain));
    REQUIRE(a.CanBeMerged(a));
    Buffer buf(4096);Buffer::Writer w(&buf);a.Serialize(w);
    Buffer::Reader r(&buf);Inventory::Entry received{};received.Deserialize(r);
    REQUIRE(received==a);
    Inventory current{},incoming{};
    current.Entries={a};incoming.Entries={b};
    REQUIRE(MergeSavedInventory(current,incoming));
    REQUIRE(current.Entries.size()==2);
    auto debit=a;debit.Count=-1;
    REQUIRE(ApplySharedContainerDelta(current,debit)==-1);
    REQUIRE(current.Entries[0].Count==1);
    REQUIRE(current.Entries[1].Count==2);
    auto unknown=a;unknown.ExtraName.clear();unknown.ExtraNameUnresolved=true;
    REQUIRE_FALSE(unknown.CanBeMerged(plain));
    REQUIRE_FALSE(unknown.CanBeMerged(unknown));
    REQUIRE_FALSE(TradeWire::Supported(unknown));
    REQUIRE(TradeWire::Supported(a));
    REQUIRE(ApplySharedContainerDelta(current,unknown)==0);
    incoming.Entries={unknown};auto original=current;
    REQUIRE_FALSE(MergeSavedInventory(current,incoming));
    REQUIRE(current==original);
    a.ExtraName.assign(Inventory::Entry::MaxNameBytes+1,'x');
    REQUIRE_FALSE(a.HasUsableNameData());
    REQUIRE_FALSE(TradeWire::Supported(a));
}

TEST_CASE("STM native merchant stock reset requires the exact known cycle and actual acknowledgement", "[stm.inventory]")
{
    REQUIRE(CanAcceptNativeReset(3,3,true,true,false,false));
    REQUIRE(CanAcceptNativeReset(3,3,true,false,true,false));
    REQUIRE_FALSE(CanAcceptNativeReset(3,3,true,false,false,false));
    REQUIRE_FALSE(CanAcceptNativeReset(3,3,false,false,true,false));
    REQUIRE_FALSE(CanAcceptNativeReset(3,2,true,false,true,false));
    REQUIRE_FALSE(CanAcceptNativeReset(3,3,true,false,true,true));
    REQUIRE_FALSE(CanAcceptNativeReset(0,0,true,false,true,false));
    REQUIRE_FALSE(CanAcceptNativeReset(UINT32_MAX,UINT32_MAX,true,false,true,false));
    REQUIRE(IsNativeResetReply(true,true,false));
    REQUIRE_FALSE(IsNativeResetReply(false,true,false));
    REQUIRE_FALSE(IsNativeResetReply(true,false,false)); // ordinary assignment/broadcast
    REQUIRE_FALSE(IsNativeResetReply(true,true,true)); // catch-up is never a reset reply
    REQUIRE(NativeResetAccepted(3,4,true,true));
    REQUIRE_FALSE(NativeResetAccepted(3,4,false,true));
    REQUIRE_FALSE(NativeResetAccepted(3,5,true,true));
    REQUIRE_FALSE(NativeResetAccepted(3,3,true,true));
    REQUIRE_FALSE(NativeResetAccepted(3,4,true,false));
}

TEST_CASE("STM guard reactions preserve the native participant without copying crime gold", "[encoding.stm.npc]")
{
    using namespace GuardReaction;
    REQUIRE(LocalEvidence(true,false,true,true,40));
    REQUIRE(LocalEvidence(false,true,true,true,40));
    REQUIRE_FALSE(LocalEvidence(false,false,true,true,40));
    REQUIRE_FALSE(LocalEvidence(true,false,false,true,40));
    REQUIRE_FALSE(LocalEvidence(true,false,true,false,40));
    REQUIRE_FALSE(LocalEvidence(true,false,true,true,0));
    REQUIRE_FALSE(LocalEvidence(false,true,true,true,-1));
    REQUIRE(ValidClaimFlags(false,false,true));
    REQUIRE_FALSE(ValidClaimFlags(true,false,true));
    REQUIRE_FALSE(ValidClaimFlags(false,true,true));
    REQUIRE(ProtectsOwner(true,false,false));
    REQUIRE_FALSE(ProtectsOwner(false,false,false));
    REQUIRE_FALSE(ProtectsOwner(true,true,false));
    REQUIRE_FALSE(ProtectsOwner(true,false,true));
    RequestOwnershipClaim claim{},read{};
    claim.ServerId=42;claim.ExpectedOwnershipEpoch=8;claim.NativeGuard=true;
    Buffer b(256);Buffer::Writer w(&b);claim.SerializeRaw(w);Buffer::Reader r(&b);read.DeserializeRaw(r);
    REQUIRE(read==claim);REQUIRE(read.NativeGuard);
    Movement move{},decoded{};move.OwnershipEpoch=9;move.CombatMode=2;move.NativeGuard=true;
    Buffer mb(4096);Buffer::Writer mw(&mb);move.Serialize(mw);Buffer::Reader mr(&mb);decoded.Deserialize(mr);
    REQUIRE(decoded==move);REQUIRE(decoded.NativeGuard);
}


TEST_CASE("STM confirmed solo additions preserve pending credit without exact replacement","[stm.cosave]")
{
    using namespace STMCoSave;
    REQUIRE(AfterLocalMutation(ExactCycle,true)==Restored);
    REQUIRE(AfterLocalMutation(Vendor|ExactCycle,true)==(Vendor|Restored));
    REQUIRE(AfterLocalMutation(Conflict|Restored,true)==(Conflict|Restored));
    REQUIRE(AfterLocalMutation(ExactCycle,false)==(Conflict|Restored));
    REQUIRE(AfterLocalMutation(Corpse|Restored,false)==(Corpse|Restored|Conflict));

    Inventory::Entry ordinary{},added{};
    ordinary.BaseId=GameId(1,0x100);ordinary.Count=3;
    added.BaseId=GameId(1,0x200);added.Count=2;
    Inventory current{},pending{};
    current.Entries={added};pending.Entries={ordinary};
    REQUIRE(MergeSavedInventory(current,pending));
    REQUIRE(PendingInventoryCovered(current,pending));
    Inventory soloAddition{};soloAddition.Entries={added};
    REQUIRE(PendingInventoryCovered(current,soloAddition));
}

TEST_CASE("STM unrelated solo withdrawal does not strand pending common stacks","[stm.cosave]")
{
    using namespace STMCoSave;
    constexpr uint32_t withdrawn=0x01000030,kept=0x01000040,second=0x01000050;
    Bytes bytes;
    Append(bytes,Header{0x01000010,0x01000020,2,ExactCycle});
    Item named{};
    named.Base=kept;named.Count=3;named.Flags=DynamicEnchant;
    named.Effects=1;named.NameBytes=4;
    Append(bytes,named);
    Append(bytes,Effect{withdrawn,1.f,0.f,0,1});
    bytes.insert(bytes.end(),{'N','a','m','e'});
    Item ordinary{};ordinary.Base=second;ordinary.Count=2;
    Append(bytes,ordinary);
    REQUIRE(Valid(bytes));
    REQUIRE(PendingExcludesBase(bytes,withdrawn)); // effect ID is not a base
    REQUIRE_FALSE(PendingExcludesBase(bytes,kept));
    REQUIRE_FALSE(PendingExcludesBase(bytes,second)); // after variable length entry
    REQUIRE_FALSE(PendingExcludesBase(bytes,0));
    REQUIRE_FALSE(PendingExcludesBase(bytes,0xff000001));
    REQUIRE(AfterLocalMutation(ExactCycle,PendingExcludesBase(bytes,withdrawn))==Restored);
    REQUIRE(AfterLocalMutation(ExactCycle,PendingExcludesBase(bytes,kept))==(Restored|Conflict));
    REQUIRE(AfterLocalMutation(Restored|Conflict,PendingExcludesBase(bytes,withdrawn))==(Restored|Conflict));
    auto remapped=bytes;
    REQUIRE(Remap(remapped,[](uint32_t in,uint32_t& out){out=in+0x01000000;return true;}));
    REQUIRE_FALSE(PendingExcludesBase(remapped,second+0x01000000));
    REQUIRE(PendingExcludesBase(remapped,withdrawn+0x01000000));
    bytes.pop_back();
    REQUIRE_FALSE(PendingExcludesBase(bytes,withdrawn));
    Bytes empty;
    Append(empty,Header{0x01000010,0x01000020,0,Restored});
    REQUIRE(Valid(empty));
    REQUIRE(PendingExcludesBase(empty,withdrawn));
    Bytes corpse;
    Append(corpse,Header{0x01000010,0x01000020,0,Corpse});
    Append(corpse,uint32_t{0});
    REQUIRE(Valid(corpse));
    REQUIRE_FALSE(PendingExcludesBase(corpse,withdrawn));
}

TEST_CASE("STM pending co-save local form remapping and bounded validation","[stm.cosave]")
{
    using namespace STMCoSave;
    Bytes empty;
    Append(empty,Header{0x01000010,0x01000020,0,ExactCycle});
    REQUIRE(Valid(empty));
    REQUIRE(Remap(empty,[](uint32_t in,uint32_t& out){out=in+0x1000000;return true;}));
    size_t pos=0;Header h{};
    REQUIRE(Read(empty,pos,h));
    REQUIRE(h.Form==0x02000010);
    REQUIRE(h.Cell==0x02000020);
    REQUIRE(h.Count==0); // present known empty, not missing

    Bytes named;
    Append(named,Header{0x01000010,0x01000020,1,Restored});
    Item item{};
    item.Base=0xfe004123;item.Poison=0x01000200;item.Count=3;
    item.Charge=0;item.Health=1.5f;item.PoisonCount=1;
    item.EnchantCharge=10;item.Soul=2;item.Flags=ChargePresent|DynamicEnchant|Weapon;
    item.Effects=1;item.NameBytes=3;Append(named,item);
    Append(named,Effect{0x01000300,4,0,0,2});
    named.insert(named.end(),{'A','B','C'});
    REQUIRE(Valid(named));
    auto remapped=named;
    REQUIRE(Remap(remapped,[](uint32_t in,uint32_t& out)
    {out=(in>>24)==0xfe?in+0x1000:in+0x1000000;return true;}));
    pos=0;Item actual{};Effect effect{};
    REQUIRE(Read(remapped,pos,h));
    REQUIRE(Read(remapped,pos,actual));
    REQUIRE(Read(remapped,pos,effect));
    REQUIRE(h.Form==0x02000010);
    REQUIRE(actual.Base==0xfe005123);
    REQUIRE(actual.Poison==0x02000200);
    REQUIRE(effect.Form==0x02000300);
    REQUIRE(actual.Count==3);
    REQUIRE(actual.Charge==0);
    REQUIRE(actual.Flags==item.Flags);
    REQUIRE(actual.NameBytes==3);
    REQUIRE(remapped[pos]=='A');

    auto missing=named;
    REQUIRE_FALSE(Remap(missing,[](uint32_t in,uint32_t& out){out=in;return in!=0x01000300;}));
    for(size_t n=0;n<named.size();++n)
    {
        auto cut=named;cut.resize(n);
        REQUIRE_FALSE(Valid(cut));
    }
    auto invalid=named;invalid.push_back(0);REQUIRE_FALSE(Valid(invalid));
    invalid=named;invalid.back()=0;REQUIRE_FALSE(Valid(invalid));
    auto bad=item;bad.Base=0xff000001;invalid=named;Replace(invalid,sizeof(Header),bad);REQUIRE_FALSE(Valid(invalid));
    bad=item;bad.Count=0;invalid=named;Replace(invalid,sizeof(Header),bad);REQUIRE_FALSE(Valid(invalid));
    bad=item;bad.Effects=MaxEffects+1;invalid=named;Replace(invalid,sizeof(Header),bad);REQUIRE_FALSE(Valid(invalid));
    bad=item;bad.Charge=std::numeric_limits<float>::quiet_NaN();invalid=named;Replace(invalid,sizeof(Header),bad);REQUIRE_FALSE(Valid(invalid));
    bad=item;bad.Enchant=0x1234;invalid=named;Replace(invalid,sizeof(Header),bad);REQUIRE_FALSE(Valid(invalid));
}

TEST_CASE("STM stable native drop binding remaps only local FormIDs","[stm.cosave]")
{
    using namespace STMCoSave;
    DropBinding d{0x9ca1fbb21a34b77full,0xff000012u,0xfe004123u,0x01000020u,4};
    REQUIRE(ValidDrop(d));
    REQUIRE(d.Target==NoDropTarget);
    d.Target=0; // confirmed full pickup, native deletion still pending
    REQUIRE(ValidDrop(d));
    const auto token=d.Token;
    REQUIRE(RemapDrop(d,[](uint32_t in,uint32_t& out){out=in>=0xff000000u?in:(in>>24)==0xfe?in+0x1000:in+0x1000000;return true;}));
    REQUIRE(d.Token==token);
    REQUIRE(d.Form==0xff000012u);
    REQUIRE(d.Base==0xfe005123u);
    REQUIRE(d.Cell==0x02000020u);
    REQUIRE(d.Target==0);
    auto bad=d;bad.Target=4;REQUIRE_FALSE(ValidDrop(bad));
    bad=d;bad.Count=0;REQUIRE_FALSE(ValidDrop(bad));
    bad=d;bad.Form=0x01000012u;REQUIRE_FALSE(ValidDrop(bad));
    bad=d;bad.Base=0xff000001u;REQUIRE_FALSE(ValidDrop(bad));
    REQUIRE_FALSE(RemapDrop(d,[](uint32_t in,uint32_t& out){out=in;return in!=0xfe005123u;}));
    REQUIRE(d.Base==0xfe005123u); // failed remap cannot partially replace binding
}

TEST_CASE("STM restored drop report does not represent an inventory change","[encoding.stm.drop]")
{
    RequestInventoryChanges sent{},received{};
    sent.ServerId=12;sent.OwnershipEpoch=3;sent.Item.BaseId=GameId(1,0x1234);
    sent.Ground.Token=0x9ca1fbb21a34b77full;sent.Ground.Cell=GameId(1,0x2345);
    sent.Ground.Position=glm::vec3(100,200,30);sent.Ground.Remaining=3;
    sent.Ground.Motion=LiveDropWire::Restore;
    Buffer b(1024);Buffer::Writer w(&b);sent.SerializeRaw(w);
    Buffer::Reader r(&b);received.DeserializeRaw(r);
    REQUIRE(received==sent);REQUIRE_FALSE(received.Drop);REQUIRE(received.Item.Count==0);
    REQUIRE(received.Ground.Motion==LiveDropWire::Restore);
    REQUIRE(received.Ground.PreviousRemaining==0);
}


TEST_CASE("STM pending corpse format remaps selected native life without changing old container layout","[stm.cosave]")
{
    using namespace STMCoSave;
    Bytes corpse;
    Append(corpse,Header{0x01000010,0x01000020,0,Corpse|Restored});
    Append(corpse,uint32_t{0xfe004123});
    REQUIRE(Valid(corpse));
    REQUIRE(Remap(corpse,[](uint32_t in,uint32_t& out)
    {out=(in>>24)==0xfe?in+0x1000:in+0x1000000;return true;}));
    size_t pos=0;Header h{};uint32_t pick{};
    REQUIRE(Read(corpse,pos,h));REQUIRE(Read(corpse,pos,pick));
    REQUIRE(h.Form==0x02000010);REQUIRE(h.Cell==0x02000020);
    REQUIRE(h.Count==0);REQUIRE(pick==0xfe005123);
    auto missing=corpse;
    REQUIRE_FALSE(Remap(missing,[](uint32_t in,uint32_t& out){out=in;return in!=0xfe005123;}));
    auto invalid=corpse;invalid.pop_back();REQUIRE_FALSE(Valid(invalid));
    h.Flags|=Vendor;invalid=corpse;Replace(invalid,0,h);REQUIRE_FALSE(Valid(invalid));
    h.Flags=Corpse;invalid.clear();Append(invalid,h);Append(invalid,uint32_t{});REQUIRE(Valid(invalid));
    h.Flags=0;Bytes legacy;Append(legacy,h);REQUIRE(Valid(legacy));
}
TEST_CASE("STM corpse snapshot survives a missing network entity","[encoding.stm.corpse]")
{
    NotifyInventorySnapshot sent{},received{};
    sent.CorpseRecovery=true;
    sent.CorpseReference=GameId(1,0x111);
    sent.CorpseCell=GameId(2,0x222);
    sent.CorpsePick=GameId(3,0x333);
    sent.CorpseGeneration=2;sent.CorpseBasis=ObjectData::LiveInventory;
    Buffer b(1024);Buffer::Writer w(&b);sent.SerializeRaw(w);
    Buffer::Reader r(&b);received.DeserializeRaw(r);
    REQUIRE(sent==received);
    REQUIRE(received.ServerId==0);REQUIRE(received.OwnershipEpoch==0);
    REQUIRE(received.CurrentInventory.Entries.empty());
    REQUIRE(received.CorpseReference==sent.CorpseReference);
    REQUIRE(received.CorpseGeneration==2);
}


TEST_CASE("STM native vendor restock requires matching engine generation and marker","[stm.vendor]")
{
    REQUIRE(NativeVendorRestockObserved(0x123,0x123,12,14,true,true,false));
    REQUIRE_FALSE(NativeVendorRestockObserved(0x123,0x123,12,14,false,true,false));
    REQUIRE_FALSE(NativeVendorRestockObserved(0x123,0x123,12,12,true,true,false));
    REQUIRE_FALSE(NativeVendorRestockObserved(0x123,0x123,14,12,true,true,false));
    REQUIRE_FALSE(NativeVendorRestockObserved(0x123,0x124,12,14,true,true,false));
    REQUIRE_FALSE(NativeVendorRestockObserved(0x123,0x123,12,14,true,false,false));
    REQUIRE_FALSE(NativeVendorRestockObserved(0x123,0x123,12,14,true,true,true));
    REQUIRE_FALSE(NativeVendorRestockObserved(0,0,12,14,true,true,false));
}

TEST_CASE("STM native vendor view opens and closes without an inventory assignment","[encoding.stm.vendor]")
{
    for(const GameId id:{GameId(1,0x1234),GameId{}})
    {
        AssignObjectsRequest sent{},received{};
        sent.HasVendorView=true;sent.VendorView=id;
        Buffer b(1024);Buffer::Writer w(&b);sent.SerializeRaw(w);
        Buffer::Reader r(&b);received.DeserializeRaw(r);
        REQUIRE(sent==received);
        REQUIRE(received.Objects.empty());
        REQUIRE(received.HasVendorView);
        REQUIRE(received.VendorView==id);
    }
    AssignObjectsRequest ordinary{},received{};
    Buffer b(1024);Buffer::Writer w(&b);ordinary.SerializeRaw(w);
    Buffer::Reader r(&b);received.DeserializeRaw(r);
    REQUIRE(ordinary==received);REQUIRE_FALSE(received.HasVendorView);
}


TEST_CASE("STM disputed pending stock retires only if native inventory covers every represented stack","[stm.pending]")
{
    Inventory::Entry ordinary{};ordinary.BaseId=GameId(1,0x1234);ordinary.Count=5;
    Inventory::Entry named=ordinary;named.Count=1;named.ExtraName="Named";
    Inventory pending{};pending.Entries={ordinary,named};
    Inventory current=pending;
    REQUIRE(PendingInventoryCovered(current,pending));
    current.Entries[0].Count=2;
    auto split=ordinary;split.Count=4;current.Entries.push_back(split);
    REQUIRE(PendingInventoryCovered(current,pending)); // surplus local property is preserved
    REQUIRE_FALSE(PendingInventoryCovered(pending,current)); // not an equal canonical result
    current.Entries.erase(current.Entries.begin()+1);
    REQUIRE_FALSE(PendingInventoryCovered(current,pending)); // same BaseID is not same named item
    Inventory empty{};
    REQUIRE(PendingInventoryCovered(current,empty)); // no missing positive property
    REQUIRE_FALSE(PendingInventoryCovered(empty,pending));
    auto invalid=ordinary;invalid.Count=-1;pending.Entries.push_back(invalid);
    REQUIRE_FALSE(PendingInventoryCovered(current,pending));
}


TEST_CASE("STM crime package priority requires actual native package and local target","[stm.crime]")
{
    for(uint8_t type:{21,23,34,35})
    {
        REQUIRE(GuardReaction::NativePackageEvidence(type,true));
        REQUIRE_FALSE(GuardReaction::NativePackageEvidence(type,false));
    }
    for(uint8_t type:{0,14,15,28,30,31,255})
        REQUIRE_FALSE(GuardReaction::NativePackageEvidence(type,true));
    REQUIRE(GuardReaction::LocalScope(true,true,true,false,false));
    REQUIRE_FALSE(GuardReaction::LocalScope(true,false,true,false,true)); // different interiors
    REQUIRE(GuardReaction::LocalScope(true,false,true,true,true)); // adjacent loaded exterior
    REQUIRE_FALSE(GuardReaction::LocalScope(true,false,true,true,false)); // out of range
    REQUIRE_FALSE(GuardReaction::LocalScope(true,true,false,true,true)); // different worldspaces
    REQUIRE_FALSE(GuardReaction::LocalScope(false,true,true,true,true)); // detached
    REQUIRE_FALSE(GuardReaction::LocalEvidence(false,false,true,true,1000));
    REQUIRE_FALSE(GuardReaction::LocalEvidence(true,false,true,true,0));
    REQUIRE(GuardReaction::LocalEvidence(true,false,true,true,1));
    REQUIRE(GuardReaction::LocalEvidence(false,true,true,true,1));
    REQUIRE(GuardReaction::ProtectsOwner(true,false,false));
    REQUIRE_FALSE(GuardReaction::ProtectsOwner(false,false,false));
}

TEST_CASE("STM old assignment response does not consume a later native reset","[stm.leveled]")
{
    REQUIRE(UnreportedOwnedReset(true,true,7,0,7));
    REQUIRE_FALSE(UnreportedOwnedReset(true,true,7,7,7));
    REQUIRE_FALSE(UnreportedOwnedReset(true,true,7,0,8));
    REQUIRE_FALSE(UnreportedOwnedReset(false,true,7,0,7));
    REQUIRE_FALSE(UnreportedOwnedReset(true,false,7,0,7));
    REQUIRE_FALSE(UnreportedOwnedReset(true,true,0,0,0));
}

TEST_CASE("STM quest target identity cannot omit an unresolved assigned alias","[stm.quest]")
{
    REQUIRE(QuestRecovery::CanOmitAlias(true,false));
    REQUIRE_FALSE(QuestRecovery::CanOmitAlias(true,true));
    REQUIRE_FALSE(QuestRecovery::CanOmitAlias(false,false));
    REQUIRE_FALSE(QuestRecovery::CanOmitAlias(false,true));
    REQUIRE_FALSE(QuestRecovery::MatchingRepeatTargets("1:r:15;3:l:42;","1:r:16;3:l:42;"));
}

TEST_CASE("STM native quest inventory keeps ambiguous same-base siblings on either side","[stm.quest]")
{
    Inventory local{},peer{};
    Inventory::Entry ordinary{};ordinary.BaseId=GameId(1,0x100);ordinary.Count=2;
    auto original=ordinary;original.Count=1;original.IsQuestItem=true;
    auto other=ordinary;other.BaseId=GameId(1,0x200);
    auto remote=original;remote.BaseId=GameId(2,0x100);
    local.Entries={ordinary,other,original}; // ordinary precedes protected entry
    peer.Entries={remote,ordinary};
    const auto bases=QuestInventory::ProtectedBases(local,&peer);
    REQUIRE(bases.size()==2);
    REQUIRE(QuestInventory::ProtectedBase(bases,ordinary.BaseId));
    REQUIRE(QuestInventory::ProtectedBase(bases,remote.BaseId));
    REQUIRE_FALSE(QuestInventory::ProtectedBase(bases,other.BaseId));
    REQUIRE_FALSE(QuestInventory::ProtectedBase(QuestInventory::ProtectedBases(local),remote.BaseId));
}

TEST_CASE("STM diagnostic correlation packets carry only explicit numeric capture IDs","[encoding.stm]")
{
    RequestDiagnosticCapture request{},read{};
    request.Local=0xABCDEF1234567890ull;request.Enabled=true;
    Buffer b(4096);Buffer::Writer w(&b);request.SerializeRaw(w);
    Buffer::Reader r(&b);read.DeserializeRaw(r);
    REQUIRE(read.Local==request.Local);REQUIRE(read.Enabled);
    NotifyDiagnosticCapture reply{},received{};
    reply.Local=request.Local;reply.Server=0x1234567890ABCDEFull;reply.Player=2;
    Buffer b2(4096);Buffer::Writer w2(&b2);reply.SerializeRaw(w2);
    Buffer::Reader r2(&b2);received.DeserializeRaw(r2);
    REQUIRE(received.Local==reply.Local);REQUIRE(received.Server==reply.Server);REQUIRE(received.Player==reply.Player);
}


TEST_CASE("STM diagnostic transfer packets carry bounded chunks", "[encoding.stm]")
{
    using namespace DiagnosticTransfer;
    RequestDiagnosticTransfer request{},received{};
    auto& p=request.Transfer;
    p.Op=Action::Chunk;p.From=Source::Peer;p.Server=111;p.Local=222;p.Other=333;
    p.Offset=ChunkSize;p.Total=ChunkSize+3;p.Size=3;
    p.Data[0]=0;p.Data[1]=0xFF;p.Data[2]=0x41;
    Buffer b(4096);Buffer::Writer w(&b);request.SerializeRaw(w);
    Buffer::Reader reader(&b);received.DeserializeRaw(reader);
    const auto& q=received.Transfer;
    REQUIRE(q.ValidChunk());REQUIRE(q.Server==111);REQUIRE(q.Local==222);REQUIRE(q.Other==333);
    REQUIRE(q.Offset==ChunkSize);REQUIRE(q.Total==ChunkSize+3);REQUIRE(q.Size==3);
    REQUIRE(q.Data[0]==0);REQUIRE(q.Data[1]==0xFF);REQUIRE(q.Data[2]==0x41);
    NotifyDiagnosticTransfer notice{},reply{};notice.Transfer=p;
    Buffer b2(4096);Buffer::Writer w2(&b2);notice.SerializeRaw(w2);
    Buffer::Reader r2(&b2);reply.DeserializeRaw(r2);
    REQUIRE(reply.Transfer.ValidChunk());REQUIRE(reply.Transfer.Data[1]==0xFF);
    // Truncated bytes must not be interpreted as a complete chunk.
    Buffer shortBuffer(b.GetData(),w.Size()-1);
    Buffer::Reader truncated(&shortBuffer);RequestDiagnosticTransfer malformed;
    malformed.DeserializeRaw(truncated);REQUIRE_FALSE(malformed.Transfer.ValidChunk());
    p.Total=MaxReport+1;
    Buffer b3(4096);Buffer::Writer w3(&b3);request.SerializeRaw(w3);
    Buffer::Reader r3(&b3);received.DeserializeRaw(r3);
    REQUIRE_FALSE(received.Transfer.ValidChunk());
}

TEST_CASE("STM diagnostic transfer requires complementary explicit consent", "[encoding.stm]")
{
    using namespace DiagnosticTransfer;
    Cohort<uint64_t> c;
    c.Join(77,1,100,10,9);c.Join(77,2,200,20,9);
    Packet a;a.Op=Action::Receive;a.Server=77;a.Local=100;a.Peer=20;
    Packet b;b.Op=Action::Share;b.Server=77;b.Local=200;b.Peer=10;
    REQUIRE_FALSE(c.Authorize(1,a));c.Stop(1);c.Stop(2);
    REQUIRE_FALSE(c.Authorize(3,a));
    auto wrong=a;wrong.Peer=21;REQUIRE_FALSE(c.Authorize(1,wrong));
    wrong=a;wrong.Local=200;REQUIRE_FALSE(c.Authorize(1,wrong));
    REQUIRE(c.Authorize(1,a));REQUIRE_FALSE(c.Ready());
    wrong=b;wrong.Op=Action::Receive;REQUIRE_FALSE(c.Authorize(2,wrong));
    REQUIRE(c.Authorize(2,b));REQUIRE(c.Ready());
    REQUIRE(c.Receiver()->Conn==1);REQUIRE(c.Sender()->Conn==2);
    Packet p;p.Server=77;p.Local=100;p.Other=200;REQUIRE(c.Matches(p));
    p.Other=201;REQUIRE_FALSE(c.Matches(p));
    c.Disconnect(2);REQUIRE_FALSE(c.Ready());
    c.Reset(78);c.Join(78,1,100,10,9);c.Join(78,1,100,10,9);REQUIRE(c.Invalid);
    c.Reset(79);c.Join(79,1,100,10,9);c.Stop(1);c.Join(79,2,200,20,9);REQUIRE(c.Invalid);
}

TEST_CASE("STM diagnostic transfer flow has one pending ordered block", "[encoding.stm]")
{
    using namespace DiagnosticTransfer;
    Flow f;
    Packet pull;pull.Op=Action::Pull;pull.From=Source::Peer;
    Packet chunk;chunk.Op=Action::Chunk;chunk.From=Source::Peer;
    chunk.Total=ChunkSize+1;chunk.Size=ChunkSize;
    REQUIRE_FALSE(f.Chunk(chunk));REQUIRE(f.Pull(pull));REQUIRE_FALSE(f.Pull(pull));
    auto wrong=chunk;wrong.Offset=1;REQUIRE_FALSE(f.Chunk(wrong));
    REQUIRE(f.Chunk(chunk));REQUIRE_FALSE(f.Chunk(chunk));
    REQUIRE_FALSE(f.Pull(pull));pull.Offset=ChunkSize;REQUIRE(f.Pull(pull));
    chunk.Offset=ChunkSize;chunk.Size=1;wrong=chunk;wrong.Total=ChunkSize+2;wrong.Size=2;
    REQUIRE_FALSE(f.Chunk(wrong));REQUIRE(f.Chunk(chunk));REQUIRE(f.Current==Source::Server);
    pull.From=Source::Server;pull.Offset=0;REQUIRE(f.Pull(pull));
    chunk.From=Source::Server;chunk.Offset=0;chunk.Total=1;chunk.Size=1;
    REQUIRE(f.Chunk(chunk));REQUIRE(f.Complete);REQUIRE_FALSE(f.Pull(pull));
}
