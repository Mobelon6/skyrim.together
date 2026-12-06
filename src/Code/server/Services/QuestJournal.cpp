#include <GameServer.h>
#include <World.h>
#include <Game/Player.h>
#include <Services/QuestService.h>
#include <Messages/NotifyQuestUpdate.h>
#include <QuestJournalDisk.h>
#include <CampaignReplication.h>
#include <CampaignIdentity.h>
#include <CampaignCheckpoint.h>
#include <Services/CampaignAccess.h>
#include <Messages/RequestCampaignPull.h>
#include <Messages/NotifyCampaignRecord.h>
#include <sstream>
#include <iomanip>
#include <TiltedCore/Filesystem.hpp>
#include <common/RuntimeDirectory.h>
#include <HomeEstateConstruction.h>
#include <QuestRecoveryWitness.h>
#include <cryptopp/hmac.h>
#include <cryptopp/sha.h>
#include <array>
#include <set>

namespace
{
CampaignReplication::Link campaignLink;
CampaignIdentity::Admission admission;
bool admissionLoaded{};
// A missing registry permits only a new private live session, not old receipts.
bool liveRegistration{};
bool unboundLiveSession{};
std::filesystem::path campaignRoot;
std::string recoveryKey;
std::string RecoveryHex(const std::array<CryptoPP::byte,CryptoPP::SHA256::DIGESTSIZE>& bytes)
{
    std::string hex;constexpr char digits[]="0123456789abcdef";
    for(auto byte:bytes) {hex+=digits[byte>>4];hex+=digits[byte&15];}
    return hex;
}
std::string RecoveryHash(std::string_view value)
{
    CryptoPP::SHA256 hash;
    std::array<CryptoPP::byte,CryptoPP::SHA256::DIGESTSIZE> digest{};
    hash.CalculateDigest(digest.data(),reinterpret_cast<const CryptoPP::byte*>(value.data()),value.size());
    return RecoveryHex(digest);
}
std::string SignRecovery(std::string_view body)
{
    CryptoPP::HMAC<CryptoPP::SHA256> hmac(reinterpret_cast<const CryptoPP::byte*>(recoveryKey.data()),recoveryKey.size());
    std::array<CryptoPP::byte,CryptoPP::SHA256::DIGESTSIZE> digest{};
    hmac.CalculateDigest(digest.data(),reinterpret_cast<const CryptoPP::byte*>(body.data()),body.size());
    return RecoveryHex(digest);
}
std::string GameplayPrefix()
{
    // The main server thread owns the journal vectors. Hash new rows once;
    // the disk writer never mutates the vector or the prefix cache.
    static uint64_t campaign{};
    static size_t count{};
    static CampaignJournal::Head previous{};
    static std::string digest;
    const auto& journal=campaignLink.Journal;
    const auto& ops=journal.Operations();
    const auto head=journal.Current();
    if(campaign!=campaignLink.Campaign||digest.empty()||count>ops.size()||
        (count==ops.size()&&previous!=head))
    {
        campaign=campaignLink.Campaign;count=0;digest=RecoveryHash("stm-quest-recovery-v1");
    }
    while(count<ops.size())
    {
        digest=QuestRecoveryWitness::Advance(digest,ops[count],RecoveryHash);
        ++count;
    }
    previous=head;
    return digest;
}
void RecoverWitness(std::string_view value,const CampaignReplication::Pull& pull)
{
    const auto receipt=QuestRecoveryWitness::Decode(value);
    if(!receipt||recoveryKey.empty()||receipt->Campaign!=pull.Campaign) return;
    const auto expected=SignRecovery(receipt->Body());
    unsigned diff{};
    for(size_t i=0;i<expected.size();++i) diff|=static_cast<unsigned char>(expected[i])^static_cast<unsigned char>(receipt->Signature[i]);
    if(diff) return;
    const auto decision=QuestRecoveryWitness::Classify(campaignLink.Journal,*receipt,GameplayPrefix());
    if(decision==QuestRecoveryWitness::Decision::AlreadyRecorded) return;
    if(decision==QuestRecoveryWitness::Decision::Conflict)
    {
        // A later gameplay row may be waiting for its predecessor. Retry via
        // the existing pull; report the unresolved conflict only once.
        static std::set<std::string> reported;
        if(reported.size()<4096&&reported.insert(receipt->Signature).second)
            spdlog::warn("STM recovery witness {}: incompatible or missing preceding gameplay history",receipt->Ordinal);
        return;
    }
    const auto head=campaignLink.Journal.Current();
    const auto result=campaignLink.Journal.AppendDeferred(head,{"quest-progress-"+std::to_string(head.Revision+1),
        "quest-progress-v1",receipt->Payload});
    if(result==CampaignJournal::Result::Accepted)
        spdlog::info("STM restored ordinary quest result {} from participant witness",receipt->Ordinal);
}
}

bool CampaignAccess::InitializeStorage() noexcept
{
    try
    {
#if defined(_WIN32)
        const auto root=RuntimeDirectory::PhysicalExecutableDirectory()/L"Campaigns";
#else
        const auto root=TiltedPhoques::GetPath()/"Campaigns";
#endif
        if (!root.is_absolute()) throw std::runtime_error("campaign storage path is not absolute");
        std::filesystem::create_directories(root);
        if (!std::filesystem::is_directory(root)) throw std::runtime_error("campaign storage is not a directory");
        const auto path=root.u8string();
        spdlog::info("STM server campaign storage: {}",std::string(path.begin(),path.end()));
        campaignRoot=root;
        // Reuse the existing persistent-secret helper. This server-only key
        // is never sent. Signing is optional recovery evidence.
        if(auto key=CampaignIdentity::InstallationSecret(root/"authority-witness")) recoveryKey=*key;
        else spdlog::warn("STM recovery signing unavailable; ordinary quest progress remains live");
        return true;
    }
    catch (const std::exception& e) {spdlog::error("STM server campaign storage initialization failed: {}",e.what());return false;}
    catch (...) {spdlog::error("STM server campaign storage initialization failed");return false;}
}
CampaignReplication::Link& CampaignAccess::Authority() { return campaignLink; }
std::string CampaignAccess::RecoveryPrefix() noexcept
{
    try
    {
        if(recoveryKey.empty()||!campaignLink.Automatic()||!campaignLink.Journal.Ready()) return {};
        return GameplayPrefix();
    }
    catch (...) {return {};}
}
std::string CampaignAccess::MakeRecoveryWitness(std::string_view prior) noexcept
{
    try
    {
        const auto& journal=campaignLink.Journal;
        if(recoveryKey.empty()||!campaignLink.Automatic()||!journal.Ready()||
            !QuestRecoveryWitness::HexDigest(prior)||journal.Operations().empty()) return {};
        const auto& op=journal.Operations().back();
        if(op.Kind!="quest-progress-v1") return {};
        QuestRecoveryWitness::Receipt receipt{campaignLink.Campaign,journal.Current().Revision,std::string(prior),{},op.Payload};
        receipt.Signature=SignRecovery(receipt.Body());
        auto value=receipt.Encode();
        return QuestRecoveryWitness::Decode(value)?value:std::string{};
    }
    catch (...) {return {};}
}
std::optional<CampaignIdentity::Stamp> CampaignAccess::Authenticate(World& world,Player& player,
    const CampaignIdentity::Stamp& requested,std::string_view secret)
{
    using namespace CampaignIdentity;
    using Mode=CampaignReplication::Link::Mode;
    try
    {
        if (!ValidSecret(secret)) return {};
        const bool blank=requested==Stamp{};
        if (!blank&&!Encode(requested)) return {};
        const bool storageReady=!campaignRoot.empty()||InitializeStorage();
        const auto& root=campaignRoot;
        auto authorize=[&](CampaignReplication::Link& link,Admission& members)->std::optional<Stamp>
        {
            Stamp stamp=requested;
            if (blank)
            {
                const auto existing=members.FindSecret(secret);
                // A blank save may join a new campaign, but never silently
                // replace a previously saved participant or merge played worlds.
                // The second participant may join an active campaign; their
                // unstamped ESS starts at genesis and receives normal replay.
                // A known participant cannot replace a saved character with
                // an unmarked ESS. Only a retry before progress is allowed.
                if (existing)
                    for (const auto& op:link.Journal.Operations())
                    {
                        if (op.Kind!=CampaignCheckpoint::Kind) return {};
                        const auto checkpoint=CampaignCheckpoint::Decode(op.Payload);
                        if (!checkpoint||checkpoint->Save.Character==*existing) return {};
                    }
                const auto character=members.RegisterAutomatic(root,link.Campaign,secret);
                const auto genesis=link.Journal.At(0);
                if (!character||!genesis) return {};
                stamp={link.Campaign,*character,*genesis};
            }
            if (!Known(link.Journal,link.Campaign,stamp)||
                !members.Claim(player.GetId(),{stamp.Character,std::string(secret)})) return {};
            return stamp;
        };
        // Normal STR version, password, mod policy and script join checks
        // have already succeeded. Live admission is not proof of old receipts.
        auto authorizeLive=[&](CampaignReplication::Link& link,Admission& members,
            bool mayRegister,bool unbound)->std::optional<Stamp>
        {
            if (blank!=unbound) return {};
            if (!blank&&requested.Campaign!=link.Campaign) return {};
            auto stamp=requested;
            if (blank)
            {
                const auto existing=members.FindSecret(secret);
                const auto character=existing?*existing:RandomId();
                if (!character) return {};
                // Session identity only, no fake durable genesis or ESS stamp.
                stamp={link.Campaign,character,{}};
            }
            const Credential credential{stamp.Character,std::string(secret)};
            const bool claimed=mayRegister?members.ClaimLive(player.GetId(),credential):
                members.Claim(player.GetId(),credential);
            return claimed?std::optional<Stamp>{stamp}:std::nullopt;
        };
        if (campaignLink.Automatic())
        {
            std::vector<uint32_t> disconnected;
            for (const auto& entry:admission.Active())
                if (!world.GetPlayerManager().GetById(entry.first)) disconnected.push_back(entry.first);
            for (const auto id:disconnected) admission.Release(id);
            if (campaignLink.State()==Mode::Ready) return authorize(campaignLink,admission);
            return authorizeLive(campaignLink,admission,liveRegistration,unboundLiveSession);
        }
        // Select the campaign on the first successful connection.
        CampaignReplication::Link candidate;
        Admission members;
        uint64_t id=requested.Campaign;
        if (blank)
        {
            for (unsigned attempt=0;attempt<16;++attempt)
            {
                id=RandomId();
                std::error_code ec;
                if (id&&(!storageReady||!std::filesystem::exists(root/std::to_string(id),ec))) break;
                id=0;
            }
        }
        if (!id) return {};
        const bool opened=storageReady&&candidate.OpenAutomatic(root,true,id,blank);
        const bool registered=storageReady&&members.LoadAutomatic(root,id,blank);
        std::optional<Stamp> stamp;
        if (opened&&registered)
        {
            stamp=authorize(candidate,members);
            // A verifiable existing history or credential conflict is not
            // equivalent to unavailable history. Never bypass it.
            if (!stamp&&!blank) return {};
        }
        if (!stamp)
        {
            const bool knownMembers=!blank&&registered;
            if (!knownMembers&&GameServer::Get()->IsPublicServer()) return {};
            if (!knownMembers) members=Admission{};
            candidate=CampaignReplication::Link{};
            if (!candidate.OpenLiveOnly(id)) return {};
            stamp=authorizeLive(candidate,members,!knownMembers,blank);
            if (!stamp) return {};
            liveRegistration=!knownMembers;
            unboundLiveSession=blank;
            spdlog::warn("STM campaign {}: history unavailable; live session only, protected replay disabled",id);
        }
        campaignLink=std::move(candidate);
        admission=std::move(members);
        admissionLoaded=true;
        HomeEstateConstruction::EnableAutomaticSharedMode();
        spdlog::info("STM campaign {} selected; history {}",id,campaignLink.State()==Mode::Ready?"available":"unavailable");
        return stamp;
    }
    catch (...) {spdlog::error("STM campaign authentication failed");return {};}
}
bool CampaignAccess::Admit(World& world, Player& player, const CampaignIdentity::Stamp& stamp, std::string_view profile, std::string_view secret)
{
    if (Authority().State()!=CampaignReplication::Link::Mode::Ready || profile!=campaignLink.Profile || secret.size()!=64)
        return false;
    if (!admissionLoaded)
    {
        admissionLoaded=admission.Load(campaignLink.Root);
        if (!admissionLoaded) { campaignLink.Fail(); return false; }
    }
    std::vector<uint32_t> disconnected;
    for (const auto& entry:admission.Active())
        if (!world.GetPlayerManager().GetById(entry.first)) disconnected.push_back(entry.first);
    for (auto id:disconnected) admission.Release(id);
    return CampaignIdentity::Known(campaignLink.Journal,campaignLink.Campaign,stamp) &&
        admission.Claim(player.GetId(),{stamp.Character,std::string(secret)});
}
void CampaignAccess::Disconnect(uint32_t connection) { admission.Release(connection); }

uint64_t CampaignAccess::Character(const Player& player)
{
    const auto it=admission.Active().find(player.GetId());
    return it==admission.Active().end()?0:it->second;
}

void QuestService::OnCampaignPull(const PacketEvent<RequestCampaignPull>& event) noexcept
{
    try
    {
        const auto& p=event.Packet;
        if (!p.Nonce || p.Profile.size()>128 || p.Credential.size()!=64 || p.Checkpoint.size()>1024 || p.LearnedWord.size()>1024 || p.AbsorbedDragon.size()>224 || p.PickupClaim.size()>800 || p.QuestReceipt.size()>800) return;
        // A pickup/turn-in decision is a direct authenticated action, not
        // part of periodic history replication. No journal readback is needed.
        if (!p.PickupClaim.empty())
        {
            NotifyCampaignRecord out;
            out.Campaign=p.Campaign;out.Nonce=p.Nonce;
            out.State=static_cast<uint32_t>(CampaignReplication::Status::PickupDecision);
            if (p.Campaign==campaignLink.Campaign&&p.Profile==campaignLink.Profile.c_str()&&
                p.Character&&p.Character==CampaignAccess::Character(*event.pPlayer)&&
                p.Checkpoint.empty()&&p.QuestReceipt.empty())
                out.PickupPermit=CampaignAccess::ReserveQuestPickup(m_world,*event.pPlayer,
                    {p.PickupClaim.data(),p.PickupClaim.size()},p.Nonce);
            event.pPlayer->Send(out);
            return;
        }
        CampaignReplication::Pull pull{p.Campaign,p.Nonce,std::string(p.Profile.data(),p.Profile.size()),{p.Revision,p.Tag}};
        CampaignReplication::Reply reply;
        reply.Campaign=p.Campaign;reply.Nonce=p.Nonce;reply.Base=pull.Base;
        const CampaignIdentity::Stamp stamp{p.Campaign,p.Character,{p.SaveRevision,p.SaveTag}};
        const bool admitted=CampaignAccess::Admit(m_world,*event.pPlayer,stamp,pull.Profile,
            {p.Credential.data(),p.Credential.size()});
        // A connected character already admitted by normal STR checks may
        // learn that history has been suspended. Do not authorize a receipt
        // or disclose rows from a failed authority.
        if (campaignLink.State()==CampaignReplication::Link::Mode::Failed&&
            p.Campaign==campaignLink.Campaign&&pull.Profile==campaignLink.Profile&&
            p.Character&&p.Character==CampaignAccess::Character(*event.pPlayer))
            reply.State=CampaignReplication::Status::LiveOnly;
        else if (admitted && campaignLink.Journal.At(pull.Base.Revision)!=pull.Base)
            reply.State=CampaignReplication::Status::Conflict;
        else if (admitted)
        {
            if (!p.QuestReceipt.empty()&&CampaignIdentity::Known(campaignLink.Journal,campaignLink.Campaign,
                {p.Campaign,p.Character,{p.Revision,p.Tag}}))
            {
                const std::string_view receipt(p.QuestReceipt.data(),p.QuestReceipt.size());
                if(receipt.starts_with(QuestRecoveryWitness::Prefix)) RecoverWitness(receipt,pull);
                else CampaignAccess::ReplayQuestReceipt(m_world,*event.pPlayer,receipt);
            }
            if (!p.Checkpoint.empty())
            {
                const auto record=CampaignCheckpoint::Decode({p.Checkpoint.data(),p.Checkpoint.size()});
                if (record)
                {
                    const auto result=CampaignCheckpoint::Publish(campaignLink.Journal,campaignLink.Campaign,
                        CampaignAccess::Character(*event.pPlayer),*record);
                    const char* outcome=result==CampaignJournal::Result::Committed?"COMMITTED":
                        result==CampaignJournal::Result::Duplicate?"DUPLICATE":"REFUSED";
                    spdlog::info("STM checkpoint authority: campaign {}, character {}, digest {}, result {}, journal_code {}",
                        record->Save.Campaign,record->Save.Character,record->Digest,outcome,static_cast<int>(result));
                    if (result!=CampaignJournal::Result::Committed&&result!=CampaignJournal::Result::Duplicate)
                        spdlog::warn("STM checkpoint refused for character {}",p.Character);
                }
            }
            reply=CampaignReplication::Serve(campaignLink.Journal,campaignLink.Campaign,campaignLink.Profile,pull);
            // Ordinary replication never authorizes a live action.
        }
        NotifyCampaignRecord out;
        out.Campaign=reply.Campaign;out.Nonce=reply.Nonce;out.BaseRevision=reply.Base.Revision;out.BaseTag=reply.Base.Tag;
        out.TargetRevision=reply.Target.Revision;out.TargetTag=reply.Target.Tag;out.Total=reply.Total;
        out.State=static_cast<uint32_t>(reply.State);out.Row=reply.Row.c_str();
        event.pPlayer->Send(out);
    }
    catch (...) {spdlog::error("Campaign replication request failed");}
}
