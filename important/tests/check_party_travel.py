"""Execute the two production carriage adapters with simulated Skyrim, transport and time."""
import subprocess, sys, tempfile
from pathlib import Path

root = Path(sys.argv[1], 'Code')
shared = r"""
#include <algorithm>
#include <array>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include <DiagnosticSession.h>
#include <WorldTaskEpoch.h>
#include <functional>
namespace glm {
struct vec3 { float x{}, y{}, z{}; };
vec3 operator-(vec3 a, vec3 b){return {a.x-b.x,a.y-b.y,a.z-b.z};}
float dot(vec3 a,vec3 b){return a.x*b.x+a.y*b.y+a.z*b.z;}
float distance(vec3 a,vec3 b){return std::sqrt(dot(a-b,a-b));}
}
using GameId=unsigned;
struct UpdateEvent{};
enum TravelAction:unsigned{BoardCarriage,ArriveByCarriage,AcceptCarriage,DeclineCarriage,CancelCarriage,OpenTravelMap,ArriveByMarker};
enum TravelNotice:unsigned{InvitePassenger,CancelPassenger,TransportPassenger,InviteMarkerPassenger};
struct NotifyPartyTravel{unsigned Rider{},Trip{},Kind{},Cell{},World{};glm::vec3 Position{};std::string Name;};
struct PartyTravelRequest{unsigned Action{},Rider{},Trip{},Cell{},World{};glm::vec3 Position{};};
"""
server = r"""
struct Party{std::optional<unsigned> JoinedPartyId;};
struct Cell{unsigned WorldSpaceId=1;};
struct Player{
 unsigned id;Party party{{5}};Cell cell;std::vector<NotifyPartyTravel> events;
 auto& GetParty(){return party;} unsigned GetId(){return id;}
 bool bound=true;
 auto GetCharacter(){return bound?std::optional<unsigned>(id):std::nullopt;}
 auto& GetCellComponent(){return cell;}std::string GetUsername(){return "Rider";}
 void Send(const NotifyPartyTravel& n){events.push_back(n);}
};
struct MovementComponent{glm::vec3 Position;};
struct Players:std::vector<Player*>{
 Player* GetById(unsigned id){for(auto *p:*this)if(p->id==id)return p;return nullptr;}
};
struct World{Players players;std::map<unsigned,MovementComponent> movements;unsigned leader=1;
 auto& GetPartyService(){return *this;}bool IsPlayerLeader(const Player* p){return p&&p->id==leader;}
 auto& GetPlayerManager(){return players;}
 template<class T>T* try_get(unsigned id){return movements.count(id)?&movements.at(id):nullptr;}
};
template<class T>struct PacketEvent{Player*pPlayer;T Packet;};
struct OverlayService{World& m_world;
"""
header = (root/'server/Services/OverlayService.h').read_text()
server += header[header.index('    void ResetPlayerWorld('):header.index('\nprotected:')]
server += header[header.index('    struct Ride'):header.index('    entt::scoped_connection m_rideConnection')]
server += r"""
};
int main();
"""
server_cases = r"""
int main(){
 Player rider{1}, yes{2}, no{3}, far{4}, stranger{5}, otherWorld{6};
 stranger.party.JoinedPartyId=27;otherWorld.cell.WorldSpaceId=2;
 World w;w.players={};for(auto* p:{&rider,&yes,&no,&far,&stranger,&otherWorld}){w.players.push_back(p);w.movements[p->id]={};}
 w.movements[2].Position.x=1200;w.movements[4].Position.x=1201;
 OverlayService service{w};auto act=[&](Player& p,unsigned action,unsigned n,unsigned pos=0,unsigned world=1){
   service.OnPartyTravel({&p,{action,1,n,14,world,{float(pos),256,0}}});};
 act(yes,BoardCarriage,99);assert(service.m_rides.empty());
 act(rider,BoardCarriage,1);act(rider,BoardCarriage,1);
 assert(yes.events.size()==1&&no.events.size()==1&&far.events.empty()&&stranger.events.empty()&&otherWorld.events.empty());
 act(no,DeclineCarriage,1);act(no,AcceptCarriage,1);act(yes,AcceptCarriage,1);act(yes,AcceptCarriage,1);
 act(far,AcceptCarriage,1);act(yes,ArriveByCarriage,1,10000);service.UpdateRides({});
 act(rider,ArriveByCarriage,1,500);act(rider,ArriveByCarriage,1,10000,2);service.UpdateRides({});
 assert(yes.events.size()==1);
 act(rider,ArriveByCarriage,1,10000);act(rider,ArriveByCarriage,1,30000);service.UpdateRides({});service.UpdateRides({});
 assert(yes.events.size()==2&&yes.events.back().Kind==TransportPassenger&&yes.events.back().Position.x==10000&&no.events.size()==1);
 act(rider,BoardCarriage,2);act(rider,ArriveByCarriage,2,11000);act(yes,AcceptCarriage,1);service.UpdateRides({});
 assert(yes.events.back().Kind==InvitePassenger);
 act(yes,AcceptCarriage,2);yes.party.JoinedPartyId.reset();service.UpdateRides({});
 assert(yes.events.back().Kind==CancelPassenger);
 act(no,AcceptCarriage,2);service.UpdateRides({});assert(no.events.back().Position.x==11000);
 yes.party.JoinedPartyId=5;act(rider,BoardCarriage,3);act(rider,CancelCarriage,3);service.UpdateRides({});
 assert(yes.events.back().Kind==CancelPassenger);
 act(rider,BoardCarriage,4);w.players.erase(w.players.begin());service.UpdateRides({});
 assert(no.events.back().Kind==CancelPassenger&&service.m_rides.empty());
 auto before=yes.events.size();w.players.push_back(&rider);
 act(rider,OpenTravelMap,10);act(rider,OpenTravelMap,10);service.UpdateRides({});assert(yes.events.size()==before);
 act(rider,CancelCarriage,10);service.UpdateRides({});assert(yes.events.size()==before);
 act(rider,OpenTravelMap,11);act(yes,AcceptCarriage,11);act(rider,ArriveByCarriage,11,12000);service.UpdateRides({});assert(yes.events.size()==before);
 act(rider,ArriveByMarker,11,300);service.UpdateRides({});assert(yes.events.size()==before+1 && yes.events.back().Kind==InviteMarkerPassenger);
 act(yes,AcceptCarriage,11);act(no,DeclineCarriage,11);service.UpdateRides({});assert(yes.events.back().Kind==TransportPassenger);
 act(rider,BoardCarriage,12);act(yes,AcceptCarriage,12);
 w.movements[yes.id].Position.x=1300;no.cell.WorldSpaceId=2;
 act(rider,ArriveByCarriage,12,9530);service.UpdateRides({});
 assert(yes.events.back().Kind==CancelPassenger && no.events.back().Kind==CancelPassenger);
 assert(service.m_rides.empty());w.movements[yes.id].Position.x=1200;no.cell.WorldSpaceId=1;
 act(rider,BoardCarriage,13);act(yes,AcceptCarriage,13);w.leader=2;
 service.UpdateRides({});assert(service.m_rides.empty()&&yes.events.back().Kind==CancelPassenger);w.leader=1;
 act(rider,BoardCarriage,5);service.m_rides.at(1).expires={};
 act(yes,AcceptCarriage,5);service.UpdateRides({});assert(yes.events.back().Kind==CancelPassenger&&service.m_rides.empty());
 // Reload of the leader cancels both accepted and invited passengers,
 // before new character binding even if party and player IDs remain.
 act(rider,BoardCarriage,20);act(yes,AcceptCarriage,20);act(rider,ArriveByCarriage,20,11000);
 service.ResetPlayerWorld(1);assert(service.m_rides.empty());
 assert(yes.events.back().Kind==CancelPassenger&&yes.events.back().Trip==20);
 assert(no.events.back().Kind==CancelPassenger&&no.events.back().Trip==20);
 auto y=yes.events.size(),n=no.events.size();
 service.ResetPlayerWorld(1);service.UpdateRides({});act(yes,AcceptCarriage,20);
 assert(yes.events.size()==y&&no.events.size()==n);
 // An unannounced fast-travel arm has no prompt to cancel.
 act(rider,OpenTravelMap,21);service.ResetPlayerWorld(1);
 assert(service.m_rides.empty()&&yes.events.size()==y&&no.events.size()==n);
 // A passenger reload must not cancel the unaffected passenger.
 act(rider,BoardCarriage,22);act(yes,AcceptCarriage,22);act(no,AcceptCarriage,22);
 service.ResetPlayerWorld(2);act(yes,AcceptCarriage,22);
 y=yes.events.size();
 act(rider,ArriveByCarriage,22,11000);service.UpdateRides({});
 assert(service.m_rides.empty()&&yes.events.size()==y&&no.events.back().Kind==TransportPassenger&&no.events.back().Trip==22);
 // No destination may be dispatched while the leader has no actor.
 act(rider,BoardCarriage,23);act(yes,AcceptCarriage,23);act(rider,ArriveByCarriage,23,11000);
 rider.bound=false;service.UpdateRides({});
 assert(service.m_rides.empty()&&yes.events.back().Kind==CancelPassenger&&yes.events.back().Trip==23);
 rider.bound=true;act(rider,BoardCarriage,24);assert(service.m_rides.count(1));
 service.ResetPlayerWorld(2);service.ResetPlayerWorld(3);assert(service.m_rides.empty());
 // A cancel followed immediately by a new board must not be rejected
 // merely because the update tick has not run yet.
 act(rider,BoardCarriage,30);act(yes,AcceptCarriage,30);
 act(rider,CancelCarriage,30);
 assert(service.m_rides.empty()&&yes.events.back().Kind==CancelPassenger&&yes.events.back().Trip==30);
 act(rider,BoardCarriage,31);assert(service.m_rides.at(1).number==31);
 act(rider,CancelCarriage,31);
 // A former leader must not emit a new marker invitation on late arrival.
 act(rider,OpenTravelMap,32);auto oldCount=yes.events.size();
 w.leader=2;act(rider,ArriveByMarker,32,300);
 assert(yes.events.size()==oldCount&&!service.m_rides.at(1).destination.Cell);
 service.UpdateRides({});assert(service.m_rides.empty());
}
"""
client = r"""
struct TESForm{unsigned formID{};static std::map<unsigned,TESForm*> forms;
 static TESForm* GetById(unsigned id){return forms[id];}virtual ~TESForm()=default;};
std::map<unsigned,TESForm*> TESForm::forms;
template<class T>T* Cast(TESForm*p){return dynamic_cast<T*>(p);}
struct TESObjectREFR:TESForm{
 glm::vec3 position{};TESForm* space{};auto GetWorldSpace(){return space;}
 enum OpenState:uint8_t{kNone,kOpen,kOpening,kClosed,kClosing};
 uint32_t handleValue{};bool deleted{};
 struct Handle{struct{uint32_t iBits;}handle;};
 Handle GetHandle()const noexcept{return {{handleValue}};}
 bool IsDeleted()const{return deleted;}
 static inline uint32_t nullHandle=0xffffffff;
 static inline std::map<uint32_t,TESObjectREFR*> refs;
 static uint32_t* GetNullHandle(){return &nullHandle;}
 static TESObjectREFR* GetByHandle(uint32_t h){auto i=refs.find(h);return i==refs.end()?nullptr:i->second;}
};
struct Actor:TESObjectREFR{};
struct TESBoundObject:TESForm{};
struct TESQuest:TESForm{TESObjectREFR* alias{};auto GetAliasedRef(unsigned i){assert(i==14);return alias;}};
struct PlayerCharacter:Actor{TESForm* parentCell{};bool combat{},combatKnown=true;
 static PlayerCharacter*Get(){static PlayerCharacter p;return &p;} auto GetParentCellEx(){return parentCell;}
 struct State{bool IsBleedingOut(){return false;}} actorState;
 bool IsInCombat(bool ifUnavailable){return combatKnown ? combat : ifUnavailable;}bool IsDead(){return false;}bool GetNiNode(){return true;}};
using BSFixedString=std::string;struct UI{bool blocked{},open{},loading{},menuSystemVisible=true,modal{};unsigned numPausesGame{},numItemMenus{};bool GetMenuOpen(const BSFixedString& n)const{return n=="MapMenu"?open:loading;}static UI*Get(){static UI ui;return &ui;}bool IsUnpausedMenuOpen()const{return blocked;}};
"""
# Use the actual activation event declaration and identity resolver. A mock
# with the old raw-pointer fields previously hid an invalid consumer API.
activation_header=(root/'client/Events/ActivateEvent.h').read_text()
activation_source=(root/'client/Games/Skyrim/TESObjectREFR.cpp').read_text()
begin=activation_source.index('ActivateEvent::ActivateEvent(')
end=activation_source.index('bool TP_MAKE_THISCALL(HookActivate,',begin)
client += activation_header.replace('#pragma once','') + activation_source[begin:end]
client += r"""
struct Party{bool joined=true;unsigned leader=7;bool IsInParty(){return joined;}bool IsLeader(){return joined&&leader==7;}unsigned GetLeaderPlayerId(){return leader;}};
struct Mods{bool GetServerModId(unsigned id,unsigned&out){out=id;return id!=0;}};
enum class BSTEventResult{kOk};
struct TESFastTravelEndEvent{};
template<class T>struct EventDispatcher{};
struct Runner {
 WorldTaskEpoch epoch;
 std::vector<std::function<void()>> jobs;
 uint64_t WorldTicket()const{return epoch.Ticket();}
 bool AllowsWorldTicket(uint64_t t)const{return epoch.Allows(t);}
 void Queue(std::function<void()> f){const auto t=epoch.Ticket();if(epoch.Allows(t))jobs.push_back([this,t,f=std::move(f)]{if(epoch.Allows(t))f();});}
 void Drain(){auto batch=std::move(jobs);jobs.clear();for(auto& f:batch)f();}
};
struct World{Party p;Mods m;Runner runner;bool resetting{};
 auto& GetPartyService(){return p;}auto& GetModSystem(){return m;}bool IsLoadingSave(){return resetting;}
 bool IsWorldResetPending(){return resetting;}auto& GetRunner(){return runner;}};
struct Transport{bool connected=true,sendOK=true;std::vector<PartyTravelRequest> sent;
 unsigned attempts{};
 bool IsConnected(){return connected;}unsigned GetLocalPlayerId(){return 7;}bool Send(PartyTravelRequest p){++attempts;if(!sendOK)return false;sent.push_back(p);return true;}};
struct NotifyTeleport{unsigned CellId{},WorldSpaceId{};glm::vec3 Position{};};
struct CefListValue{static auto Create(){return std::make_shared<CefListValue>();}
 void SetInt(int,unsigned){}void SetString(int,const char*){}};
struct OverlayClient{bool active{};void SetUIVisible(bool flag){active=flag;}};
struct Overlay{std::vector<std::string> events;template<class... T>void ExecuteAsync(std::string e,T...){events.push_back(e);}};
struct OverlayService{World m_world;Transport m_transport;Overlay ui;OverlayClient client;
 bool m_showingProgress{};Overlay* m_pOverlay=&ui;
 bool GetInGame(){return true;}bool GetActive(){return client.active;}
 std::vector<NotifyTeleport> jumps;void OnNotifyTeleport(NotifyTeleport p){jumps.push_back(p);}
 void AnswerCarriage(unsigned,unsigned,bool)noexcept;void OnBoardCarriage(const ActivateEvent&)noexcept;
 void OnTravelNotice(const NotifyPartyTravel&)noexcept;void UpdateCarriage()noexcept;void ClearCarriage()noexcept;
 void CloseTravelPrompt()noexcept;void UpdateMapTravel()noexcept;void ConfirmMarkerTravel()noexcept;
 BSTEventResult OnEvent(const TESFastTravelEndEvent*,const EventDispatcher<TESFastTravelEndEvent>*);
"""
header = (root/'client/Services/OverlayService.h').read_text()
client += header[header.index('    uint32_t m_tripCounter'):header.index('    entt::scoped_connection m_boardConnection')]
client += '};\n'
client_cases = r"""
int main(){
 OverlayService s;s.m_gameOverlayClient=&s.client;
 auto* player=PlayerCharacter::Get();TESForm cell,world;cell.formID=12;world.formID=1;
 player->parentCell=&cell;player->space=&world;
 TESObjectREFR tavern,seat,marker;Actor npc;
 tavern.formID=101;tavern.handleValue=1;seat.formID=0x1070F0;seat.handleValue=2;
 npc.formID=102;npc.handleValue=3;player->formID=0x14;player->handleValue=4;
 TESObjectREFR::refs={{1,&tavern},{2,&seat},{3,&npc},{4,player}};
 marker.space=&world;marker.position.x=15000;TESForm::forms[0x108D8D]=&marker;
 auto activation=[](TESObjectREFR* object,Actor* actor){
     return ActivateEvent(object,actor,nullptr,1,true,0,TESObjectREFR::kNone);
 };
 s.OnBoardCarriage(activation(&tavern,player));s.OnBoardCarriage(activation(&seat,&npc));assert(s.m_transport.sent.empty());
 auto board=activation(&seat,player);
 TESObjectREFR::refs.erase(2);s.OnBoardCarriage(board);assert(s.m_transport.sent.empty());
 TESObjectREFR::refs[2]=&tavern;s.OnBoardCarriage(board);assert(s.m_transport.sent.empty());
 TESObjectREFR::refs[2]=&seat;seat.deleted=true;s.OnBoardCarriage(board);assert(s.m_transport.sent.empty());seat.deleted=false;
 TESObjectREFR::refs.erase(4);s.OnBoardCarriage(board);assert(s.m_transport.sent.empty());
 TESObjectREFR::refs[4]=player;
 s.m_transport.sendOK=false;s.OnBoardCarriage(board);assert(!s.m_boardedTrip&&s.m_transport.sent.empty());
 s.m_transport.sendOK=true;
 s.OnBoardCarriage(board);s.OnBoardCarriage(board);assert(s.m_transport.sent.size()==1);
 s.UpdateCarriage();assert(s.m_transport.sent.size()==1);
 player->position.x=9000;s.UpdateCarriage();assert(s.m_transport.sent.size()==1);
 player->position=marker.position;s.UpdateCarriage();s.UpdateCarriage();
 assert(s.m_transport.sent.size()==2&&s.m_transport.sent.back().Action==ArriveByCarriage&&s.m_transport.sent.back().Cell==12);
 s.m_world.p.leader=9;
 NotifyPartyTravel notice;notice.Rider=9;notice.Trip=20;notice.Name="Other";s.OnTravelNotice(notice);
 UI::Get()->blocked=true;s.UpdateCarriage();assert(!s.GetActive());UI::Get()->blocked=false;
 s.UpdateCarriage();s.UpdateCarriage();assert(s.GetActive()&&s.ui.events.size()==1);
 s.AnswerCarriage(9,99,true);assert(s.GetActive());s.AnswerCarriage(9,20,false);assert(!s.GetActive());
 notice.Kind=TransportPassenger;notice.Cell=12;notice.World=1;s.OnTravelNotice(notice);s.UpdateCarriage();assert(s.jumps.empty());
 notice.Kind=InvitePassenger;notice.Trip++;s.OnTravelNotice(notice);s.UpdateCarriage();s.AnswerCarriage(9,21,true);
 s.AnswerCarriage(9,21,true);notice.Kind=TransportPassenger;s.OnTravelNotice(notice);
 player->combatKnown=false;s.UpdateCarriage();assert(s.jumps.empty());player->combatKnown=true;
 player->combat=true;s.UpdateCarriage();assert(s.jumps.empty());player->combat=false;s.UpdateCarriage();
 s.OnTravelNotice(notice);s.UpdateCarriage();assert(s.jumps.size()==1&&s.jumps[0].CellId==12);
 notice.Kind=InvitePassenger;notice.Trip++;s.OnTravelNotice(notice);s.UpdateCarriage();s.client.active=false;
 s.UpdateCarriage();assert(s.m_transport.sent.back().Action==DeclineCarriage);
 s.client.active=true;notice.Trip++;s.OnTravelNotice(notice);s.UpdateCarriage();s.AnswerCarriage(9,23,false);assert(s.client.active);
 notice.Trip++;s.client.active=false;s.OnTravelNotice(notice);s.UpdateCarriage();s.ClearCarriage();assert(!s.client.active&&!s.m_offer);
 // A rejected transport send must not arm a ride or consume a later destination.
 notice.Trip++;notice.Kind=InvitePassenger;s.OnTravelNotice(notice);s.UpdateCarriage();
 s.m_transport.sendOK=false;s.AnswerCarriage(9,notice.Trip,true);
 assert(!s.m_offer&&!s.m_acceptedRide);
 notice.Kind=TransportPassenger;s.OnTravelNotice(notice);s.UpdateCarriage();assert(s.jumps.size()==1);
 s.m_transport.sendOK=true;
 s.m_world.p.leader=7;
 s.m_shareNpc=false;size_t count=s.m_transport.sent.size();s.OnBoardCarriage(activation(&seat,player));assert(s.m_transport.sent.size()==count);
 s.m_shareMap=false;UI::Get()->open=true;s.UpdateMapTravel();assert(s.m_transport.sent.size()==count);
 s.m_shareMap=true;s.UpdateMapTravel();assert(s.m_transport.sent.back().Action==OpenTravelMap);
 UI::Get()->open=false;s.UpdateMapTravel();assert(s.m_transport.sent.size()==count+1);
 TESFastTravelEndEvent event;
 s.OnEvent(&event,nullptr);assert(!s.m_mapConfirmed);
 s.m_world.runner.Drain();assert(s.m_mapConfirmed);
 player->position.x+=100;s.UpdateMapTravel();assert(s.m_transport.sent.back().Action==ArriveByMarker);
 s.UpdateMapTravel();assert(s.m_transport.sent.size()==count+2);
 UI::Get()->open=true;s.UpdateMapTravel();UI::Get()->open=false;s.UpdateMapTravel();
 s.m_mapExpires={};s.UpdateMapTravel();assert(s.m_transport.sent.back().Action==CancelCarriage);
 // Actual native callback with an old trip or old world, not a direct confirm.
 s.OnEvent(&event,nullptr);assert(s.m_world.runner.jobs.empty());
 UI::Get()->open=true;s.UpdateMapTravel();
 assert(s.m_mapTrip.load()!=0&&!s.m_mapConfirmed);
 s.OnEvent(&event,nullptr);s.ClearCarriage();s.UpdateMapTravel();
 assert(s.m_mapTrip.load()!=0);s.m_world.runner.Drain();assert(!s.m_mapConfirmed);
 s.OnEvent(&event,nullptr);s.m_world.runner.epoch.Suspend();s.m_world.runner.epoch.Resume();
 s.m_world.runner.Drain();assert(!s.m_mapConfirmed);
 s.m_world.resetting=true;s.OnEvent(&event,nullptr);assert(s.m_world.runner.jobs.empty());
 s.m_world.resetting=false;s.OnEvent(&event,nullptr);s.m_world.runner.Drain();assert(s.m_mapConfirmed);
 // A carriage supersedes a confirmed map arm. The next map can arm again.
 s.m_shareNpc=true;s.OnBoardCarriage(board);
 assert(s.m_boardedTrip&&!s.m_mapTrip&&!s.m_mapConfirmed);
 s.ClearCarriage();
 s.m_transport.sendOK=false;auto attempts=s.m_transport.attempts;
 s.UpdateMapTravel();assert(!s.m_mapTrip&&s.m_transport.attempts==attempts+1);
 s.UpdateMapTravel();assert(s.m_transport.attempts==attempts+1);
 s.OnEvent(&event,nullptr);assert(s.m_world.runner.jobs.empty());
 s.m_transport.sendOK=true;s.m_mapRefresh={};s.UpdateMapTravel();
 assert(s.m_mapTrip&&!s.m_mapConfirmed&&s.m_transport.sent.back().Action==OpenTravelMap);
 s.m_world.resetting=true;s.UpdateMapTravel();assert(!s.m_mapTrip&&!s.m_mapConfirmed);
 s.m_world.resetting=false;s.UpdateMapTravel();assert(s.m_mapTrip);
}
"""
# Reload and disconnect both cancel the transient trip before releasing actors.
game=(root/'server/GameServer.cpp').read_text()
for begin,end in [('void GameServer::OnDisconnection(', 'void GameServer::ReleasePlayerActors('),
                  ('void GameServer::ResetPlayerWorld(', 'bool GameServer::Send(')]:
    route=game[game.index(begin):game.index(end,game.index(begin))]
    assert route.index('at<OverlayService>().ResetPlayerWorld(')<route.index('ReleasePlayerActors(')
    if 'NotifyWorldReload ready' in route:
        assert route.index('at<OverlayService>().ResetPlayerWorld(')<route.index('NotifyWorldReload ready')
chat=(root/'server/Services/OverlayService.cpp').read_text()
chat=chat[chat.index('void OverlayService::HandleChatMessage('):chat.index('void OverlayService::OnPlayerDialogue(')]
assert chat.index('if(!character)return;')<chat.index('GetScriptService().HandleChatMessage(*character')
with tempfile.TemporaryDirectory() as td:
    for side, mocks, tests, path in [('server',server,server_cases,'server/Services/PartyTravel.cpp'),
                                     ('client',client,client_cases,'client/Services/Generic/PartyTravel.cpp')]:
        source=(root/path).read_text()
        cpp=Path(td,side+'.cpp')
        # Execute the native callback body too; the dispatcher itself is modeled.
        cpp.write_text(shared+mocks+source[source.index('namespace\n{'):]+tests)
        exe=Path(td,side)
        subprocess.run(['g++','-std=c++20','-pthread','-Wall','-Werror','-I',str((root/'common').resolve()),str(cpp),'-o',str(exe)],check=True)
        subprocess.run([str(exe)],check=True)
        print('PASS',side,'carriage production handlers')


# QA-01 E: real client calendar admission / deferred first update.
calendar=(root/"client/Services/Generic/CalendarService.cpp").read_text()
server_calendar=(root/"server/Services/CalendarService.cpp").read_text()
def extract_calendar(src,signature):
    i=src.index(signature);j=src.index("{",i);depth=1;k=j+1
    while depth:
        depth+=(src[k]=="{")-(src[k]=="}");k+=1
    return src[i:k]
clock_code=r"""
#include <cassert>
#include <cstdint>
#include <cmath>
#include <optional>
#include <limits>
#include <vector>
#include <RestClock.h>
struct TimeModel{float TimeScale=20.f,Time=12.f;uint32_t Year=1,Month=1,Day=1;};
struct DateTime{
 TimeModel m_timeModel;
 DateTime()=default;DateTime(TimeModel t):m_timeModel(t){}
 static uint32_t GetNumberOfDaysByMonthIndex(int m){return m==1?28:31;}
 void Update(uint64_t){}
};
struct Global{float f;};
struct TimeData{
 Global* GameDay{};Global* GameMonth{};Global* GameYear{};Global* GameHour{};
 Global* GameDaysPassed{};Global* TimeScale{};
 static inline TimeData* current{};static TimeData* Get(){return current;}
};
struct ServerTimeSettings{TimeModel timeModel;uint32_t Revision{};bool RestAdvance{};};
struct RequestRestTime{TimeModel Start,Arrival;uint32_t Revision{};};
struct Party{bool joined{};std::vector<uint32_t> members;
 bool IsInParty()const{return joined;}const auto& GetPartyMembers()const{return members;}};
struct TransportService{bool online=true;uint32_t GetLocalPlayerId(){return 7;}
 bool IsOnline(){return online;}std::vector<RequestRestTime> sent;
 bool Send(const RequestRestTime& r){sent.push_back(r);return true;}};
struct World{bool loading{},resetting{};Party party;struct Settings{bool SyncPlayerCalendar=false;}settings;
 bool IsLoadingSave(){return loading;}bool IsWorldResetPending(){return resetting;}
 bool IsGameThread(){return true;}Party& GetPartyService(){return party;}
 Settings& GetServerSettings(){return settings;}
 uint64_t GetTick(){return 100;}
};
bool RestMenu(){return true;}
namespace spdlog{void warn(const char*){}}
namespace fmt{template<class...T>int format(const char*,T...){return 0;}}
namespace RuntimeDiagnostics{template<class F>void RecordLazy(const char*,F f){f();}}
constexpr float kTransitionSpeed=5.f;
struct CalendarService{
 World m_world;TransportService m_transport;bool s_resting{},s_gameClockLocked{};std::optional<ServerTimeSettings> m_deferred;
 DateTime m_onlineTime,m_localTime,m_offlineTime;uint32_t m_revision{},m_restRevision{};
 std::optional<uint32_t> m_restPeer;TimeModel m_restStart{};float m_restStartDays{};
 uint64_t m_lastTick{},m_lastLogTick{};double m_dayRemainder{};float m_fadeTimer{};
 void OnTimeUpdate(const ServerTimeSettings&)noexcept;
 void ConfirmRest()noexcept;void FinishRest()noexcept;void ResetClock()noexcept;
};
"""
clock_code+=extract_calendar(calendar,"bool ReadyClock(")
clock_code+=extract_calendar(calendar,"bool ReadClockModel(")
clock_code+=extract_calendar(calendar,"std::optional<uint32_t> RestPeer(")
clock_code+=extract_calendar(calendar,"void CalendarService::ConfirmRest(")
clock_code+=extract_calendar(calendar,"void CalendarService::FinishRest(")
clock_code+=extract_calendar(calendar,"void CalendarService::ResetClock(")
clock_code+=extract_calendar(calendar,"void CalendarService::OnTimeUpdate(")
clock_code+=r"""
int main(){
 CalendarService service;
 ServerTimeSettings first;first.timeModel.Time=8;first.Revision=1;
 service.OnTimeUpdate(first);assert(!service.s_gameClockLocked&&service.m_deferred);
 ServerTimeSettings newer=first;newer.timeModel.Time=10;newer.Revision=2;
 service.OnTimeUpdate(newer);assert(service.m_deferred->Revision==2);
 Global day{5},month{2},year{201},hour{6},elapsed{30},scale{20};
 TimeData globals{&day,&month,&year,&hour,&elapsed,&scale};TimeData::current=&globals;
 day.f=std::numeric_limits<float>::quiet_NaN();
 auto invalid=*service.m_deferred;service.OnTimeUpdate(invalid);assert(!service.s_gameClockLocked&&service.m_deferred);
 day.f=5;auto pending=*service.m_deferred;service.OnTimeUpdate(pending);
 assert(service.s_gameClockLocked&&!service.m_deferred&&service.m_revision==2);
 assert(service.m_localTime.m_timeModel.Year==201&&service.m_localTime.m_timeModel.Day==5);
 assert(service.m_onlineTime.m_timeModel.Time==10);
 TimeData::current=nullptr;newer.Revision=3;service.OnTimeUpdate(newer);assert(service.m_deferred);
 TimeData::current=&globals;service.s_resting=true;newer.Revision=4;service.OnTimeUpdate(newer);
 assert(service.m_deferred->Revision==4&&service.m_revision==2);
 service.s_resting=false;pending=*service.m_deferred;service.OnTimeUpdate(pending);
 assert(!service.m_deferred&&service.m_revision==4);
 // No party must not suppress the original local sleep/wait clock.
 service.ConfirmRest();assert(service.s_resting&&!service.m_restPeer);
 elapsed.f+=.125f;service.FinishRest();
 assert(!service.s_resting&&service.m_transport.sent.empty());
 assert(service.m_onlineTime.m_timeModel.Time==13.f);
 assert(elapsed.f==30.125f); // native elapsed not added a second time
 auto& party=service.m_world.party;party.joined=true;party.members={7,9};
 service.ConfirmRest();assert(service.m_restPeer==9);
 elapsed.f+=.125f;service.FinishRest();
 assert(service.m_transport.sent.size()==1&&service.m_transport.sent[0].Arrival.Time==16.f);
 // A different duo at completion must not inherit the previous rest.
 service.ConfirmRest();party.members={7,11};elapsed.f+=.125f;service.FinishRest();
 assert(service.m_transport.sent.size()==1&&!service.m_restPeer);
 party.members={7};service.ConfirmRest();assert(service.s_resting&&!service.m_restPeer);
 party.members={7,9};elapsed.f+=.125f;service.FinishRest();
 assert(service.m_transport.sent.size()==1);
 service.m_world.resetting=true;service.ConfirmRest();assert(!service.s_resting);
 service.OnTimeUpdate(first);assert(service.m_revision==4);
 service.m_world.resetting=false;
 service.ConfirmRest();assert(service.m_restPeer==9);
 service.m_dayRemainder=0.00001;service.ResetClock();assert(service.m_dayRemainder==0);assert(!service.m_restPeer&&!service.s_resting&&!service.s_gameClockLocked);
}
"""
with tempfile.TemporaryDirectory() as d:
    src=Path(d)/"calendar_admission.cpp";src.write_text(clock_code)
    exe=src.with_suffix("")
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined","-I",str(root/"common"),str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
update=extract_calendar(calendar,"void CalendarService::HandleUpdate(")
assert update.index("if(!s_resting&&m_deferred)")<update.index("if(!s_gameClockLocked)return;")
assert "const auto pending=*m_deferred;" in update
join=extract_calendar(server_calendar,"void CalendarService::OnPlayerJoin(")
assert join.index("RestClock::Valid(incoming")<join.index("RestClock::HoursBetween(")
assert "GetTimeInDays() >" not in join
print("PASS calendar: native readiness, initial local calendar, rest deferral, native solo/duo rest and same-peer admission, validated server join")


# QA-01 E: real direct teleport server/client handlers. Native lookup,
# grid loading and movement are simulated; no Skyrim ABI claim.
teleport_server=(root/'server/Services/OverlayService.cpp').read_text()
teleport_client=(root/'client/Services/Generic/OverlayService.cpp').read_text()
teleport_mocks=r"""
#include <cassert>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <vector>
#include <string>
struct GameId{uint32_t BaseId{},ModId{};operator bool()const{return BaseId||ModId;}};
struct Pos{float x{},y{},z{};};
struct NotifyTeleport{GameId CellId{},WorldSpaceId{};Pos Position{};};
struct TeleportRequest{unsigned PlayerId{};};
struct CellData{GameId Cell{},WorldSpaceId{};};
struct MovementComponent{Pos Position{};};
struct Player{bool bound=true;CellData cell;std::vector<NotifyTeleport> sent;
 auto GetCharacter(){return bound?std::optional<unsigned>(1):std::nullopt;}
 auto& GetCellComponent(){return cell;}void Send(const NotifyTeleport& p){sent.push_back(p);}};
template<class T>struct PacketEvent{Player* pPlayer;T Packet;};
struct TESForm{unsigned formID{};static inline TESForm* cell{};static inline TESForm* space{};
 static TESForm* GetById(unsigned id){return id==1?cell:id==2?space:nullptr;}virtual ~TESForm()=default;};
template<class T>T* Cast(TESForm* p){return dynamic_cast<T*>(p);}
struct TESObjectCELL:TESForm{};
struct TESWorldSpace:TESForm{int loads{};TESObjectCELL* result{};
 TESObjectCELL* LoadCell(int32_t,int32_t){++loads;return result;}};
struct GridCellCoords{int32_t X{},Y{};static GridCellCoords CalculateGridCellCoords(const Pos& p){
 return {static_cast<int32_t>(std::floor(p.x/4096.f)),static_cast<int32_t>(std::floor(p.y/4096.f))};}};
struct PlayerCharacter{static inline PlayerCharacter* current{};int moves{};
 static auto Get(){return current;}void MoveTo(TESObjectCELL*,const Pos&){++moves;}};
struct Mods{unsigned lookups{};unsigned GetGameId(GameId id){++lookups;return id.BaseId;}};
struct Transport{unsigned GetLocalPlayerId(){return 1;}};
namespace RuntimeDiagnostics{template<class F>void RecordLazy(const char*,F f){f();}}
namespace fmt{template<class...T>int format(const char*,T...){return 0;}}
namespace spdlog{void error(const char*){}}
struct OverlayService;
struct World{Player* target{};MovementComponent* movement{};Mods mods;bool loading{},resetting{};
 OverlayService* overlay{};World& GetPlayerManager(){return *this;}Player* GetById(unsigned){return target;}
 template<class T>T* try_get(unsigned){return movement;}Mods& GetModSystem(){return mods;}
 bool IsLoadingSave(){return loading;}bool IsWorldResetPending(){return resetting;}
 OverlayService& GetOverlayService(){return *overlay;}};
struct OverlayService{World& m_world;Transport m_transport;int errors{};
 void SendSystemMessage(const char*){++errors;}
 void OnTeleport(const PacketEvent<TeleportRequest>&)const noexcept;
 void OnNotifyTeleport(const NotifyTeleport&)noexcept;};
"""
teleport_code=teleport_mocks+extract_calendar(teleport_server,"void OverlayService::OnTeleport(")+extract_calendar(teleport_client,"void OverlayService::OnNotifyTeleport(")+r"""
int main(){
 World world;OverlayService service{world,{}};world.overlay=&service;
 Player sender,target;world.target=&target;
 MovementComponent movement{{8,9,10}};target.cell.Cell={1,0};
 auto request=[&](){service.OnTeleport({&sender,{2}});return sender.sent.back();};
 target.bound=false;auto denied=request();assert(!denied.CellId&&!denied.WorldSpaceId);
 target.bound=true;denied=request();assert(!denied.CellId);
 world.movement=&movement;auto valid=request();assert(valid.CellId.BaseId==1&&valid.Position.x==8);
 movement.Position.x=std::numeric_limits<float>::quiet_NaN();denied=request();assert(!denied.CellId);
 movement.Position.x=8;world.target=nullptr;denied=request();assert(!denied.CellId);
 world.target=&target;target.cell.Cell={};target.cell.WorldSpaceId={};denied=request();assert(!denied.CellId&&!denied.WorldSpaceId);
 target.cell.WorldSpaceId={2,0};auto exterior=request();assert(exterior.WorldSpaceId.BaseId==2);
 TESObjectCELL cell;cell.formID=1;TESForm::cell=&cell;
 TESWorldSpace space;space.result=&cell;TESForm::space=&space;
 PlayerCharacter player;
 service.OnNotifyTeleport(valid);assert(!world.mods.lookups);
 PlayerCharacter::current=&player;
 world.loading=true;service.OnNotifyTeleport(valid);world.loading=false;
 world.resetting=true;service.OnNotifyTeleport(valid);world.resetting=false;
 assert(!player.moves&&!world.mods.lookups);
 service.OnNotifyTeleport(denied);assert(service.errors==1&&!world.mods.lookups);
 auto bad=valid;bad.Position.z=std::numeric_limits<float>::infinity();
 service.OnNotifyTeleport(bad);assert(service.errors==2&&!world.mods.lookups);
 bad=exterior;bad.Position.x=std::numeric_limits<float>::max();
 service.OnNotifyTeleport(bad);assert(service.errors==3&&!space.loads&&!player.moves);
 service.OnNotifyTeleport(valid);assert(player.moves==1&&!space.loads);
 service.OnNotifyTeleport(exterior);assert(player.moves==2&&space.loads==1);
}
"""
with tempfile.TemporaryDirectory() as d:
    src=Path(d)/"teleport_admission.cpp";src.write_text(teleport_code)
    exe=src.with_suffix("")
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined","-fsanitize=float-cast-overflow",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS direct teleport: missing binding, invalid destination, native world readiness, interior/exterior movement")
