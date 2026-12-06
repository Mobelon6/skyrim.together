#include <Services/CityHomeClient.h>
#include <TiltedOnlinePCH.h>
#include <World.h>
#include <Services/QuestService.h>
#include <Services/PartyService.h>
#include <Services/TransportService.h>
#include <Events/UpdateEvent.h>
#include <QuestJournalDisk.h>
#include <CampaignReplication.h>
#include <CampaignIdentity.h>
#include <Services/CampaignAccess.h>
#include <Services/CampaignCheckpointClient.h>
#include <UniqueQuestReward.h>
#include <KeywordQuestReward.h>
#include <QuestPhysicalStage.h>
#include <Services/QuestPhysicalStageClient.h>
#include <Services/ScriptedTravelClient.h>
#include <AI/Movement/PlayerControls.h>
#include <Services/QuestRewardClient.h>
#include <Components/BGSKeywordForm.h>
#include <Forms/BGSKeyword.h>
#include <array>
#include <Components.h>
#include <QuestPickupPermit.h>
#include <Messages/RequestInventoryChanges.h>
#include <Messages/RequestInventorySnapshot.h>
#include <Messages/RequestQuestUpdate.h>
#include <Games/Misc/MenuTopicManager.h>
#include <QuestRunMember.h>
#include <tuple>
#include <Events/ActivateEvent.h>
#include <Utils.h>
#include <atomic>
#include <Services/HomeInstance.h>
#include <InventoryEvidence.h>
#include <Forms/TESObjectCELL.h>
#include <Forms/TESWorldSpace.h>
#include <algorithm>
#include <mutex>
#include <map>
#include <Forms/TESQuest.h>
#include <Services/OverlayService.h>
#include <TradeProperties.h>
#include <set>
#include <sstream>
#include <Events/InventoryChangeEvent.h>
#include <Games/Overrides.h>
#include <ExtraData/ExtraCount.h>
#include <ExtraData/ExtraContainerChanges.h>
#include <Forms/TESBoundObject.h>
#include <Misc/BSScript.h>
#include <Misc/GameVM.h>
#include <HomeRegistry.h>

uint32_t NativeUniqueRewardQuest() noexcept;
uint16_t NativeUniqueRewardStage() noexcept;
uint32_t NativeUniqueRewardInstance() noexcept;
#include <HomeSnapshot.h>
#include <HomePermissions.h>
#include <TradeLedger.h>
#include <Services/PapyrusService.h>
#include <PlayerCharacter.h>
#include <Forms/TESGlobal.h>
#include <Games/TES.h>
#include <Interface/UI.h>
#include <cstdlib>
#include <Messages/RequestCampaignPull.h>
#include <Services/LiveDropClient.h>
#include <Messages/AuthenticationRequest.h>
#include <Messages/AuthenticationResponse.h>
#include <Messages/NotifyCampaignRecord.h>
#include <QuestRecoveryWitness.h>
#include <condition_variable>
#include <deque>
#include <thread>

namespace
{
CampaignReplication::Link campaignLink;
std::filesystem::path runtimeRoot;
// Opaque, unconfirmed server receipts are kept beside the existing replica.
// A single background worker reuses QuestJournalDisk's atomic record format.
// It never reads Skyrim memory, modifies ESS or advances the replica cursor.
class RecoveryWitnessWriter
{
    struct Job {std::filesystem::path Root;uint64_t Stream;std::string Value;bool Remove{};};
    std::mutex Mutex;
    std::condition_variable Changed;
    std::deque<Job> Jobs;
    bool Stopping{};
    std::atomic_bool Failed{};
    std::thread Worker;
    void Run()
    {
        using namespace std::chrono_literals;
        std::unique_lock lock(Mutex);
        for(;;)
        {
            Changed.wait(lock,[&]{return Stopping||!Jobs.empty();});
            if(Jobs.empty()) return;
            auto job=std::move(Jobs.front());
            Jobs.pop_front();
            lock.unlock();
            bool ok=false;
            for(unsigned attempt=0;attempt<3&&!ok;++attempt)
            {
                try
                {
                    if(job.Remove)
                    {
                        // Only remove this exact witness after the replica has
                        // durably received its matching authoritative payload.
                        const auto dir=job.Root/std::to_string(job.Stream);
                        std::error_code ec;
                        std::string stored;
                        if(QuestJournalDisk::Read(job.Root,job.Stream,1,stored))
                        {
                            if(stored==job.Value) {std::filesystem::remove(dir/"1.tsv",ec);ok=!ec;}
                        }
                        else ok=!std::filesystem::exists(dir/"1.tsv",ec)&&!ec;
                        if(ok) std::filesystem::remove(dir,ec);
                    }
                    else ok=QuestJournalDisk::Store(job.Root,job.Stream,1,job.Value);
                }
                catch (...) {}
                if(!ok&&attempt<2) std::this_thread::sleep_for(100ms);
            }
            if(!ok) Failed.store(true);
            lock.lock();
        }
    }
public:
    RecoveryWitnessWriter():Worker([this]{Run();}) {}
    ~RecoveryWitnessWriter()
    {
        {std::lock_guard lock(Mutex);Stopping=true;}
        Changed.notify_all();Worker.join();
    }
    bool Push(std::filesystem::path root,uint64_t stream,std::string value,bool remove=false)
    {
        std::lock_guard lock(Mutex);
        if(Jobs.size()>=4096) {Failed.store(true);return false;}
        Jobs.push_back({std::move(root),stream,std::move(value),remove});
        Changed.notify_one();return true;
    }
    bool TakeError(){return Failed.exchange(false);}
};
RecoveryWitnessWriter& WitnessWriter(){static RecoveryWitnessWriter writer;return writer;}
struct PendingRecoveryWitness
{
    QuestRecoveryWitness::Receipt Receipt;
    uint64_t Character{};
};
using RecoveryKey=std::pair<uint64_t,std::string>;
std::map<RecoveryKey,PendingRecoveryWitness> recoveryWitnesses;
size_t recoverySendCursor{};
std::filesystem::path WitnessRoot(uint64_t campaign,uint64_t character)
{return runtimeRoot/std::to_string(campaign)/"pending-quest-recovery"/std::to_string(character);}
void CleanupRecoveryWitnesses(const CampaignIdentity::Stamp& stamp)
{
    for(auto it=recoveryWitnesses.begin();it!=recoveryWitnesses.end();)
    {
        const auto& entry=it->second;
        if(entry.Receipt.Campaign!=stamp.Campaign||entry.Character!=stamp.Character||
            !QuestRecoveryWitness::Recorded(campaignLink.Journal,entry.Receipt))
        {++it;continue;}
        // Preserve the record in memory if the cleanup queue is full.
        if(!WitnessWriter().Push(WitnessRoot(stamp.Campaign,stamp.Character),entry.Receipt.Stream(),entry.Receipt.Encode(),true))
        {++it;continue;}
        it=recoveryWitnesses.erase(it);
    }
}
void LoadRecoveryWitnesses(const CampaignIdentity::Stamp& stamp)
{
    recoverySendCursor=0;
    const auto root=WitnessRoot(stamp.Campaign,stamp.Character);
    std::error_code ec;
    if(std::filesystem::is_directory(root,ec))
    {
        for(const auto& entry:std::filesystem::directory_iterator(root,ec))
        {
            if(ec||recoveryWitnesses.size()>=4096) break;
            uint64_t stream{};
            if(!QuestRecoveryWitness::Number(entry.path().filename().string(),stream)||!stream) continue;
            std::string value;
            if(!QuestJournalDisk::Read(root,stream,1,value)) continue;
            auto receipt=QuestRecoveryWitness::Decode(value);
            if(!receipt||receipt->Stream()!=stream||receipt->Campaign!=stamp.Campaign) continue;
            auto signature=receipt->Signature;
            recoveryWitnesses.try_emplace(RecoveryKey{stamp.Character,std::move(signature)},PendingRecoveryWitness{std::move(*receipt),stamp.Character});
        }
    }
    CleanupRecoveryWitnesses(stamp);
}
std::string automaticSecret;
CampaignIdentity::Stamp authRequested{};
uint64_t authEpoch{};
std::atomic<uint64_t> automaticEpoch{};
CampaignReplication::Pull pending;
CampaignIdentity::Stamp pendingSave;
uint64_t pendingLoadEpoch{};
std::chrono::steady_clock::time_point pendingDeadline{};
std::mutex checkpointLoadMutex;
std::string loadedDigest;
bool confirmedLoad{};
std::atomic<uint64_t> dragonLoadEpoch{1};
std::map<std::string,CampaignCheckpoint::Record> checkpointOutbox;
std::string LoadedDigest()
{
    std::lock_guard lock(checkpointLoadMutex);
    return confirmedLoad?loadedDigest:std::string{};
}
bool saveWarning{};
uint64_t nonce{};
std::chrono::steady_clock::time_point nextPull{};
bool SaveWorldReady()
{
    auto* ui = UI::Get();
    if (!ui)
        return false;

    static const BSFixedString main("Main Menu"), loading("Loading Menu");
    if (ui->GetMenuOpen(main) || ui->GetMenuOpen(loading))
        return false;

    auto* player = PlayerCharacter::Get();
    return player && player->parentCell && player->GetNiNode() && !player->IsDead();
}
std::optional<CampaignIdentity::Credential> ActiveCredential()
{
    if (!campaignLink.Automatic() || !authRequested.Character || automaticSecret.empty()) return {};
    return CampaignIdentity::Credential{authRequested.Character,automaticSecret};
}
std::optional<CampaignIdentity::Fields> NativeIdentityFields(TESGlobal* (&fields)[CampaignIdentity::FieldCount])
{
    using namespace CampaignIdentity;
    if (!SaveWorldReady()) return {};
    auto* manager=ModManager::Get();
    auto* plugin=manager?manager->GetByName("SkyrimCoopTrade.esp"):nullptr;
    if (!plugin||!plugin->IsLoaded()) return {};
    Fields values{};
    for (unsigned i=0;i<FieldCount;++i)
    {
        auto* f=TESForm::GetById(plugin->GetFormId(0x804+i));
        if (!f||static_cast<unsigned>(f->formType)!=9) return {};
        fields[i]=static_cast<TESGlobal*>(f);values[i]=fields[i]->f;
    }
    return values;
}
std::optional<CampaignIdentity::Stamp> ReadSave(const CampaignIdentity::Credential& credential)
{
    using namespace CampaignIdentity;
    TESGlobal* fields[FieldCount]{};
    const auto native=NativeIdentityFields(fields);
    if (!native) return {};
    auto values=*native;
    Stamp stamp;
    if (Decode(values,stamp)!=SaveState::Valid || stamp.Campaign!=campaignLink.Campaign || stamp.Character!=credential.Character)
        return {};
    return stamp;
}
}

void CampaignAccess::SetRuntimeRoot(std::filesystem::path root){runtimeRoot=std::move(root);}
const std::filesystem::path& CampaignAccess::RuntimeRoot() noexcept{return runtimeRoot;}
bool CampaignAccess::Automatic(){return automaticEpoch.load(std::memory_order_acquire)==dragonLoadEpoch.load(std::memory_order_acquire)&&campaignLink.Automatic();}
bool CampaignAccess::PrepareAuthentication(World& world,AuthenticationRequest& request) noexcept
{
    using namespace CampaignIdentity;
    try
    {
        if (world.IsLoadingSave()) return false;
        const auto path=runtimeRoot.u8string();
        spdlog::info("STM client campaign storage: {}",std::string(path.begin(),path.end()));
        TESGlobal* fields[FieldCount]{};
        const auto native=NativeIdentityFields(fields);
        if (!native) return false;
        Stamp stamp;
        const auto state=Decode(*native,stamp);
        if (state==SaveState::Invalid) return false;
        if (state==SaveState::Empty)
        {
            // An unbound legacy wallet must not be merged into a new campaign.
            auto* plugin=ModManager::Get()->GetByName("SkyrimCoopTrade.esp");
            for (unsigned i=0;i<4;++i)
            {
                auto* f=TESForm::GetById(plugin->GetFormId(0x800+i));
                if (!f||static_cast<unsigned>(f->formType)!=9||static_cast<TESGlobal*>(f)->f!=0.f) return false;
            }
        }
        auto secret=InstallationSecret(runtimeRoot);
        if (!secret)
        {
            // Do not overwrite a corrupt credential. A verified old server
            // registry still rejects an unknown key; no durable replay is
            // authorized by a new process-local key.
            secret=ValidSecret(automaticSecret)?automaticSecret:RandomSecret();
            spdlog::warn("STM local campaign credential unavailable; using process-local live credential");
        }
        const bool sameWorld=Automatic()&&campaignLink.Campaign==stamp.Campaign&&authRequested.Character==stamp.Character;
        const bool exactEss=state==SaveState::Valid&&LiveDropClient::PrepareLoadedOriginals(runtimeRoot,stamp,LoadedDigest());
        if (sameWorld||exactEss)
        {
            request.DropTokens=LiveDropClient::KnownTokens();
            request.DropOriginalTokens=LiveDropClient::KnownOriginalTokens();
        }
        authRequested=stamp;
        authEpoch=dragonLoadEpoch.load(std::memory_order_acquire);
        automaticSecret=*secret;
        request.CampaignSave=stamp;request.CampaignSecret=secret->c_str();
        return true;
    }
    catch (...) {return false;}
}
bool CampaignAccess::AcceptAuthentication(World& world,const AuthenticationResponse& reply) noexcept
{
    using namespace CampaignIdentity;
    try
    {
        if (world.IsLoadingSave()||authEpoch!=dragonLoadEpoch.load(std::memory_order_acquire)||
            !ValidSecret(automaticSecret)) return false;
        TESGlobal* fields[FieldCount]{};
        const auto native=NativeIdentityFields(fields);
        if (!native) return false;
        Stamp current;
        const auto state=Decode(*native,current);
        if (state==SaveState::Invalid||current!=authRequested) return false;
        const auto& stamp=reply.CampaignSave;
        if (!stamp.Campaign||!stamp.Character) return false;
        if (state==SaveState::Valid&&stamp!=current) return false;
        if (state==SaveState::Empty)
        {
            if (reply.HistoryAvailable)
            {
                if (!Encode(stamp)||stamp.Applied.Revision!=0) return false;
            }
            else if (stamp.Applied!=CampaignJournal::Head{}) return false;
        }
        CampaignReplication::Link candidate;
        bool history=reply.HistoryAvailable;
        if (history)
        {
            if (!candidate.OpenAutomatic(runtimeRoot,false,stamp.Campaign,false))
            {
                std::error_code ec;
                const bool existing=std::filesystem::exists(runtimeRoot/std::to_string(stamp.Campaign)/"replica"/std::to_string(stamp.Campaign),ec);
                history=!ec&&!existing&&candidate.OpenAutomatic(runtimeRoot,false,stamp.Campaign,true);
            }
            if (history)
            {
                const auto known=candidate.Journal.At(stamp.Applied.Revision);
                if (known&&*known!=stamp.Applied) history=false;
                if (state==SaveState::Empty&&!Known(candidate.Journal,stamp.Campaign,stamp)) history=false;
            }
        }
        if (!history)
        {
            candidate=CampaignReplication::Link{};
            if (!candidate.OpenLiveOnly(stamp.Campaign)) return false;
            spdlog::warn("STM campaign {}: history unavailable; continuing live without protected replay",stamp.Campaign);
        }
        if (state==SaveState::Empty&&reply.HistoryAvailable)
        {
            // Only a server-confirmed real genesis is written to an empty ESS.
            // A local replica error does not invalidate server identity.
            const auto encoded=Encode(stamp);
            const auto* method=world.ctx().at<PapyrusService>().Get("GlobalVariable","SetValue");
            if (!encoded||!method) return false;
            PapyrusFunction<void,TESGlobal,float> set(method);
            for (unsigned i=0;i<FieldCount;++i) set(fields[i],(*encoded)[i]);
            const auto after=NativeIdentityFields(fields);
            if (!after||Decode(*after,current)!=SaveState::Valid||current!=stamp) return false;
        }
        campaignLink=std::move(candidate);
        // Loading these small records is a reconnect operation, not a
        // per-frame game action. Failure does not invalidate the ESS.
        if (history)
        {
            try {LoadRecoveryWitnesses(stamp);}
            catch (...) {spdlog::warn("STM could not load local quest recovery witnesses");}
        }
        authRequested=stamp;
        pending={};pendingSave={};nextPull={};
        automaticEpoch.store(authEpoch,std::memory_order_release);
        HomeEstateConstruction::EnableAutomaticSharedMode();
        for (const auto& status:reply.DropStatus)
            LiveDropClient::ApplyPickup(status.Token,status.Remaining);
        spdlog::info("STM campaign {} connected; character {}; history {}",stamp.Campaign,stamp.Character,history?"available":"unavailable");
        return true;
    }
    catch (...) {return false;}
}
CampaignReplication::Link::Mode CampaignAccess::Mode()
{
    if (campaignLink.Automatic()&&!Automatic()) return CampaignReplication::Link::Mode::Disabled;
    return campaignLink.State();
}
bool CampaignAccess::GameReady() { return SaveWorldReady(); }
void CampaignAccess::RememberRecoveryWitness(World& world,std::string_view value) noexcept
{
    try
    {
        if(world.IsLoadingSave()||!Automatic()||Mode()!=CampaignReplication::Link::Mode::Ready) return;
        auto receipt=QuestRecoveryWitness::Decode(value);
        // Authentication already verified the ESS identity with the server.
        // A freshly connected replica can still be behind that ESS. Do not
        // discard signed, opaque recovery evidence during that catch-up.
        // This only stores evidence; it never authorizes an item or a stage.
        const auto credential=ActiveCredential();
        const auto stamp=credential?ReadSave(*credential):std::nullopt;
        if(!receipt||!stamp||*stamp!=authRequested||stamp->Campaign!=receipt->Campaign||
            QuestRecoveryWitness::Recorded(campaignLink.Journal,*receipt)) return;
        const RecoveryKey key{stamp->Character,receipt->Signature};
        if(recoveryWitnesses.contains(key)) return;
        if(recoveryWitnesses.size()>=4096) {spdlog::warn("STM recovery witness memory full");return;}
        const auto stream=receipt->Stream();
        recoveryWitnesses.emplace(key,PendingRecoveryWitness{std::move(*receipt),stamp->Character});
        WitnessWriter().Push(WitnessRoot(stamp->Campaign,stamp->Character),stream,std::string(value));
    }
    catch (...) {spdlog::warn("STM could not retain recovery witness");}
}
uint32_t CampaignAccess::HomeScope(uint64_t campaign,uint64_t character,std::string_view root)
{
    if (Mode()!=CampaignReplication::Link::Mode::Ready || campaign!=campaignLink.Campaign) return 0;
    auto key=TradeProperties::DecodeForm(root);
    if (!key) return 0;
    auto home=HomeRegistry::Find(campaignLink.Journal,character,*key);
    return home?home->Slot:0;
}

std::optional<std::string> CampaignAccess::HomeBaseline(uint64_t campaign,uint32_t slot)
{
    if (Mode()!=CampaignReplication::Link::Mode::Ready || campaign!=campaignLink.Campaign) return {};
    try
    {
        TradeLedger view(campaignLink.Journal,campaign);
        auto state=view.HomeState(slot);
        if (state) return state->Encode();
    }
    catch (...) {}
    return {};
}

std::optional<std::vector<HomePlacement::Stack>> CampaignAccess::HomePlacements(uint64_t campaign,uint32_t slot)
{
    if (Mode()!=CampaignReplication::Link::Mode::Ready || campaign!=campaignLink.Campaign ||
        !slot || slot>HomeRegistry::MaxSlot) return {};
    try
    {
        TradeLedger view(campaignLink.Journal,campaign);
        if (!view.HomeState(slot)) return {};
        return view.Placed(slot);
    }
    catch (...) {return {};}
}
std::optional<std::vector<HomePlacement::Stack>> CampaignAccess::WorldPlacements(uint64_t campaign,const TradeProperties::FormKey& cell)
{
    if (Mode()!=CampaignReplication::Link::Mode::Ready||campaign!=campaignLink.Campaign||!cell.Valid()) return {};
    try
    {
        // Update reads at frame cadence; replay the durable ledger only
        // when the journal head, selected campaign or current cell changes.
        static uint64_t cachedCampaign{};
        static CampaignJournal::Head cachedHead{};
        static std::string cachedCell;
        static std::optional<std::vector<HomePlacement::Stack>> cached;
        const auto head=campaignLink.Journal.Current();
        const auto cellKey=cell.Encode();
        if (cached&&cachedCampaign==campaign&&cachedHead==head&&cachedCell==cellKey) return cached;
        TradeLedger view(campaignLink.Journal,campaign);
        auto stacks=view.WorldPlaced(cell);
        cachedCampaign=campaign;cachedHead=head;cachedCell=cellKey;
        cached=std::move(stacks);
        return cached;
    }
    catch (...) {return {};}
}
bool CampaignAccess::HomeCanModify(uint64_t campaign,uint32_t slot,uint64_t character)
{
    return Mode()==CampaignReplication::Link::Mode::Ready && campaign==campaignLink.Campaign &&
        HomePermissions::Effective(campaignLink.Journal,slot,character)==HomePermissions::Right::Modify;
}

std::optional<HomeEstateConstruction::Record> CampaignAccess::SharedEstateConstruction(uint64_t campaign,const std::string& plot)
{
    if (Mode()!=CampaignReplication::Link::Mode::Ready||campaign!=campaignLink.Campaign) return {};
    return HomeEstateConstruction::ReadShared(campaignLink.Journal,plot);
}
std::optional<HomeCityPurchase::State> CampaignAccess::CityHome(uint64_t campaign,uint32_t cell)
{
    if (Mode()!=CampaignReplication::Link::Mode::Ready||campaign!=campaignLink.Campaign) return {};
    return HomeCityPurchase::Read(campaignLink.Journal,cell);
}

std::optional<HomeRoomChoice::State> CampaignAccess::RoomChoice(uint64_t campaign,const HomeRoomChoice::Room& room)
{
    if(Mode()!=CampaignReplication::Link::Mode::Ready||campaign!=campaignLink.Campaign)return {};
    return HomeRoomChoice::Read(campaignLink.Journal,room);
}

std::optional<HomeLumber::State> CampaignAccess::Lumber(uint64_t campaign)
{
    if(Mode()!=CampaignReplication::Link::Mode::Ready||campaign!=campaignLink.Campaign)return {};
    return HomeLumber::Read(campaignLink.Journal);
}
bool CampaignAccess::NativeSharedCityHome(uint32_t cell)
{
    if(Mode()!=CampaignReplication::Link::Mode::Ready||!HomeEstateConstruction::SharedMode())return false;
    return HomeCityPurchase::NativeContainerRoute(campaignLink.Journal,cell);
}

bool CampaignAccess::NativeSharedEstateRoom(const TradeProperties::FormKey& room)
{
    if(Mode()!=CampaignReplication::Link::Mode::Ready||!HomeEstateConstruction::SharedMode())return false;
    const auto* plot=HomeSharedStorage::NativeEstate(room);
    return plot&&HomeSharedStorage::NativeEstateRoute(campaignLink.Journal,plot->Cell);
}

bool CampaignAccess::NativeSharedStorage(const HomeSharedStorage::Address& address)
{
    return Mode()==CampaignReplication::Link::Mode::Ready&&HomeEstateConstruction::SharedMode()&&
        HomeSharedStorage::Route(campaignLink.Journal,address);
}

bool CampaignAccess::NativeEstateStorage(const HomeSharedStorage::Address& address,const TradeProperties::FormKey& room,
                                         const TradeProperties::FormKey& base,bool registered)
{
    if(Mode()!=CampaignReplication::Link::Mode::Ready||!HomeEstateConstruction::SharedMode())return false;
    const auto& j=campaignLink.Journal;
    return registered?HomeSharedStorage::Recorded(j,address):HomeSharedStorage::CanOpen(j,address,room,&base);
}

bool CampaignAccess::TradeEnabled()
{
    using Mode=CampaignReplication::Link::Mode;
    return CampaignAccess::Mode()==Mode::Ready;
}
bool CampaignAccess::ConfirmReceipt(World& world,uint64_t stream,uint64_t savedStream,uint32_t cursor,
                                     uint32_t receipt,std::string_view plugin,uint32_t base,int count,int64_t before,std::string_view variant,uint32_t rescueFall)
{
    try
    {
        const auto identity=Current(world);
        if (!identity || stream!=identity->Save.Campaign) return false;
        TradeLedger view(campaignLink.Journal,stream);
        // OnTrade has already checked the authenticated campaign/character.
        // Automatic servers send Receipt only from the committed TradeLedger.
        // Use that confirmation directly while the replica catches up; an
        // already replicated conflicting row still rejects the operation.
        const auto user=std::to_string(identity->Save.Character);
        const auto item=std::string(plugin),properties=std::string(variant);
        const bool replicated=view.MatchesReceipt(user,savedStream,cursor,receipt,item,base,count,before,properties,rescueFall);
        if (replicated) return true;
        nextPull={};
        return Automatic()&&view.AcceptServerReceipt(user,savedStream,cursor,receipt,item,base,count,before,properties,rescueFall);
    }
    catch (...) { return false; }
}
std::optional<CampaignAccess::Identity> CampaignAccess::LocalIdentity(World& world)
{
    if (Mode()!=CampaignReplication::Link::Mode::Ready) return {};
    const auto credential=ActiveCredential();
    const auto stamp=credential ? ReadSave(*credential) : std::nullopt;
    if (!stamp || !CampaignIdentity::Known(campaignLink.Journal,campaignLink.Campaign,*stamp)) return {};
    return Identity{*stamp,*credential,campaignLink.Profile};
}
std::optional<CampaignAccess::Identity> CampaignAccess::Current(World& world)
{
    if (!world.GetTransport().IsOnline()) return {};
    return LocalIdentity(world);
}
uint32_t CampaignAccess::HomeContainerState(uint64_t campaign,uint32_t slot,std::string_view reference)
{
    if (Mode()!=CampaignReplication::Link::Mode::Ready || campaign!=campaignLink.Campaign) return 2;
    auto b=HomeSnapshot::Read(campaignLink.Journal,slot);
    if (b.State==HomeSnapshot::Status::Missing) return 0;
    if (b.State!=HomeSnapshot::Status::Ready) return 2;
    auto state=HomeSnapshot::Decode(b.Bytes);
    if (!state) return 2;
    for (const auto& r:state->Refs)
    {
        if (r.Key.Encode()!=reference) continue;
        if (r.Inventory==1 || r.Inventory==3) return 1;
        if (HomeSnapshot::LooseType(r.Type) && r.Inventory==0) return 3;
    }
    return 2;
}

namespace
{
// Reuse the campaign journal, pull and existing progress window. A native
// quest grant is deferred only for an explicitly catalogued reward.
std::atomic<uint64_t> uniqueRewardEpoch{};
std::map<uint32_t,uint32_t> uniqueRewardChoices;
TESGlobal* UniqueRewardField(const UniqueQuestReward::Entry& entry)
{
    auto* mods=ModManager::Get();
    auto* plugin=mods?mods->GetByName("SkyrimCoopTrade.esp"):nullptr;
    auto* form=plugin&&plugin->IsLoaded()?TESForm::GetById(plugin->GetFormId(entry.Receipt)):nullptr;
    return form&&static_cast<unsigned>(form->formType)==9?static_cast<TESGlobal*>(form):nullptr;
}
bool SetUniqueRewardField(World& world,const UniqueQuestReward::Entry& entry,float value)
{
    auto* field=UniqueRewardField(entry);
    const auto* setter=world.ctx().at<PapyrusService>().Get("GlobalVariable","SetValue");
    if (!field||!setter) return false;
    PapyrusFunction<void,TESGlobal,float> set(setter);set(field,value);
    return field->f==value;
}
void SendUniqueReward(World& world,const CampaignIdentity::Stamp& stamp,RequestCampaignPull& request)
{
    if (!request.QuestReceipt.empty()||!world.GetPartyService().IsInParty()) return;
    for (const auto& entry:UniqueQuestReward::Catalog)
    {
        const auto state=UniqueQuestReward::Read(campaignLink.Journal.Operations(),entry.Quest);
        if (!state||state->Recipient) continue;
        if (state->Item==entry.Item&&state->Source==stamp.Character)
        {
            const auto selection=uniqueRewardChoices.find(entry.Item);
            if (selection!=uniqueRewardChoices.end())
            {
                const auto& members=world.GetPartyService().GetPartyMembers();
                if (std::find(members.begin(),members.end(),selection->second)!=members.end()||
                    selection->second==world.GetTransport().GetLocalPlayerId())
                    request.QuestReceipt=("reward-choice "+std::to_string(entry.Item)+" "+std::to_string(selection->second)).c_str();
                else uniqueRewardChoices.erase(selection);
                if (!request.QuestReceipt.empty()) return;
            }
        }
        else if (!state->Item&&UniqueQuestReward::StageSource(campaignLink.Journal.Operations(),entry)==stamp.Character)
        {
            const auto* field=UniqueRewardField(entry);
            if (field&&field->f==1.f)
            {
                request.QuestReceipt=("reward-offer "+std::to_string(entry.Item)).c_str();
                return;
            }
        }
    }
}
std::string RewardPeerName(World& world,uint32_t peer)
{
    auto view=world.view<PlayerComponent,FormIdComponent>();
    for (auto entity:view)
        if (view.get<PlayerComponent>(entity).Id==peer)
            if (auto* actor=Cast<Actor>(TESForm::GetById(view.get<FormIdComponent>(entity).Id));actor&&actor->baseForm)
                if (const auto* name=actor->baseForm->GetName();name&&*name) return name;
    // The existing player list carries account names, not guaranteed actor names.
    const auto& players=world.GetPartyService().GetPlayers();
    const auto it=players.find(peer);
    return it!=players.end()?std::string(it.value().data(),it.value().size())+" (сетевое имя)":"Участник группы";
}
void UpdateUniqueRewards(World& world,const CampaignIdentity::Stamp& stamp)
{
    uniqueRewardEpoch.store(0,std::memory_order_release);
    if (!world.GetTransport().IsOnline()||!world.GetPartyService().IsInParty()||world.IsLoadingSave()||!SaveWorldReady()) return;
    auto* player=PlayerCharacter::Get();
    if (!player) return;
    const auto epoch=dragonLoadEpoch.load(std::memory_order_acquire);
    const auto own=world.GetTransport().GetLocalPlayerId();
    uint32_t peer{};
    for (auto id:world.GetPartyService().GetPartyMembers())
        if (id&&id!=own) {if (peer&&peer!=id) return;peer=id;}
    // Legacy receipt recovery below is independent of new keyword observations.
    // Readiness is the confirmed full journal prefix for this loaded campaign.
    uniqueRewardEpoch.store(own&&peer?epoch:0,std::memory_order_release);
    for (const auto& entry:UniqueQuestReward::Catalog)
    {
        const auto state=UniqueQuestReward::Read(campaignLink.Journal.Operations(),entry.Quest);
        if (!state||state->Item!=entry.Item) continue;
        auto* field=UniqueRewardField(entry);
        if (!field) continue;
        if (state->Recipient)
        {
            uniqueRewardChoices.erase(entry.Item);
            if (field->f==2.f) continue;
            if (state->Recipient!=stamp.Character)
            {SetUniqueRewardField(world,entry,2.f);continue;}
            auto* item=Cast<TESBoundObject>(TESForm::GetById(entry.Item));
            if (!item) continue;
            // A previously obtained native item is not granted a second time.
            if (player->GetItemCountInInventory(item)==0)
                player->AddObjectToContainer(item,nullptr,1,nullptr);
            if (player->GetItemCountInInventory(item)>0)
                SetUniqueRewardField(world,entry,2.f);
            continue;
        }
        if (!own||!peer||state->Source!=stamp.Character||uniqueRewardChoices.contains(entry.Item)) continue;
        auto* item=TESForm::GetById(entry.Item);
        if (!item) continue;
        const auto* name=item->GetName();
        const auto* self=player->baseForm?player->baseForm->GetName():nullptr;
        const auto other=RewardPeerName(world,peer);
        const auto form=entry.Item,quest=entry.Quest;
        const auto character=stamp.Character,campaign=stamp.Campaign;
        auto needed=[epoch,form,quest,character,campaign,peer]{
            if (epoch!=dragonLoadEpoch.load(std::memory_order_acquire)||campaign!=campaignLink.Campaign||
                uniqueRewardChoices.contains(form)||!World::Exists()) return false;
            auto& w=World::Get();
            if (!w.GetTransport().IsOnline()||!w.GetPartyService().IsInParty()||w.IsLoadingSave()) return false;
            const auto& members=w.GetPartyService().GetPartyMembers();
            if (std::find(members.begin(),members.end(),peer)==members.end()) return false;
            const auto state=UniqueQuestReward::Read(campaignLink.Journal.Operations(),quest);
            return state&&state->Item==form&&state->Source==character&&!state->Recipient;
        };
        world.GetOverlayService().QueueRewardChoice(form,name?name:"Уникальная награда",
            self&&*self?self:"Ваш персонаж",other,
            [form,own,peer](bool chooseSelf){uniqueRewardChoices[form]=chooseSelf?own:peer;nextPull={};},needed);
    }
}

struct DeferredQuestPickup
{
    QuestPickupPermit::Claim Claim;
    uint32_t Form{},QuestForm{},Instance{},Cell{};
    uint64_t Character{},Nonce{},Epoch{};
    uint32_t Connection{};
    uint8_t Unk{};
    char DefaultProcessing{};
    std::chrono::steady_clock::time_point Deadline{};
};
std::optional<DeferredQuestPickup> deferredQuestPickup;

std::string StablePickupKey(uint32_t id)
{
    std::vector<InventoryEvidence::PluginSlot> slots;
    auto* mods=ModManager::Get();
    if (!mods) return {};
    for (const auto* mod:mods->mods)
    {
        if (!mod||!mod->IsLoaded()) continue;
        const auto* end=std::find(mod->filename,mod->filename+sizeof(mod->filename),'\0');
        if (end!=mod->filename+sizeof(mod->filename))
            slots.push_back({mod->GetId(),mod->IsLite(),std::string(mod->filename,end)});
    }
    const auto stable=InventoryEvidence::Resolve(id,slots);
    if (!stable) return {};
    const TradeProperties::FormKey key{stable->Plugin,stable->Local};
    return key.Valid()?key.Encode():std::string{};
}
// Q-13 native-first observation. No grants are suppressed, no new
// per-item ESS fields. Only a verified native duplicate may be debited.
namespace KR=KeywordQuestReward;
struct KeywordObservation
{
    KR::Key Key;
    uint32_t Quest{},Item{},Instance{},ObservedRevision{},Selection{};
    uint64_t Epoch{},Version{},Character{},Campaign{};
    bool FragmentDone{},Debited{},LegacyEligible{};
    uint64_t ReadyToken{};
    std::chrono::steady_clock::time_point NextLiveSend{};
};
std::map<std::string,KeywordObservation> keywordObservations;
std::map<std::string,KR::LiveStage> liveRewardStages;
std::set<std::tuple<uint32_t,uint32_t,uint16_t>> completedRewardStages;
std::pair<uint32_t,uint32_t> liveRewardPair{};
std::atomic<uint64_t> liveRewardEpoch{};
void ResetKeywordRewards();
std::optional<CampaignIdentity::Stamp> RefreshLiveRewardSession(World& world)
{
    uint32_t own{},peer{};
    if (CampaignAccess::Automatic()&&world.GetTransport().IsOnline()&&
        world.GetPartyService().IsInParty()&&!world.IsLoadingSave()&&SaveWorldReady())
    {
        own=world.GetTransport().GetLocalPlayerId();
        for (auto id:world.GetPartyService().GetPartyMembers())
            if (id&&id!=own) {if (peer&&peer!=id) {peer=0;break;}peer=id;}
    }
    const auto epoch=dragonLoadEpoch.load(std::memory_order_acquire);
    const auto pair=std::pair{own,peer};
    if (!own||!peer||!authRequested.Campaign||!authRequested.Character)
    {
        if (liveRewardPair.first||liveRewardEpoch.load(std::memory_order_acquire)) ResetKeywordRewards();
        return {};
    }
    if (pair!=liveRewardPair||liveRewardEpoch.load(std::memory_order_acquire)!=epoch)
    {
        ResetKeywordRewards();
        liveRewardPair=pair;
        liveRewardEpoch.store(epoch,std::memory_order_release);
    }
    // Authentication supplied this current-world identity, even with no
    // history and no durable stamp for a newly started game.
    return authRequested;
}
KR::LiveStage* LiveRewardTicket(const KR::Key& key)
{
    const auto it=liveRewardStages.find(KR::StageKey(key.Quest,key.Stage));
    return it==liveRewardStages.end()?nullptr:&it->second;
}
std::mutex rewardVersionMutex;
std::map<uint32_t,uint64_t> rewardVersions;
uint64_t rewardVersionCounter{};
thread_local unsigned rewardAddDepth{};
uint64_t TrackRewardVersion(uint32_t id)
{
    std::lock_guard lock(rewardVersionMutex);
    auto version=++rewardVersionCounter;
    rewardVersions[id]=version;
    return version;
}
bool CurrentRewardVersion(uint32_t id,uint64_t version)
{
    std::lock_guard lock(rewardVersionMutex);
    const auto it=rewardVersions.find(id);
    return it!=rewardVersions.end()&&it->second==version;
}
bool HasRewardKeyword(TESForm* item)
{
    if (!item||item->IsTemporary()) return false;
    const auto* form=Cast<BGSKeywordForm>(item);
    if (!form) return false;
    const auto has=[form](uint32_t id){
        auto* keyword=Cast<BGSKeyword>(TESForm::GetById(id));
        return keyword&&form->Contains(keyword);
    };
    return KR::Classify(true,false,has(KR::Artifact),has(KR::VendorArtifact),has(KR::DisallowEnchanting))==KR::Policy::Choice;
}
bool CleanReward(PlayerCharacter& player,TESBoundObject* item)
{
    if (!item||player.GetItemCountInInventory(item)!=1) return false;
    // Same conservative clean-stack rule as native trade; protected,
    // equipped, modified, owned or otherwise ambiguous copies stay native.
    if (const auto* base=player.GetContainer())
    {
        if (base->count&&!base->entries) return false;
        for (uint32_t i=0;i<base->count;++i)
        {
            const auto* e=base->entries[i];
            if (e&&e->form==item&&e->data) return false;
        }
    }
    const auto* changes=player.GetContainerChanges();
    if (!changes||!changes->entries) return false;
    for (auto* e:*changes->entries)
    {
        if (!e||!e->form||e->form!=item) continue;
        if (e->IsQuestObject()) return false;
        if (!e->dataList) continue;
        for (auto* list:*e->dataList)
        {
            if (!list) continue;
            list->lock.LockForRead();
            bool special=false;
            for (auto* x=list->data;x;x=x->next)
                if (x->GetType()!=ExtraDataType::Count) {special=true;break;}
            list->lock.UnlockRead();
            if (special) return false;
        }
    }
    return true;
}
bool LiveReward(World& world,const KeywordObservation& r,const CampaignIdentity::Stamp& stamp)
{
    if (!r.FragmentDone||r.Debited||r.Epoch!=dragonLoadEpoch.load(std::memory_order_acquire)||
        r.Character!=stamp.Character||r.Campaign!=stamp.Campaign||
        !CurrentRewardVersion(r.Item,r.Version)||!world.GetPartyService().IsInParty()||
        !world.GetTransport().IsOnline()||world.IsLoadingSave()||!SaveWorldReady()) return false;
    auto* player=PlayerCharacter::Get();
    auto* q=Cast<TESQuest>(TESForm::GetById(r.Quest));
    auto* item=Cast<TESBoundObject>(TESForm::GetById(r.Item));
    // Complete the quest natively before touching a reward. Intermediate
    // quest items and more complex script paths are not redistributed.
    return player&&q&&q->currentInstanceID==r.Instance&&q->IsStageReached(r.Key.Stage)&&
        (q->flags&TESQuest::Completed)&&!(q->flags&TESQuest::Failed)&&
        HasRewardKeyword(item)&&CleanReward(*player,item);
}
void RememberKeywordReward(uint32_t questId,uint16_t stage,uint32_t instance,uint32_t itemId,
                           uint64_t epoch,uint64_t version,bool legacyEligible)
{
    auto& world=World::Get();
    if (epoch!=dragonLoadEpoch.load(std::memory_order_acquire)||!CurrentRewardVersion(itemId,version)||
        world.IsLoadingSave()||!world.GetPartyService().IsInParty()||!SaveWorldReady()) return;
    const auto stamp=RefreshLiveRewardSession(world);
    auto* q=Cast<TESQuest>(TESForm::GetById(questId));
    auto* item=Cast<TESBoundObject>(TESForm::GetById(itemId));
    auto* player=PlayerCharacter::Get();
    if (!stamp||!CurrentRewardVersion(itemId,version)||!q||!item||!player||q->currentInstanceID!=instance||
        !(q->flags&TESQuest::RunOnce)||(q->flags&TESQuest::AllowRepeatStages)||
        q->GetStageItemCount(stage)!=1||QuestService::IsNonSyncableQuest(q)||
        !HasRewardKeyword(item)||!CleanReward(*player,item)) return;
    KR::Key key{StablePickupKey(questId),StablePickupKey(itemId),stage};
    if (key.Quest.empty()||key.Item.empty()) return;
    const auto encoded=key.Encode();
    // Two additions of the same item from one stage are ambiguous.
    if (keywordObservations.contains(encoded)) {keywordObservations.erase(encoded);return;}
    const auto revision=campaignLink.Journal.Ready()?campaignLink.Journal.Current().Revision:0u;
    keywordObservations.emplace(encoded,KeywordObservation{key,questId,itemId,instance,
        revision,0,epoch,version,stamp->Character,stamp->Campaign,
        completedRewardStages.contains({questId,instance,stage}),false,legacyEligible});
    nextPull={};
}
void ResetKeywordRewards()
{
    liveRewardEpoch.store(0,std::memory_order_release);
    liveRewardPair={};
    keywordObservations.clear();
    liveRewardStages.clear();
    completedRewardStages.clear();
    std::lock_guard lock(rewardVersionMutex);
    rewardVersions.clear();
}
void SendKeywordRewards(World& world,const CampaignIdentity::Stamp& stamp,RequestCampaignPull& request)
{
    if (!request.QuestReceipt.empty()||!world.GetPartyService().IsInParty()) return;
    for (auto& [encoded,r]:keywordObservations)
    {
        if (!r.LegacyEligible||LiveRewardTicket(r.Key)) continue;
        auto state=KR::Read(campaignLink.Journal.Operations(),r.Key);
        if (!state||r.Character!=stamp.Character||r.Campaign!=stamp.Campaign) continue;
        std::string verb,tail;
        if (r.Debited&&state->Kept&&!state->Removed&&state->Recipient!=stamp.Character)
            verb="reward-keyword-removed";
        else if (!LiveReward(world,r,stamp)) continue;
        else if (!state->Recipient&&!state->Ready.contains(stamp.Character))
            verb="reward-keyword-ready";
        else if (!state->Recipient&&state->BothReady()&&state->Source==stamp.Character&&r.Selection)
        {
            const auto own=world.GetTransport().GetLocalPlayerId();
            const auto& members=world.GetPartyService().GetPartyMembers();
            if (r.Selection!=own&&std::find(members.begin(),members.end(),r.Selection)==members.end())
            {r.Selection=0;continue;}
            verb="reward-keyword-choice";tail=" "+std::to_string(r.Selection);
        }
        else if (state->Recipient==stamp.Character&&!state->Kept&&KR::LiveChoice(*state,r.ObservedRevision))
            verb="reward-keyword-keep";
        if (!verb.empty()) {request.QuestReceipt=(verb+" "+encoded+tail).c_str();return;}
    }
}
void UpdateKeywordRewards(World& world,const CampaignIdentity::Stamp& stamp)
{
    if (!world.GetTransport().IsOnline()||!world.GetPartyService().IsInParty()||world.IsLoadingSave()||!SaveWorldReady()) return;
    const auto own=world.GetTransport().GetLocalPlayerId();
    uint32_t peer{};
    for (auto id:world.GetPartyService().GetPartyMembers())
        if (id&&id!=own) {if (peer&&peer!=id) return;peer=id;}
    if (!own||!peer) return;
    for (auto& [encoded,r]:keywordObservations)
    {
        if (!r.LegacyEligible||LiveRewardTicket(r.Key)) continue;
        auto state=KR::Read(campaignLink.Journal.Operations(),r.Key);
        if (!state||!LiveReward(world,r,stamp)) continue;
        if (KR::CanRemove(*state,stamp.Character,r.ObservedRevision,true))
        {
            auto* p=PlayerCharacter::Get();
            auto* item=Cast<TESBoundObject>(TESForm::GetById(r.Item));
            // No compensating AddItem is issued. The selected character
            // confirmed its own native copy; only our exact clean unit goes.
            if (p&&item&&LiveReward(world,r,stamp))
            {
                p->RemoveItem(item,1,ITEM_REMOVE_REASON::kRemove,nullptr,nullptr);
                if (p->GetItemCountInInventory(item)==0)
                {r.Debited=true;nextPull={};}
            }
            continue;
        }
        if (state->Recipient||!state->BothReady()||state->Source!=stamp.Character||r.Selection) continue;
        auto* player=PlayerCharacter::Get();
        auto* item=TESForm::GetById(r.Item);
        if (!player||!item) continue;
        const auto key=encoded;
        const auto saved=stamp;
        const auto needed=[key,saved]{
            if (!World::Exists()) return false;
            auto& w=World::Get();
            auto it=keywordObservations.find(key);
            if (it==keywordObservations.end()||it->second.Selection||!it->second.LegacyEligible||
                LiveRewardTicket(it->second.Key)||!LiveReward(w,it->second,saved)) return false;
            auto s=KR::Read(campaignLink.Journal.Operations(),it->second.Key);
            return s&&s->BothReady()&&!s->Recipient&&s->Source==saved.Character;
        };
        const auto* self=player->baseForm?player->baseForm->GetName():nullptr;
        world.GetOverlayService().QueueRewardChoice(r.Item,item->GetName(),self&&*self?self:"Ваш персонаж",
            RewardPeerName(world,peer),[key,own,peer,needed](bool chooseSelf){
                if (!needed()) return;
                keywordObservations.at(key).Selection=chooseSelf?own:peer;nextPull={};
            },needed);
    }
}

// The same native observation and UI as the old path, but a fresh
// accepted stage's Ready/Choice/Keep/Removed messages travel immediately
// through QuestService. Nothing here consults disk or creates a receipt.
void PumpLiveKeywordRewards(World& world)
{
    const auto stamp=RefreshLiveRewardSession(world);
    if (!stamp) return;
    const auto [own,peer]=liveRewardPair;
    const auto now=std::chrono::steady_clock::now();
    for (auto& [encoded,r]:keywordObservations)
    {
        auto* ticket=LiveRewardTicket(r.Key);
        if (!ticket||!ticket->Pair(own,peer)||r.Campaign!=stamp->Campaign||
            r.Character!=stamp->Character||r.Epoch!=dragonLoadEpoch.load(std::memory_order_acquire)) continue;
        if (now<r.NextLiveSend) continue;
        const auto it=ticket->Items.find(encoded);
        KR::State state;
        state.Source=ticket->Source;
        if (it!=ticket->Items.end()) state=it->second;
        std::string verb,tail;
        if (r.Debited)
        {
            if (r.ReadyToken==ticket->Token&&state.Kept&&!state.Removed&&state.Recipient!=own)
                verb="reward-keyword-removed";
        }
        else if (!LiveReward(world,r,*stamp)) continue;
        else if (!state.Recipient&&!state.Ready.contains(own))
            verb="reward-keyword-ready";
        else if (r.ReadyToken!=ticket->Token) continue; // no proof of this exact native copy
        else if (KR::CanRemove(state,own,0,true))
        {
            auto* p=PlayerCharacter::Get();
            auto* item=Cast<TESBoundObject>(TESForm::GetById(r.Item));
            if (p&&item&&LiveReward(world,r,*stamp))
            {
                p->RemoveItem(item,1,ITEM_REMOVE_REASON::kRemove,nullptr,nullptr);
                if (p->GetItemCountInInventory(item)==0)
                {r.Debited=true;verb="reward-keyword-removed";}
            }
        }
        else if (state.Recipient==own&&!state.Kept)
            verb="reward-keyword-keep";
        else if (!state.Recipient&&state.BothReady()&&state.Source==own)
        {
            if (r.Selection==own||r.Selection==peer)
            {verb="reward-keyword-choice";tail=" "+std::to_string(r.Selection);}
            else
            {
                auto* p=PlayerCharacter::Get();
                auto* item=TESForm::GetById(r.Item);
                if (!p||!item) continue;
                const auto token=ticket->Token;
                const auto key=encoded;
                const auto saved=*stamp;
                const auto needed=[key,token,own,peer,saved]{
                    if (!World::Exists()) return false;
                    auto& w=World::Get();
                    if (liveRewardPair!=std::pair{own,peer}) return false;
                    const auto it=keywordObservations.find(key);
                    if (it==keywordObservations.end()||it->second.Selection||
                        it->second.ReadyToken!=token||!LiveReward(w,it->second,saved)) return false;
                    const auto* t=LiveRewardTicket(it->second.Key);
                    if (!t||t->Token!=token||!t->Pair(own,peer)) return false;
                    const auto state=t->Items.find(key);
                    return state!=t->Items.end()&&state->second.BothReady()&&
                        !state->second.Recipient&&state->second.Source==own;
                };
                const auto* self=p->baseForm?p->baseForm->GetName():nullptr;
                world.GetOverlayService().QueueRewardChoice(r.Item,item->GetName(),
                    self&&*self?self:"Ваш персонаж",RewardPeerName(world,peer),
                    [key,own,peer,needed](bool chooseSelf){
                        if (!needed()) return;
                        auto& r=keywordObservations.at(key);
                        r.Selection=chooseSelf?own:peer;r.NextLiveSend={};
                    },needed);
                r.NextLiveSend=now+std::chrono::milliseconds(250);
            }
        }
        if (verb.empty()) continue;
        RequestQuestUpdate request{};
        if (!world.GetModSystem().GetServerModId(r.Quest,request.Id)) continue;
        request.Stage=r.Key.Stage;
        request.RewardToken=ticket->Token;
        request.RewardCommand=(verb+" "+encoded+tail).c_str();
        if (world.GetTransport().Send(request)&&verb=="reward-keyword-ready")
            r.ReadyToken=ticket->Token;
        r.NextLiveSend=now+std::chrono::milliseconds(250); // retry only unconfirmed live transitions
    }
}

struct PendingQuestReceipt
{
    QuestPickupPermit::Receipt Receipt;
    uint64_t Campaign{},Character{};
};
std::vector<PendingQuestReceipt> pendingQuestReceipts;
void SendRecoveryWitness(const CampaignIdentity::Stamp& stamp,RequestCampaignPull& request)
{
    if(!request.QuestReceipt.empty()||!campaignLink.Automatic()||recoveryWitnesses.empty()) return;
    if(WitnessWriter().TakeError()) spdlog::warn("STM local recovery witness storage failed");
    std::vector<std::pair<uint32_t,RecoveryKey>> candidates;
    for(const auto& [key,entry]:recoveryWitnesses)
        if(entry.Receipt.Campaign==stamp.Campaign&&entry.Character==stamp.Character)
            candidates.emplace_back(entry.Receipt.Ordinal,key);
    if(candidates.empty()) return;
    std::sort(candidates.begin(),candidates.end());
    // Retry in observed order; an incompatible witness must not starve
    // other valid receipts. The server verifies the complete game prefix.
    const auto& selected=candidates[recoverySendCursor++%candidates.size()];
    request.QuestReceipt=recoveryWitnesses.at(selected.second).Receipt.Encode().c_str();
}
void SendQuestReceipt(const CampaignIdentity::Stamp& stamp,RequestCampaignPull& request)
{
    std::erase_if(pendingQuestReceipts,[&](const auto& entry){
        if (entry.Campaign!=stamp.Campaign||entry.Character!=stamp.Character) return true;
        if (QuestPickupPermit::Acknowledged(campaignLink.Journal.Operations(),entry.Receipt,stamp.Character)) return true;
        // A confirmed native mutation is not invalidated by elapsed wall
        // time or a short network outage. Retry in this loaded ESS until ACK;
        // load/identity change clears the observation, not the server history.
        return false;
    });
    if (pendingQuestReceipts.empty()) return;
    request.QuestReceipt=pendingQuestReceipts.front().Receipt.Encode().c_str();
    // Do not let one unresolved receipt prevent retry of other actual events.
    std::rotate(pendingQuestReceipts.begin(),pendingQuestReceipts.begin()+1,pendingQuestReceipts.end());
}
// The current authenticated identity is available even when history is
// missing and a fresh ESS does not yet have a durable stamp.
std::optional<CampaignIdentity::Stamp> LiveQuestIdentity(World& world)
{
    if (!CampaignAccess::Automatic()||!world.GetTransport().IsOnline()||
        !world.GetPartyService().IsInParty()||world.IsLoadingSave()||
        !SaveWorldReady()||!authRequested.Campaign||!authRequested.Character) return {};
    return authRequested;
}
bool SendLiveQuestClaim(World& world,std::string claim,uint64_t& requestNonce)
{
    const auto stamp=LiveQuestIdentity(world);
    const auto credential=ActiveCredential();
    if (!stamp||!credential||claim.empty()) return false;
    RequestCampaignPull request{};
    request.Campaign=stamp->Campaign;request.Character=stamp->Character;
    request.Profile=campaignLink.Profile.c_str();request.Credential=credential->Secret.c_str();
    if (!++nonce) ++nonce;
    requestNonce=nonce;request.Nonce=requestNonce;request.PickupClaim=claim.c_str();
    return world.GetTransport().Send(request);
}
std::optional<DeferredQuestPickup> DescribeQuestPickup(World& world,TESObjectREFR* ref)
{
    if (!ref||!ref->baseForm||ref->IsTemporary()||ref->IsDisabled()||ref->IsDeleted()||!ref->GetNiNode()) return {};
    const auto type=ref->baseForm->formType;
    if (type==FormType::Door||type==FormType::Container||type==FormType::Book||type==FormType::Npc) return {};
    auto* player=PlayerCharacter::Get();
    auto* cell=player?player->GetParentCellEx():nullptr;
    if (!cell||ref->GetParentCellEx()!=cell||!cell->IsAttached()) return {};
    InventoryChangeEvent evidence(player->formID,Inventory::Entry{});
    CaptureQuestItem(ref->GetExtraDataList(),ref,ref->baseForm,evidence);
    if (!evidence.QuestId||!evidence.QuestRef) return {};
    const auto questId=world.GetModSystem().GetGameId(evidence.QuestId);
    auto* quest=Cast<TESQuest>(TESForm::GetById(questId));
    if (!quest||quest->IsStopped()||!(quest->flags&TESQuest::RunOnce)||
        (quest->flags&(TESQuest::Failed|TESQuest::Completed|TESQuest::AllowRepeatStages))||
        QuestService::IsNonSyncableQuest(quest)) return {};
    bool objective=false;
    for (const auto& entry:player->objectives)
        if (entry.instance&&entry.instance->quest==quest) {objective=true;break;}
    if (!objective) return {};
    const auto identity=LiveQuestIdentity(world);
    if (!identity) return {};
    DeferredQuestPickup result;
    result.Claim={StablePickupKey(questId),StablePickupKey(ref->formID),StablePickupKey(ref->baseForm->formID),evidence.QuestAlias};
    if (!result.Claim.Valid()) return {};
    result.Form=ref->formID;result.QuestForm=questId;result.Instance=quest->currentInstanceID;
    result.Cell=cell->formID;result.Character=identity->Character;
    result.Epoch=dragonLoadEpoch.load(std::memory_order_acquire);
    result.Connection=world.GetTransport().GetLocalPlayerId();
    return result;
}
void ResolveQuestPickup(World& world,uint64_t nonce,bool permitted,uint64_t character)
{
    if (!deferredQuestPickup||deferredQuestPickup->Nonce!=nonce) return;
    auto pickup=std::move(*deferredQuestPickup);deferredQuestPickup.reset();
    if (!permitted)
    {
        spdlog::info("STM quest pickup refused: already acquired or reserved");
        Utils::ShowHudMessage("Общий квестовый предмет уже подобран или занят.");
        return;
    }
    if (pickup.Character!=character||pickup.Epoch!=dragonLoadEpoch.load(std::memory_order_acquire)||
        pickup.Connection!=world.GetTransport().GetLocalPlayerId()||
        pickup.Deadline<=std::chrono::steady_clock::now()||
        !world.GetPartyService().IsInParty()||world.IsLoadingSave()||!SaveWorldReady()) return;
    auto* ref=Cast<TESObjectREFR>(TESForm::GetById(pickup.Form));
    auto current=DescribeQuestPickup(world,ref);
    if (!current||current->Claim.Encode()!=pickup.Claim.Encode()||current->Character!=character||
        current->Cell!=pickup.Cell||current->Instance!=pickup.Instance) return;
    // Existing activation event already supports delayed native activation.
    // Only one local attempt is executed for this reply, never an item grant.
    world.GetRunner().Trigger(ActivateEvent(ref,PlayerCharacter::Get(),nullptr,1,
        pickup.DefaultProcessing,pickup.Unk,TESObjectREFR::kNone,true));
}

std::string NextCheckpoint(const CampaignIdentity::Stamp& stamp)
{
    static std::pair<uint64_t,uint64_t> restored{};
    const auto owner=std::pair{stamp.Campaign,stamp.Character};
    if (restored!=owner && CampaignCheckpoint::RestoreOutbox(campaignLink.Root,campaignLink.Journal,
        stamp.Campaign,stamp.Character,checkpointOutbox))
        restored=owner;
    for (auto it=checkpointOutbox.begin();it!=checkpointOutbox.end();)
    {
        auto& r=it->second;
        if (r.Save.Campaign!=stamp.Campaign||r.Save.Character!=stamp.Character) {++it;continue;}
        if (auto known=CampaignCheckpoint::Find(campaignLink.Journal,stamp.Campaign,stamp.Character,r.Digest))
        {
            if (known->Encode()!=r.Encode()) spdlog::warn("STM checkpoint digest already has different metadata");
            else spdlog::info("STM checkpoint confirmed: campaign {}, character {}, digest {}",r.Save.Campaign,r.Save.Character,r.Digest);
            it=checkpointOutbox.erase(it);continue;
        }
        if (CampaignCheckpoint::Known(campaignLink.Journal,stamp.Campaign,r)) return r.Encode();
        ++it;
    }
    return {};
}
}
std::optional<CampaignCheckpoint::Record> CampaignCheckpointClient::Capture(World& world) noexcept
{
    try
    {
        const auto identity=CampaignAccess::Current(world);
        auto* player=PlayerCharacter::Get();
        auto* cell=player?player->GetParentCellEx():nullptr;
        if (!identity||!cell||!cell->IsAttached()||HomeInstance::ProjectionForm(cell->formID)) return {};
        std::vector<InventoryEvidence::PluginSlot> slots;
        if (auto* mods=ModManager::Get())
            for (const auto* mod:mods->mods)
            {
                if (!mod||!mod->IsLoaded()) continue;
                const auto* end=std::find(mod->filename,mod->filename+sizeof(mod->filename),'\0');
                if (end!=mod->filename+sizeof(mod->filename))
                    slots.push_back({mod->GetId(),mod->IsLite(),std::string(mod->filename,end)});
            }
        CampaignCheckpoint::Record r;
        r.Save=identity->Save;r.Observed=campaignLink.Journal.Current();
        if (auto key=InventoryEvidence::Resolve(cell->formID,slots)) r.Cell={key->Plugin,key->Local};
        if (auto* space=player->GetWorldSpace())
            if (auto key=InventoryEvidence::Resolve(space->formID,slots)) r.WorldSpace={key->Plugin,key->Local};
        if (r.Cell.Empty()&&r.WorldSpace.Empty()) return {};
        uint32_t scope{},base{};
        if (HomeInstance::Encode(cell->formID,scope,base))
        {
            if (!HomeRegistry::Scoped(scope)) return {};
            r.HomeSlot=scope&HomeRegistry::MaxSlot;
        }
        if (HomeInstance::PrivateCell(cell->formID)&&!r.HomeSlot) return {};
        r.Pose={std::bit_cast<uint32_t>(player->position.x),std::bit_cast<uint32_t>(player->position.y),
                std::bit_cast<uint32_t>(player->position.z),std::bit_cast<uint32_t>(player->rotation.x),
                std::bit_cast<uint32_t>(player->rotation.y),std::bit_cast<uint32_t>(player->rotation.z)};
        return r;
    }
    catch (...) {return {};}
}
bool CampaignCheckpointClient::Queue(CampaignCheckpoint::Record r) noexcept
{
    try
    {
        if (!CampaignCheckpoint::Known(campaignLink.Journal,campaignLink.Campaign,r))
        {spdlog::warn("STM checkpoint rejected: incompatible save or observed journal prefix");return false;}
        const auto id=CampaignCheckpoint::Id(r.Save.Character,r.Digest);
        const auto payload=r.Encode();
        // Preserve the first immutable record for this exact ESS. A local
        // write failure is not a reason to discard valid evidence while
        // the authoritative server is reachable.
        if (const auto* op=campaignLink.Journal.Find(id))
            return op->Kind==CampaignCheckpoint::Kind&&op->Payload==payload;
        if (const auto it=checkpointOutbox.find(id);it!=checkpointOutbox.end()&&it->second.Encode()!=payload)
        {spdlog::warn("STM checkpoint conflicts with pending exact ESS metadata");return false;}
        if (auto local=CampaignCheckpoint::ReadLocal(campaignLink.Root,r.Save.Campaign,r.Save.Character,r.Digest);
            local&&local->Encode()!=payload)
        {spdlog::warn("STM checkpoint conflicts with stored exact ESS metadata");return false;}
        const auto saved=CampaignCheckpoint::StoreLocal(campaignLink.Root,r);
        spdlog::info("STM checkpoint captured: campaign {}, character {}, digest {}, durable {}",r.Save.Campaign,r.Save.Character,r.Digest,saved);
        checkpointOutbox.try_emplace(id,std::move(r));nextPull={};
        if (!saved)
        {
            spdlog::warn("STM checkpoint local outbox write failed; retained in memory for server delivery (not durable)");
            return false;
        }
        spdlog::info("STM exact ESS checkpoint queued");return true;
    }
    catch (...) {spdlog::warn("STM checkpoint queue failed");return false;}
}
void CampaignCheckpointClient::ForgetLoaded() noexcept
{
    dragonLoadEpoch.fetch_add(1,std::memory_order_acq_rel);
    LiveDropClient::Forget();
    std::lock_guard lock(checkpointLoadMutex);loadedDigest.clear();confirmedLoad=false;
}
void CampaignCheckpointClient::NoteLoadedFile(std::string digest) noexcept
{
    std::lock_guard lock(checkpointLoadMutex);loadedDigest=std::move(digest);confirmedLoad=false;
}
void CampaignCheckpointClient::CompleteLoad() noexcept
{
    std::lock_guard lock(checkpointLoadMutex);confirmedLoad=CampaignCheckpoint::DigestValid(loadedDigest);
}
std::optional<CampaignCheckpoint::Record> CampaignCheckpointClient::Loaded(World& world) noexcept
{
    try
    {
        const auto identity=CampaignAccess::Current(world);
        if (!identity) return {};
        auto r=CampaignCheckpoint::Find(campaignLink.Journal,identity->Save.Campaign,
            identity->Save.Character,LoadedDigest());
        if (r&&r->Save==identity->Save) return r;
    }
    catch (...) {}
    return {};
}

namespace
{
struct QuestReplayState
{
    uint32_t Generation{1};
    bool Stopped{};
    bool CompletedRunOnce{};
    std::string Targets;
    bool Seen{};
    std::vector<std::pair<uint16_t,uint8_t>> Stages;
    uint16_t StopStage{};
    uint8_t StopType{};
    uint64_t StartedBy{};
    uint16_t StartStage{};
    uint8_t StartType{};
    bool CanRestoreStart(uint64_t character) const noexcept
    {
        if (!character||!StartedBy||Generation!=1||!Targets.empty()) return false;
        if (!Stopped) return true;
        // A late participant may replay a witnessed completed one-shot run,
        // but only with its recorded start and final native stage. Never
        // invent completion from a stop row or reopen a failed/abandoned run.
        return CompletedRunOnce&&std::any_of(Stages.begin(),Stages.end(),
            [&](const auto& entry){return entry.first==StopStage;});
    }
};
struct QuestCatchup : QuestReplayState
{
    QuestRunMember::Members Members;
    std::vector<QuestReplayState> Prior;
};

// Read the existing authoritative history, not the numeric maximum stage.
// Do not assume that a local radiant quest belongs to a later shared run.
std::optional<std::map<std::string,QuestCatchup>> ActiveQuestHistory(
    const std::vector<CampaignJournal::Operation>& ops)
{
    std::map<std::string,QuestCatchup> quests;
    for (const auto& op:ops)
    {
        const bool completed=op.Kind=="quest-completed-v1";
        const bool binding=op.Kind=="quest-binding-v1";
        if (!completed && !binding && !QuestPhysicalStage::IsProgress(op.Kind)) continue;
        std::istringstream in(op.Payload);
        std::string key,extra;
        uint32_t run{},status{},stage{},type{};
        uint64_t character{};
        if (!(in>>key>>run>>status>>stage>>type>>character)||
            !run||!character||status>NotifyQuestUpdate::Stopped||stage>UINT16_MAX||type>UINT8_MAX)
            return {};
        std::string targets;
        std::optional<uint32_t> instance;
        if (!QuestRunMember::ReadTail(in,targets,instance)||targets.size()>2048) return {};
        // Scoped rows use the existing canonical target tail for identity.
        // Keep legacy variable history isolated as well.
        if (key.ends_with('~'))
        {
            if (targets.empty()) return {};
            key=QuestRunMember::ScopeKey(key.substr(0,key.size()-1),targets);
        }
        else if (!targets.empty())
            key+="~legacy"; // old unscoped rows retained, never replayed
        auto& quest=quests[key];
        if (binding)
        {
            if (!instance||!quest.Seen||quest.Stopped||quest.Generation!=run||quest.Targets!=targets||
                !QuestRunMember::Remember(quest.Members,character,run,*instance)) return {};
            continue;
        }
        if (quest.CompletedRunOnce || (completed&&(status!=NotifyQuestUpdate::Stopped||run!=1||quest.Stopped))) return {};
        if (run!=quest.Generation)
        {
            if (!quest.Stopped||status!=NotifyQuestUpdate::Started||
                quest.Generation==UINT32_MAX||run!=quest.Generation+1) return {};
            quest.Prior.push_back(static_cast<const QuestReplayState&>(quest));
            static_cast<QuestReplayState&>(quest)={};
            quest.Generation=run;
        }
        if (quest.Seen&&quest.Targets!=targets) return {};
        quest.Seen=true;quest.Targets=std::move(targets);
        if (instance&&!QuestRunMember::Remember(quest.Members,character,run,*instance)) return {};
        if (status==NotifyQuestUpdate::Started)
        {
            if (quest.Stopped||quest.StartedBy) return {};
            quest.StartedBy=character;
            quest.StartStage=static_cast<uint16_t>(stage);
            quest.StartType=static_cast<uint8_t>(type);
        }
        else if (status==NotifyQuestUpdate::Stopped)
        {
            if (quest.Stopped) return {};
            quest.Stopped=true;
            quest.CompletedRunOnce=completed;
            quest.StopStage=static_cast<uint16_t>(stage);
            quest.StopType=static_cast<uint8_t>(type);
        }
        else if (status==NotifyQuestUpdate::StageUpdate)
        {
            if (quest.Stopped) return {};
            quest.Stages.emplace_back(static_cast<uint16_t>(stage),static_cast<uint8_t>(type));
        }
    }
    return quests;
}

struct QuestPickup
{
    std::string Quest, Reference, Item;
    uint32_t Generation{}, Alias{};
    int32_t Count{};
    uint64_t Character{};
    bool Consumed{};
    std::set<uint64_t> Copies;
};

std::optional<std::vector<QuestPickup>> QuestPickupHistory(
    const std::vector<CampaignJournal::Operation>& ops)
{
    std::vector<QuestPickup> pickups;
    for (const auto& op:ops)
    {
        if (op.Kind!="quest-pickup-v1"&&op.Kind!="quest-consumed-v1"&&
            op.Kind!="quest-copy-v1"&&op.Kind!="quest-consumed-v2") continue;
        QuestPickup item;
        std::istringstream in(op.Payload);
        std::string extra;
        if (!(in>>item.Quest>>item.Generation>>item.Alias>>item.Reference>>item.Item>>item.Count>>item.Character)||
            in>>extra||!item.Generation||item.Count<=0||!item.Character) return {};
        auto found=std::find_if(pickups.begin(),pickups.end(),[&](const auto& p)
        {
            return p.Quest==item.Quest&&p.Generation==item.Generation&&p.Alias==item.Alias;
        });
        if (found==pickups.end())
        {
            if (op.Kind!="quest-pickup-v1") return {};
            pickups.push_back(std::move(item));
            continue;
        }
        if (found->Reference!=item.Reference||found->Item!=item.Item||
            found->Count!=item.Count) return {};
        if (op.Kind=="quest-copy-v1")
        {
            if (item.Count!=1||found->Character==item.Character) return {};
            found->Copies.insert(item.Character);
        }
        else if (op.Kind=="quest-consumed-v2")
        {
            if (item.Count!=1||!found->Copies.contains(item.Character)) return {};
            found->Consumed=true;
        }
        else
        {
            if (found->Character!=item.Character) return {};
            if (op.Kind=="quest-consumed-v1") found->Consumed=true;
        }
    }
    return pickups;
}

bool ShouldRestorePickup(const QuestPickup& item,uint64_t character,uint32_t generation,bool stopped)
{
    return character&&item.Character==character&&generation==1&&item.Generation==generation&&
        !stopped&&!item.Consumed&&item.Count==1;
}

bool ShouldReconcileSpentPickup(const QuestPickup& item,uint64_t character,uint32_t generation)
{
    return character&&(item.Character==character||item.Copies.contains(character))&&item.Consumed&&item.Count==1&&
        generation==1&&item.Generation==generation;
}

// Return only a single unambiguous native inventory stack bearing the
// exact quest alias and reference. A base-form match alone is never enough.
ExtraDataList* FindSpentQuestStack(PlayerCharacter& player,TESBoundObject* base,
    const GameId& questNet,const GameId& refNet,uint32_t alias)
{
    auto* changes=player.GetContainerChanges();
    if (!changes||!changes->entries||!base) return nullptr;
    ExtraDataList* match=nullptr;
    for (auto* entry:*changes->entries)
    {
        if (!entry||entry->form!=base||entry->count<=0||!entry->dataList) continue;
        for (auto* extra:*entry->dataList)
        {
            if (!extra) continue;
            InventoryChangeEvent identity(player.formID,Inventory::Entry{});
            CaptureQuestItem(extra,nullptr,base,identity,true);
            if (identity.QuestId!=questNet||identity.QuestRef!=refNet||identity.QuestAlias!=alias) continue;
            auto* stackCount=Cast<ExtraCount>(extra->GetByType(ExtraDataType::Count));
            if (match||(stackCount&&stackCount->count!=1)) return nullptr;
            match=extra;
        }
    }
    return match;
}

bool ReconcileSpentQuestStack(PlayerCharacter& player,TESBoundObject* base,
    const GameId& questNet,const GameId& refNet,uint32_t alias)
{
    if (!base||!player.GetContainer()||!player.GetContainerChanges()||
        !player.GetContainerChanges()->entries) return false;
    auto* stack=FindSpentQuestStack(player,base,questNet,refNet,alias);
    if (!stack) return false;
    const auto before=player.GetItemCountInInventory(base);
    if (before<=0) return false;
    {
        ScopedInventoryOverride inventory;
        ScopedQuestOverride quest;
        ScopedEquipOverride equip;
        player.RemoveItem(base,1,ITEM_REMOVE_REASON::kRemove,stack,nullptr);
    }
    return player.GetItemCountInInventory(base)==before-1&&
        !FindSpentQuestStack(player,base,questNet,refNet,alias);
}

// Keep attempts local to the current loaded world. A failed native operation
// must not be invoked every time a journal reply arrives.
std::set<std::pair<uint32_t,uint32_t>> attemptedQuestPickups,attemptedQuestConsumption;
uint32_t LocalQuestForm(const std::string& key)
{
    const auto form=TradeProperties::DecodeForm(key);
    if (!form||!form->Valid()) return 0;
    auto* mod=ModManager::Get()->GetByName(form->Plugin.c_str());
    return mod&&mod->IsLoaded()&&(!mod->IsLite()||form->Local<=0xfff)?mod->GetFormId(form->Local):0;
}

struct DeferredQuestTurnIn
{
    QuestPickupPermit::Claim Claim;
    uint32_t QuestForm{},BaseForm{},Npc{},Info{},Instance{};
    uint64_t Campaign{},Character{},Nonce{};
    std::chrono::steady_clock::time_point Deadline{};
    uint64_t Epoch{};
    uint32_t Connection{};
};
std::optional<DeferredQuestTurnIn> deferredQuestTurnIn;
thread_local bool questDialogueThread{};

std::optional<QuestPickup> FindSharedTurnIn(uint32_t questId,uint32_t baseId)
{
    const auto questKey=StablePickupKey(questId),baseKey=StablePickupKey(baseId);
    if (questKey.empty()||baseKey.empty()) return {};
    const auto items=QuestPickupHistory(campaignLink.Journal.Operations());
    if (!items) return {};
    std::optional<QuestPickup> match;
    for (const auto& item:*items)
        if (item.Quest==questKey&&item.Item==baseKey&&item.Generation==1&&item.Count==1)
        {
            if (match) return {}; // the condition does not distinguish aliases
            match=item;
        }
    return match;
}
// If history has no usable record, derive the candidate from the exact
// native inventory stack and assigned reference. Do not grant a copy,
// synthesize an alias, or infer ownership from a base form alone.
std::optional<QuestPickup> FindNativeTurnIn(World& world,uint32_t questId,uint32_t baseId,uint64_t character)
{
    auto* player=PlayerCharacter::Get();
    auto* quest=Cast<TESQuest>(TESForm::GetById(questId));
    auto* base=Cast<TESBoundObject>(TESForm::GetById(baseId));
    if (!character||!player||!quest||!base||player->GetItemCountInInventory(base)!=1||
        quest->IsStopped()||!(quest->flags&TESQuest::RunOnce)||
        (quest->flags&(TESQuest::Completed|TESQuest::Failed|TESQuest::AllowRepeatStages))) return {};
    const auto* changes=player->GetContainerChanges();
    if (!changes||!changes->entries) return {};
    std::optional<QuestPickup> found;
    for (auto* entry:*changes->entries)
    {
        if (!entry||entry->form!=base||entry->count<=0||!entry->dataList) continue;
        for (auto* extra:*entry->dataList)
        {
            if (!extra) continue;
            InventoryChangeEvent evidence(player->formID,Inventory::Entry{});
            CaptureQuestItem(extra,nullptr,base,evidence);
            if (!evidence.QuestId||!evidence.QuestRef||
                world.GetModSystem().GetGameId(evidence.QuestId)!=questId) continue;
            const auto ref=world.GetModSystem().GetGameId(evidence.QuestRef);
            const auto* assigned=quest->GetAliasedRef(evidence.QuestAlias);
            if (!assigned||assigned->formID!=ref||assigned->baseForm!=base) continue;
            if (found||!FindSpentQuestStack(*player,base,evidence.QuestId,evidence.QuestRef,evidence.QuestAlias)) return {};
            QuestPickup item{StablePickupKey(questId),StablePickupKey(ref),StablePickupKey(baseId),
                1,evidence.QuestAlias,1,character,false,{}};
            if (!QuestPickupPermit::Claim{item.Quest,item.Reference,item.Item,item.Alias}.Valid()) return {};
            found=std::move(item);
        }
    }
    return found;
}
std::optional<QuestPickup> FindLiveTurnIn(World& world,uint32_t questId,uint32_t baseId,uint64_t character)
{
    if (CampaignAccess::Mode()==CampaignReplication::Link::Mode::Ready)
        if (auto known=FindSharedTurnIn(questId,baseId)) return known;
    return FindNativeTurnIn(world,questId,baseId,character);
}
bool CanUseSharedTurnIn(World& world,const QuestPickup& item,uint32_t questId,uint32_t baseId,uint64_t character)
{
    auto* player=PlayerCharacter::Get();
    auto* quest=Cast<TESQuest>(TESForm::GetById(questId));
    auto* base=Cast<TESBoundObject>(TESForm::GetById(baseId));
    const auto refId=LocalQuestForm(item.Reference);
    if (!player||!quest||quest->IsStopped()||!(quest->flags&TESQuest::RunOnce)||
        (quest->flags&(TESQuest::Failed|TESQuest::Completed|TESQuest::AllowRepeatStages))||
        !base||!refId) return false;
    auto* ref=quest->GetAliasedRef(item.Alias);
    if (!ref||ref->formID!=refId||!ref->baseForm||ref->baseForm!=base) return false;
    const auto count=player->GetItemCountInInventory(base);
    // A native dialogue must be backed by the submitter's physical exact stack.
    if (!QuestPickupPermit::PhysicalHolder(character,item.Character,item.Copies.contains(character),count)) return false;
    GameId questNet{},refNet{};
    return world.GetModSystem().GetServerModId(questId,questNet)&&
        world.GetModSystem().GetServerModId(refId,refNet)&&
        FindSpentQuestStack(*player,base,questNet,refNet,item.Alias);
}
void ResolveQuestTurnIn(World& world,uint64_t nonce,bool permitted,uint64_t character)
{
    if (!deferredQuestTurnIn||deferredQuestTurnIn->Nonce!=nonce) return;
    const auto pending=std::move(*deferredQuestTurnIn);deferredQuestTurnIn.reset();
    if (!permitted)
    {Utils::ShowHudMessage("Общий предмет уже сдан или сдача занята.");return;}
    if (pending.Character!=character||pending.Campaign!=campaignLink.Campaign||
        pending.Epoch!=dragonLoadEpoch.load(std::memory_order_acquire)||
        pending.Connection!=world.GetTransport().GetLocalPlayerId()||
        pending.Deadline<=std::chrono::steady_clock::now()||
        !world.GetPartyService().IsInParty()||world.IsLoadingSave()||!SaveWorldReady()) return;
    auto* quest=Cast<TESQuest>(TESForm::GetById(pending.QuestForm));
    const auto item=FindLiveTurnIn(world,pending.QuestForm,pending.BaseForm,character);
    if (!quest||quest->currentInstanceID!=pending.Instance||!item||item->Consumed||
        QuestPickupPermit::Claim{item->Quest,item->Reference,item->Item,item->Alias}.Encode()!=pending.Claim.Encode()||
        !CanUseSharedTurnIn(world,*item,pending.QuestForm,pending.BaseForm,character)) return;
    auto* menu=MenuTopicManager::Get();
    if (!menu) return;
    // The holder alone runs the original dialogue and actual native removal.
    menu->ResumeQuestTurnIn(pending.Npc,pending.Info,pending.QuestForm,pending.BaseForm);
}

void PublishReconciledQuestInventory(World& world,PlayerCharacter& player)
{
    auto view=world.view<FormIdComponent,LocalComponent>();
    for (auto entity:view)
    {
        if (view.get<FormIdComponent>(entity).Id!=player.formID) continue;
        const auto& local=view.get<LocalComponent>(entity);
        RequestInventorySnapshot request{};
        request.ServerId=local.Id;request.OwnershipEpoch=local.OwnershipEpoch;
        request.CurrentInventory=player.GetActorInventory();
        world.GetTransport().Send(request);
        return;
    }
}

void RestoreOwnQuestPickups(World& world,const CampaignJournal::Journal& journal,uint64_t character)
{
    if (!SaveWorldReady()||!world.GetPartyService().IsInParty()) return;
    auto* player=PlayerCharacter::Get();
    auto* cell=player?player->GetParentCellEx():nullptr;
    auto* ui=UI::Get();
    static const BSFixedString dialogue("Dialogue Menu"), container("ContainerMenu"), inventory("InventoryMenu");
    if (!player||!ui||ui->GetMenuOpen(container)||ui->GetMenuOpen(inventory)) return;
    const auto history=ActiveQuestHistory(journal.Operations());
    const auto pickups=QuestPickupHistory(journal.Operations());
    if (!history||!pickups) return;
    for (const auto& item:*pickups)
    {
        auto run=history->find(item.Quest);
        const auto generation=run==history->end()?1u:run->second.Generation;
        const bool stopped=run!=history->end()&&run->second.Stopped;
        const bool restore=ShouldRestorePickup(item,character,generation,stopped);
        const bool reconcile=ShouldReconcileSpentPickup(item,character,generation);
        if (!restore&&!reconcile) continue;
        const auto questId=LocalQuestForm(item.Quest),referenceId=LocalQuestForm(item.Reference),baseId=LocalQuestForm(item.Item);
        if (!questId||!referenceId||!baseId) continue;
        auto* quest=Cast<TESQuest>(TESForm::GetById(questId));
        if (!quest||QuestService::IsNonSyncableQuest(quest)) continue;
        if (reconcile)
        {
            // Consume the recorded exact stack as soon as the authoritative
            // removal is known, before replay can clear its alias on stop.
            auto* base=Cast<TESBoundObject>(TESForm::GetById(baseId));
            GameId questNet{},refNet{};
            if (!base||!world.GetModSystem().GetServerModId(questId,questNet)||
                !world.GetModSystem().GetServerModId(referenceId,refNet)) continue;
            if (!FindSpentQuestStack(*player,base,questNet,refNet,item.Alias)||
                !attemptedQuestConsumption.emplace(questId,referenceId).second) continue;
            if (ReconcileSpentQuestStack(*player,base,questNet,refNet,item.Alias))
            {
                PublishReconciledQuestInventory(world,*player);
                spdlog::info("STM reconciled spent quest item {:X} for character {}",referenceId,character);
            }
            else
                spdlog::warn("STM could not reconcile spent quest item {:X}",referenceId);
            continue;
        }
        if (!cell||!cell->IsAttached()||ui->GetMenuOpen(dialogue)||player->IsInCombat()||quest->IsStopped()) continue;
        // Never add a base form as a substitute for a missing reference.
        // A native pickup is possible only if this exact alias is still
        // bound to its original, loaded, available world object.
        auto* ref=quest->GetAliasedRef(item.Alias);
        if (!ref||ref->formID!=referenceId||ref->IsTemporary()||ref->IsDisabled()||ref->IsDeleted()||
            !ref->baseForm||ref->baseForm->formID!=baseId||ref->GetParentCellEx()!=cell||!ref->GetNiNode()) continue;
        if (player->GetItemCountInInventory(ref->baseForm)!=0) continue;
        InventoryChangeEvent check(player->formID,Inventory::Entry{});
        CaptureQuestItem(ref->GetExtraDataList(),ref,ref->baseForm,check);
        GameId questNet{},refNet{};
        if (!world.GetModSystem().GetServerModId(questId,questNet)||
            !world.GetModSystem().GetServerModId(referenceId,refNet)||
            check.QuestId!=questNet||check.QuestRef!=refNet||check.QuestAlias!=item.Alias) continue;
        if (!attemptedQuestPickups.emplace(questId,referenceId).second) continue;
        auto* base=ref->baseForm;
        // The authoritative pickup already exists. Do not send a second
        // inventory delta or create a new campaign operation.
        ScopedInventoryOverride scope;
        player->PickUpObject(ref,1,false,0.f);
        if (player->GetItemCountInInventory(base)==1)
        {
            PublishReconciledQuestInventory(world,*player);
            spdlog::info("STM restored original quest pickup {:X} for character {}",referenceId,character);
        }
        else
            spdlog::warn("STM could not restore original quest pickup {:X}",referenceId);
    }
}

// Session-local suppression of repeated offers. ESS remains the source of
// applied stages; no receipt or save cursor is advanced here.
uint64_t questObservedLoadEpoch{};
struct RepeatJoin
{
    uint64_t Campaign{},Character{};
    uint32_t Run{},Before{};
    std::chrono::steady_clock::time_point RetryAt{};
    bool SawRunning{};
};
std::map<uint32_t,RepeatJoin> repeatJoins;
void ResetQuestReplayForLoad()
{
    const auto epoch=dragonLoadEpoch.load(std::memory_order_acquire);
    if (questObservedLoadEpoch==epoch) return;
    questObservedLoadEpoch=epoch;
    if (campaignLink.Automatic()&&!CampaignAccess::Automatic())
        HomeEstateConstruction::DisableAutomaticSharedMode();
    repeatJoins.clear();
    ResetKeywordRewards();
    uniqueRewardEpoch.store(0,std::memory_order_release);uniqueRewardChoices.clear();
    attemptedQuestPickups.clear();
    attemptedQuestConsumption.clear();
    deferredQuestPickup.reset();
    pendingQuestReceipts.clear();
    deferredQuestTurnIn.reset();
    pending={};
    pendingSave={};
    nextPull={};
}

// Start only a repeatable quest with no variable alias definitions to
// resolve. Never replace aliases after startup: fragments/AI may have
// already acted on them. A generation-scoped bind must be confirmed before
// replay of later stages. Keep the guard across a temporary disconnect.
template<class CanDispatch>
void ReconcileRepeatStarts(World& world,const CampaignJournal::Journal& journal,
    uint64_t campaign,uint64_t character,CanDispatch canDispatch)
{
    if (!campaign||!character||!world.GetPartyService().IsInParty()||world.IsLoadingSave()||!SaveWorldReady()) return;
    const auto history=ActiveQuestHistory(journal.Operations());
    if (!history) return;
    const auto now=std::chrono::steady_clock::now();
    for (const auto& [key,run]:*history)
    {
        if (!run.Targets.empty()) continue; // wait for actual local selection; no forced aliases
        const auto id=LocalQuestForm(key);
        auto* quest=id?Cast<TESQuest>(TESForm::GetById(id)):nullptr;
        if (!quest||QuestService::IsNonSyncableQuest(quest)||
            (quest->flags&(TESQuest::RunOnce|TESQuest::Failed|TESQuest::AllowRepeatStages))) continue;
        const auto instance=quest->currentInstanceID;
        auto pending=repeatJoins.find(id);
        if (pending!=repeatJoins.end()&&QuestRunMember::Bound(run.Members,character,pending->second.Run,instance))
        {
            repeatJoins.erase(pending);
            pending=repeatJoins.end();
        }
        // A server stop or next generation while the native start was
        // pending must not reassign the resulting instance to that new run.
        if (pending!=repeatJoins.end()&&(pending->second.Run!=run.Generation||
            pending->second.Character!=character||pending->second.Campaign!=campaign||run.Stopped))
            continue;
        if (run.Stopped||!run.StartedBy||!QuestRunMember::Instance(run.Members,run.StartedBy,run.Generation)||
            QuestRunMember::Instance(run.Members,character,run.Generation)||!canDispatch(id,instance)) continue;
        const auto targets=QuestService::CaptureQuestTargets(quest);
        if (targets=="!"||targets!=run.Targets) continue;
        if (pending==repeatJoins.end())
        {
            if (quest->IsStopped())
            {
                if (!targets.empty()||!QuestRunMember::CanStartMissing(run.Members,character,run.Generation,instance)) continue;
            }
            else
            {
                // Generation-one late adoption is limited to a real native
                // start with the exact accepted targets and start stage.
                // Never infer a later generation from coincidentally equal aliases.
                if (run.Generation!=1||run.Members.contains(character)||!quest->IsStageReached(run.StartStage)) continue;
            }
            pending=repeatJoins.emplace(id,RepeatJoin{campaign,character,run.Generation,instance,{},!quest->IsStopped()}).first;
        }
        auto& join=pending->second;
        if (quest->IsStopped())
        {
            if (join.SawRunning||instance!=join.Before||!targets.empty()||now<join.RetryAt||
                quest->getState()==TESQuest::State::WaitingPromotion) continue;
            join.RetryAt=now+std::chrono::seconds(5);
            ScopedQuestOverride scope;
            bool started=false;
            quest->EnsureQuestStarted(started,false);
            // Read back on the next confirmed pull; startup may be asynchronous.
            continue;
        }
        if (!join.SawRunning&&instance==join.Before) continue;
        join.SawRunning=true;
        if (!QuestRunMember::CanAttach(run.Members,character,run.Generation,join.Run,instance,true,false)) continue;
        GameId gameId{};
        if (!world.GetModSystem().GetServerModId(id,gameId)) continue;
        RequestQuestUpdate bind{};
        bind.Id=gameId;bind.Stage=quest->currentStage;bind.ClientQuestType=run.StartType;
        bind.Status=RequestQuestUpdate::Started;bind.BindInstance=true;bind.Instance=instance;
        bind.ExpectedRun=join.Run;bind.Targets=targets.c_str();
        world.GetTransport().Send(bind);
    }
}

template<class CanDispatch>
std::vector<NotifyQuestUpdate> MissingActiveQuestStages(World& world,
    const CampaignJournal::Journal& journal,uint64_t character,CanDispatch canDispatch)
{
    std::vector<NotifyQuestUpdate> updates;
    if (!world.GetPartyService().IsInParty()||world.IsLoadingSave()||!SaveWorldReady()) return updates;
    auto* player=PlayerCharacter::Get();
    if (!player) return updates;
    std::set<uint32_t> localQuests;
    for (const auto& objective:player->objectives)
        if (objective.instance&&objective.instance->quest)
            localQuests.insert(objective.instance->quest->formID);
    const auto history=ActiveQuestHistory(journal.Operations());
    const auto physical=QuestPhysicalStage::Read(journal.Operations());
    if (!history||!physical) return updates;
    for (const auto& [key,latest]:*history)
    {
        if (key.ends_with("~legacy")) continue;
        const auto form=TradeProperties::DecodeForm(QuestRunMember::BaseKey(key));
        if (!form||!form->Valid()) continue;
        auto* manager=ModManager::Get();
        auto* mod=manager?manager->GetByName(form->Plugin.c_str()):nullptr;
        if (!mod||!mod->IsLoaded()||(mod->IsLite()&&form->Local>0xFFF)) continue;
        const auto id=mod->GetFormId(form->Local);
        auto* quest=Cast<TESQuest>(TESForm::GetById(id));
        if (!quest||QuestService::IsNonSyncableQuest(quest)||
            (quest->flags&TESQuest::Failed)||!canDispatch(id,quest->currentInstanceID)) continue;
        const bool sharedStart=latest.CanRestoreStart(character)&&
            (quest->flags&TESQuest::RunOnce)&&
            !(quest->flags&(TESQuest::Completed|TESQuest::Failed|TESQuest::AllowRepeatStages));
        GameId gameId{};
        if (!world.GetModSystem().GetServerModId(id,gameId)) continue;
        const bool stopped=quest->IsStopped();
        if (stopped&&sharedStart)
        {
            NotifyQuestUpdate start{};
            start.Id=gameId;start.Stage=QuestPhysicalStage::Find(*physical,key,latest.Generation,latest.StartStage)?0:latest.StartStage;
            start.ClientQuestType=latest.StartType;
            start.Status=NotifyQuestUpdate::Started;start.SharedRun=latest.Generation;
            start.Speaker=world.GetPartyService().GetLeaderPlayerId();
            updates.push_back(start);
            continue; // wait for a real native start before replaying stages
        }
        const auto targets=QuestService::CaptureQuestTargets(quest);
        if (targets=="!") continue;
        const auto instance=quest->currentInstanceID;
        const QuestReplayState* selected=&latest;
        bool bound=QuestRunMember::Bound(latest.Members,character,latest.Generation,instance);
        if (!bound)
            for (auto it=latest.Prior.rbegin();it!=latest.Prior.rend();++it)
                if (QuestRunMember::Bound(latest.Members,character,it->Generation,instance))
                { selected=&*it;bound=true;break; }
        const auto& state=*selected;
        if (targets!=state.Targets) continue;
        if (!(quest->flags&TESQuest::RunOnce)&&!bound) continue;
        const bool validCompletion=state.CompletedRunOnce&&(quest->flags&TESQuest::RunOnce)&&
            !(quest->flags&(TESQuest::Failed|TESQuest::AllowRepeatStages));
        if (state.CompletedRunOnce&&!validCompletion) continue;
        const bool completedLocally=quest->flags&TESQuest::Completed;
        const bool finishedLocally=stopped&&completedLocally;
        // A completion stage may remove the objective and mark the quest
        // completed before the native cleanup stage actually stops it.
        std::optional<uint16_t> resumeAfter;
        if (validCompletion&&!stopped&&completedLocally)
        {
            const auto stage=std::find_if(state.Stages.rbegin(),state.Stages.rend(),
                [quest](const auto& entry){return entry.first&&quest->IsStageDone(entry.first);});
            if (stage!=state.Stages.rend()) resumeAfter=stage->first;
        }
        if (!bound&&!localQuests.contains(id)&&!sharedStart&&!finishedLocally&&!resumeAfter) continue;
        if (!bound&&(state.Generation!=1||(state.Stopped&&!state.CompletedRunOnce)||
            latest.Members.contains(character))) continue;
        // Replay only recorded native stages. Do not synthesize a stop, reward,
        // completed flag or inventory grant from a completion record.
        auto stages=state.Stages;
        if (bound&&state.StartedBy&&!quest->IsStageReached(state.StartStage))
            stages.insert(stages.begin(),{state.StartStage,state.StartType});
        const bool readbackOnly=stopped||(state.CompletedRunOnce&&completedLocally&&!resumeAfter);
        bool afterCompletion=!resumeAfter;
        bool blocked=false;
        for (const auto& [stage,type]:stages)
        {
            const auto* barrier=QuestPhysicalStage::Find(*physical,key,state.Generation,stage);
            const bool pending=barrier&&QuestPhysicalStagePending(id,instance,stage);
            if (barrier&&barrier->RequiresBoth&&!barrier->Participants.contains(character)&&
                !pending&&quest->IsStageDone(stage))
            {
                // A fresh stage event may have been lost during a disconnect.
                // Read back the native stage bit for this exact quest instance.
                RequestQuestUpdate reached{};
                reached.Id=gameId;reached.Status=RequestQuestUpdate::LocalStageReached;
                reached.Stage=stage;reached.ClientQuestType=type;
                reached.ExpectedRun=state.Generation;reached.BindInstance=bound;
                reached.Instance=bound?instance:0;reached.Targets=state.Targets.c_str();
                world.GetTransport().Send(reached);
            }
            if (readbackOnly) continue;
            if(QuestPhysicalStage::Blocks(barrier,character,quest->IsStageReached(stage),pending))
            {blocked=true;break;}
            if (!afterCompletion)
            {
                afterCompletion=stage==*resumeAfter;
                continue; // never replay an earlier objective or reward after completion
            }
            if (quest->IsStageReached(stage)) continue;
            NotifyQuestUpdate update{};
            update.Id=gameId;update.Stage=stage;update.ClientQuestType=type;
            update.Status=NotifyQuestUpdate::StageUpdate;
            update.SharedRun=state.Generation;
            update.CheckInstance=bound;
            update.ExpectedInstance=bound?instance:0;
            update.Targets=state.Targets.c_str();
            update.Speaker=world.GetPartyService().GetLeaderPlayerId();
            updates.push_back(update);
        }
        // Queue an observed stop after the bound run's stages. Existing
        // native scene and fragment barriers still govern actual execution.
        if (!readbackOnly&&!blocked&&bound&&state.Stopped&&!state.CompletedRunOnce)
        {
            NotifyQuestUpdate stop{};
            stop.Id=gameId;stop.Stage=state.StopStage;stop.ClientQuestType=state.StopType;
            stop.Status=NotifyQuestUpdate::Stopped;stop.SharedRun=state.Generation;
            stop.Targets=state.Targets.c_str();stop.CheckInstance=true;stop.ExpectedInstance=instance;
            stop.Speaker=world.GetPartyService().GetLeaderPlayerId();
            updates.push_back(stop);
        }
    }
    return updates;
}
}

uint32_t ExpectedRepeatRun(uint32_t form) noexcept
{
    const auto it=repeatJoins.find(form);
    return it==repeatJoins.end()?0:it->second.Run;
}

// Called by the world runner after the exact native script call returned.
// Resolve the actor anew: the VM thread never retains a world/actor pointer.
uint64_t ScriptedTravelEpoch() noexcept
{return dragonLoadEpoch.load(std::memory_order_acquire);}

void QueueQuestItemReceipt(World& world,const RequestInventoryChanges& message) noexcept
{
    try
    {
        if (!world.GetPartyService().IsInParty()||
            world.IsLoadingSave()||!SaveWorldReady()||message.Drop||!message.Item.IsQuestItem||
            !message.QuestId||!message.QuestRef||
            (message.Item.Count!=1&&message.Item.Count!=-1)) return;
        const auto identity=CampaignAccess::LocalIdentity(world);
        if (!identity) return;
        auto& mods=world.GetModSystem();
        QuestPickupPermit::Receipt receipt{
            {StablePickupKey(mods.GetGameId(message.QuestId)),StablePickupKey(mods.GetGameId(message.QuestRef)),
             StablePickupKey(mods.GetGameId(message.Item.BaseId)),message.QuestAlias},
            message.Item.Count,message.QuestInitialEvidence&&message.Item.Count==1};
        if (!receipt.Valid()||QuestPickupPermit::Acknowledged(campaignLink.Journal.Operations(),receipt,identity->Save.Character)) return;
        const auto encoded=receipt.Encode();
        for (const auto& entry:pendingQuestReceipts)
            if (entry.Campaign==identity->Save.Campaign&&entry.Character==identity->Save.Character&&
                entry.Receipt.Encode()==encoded) return;
        if (pendingQuestReceipts.size()>=64)
        {spdlog::warn("STM pending quest item receipt capacity reached");return;}
        pendingQuestReceipts.push_back({std::move(receipt),identity->Save.Campaign,identity->Save.Character});
        nextPull={};
    }
    catch (...) {spdlog::warn("STM could not queue quest item receipt");}
}

bool ReceiveLiveRewardNotice(World& world,const NotifyQuestUpdate& notice) noexcept
{
    const auto own=world.GetTransport().GetLocalPlayerId();
    const bool consumed=!notice.RewardState.empty()||notice.Speaker==own;
    try
    {
        if (!notice.RewardToken||!notice.Stage||notice.SharedRun!=1||
            notice.Status!=NotifyQuestUpdate::StageUpdate||
            (notice.Delivery!=NotifyQuestUpdate::DeliveryKind::Live&&
             notice.Delivery!=NotifyQuestUpdate::DeliveryKind::LiveWithoutHistory)||
            !RefreshLiveRewardSession(world)) return consumed;
        const auto [self,peer]=liveRewardPair;
        if (notice.Speaker!=self&&notice.Speaker!=peer) return consumed;
        const auto form=world.GetModSystem().GetGameId(notice.Id);
        const auto quest=StablePickupKey(form);
        if (quest.empty()) return consumed;
        const auto key=KR::StageKey(quest,notice.Stage);
        if (notice.RewardState.empty())
        {
            liveRewardStages.try_emplace(key,KR::LiveStage{notice.RewardToken,notice.Speaker,
                notice.Speaker==self?peer:self,{}});
            return consumed; // only the source echo is not a native stage
        }
        const auto found=liveRewardStages.find(key);
        if (found==liveRewardStages.end()) return true;
        auto& ticket=found->second;
        const auto state=KR::DecodeLiveState({notice.RewardState.data(),notice.RewardState.size()});
        if (!state||ticket.Token!=notice.RewardToken||!ticket.Pair(self,peer)||
            state->Source!=ticket.Source||state->Peer!=ticket.Peer||
            state->Reward.Quest!=quest||state->Reward.Stage!=notice.Stage) return true;
        const auto encoded=state->Reward.Encode();
        auto& target=ticket.Items[encoded];
        if ((target.Recipient&&target.Recipient!=state->Value.Recipient)||
            (target.Kept&&!state->Value.Kept)||(target.Removed&&!state->Value.Removed)||
            !std::includes(state->Value.Ready.begin(),state->Value.Ready.end(),
                target.Ready.begin(),target.Ready.end())) return true;
        target=state->Value;
        if (const auto it=keywordObservations.find(encoded);it!=keywordObservations.end())
            it->second.NextLiveSend={};
    }
    catch (...) {spdlog::warn("STM live reward notice rejected");}
    return consumed;
}
bool HasLiveRewardStage(World& world,const NotifyQuestUpdate& notice) noexcept
{
    try
    {
        if (!notice.RewardToken||!notice.RewardState.empty()||!RefreshLiveRewardSession(world)) return false;
        const auto [self,peer]=liveRewardPair;
        const auto quest=StablePickupKey(world.GetModSystem().GetGameId(notice.Id));
        if (quest.empty()) return false;
        const auto it=liveRewardStages.find(KR::StageKey(quest,notice.Stage));
        return it!=liveRewardStages.end()&&it->second.Token==notice.RewardToken&&
            it->second.Source==notice.Speaker&&it->second.Source!=self&&it->second.Pair(self,peer);
    }
    catch (...) {return false;}
}
void ResetLiveRewardClient() noexcept
{
    ResetKeywordRewards();
    uniqueRewardEpoch.store(0,std::memory_order_release);
}

void QuestRewardInventoryTouched(TESObjectREFR* owner,uint32_t id) noexcept
{
    if (!owner||owner!=PlayerCharacter::Get()||!id) return;
    try
    {
        std::lock_guard lock(rewardVersionMutex);
        auto it=rewardVersions.find(id);
        if (it!=rewardVersions.end()) it->second=++rewardVersionCounter;
    }
    catch (...) {}
}
QuestRewardAddObservation::QuestRewardAddObservation(TESObjectREFR* owner,TESBoundObject* item,ExtraDataList* extra,
    int32_t count,TESObjectREFR* oldOwner) noexcept
{
    if (!owner||owner!=PlayerCharacter::Get()||!item) return;
    Local=true;
    if (rewardAddDepth++!=0) return;
    QuestRewardInventoryTouched(owner,item->formID);
    try
    {
        const auto epoch=dragonLoadEpoch.load(std::memory_order_acquire);
        const auto quest=NativeUniqueRewardQuest();
        if (!quest||!NativeUniqueRewardStage()||count!=1||oldOwner||extra||
            ScopedInventoryOverride::IsOverriden()||liveRewardEpoch.load(std::memory_order_acquire)!=epoch||
            !World::Exists()||World::Get().IsLoadingSave()||!HasRewardKeyword(item)||
            owner->GetItemCountInInventory(item)!=0) return;
        LegacyEligible=uniqueRewardEpoch.load(std::memory_order_acquire)==epoch;
        Version=TrackRewardVersion(item->formID);
        Owner=owner;Item=item;Quest=quest;Stage=NativeUniqueRewardStage();
        Instance=NativeUniqueRewardInstance();Epoch=epoch;
    }
    catch (...) {}
}
QuestRewardAddObservation::~QuestRewardAddObservation() noexcept
{
    if (!Local) return;
    --rewardAddDepth;
    if (!Owner||!Item) return;
    try
    {
        if (Epoch!=dragonLoadEpoch.load(std::memory_order_acquire)||!CurrentRewardVersion(Item->formID,Version)||
            !World::Exists()||World::Get().IsLoadingSave()||Owner!=PlayerCharacter::Get()||
            !CleanReward(*PlayerCharacter::Get(),Item)) return;
        World::Get().GetRunner().Queue([quest=Quest,stage=Stage,instance=Instance,item=Item->formID,epoch=Epoch,version=Version,legacy=LegacyEligible]{
            RememberKeywordReward(quest,stage,instance,item,epoch,version,legacy);
        });
    }
    catch (...) {}
}
void QuestRewardStageDone(uint32_t quest,uint16_t stage) noexcept
{
    try
    {
        const auto epoch=dragonLoadEpoch.load(std::memory_order_acquire);
        if (liveRewardEpoch.load(std::memory_order_acquire)!=epoch) return;
        auto* q=Cast<TESQuest>(TESForm::GetById(quest));
        if (!q||!(q->flags&TESQuest::RunOnce)||(q->flags&TESQuest::AllowRepeatStages)||
            q->GetStageItemCount(stage)!=1) return;
        completedRewardStages.emplace(quest,q->currentInstanceID,stage);
        for (auto& [key,r]:keywordObservations)
            if (r.Quest==quest&&r.Key.Stage==stage&&r.Instance==q->currentInstanceID&&r.Epoch==epoch)
                r.FragmentDone=true;
    }
    catch (...) {}
}

bool CaptureUniqueQuestAward(uint32_t) noexcept
{
    // The per-item reward interception was superseded by keyword-based
    // classification. Never suppress a native award using the old catalog.
    // Previously saved DA01 receipts/choices are still read by the recovery path.
    return false;
}

bool DeferSharedQuestTurnIn(uint32_t questId,uint32_t baseId,uint32_t npc,uint32_t info) noexcept
{
    try
    {
        auto& world=World::Get();
        if (!questDialogueThread||!world.GetTransport().IsOnline()||!world.GetPartyService().IsInParty()||
            world.IsLoadingSave()||!SaveWorldReady()) return false;
        const auto identity=LiveQuestIdentity(world);
        if (!identity) return false;
        auto* quest=Cast<TESQuest>(TESForm::GetById(questId));
        if (!quest||!(quest->flags&TESQuest::RunOnce)||QuestService::IsNonSyncableQuest(quest)) return false;
        const auto item=FindLiveTurnIn(world,questId,baseId,identity->Character);
        if (!item) return false; // unrelated, personal or ambiguous native condition
        if (item->Consumed)
        {Utils::ShowHudMessage("Общий квестовый предмет уже сдан.");return true;}
        const auto character=identity->Character;
        if (!CanUseSharedTurnIn(world,*item,questId,baseId,character))
        {Utils::ShowHudMessage("Не подтверждён исходный квестовый предмет.");return true;}
        const auto now=std::chrono::steady_clock::now();
        if (deferredQuestTurnIn&&deferredQuestTurnIn->Deadline>now) return true;
        deferredQuestTurnIn=DeferredQuestTurnIn{{item->Quest,item->Reference,item->Item,item->Alias},
            questId,baseId,npc,info,quest->currentInstanceID,identity->Campaign,character,0,now+std::chrono::seconds(8),
            dragonLoadEpoch.load(std::memory_order_acquire),world.GetTransport().GetLocalPlayerId()};
        if (!SendLiveQuestClaim(world,"turnin "+deferredQuestTurnIn->Claim.Encode(),deferredQuestTurnIn->Nonce))
        {
            deferredQuestTurnIn.reset();
            Utils::ShowHudMessage("Не удалось связаться с сервером. Повторите сдачу.");
        }
        return true;
    }
    catch (...) {return false;}
}

bool DeferSharedQuestPickup(TESObjectREFR* ref,uint8_t unk,char processing) noexcept
{
    try
    {
        auto& world=World::Get();
        if (!world.GetTransport().IsOnline()||!world.GetPartyService().IsInParty()||
            world.IsLoadingSave()||!SaveWorldReady()) return false;
        auto pickup=DescribeQuestPickup(world,ref);
        if (!pickup) return false; // personal/non-identified native path
        const auto now=std::chrono::steady_clock::now();
        if (deferredQuestPickup&&deferredQuestPickup->Deadline>now) return true;
        pickup->Unk=unk;pickup->DefaultProcessing=processing;pickup->Deadline=now+std::chrono::seconds(4);
        deferredQuestPickup=std::move(*pickup);
        if (!SendLiveQuestClaim(world,deferredQuestPickup->Claim.Encode(),deferredQuestPickup->Nonce))
        {
            deferredQuestPickup.reset();
            Utils::ShowHudMessage("Не удалось связаться с сервером. Повторите подбор.");
        }
        return true;
    }
    catch (...) {return false;}
}

void QuestService::PollCampaign(const UpdateEvent&) noexcept
{
    ResetQuestReplayForLoad();
    questDialogueThread=true;
    // The live reward route is independent of nextPull, pending and Ready.
    try {PumpLiveKeywordRewards(m_world);}
    catch (...) {spdlog::warn("STM live reward update failed");}
    const auto actionNow=std::chrono::steady_clock::now();
    if (deferredQuestPickup&&deferredQuestPickup->Deadline<=actionNow)
    {deferredQuestPickup.reset();Utils::ShowHudMessage("Сервер не подтвердил подбор. Повторите действие.");}
    if (deferredQuestTurnIn&&deferredQuestTurnIn->Deadline<=actionNow)
    {deferredQuestTurnIn.reset();Utils::ShowHudMessage("Сервер не подтвердил сдачу. Повторите действие.");}
    if (!m_world.GetTransport().IsOnline()||!m_world.GetPartyService().IsInParty())
    {
        uniqueRewardEpoch.store(0,std::memory_order_release);uniqueRewardChoices.clear();
        deferredQuestPickup.reset();deferredQuestTurnIn.reset();
        attemptedQuestPickups.clear();
        attemptedQuestConsumption.clear();
        // Keep already observed native receipts across a brief transport
        // break. ResetQuestReplayForLoad still clears them on a new ESS.
    }
    if (!m_world.GetTransport().IsOnline()||m_world.IsLoadingSave()||!SaveWorldReady())
    {
        uniqueRewardEpoch.store(0,std::memory_order_release);
        deferredQuestPickup.reset();deferredQuestTurnIn.reset();
    }
    if (!m_world.GetTransport().IsOnline()||m_world.IsLoadingSave()||!SaveWorldReady())
    {
        pending={};
        nextPull={};
        return;
    }
    try
    {
        if (CampaignAccess::Mode()!=CampaignReplication::Link::Mode::Ready) return;
        const auto now=std::chrono::steady_clock::now();
        if (now<nextPull || (pending.Nonce && now<pendingDeadline)) return;
        // For two players, a bounded 500ms idle refresh avoids multi-second
        // visibility lag on the receiving client. Catch-up stays immediate.
        nextPull=now+std::chrono::milliseconds(500);
        const auto credential=ActiveCredential();
        const auto stamp=credential ? ReadSave(*credential) : std::nullopt;
        if (!stamp)
        {
            pending={};
            if (!saveWarning) {spdlog::warn("STM campaign replication suspended: missing or incompatible save identity");saveWarning=true;}
            return;
        }
        saveWarning=false;
        pendingLoadEpoch=dragonLoadEpoch.load(std::memory_order_acquire);
        pendingDeadline=now+std::chrono::seconds(8);
        pending={campaignLink.Campaign,++nonce,campaignLink.Profile,campaignLink.Journal.Current()};
        RequestCampaignPull request;
        request.Campaign=pending.Campaign;request.Nonce=pending.Nonce;
        request.Profile=pending.Profile.c_str();request.Revision=pending.Base.Revision;request.Tag=pending.Base.Tag;
        pendingSave=*stamp;
        request.Character=stamp->Character;request.SaveRevision=stamp->Applied.Revision;request.SaveTag=stamp->Applied.Tag;
        request.Credential=credential->Secret.c_str();
        request.Checkpoint=NextCheckpoint(*stamp).c_str();
        SendQuestReceipt(*stamp,request);
        SendKeywordRewards(m_world,*stamp,request);
        SendUniqueReward(m_world,*stamp,request);
        SendRecoveryWitness(*stamp,request); // never displace a protected receipt
        if (!m_world.GetTransport().Send(request)) pending={};
    }
    catch (...) { campaignLink.Fail();spdlog::error("Campaign replica initialization/poll failed"); }
}
void QuestService::OnCampaignRecord(const NotifyCampaignRecord& packet) noexcept
{
    if (packet.State==static_cast<uint32_t>(CampaignReplication::Status::PickupDecision))
    {
        // This response belongs to a single pending native action. It is
        // never imported as a journal row or tied to a replication nonce.
        try
        {
            const auto identity=LiveQuestIdentity(m_world);
            if (!identity||!packet.Nonce||packet.Campaign!=identity->Campaign||!packet.Row.empty()) return;
            ResolveQuestPickup(m_world,packet.Nonce,packet.PickupPermit,identity->Character);
            ResolveQuestTurnIn(m_world,packet.Nonce,packet.PickupPermit,identity->Character);
        }
        catch (...) {spdlog::warn("STM live quest decision rejected");}
        return;
    }
    if (!m_world.GetTransport().IsOnline() || campaignLink.State()!=CampaignReplication::Link::Mode::Ready ||
        !pending.Nonce || packet.Nonce!=pending.Nonce || packet.Campaign!=pending.Campaign) return;
    if (m_world.IsLoadingSave()||pendingLoadEpoch!=dragonLoadEpoch.load(std::memory_order_acquire))
    {
        pending={};
        return;
    }
    try
    {
        const auto credential=ActiveCredential();
        const auto stamp=credential ? ReadSave(*credential) : std::nullopt;
        if (!stamp || *stamp!=pendingSave) {pending={};return;}
        CampaignReplication::Reply reply;
        reply.Campaign=packet.Campaign;reply.Nonce=packet.Nonce;
        reply.Base={packet.BaseRevision,packet.BaseTag};reply.Target={packet.TargetRevision,packet.TargetTag};
        reply.Total=packet.Total;
        if (packet.State>static_cast<uint32_t>(CampaignReplication::Status::LiveOnly) || packet.Row.size()>4096)
        {campaignLink.Fail();return;}
        reply.State=static_cast<CampaignReplication::Status>(packet.State);
        reply.Row.assign(packet.Row.data(),packet.Row.size());
        if (reply.State==CampaignReplication::Status::LiveOnly)
        {
            // Stop protected history processing, not the live connection.
            // The old files and ESS identity are retained unchanged.
            if (reply.Base!=pending.Base||!reply.Row.empty()||packet.PickupPermit) {campaignLink.Fail();return;}
            campaignLink.Fail();
            pending={};nextPull={};
            uniqueRewardEpoch.store(0,std::memory_order_release);
            spdlog::warn("STM server history suspended; live session continues");
            return;
        }
        // The old connection can still hold the character while the guest
        // reconnects. No reply data is accepted until admission succeeds.
        if (reply.State==CampaignReplication::Status::Unavailable)
        {
            pending={};
            nextPull=std::chrono::steady_clock::now()+std::chrono::seconds(2);
            return;
        }
        auto result=CampaignReplication::Receive(campaignLink.Journal,pending,reply);
        pending={};
        if (result==CampaignJournal::Result::Committed)
        {
            nextPull={};
            // A witness is not an applied/durable acknowledgement. Remove
            // it only once the same row is present in the durable replica.
            CleanupRecoveryWitnesses(*stamp);
        }
        else if (result!=CampaignJournal::Result::Duplicate)
        {
            campaignLink.Fail();
            spdlog::error("Campaign replica refused server history; restart after resolving configuration/history");
        }
        if ((result==CampaignJournal::Result::Committed||result==CampaignJournal::Result::Duplicate)&&
            campaignLink.Journal.Current().Revision==reply.Total)
        {
            // Only after the server confirmed the complete prefix for this save.
            try
            {
                CityHomeClient::ReconcileRooms(m_world);
                UpdateUniqueRewards(m_world,*stamp);
                UpdateKeywordRewards(m_world,*stamp);
                RestoreOwnQuestPickups(m_world,campaignLink.Journal,stamp->Character);
                // Reconcile against observed native state, not a permanent
                // "offered" set. Do not enqueue duplicates while the native
                // handler is already waiting on a stage, scene or promotion.
                const auto canDispatch=[this](uint32_t id,uint32_t instance){
                    if (m_heldStages.find(id)!=m_heldStages.end()||
                        m_afterHeldStages.find(id)!=m_afterHeldStages.end()) return false;
                    const auto conflict=m_branchConflicts.find(id);
                    return conflict==m_branchConflicts.end()||conflict->second!=instance;
                };
                ReconcileRepeatStarts(m_world,campaignLink.Journal,stamp->Campaign,stamp->Character,canDispatch);
                for (const auto& update:MissingActiveQuestStages(m_world,campaignLink.Journal,stamp->Character,canDispatch))
                    ReceiveQuestProgress(update);
            }
            catch (...) {spdlog::warn("STM active quest catch-up failed");}
        }
    }
    catch (...) {campaignLink.Fail();spdlog::error("Campaign replica import failed");}
}
