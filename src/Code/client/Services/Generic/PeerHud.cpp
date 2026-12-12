#include <DiagnosticSession.h>
#include <spdlog/fmt/fmt.h>
#include <TiltedOnlinePCH.h>
#include <Services/OverlayService.h>
#include <Services/NativePersonalStorage.h>
#include <PersonalStorageHud.h>
#include <Services/CharacterService.h>
#include <Services/PartyService.h>
#include <Services/TransportService.h>
#include <World.h>
#include <PlayerCharacter.h>
#include <Forms/TESObjectCELL.h>
#include <NetImmerse/NiNode.h>
#include <Interface/UI.h>
#include <Interface/Menus/HUDMenuUtils.h>
#include <PeerHudLayout.h>
#include <imgui.h>
#include <cfloat>
#include <Forms/TESWorldSpace.h>
#include <ExtraData/ExtraDataList.h>
#include <Games/Overrides.h>
#include <filesystem>
#include <fstream>
#include <base/simpleini/SimpleIni.h>
#include <set>

namespace
{
// Existing native ExtraTeleport layout, also documented in
// CommonLibSSE-NG RE/E/ExtraTeleport.h. Read-only linked door handle.
struct TeleportDataPrefix { uint32_t LinkedDoor; };
struct DoorTeleportExtra : BSExtraData { TeleportDataPrefix* Data; };
static_assert(offsetof(DoorTeleportExtra,Data)==0x10);
static_assert(sizeof(DoorTeleportExtra)==0x18);

uint32_t LinkedDoorHandle(TESObjectREFR* door) noexcept
{
    auto* extra=door->GetExtraDataList();
    if (!extra) return 0;
    uint32_t result{};
    {
        extra->lock.LockForRead();
        ScopedExtraDataOverride scope;
        auto* raw=extra->GetByType(ExtraDataType::Teleport);
        if (raw)
        {
            auto* data=static_cast<DoorTeleportExtra*>(raw)->Data;
            if (data) result=data->LinkedDoor;
        }
        extra->lock.UnlockRead();
    }
    return result;
}

bool IsDoor(TESObjectREFR* ref) noexcept
{
    return ref&&ref->baseForm&&ref->baseForm->formType==FormType::Door&&
        !ref->IsDeleted()&&!ref->IsDisabled();
}

// The engine's resolved cell references are the only portal graph. Never
// force cell loads or create a synthetic quest target/player replica.
// A bounded search is used only when the two spaces actually differ.
Vector<uint32_t> ReadDoors(TESObjectCELL* cell) noexcept
{
    Vector<uint32_t> ids;
    if (!cell) return ids;
    BSSpinLockGuard guard(cell->lock);
    const auto& refs=cell->refData;
    if (!refs.refArray||refs.capacity>32768||refs.available>refs.capacity) return ids;
    for (uint32_t i=0;i<refs.capacity;++i)
    {
        auto* door=refs.refArray[i].Get();
        if (IsDoor(door)) ids.push_back(door->formID);
    }
    return ids;
}
uint32_t SpaceId(TESObjectREFR* ref) noexcept
{
    auto* world=ref?ref->GetWorldSpace():nullptr;
    return world?world->formID:0;
}
bool Reaches(TESObjectREFR* ref,uint32_t cell,uint32_t world) noexcept
{
    if (!ref) return false;
    auto* parent=ref->GetParentCellEx();
    if (!parent) return false;
    return world?SpaceId(ref)==world:!SpaceId(ref)&&parent->formID==cell;
}

struct PortalNode { TESObjectCELL* Cell{}; uint32_t First{}; uint8_t Depth{}; };
// Forward: first door in the player's attached cell along actual links.
// Reverse: actual linked entrance in the player's exterior world, only
// when every traversed door is reciprocal (not a one-way scripted exit).
uint32_t SearchPortals(TESObjectCELL* start,uint32_t targetCell,uint32_t targetWorld,
                       bool reverse,Actor* player) noexcept
{
    if (!start||(!targetCell&&!targetWorld)||!player) return 0;
    Vector<PortalNode> queue{{start,0,0}};
    std::set<uint32_t> visited{start->formID};
    uint32_t bestDoor{};
    unsigned bestDepth=UINT32_MAX;
    float bestDistance=FLT_MAX;
    unsigned examined{};
    for (size_t cursor=0;cursor<queue.size()&&cursor<32&&examined<512;++cursor)
    {
        const auto node=queue[cursor];
        if (node.Depth>=6||node.Depth+1>bestDepth) continue;
        auto doors=ReadDoors(node.Cell);
        if (!reverse&&!node.First)
        {
            // BFS chooses the first discovered equal-depth route to a cell.
            // Order the usable initial doors by player distance so converging
            // routes do not discard a nearer first doorway.
            Vector<std::pair<float,uint32_t>> ranked;
            for (const auto id:doors)
            {
                auto* door=Cast<TESObjectREFR>(TESForm::GetById(id));
                if (!IsDoor(door)||door->GetParentCellEx()!=node.Cell||
                    !door->GetNiNode()||door->IsStillLoading()) continue;
                const auto distance=glm::distance(static_cast<const glm::vec3&>(player->position),
                    static_cast<const glm::vec3&>(door->position));
                if (std::isfinite(distance)) ranked.emplace_back(distance,id);
            }
            std::sort(ranked.begin(),ranked.end());
            doors.clear();
            for (const auto& entry:ranked) doors.push_back(entry.second);
        }
        for (const auto id:doors)
        {
            if (++examined>512) break;
            auto* door=Cast<TESObjectREFR>(TESForm::GetById(id));
            if (!IsDoor(door)||door->GetParentCellEx()!=node.Cell) continue;
            const auto handle=LinkedDoorHandle(door);
            auto* other=handle?TESObjectREFR::GetByHandle(handle):nullptr;
            if (!IsDoor(other)) continue;
            if (reverse)
            {
                const auto back=LinkedDoorHandle(other);
                if (!back||TESObjectREFR::GetByHandle(back)!=door) continue;
            }
            auto* destination=other->GetParentCellEx();
            if (!destination) continue;
            const uint32_t first=node.First?node.First:id;
            if (Reaches(other,targetCell,targetWorld))
            {
                auto* marker=reverse?other:Cast<TESObjectREFR>(TESForm::GetById(first));
                if (!IsDoor(marker)) continue;
                if (!reverse&&(!marker->GetNiNode()||marker->IsStillLoading())) continue;
                const auto distance=glm::distance(static_cast<const glm::vec3&>(player->position),
                    static_cast<const glm::vec3&>(marker->position));
                if (!std::isfinite(distance)) continue;
                const unsigned depth=node.Depth+1;
                if (depth<bestDepth||(depth==bestDepth&&distance<bestDistance))
                {bestDepth=depth;bestDistance=distance;bestDoor=marker->formID;}
                continue;
            }
            // Only already resolved cells with actual reference arrays.
            // Exterior movement within a world is not a teleport edge.
            if (queue.size()<32&&visited.insert(destination->formID).second)
                queue.push_back({destination,first,static_cast<uint8_t>(node.Depth+1)});
        }
    }
    return bestDoor;
}

uint32_t FindTransition(Actor* player,TESObjectCELL* current,uint32_t localWorld,
                        uint32_t targetCell,uint32_t targetWorld) noexcept
{
    if (!player||!current||!current->IsAttached()||!targetCell) return 0;
    if (const auto direct=SearchPortals(current,targetCell,targetWorld,false,player))
        return direct;
    if (localWorld)
    {
        // The target may be a distant interior. Its already-resolved portal
        // links can identify a real entrance in our exterior world without
        // loading it or projecting the peer's interior coordinates.
        auto* target=Cast<TESObjectCELL>(TESForm::GetById(targetCell));
        return SearchPortals(target,0,localWorld,true,player);
    }
    return 0;
}

bool TransitionAnchor(uint32_t form,TESObjectCELL* current,uint32_t localWorld,
                      NiPoint3& anchor) noexcept
{
    auto* door=form?Cast<TESObjectREFR>(TESForm::GetById(form)):nullptr;
    if (!IsDoor(door)||!LinkedDoorHandle(door)) return false;
    if (localWorld?SpaceId(door)!=localWorld:door->GetParentCellEx()!=current) return false;
    anchor=NiPoint3(static_cast<const glm::vec3&>(door->position)+glm::vec3(0,0,door->GetHeight()*.7f));
    return std::isfinite(anchor.x)&&std::isfinite(anchor.y)&&std::isfinite(anchor.z);
}

// Same native form/name access as STR's overlay cell label. An absent
// form or unnamed cell is unknown, never a coordinate-based guess.
String KnownLocationName(uint32_t cell,uint32_t world) noexcept
{
    if (auto* form=cell?Cast<TESObjectCELL>(TESForm::GetById(cell)):nullptr)
        if (const auto* name=form->GetName();name&&*name) return name;
    if (auto* form=world?Cast<TESWorldSpace>(TESForm::GetById(world)):nullptr)
        if (const auto* name=form->GetName();name&&*name) return name;
    return {};
}

// MCM Helper persists this existing user's settings under the virtual Data
// directory. Read only the one boolean; never create or modify its INI.
// The generated start-enabled MCM registration quest is local only.
bool ReadLocatorEnabled() noexcept
{
    static bool enabled=true;
    static auto next=std::chrono::steady_clock::time_point{};
    const auto now=std::chrono::steady_clock::now();
    if (now<next) return enabled;
    next=now+std::chrono::seconds(1);
    wchar_t path[32768]{};
    const auto count=GetModuleFileNameW(nullptr,path,static_cast<DWORD>(std::size(path)));
    if (!count||count>=std::size(path)) return enabled;
    try
    {
        const auto root=std::filesystem::path(path).parent_path();
        const auto ini=root/L"Data"/L"MCM"/L"Settings"/L"SkyrimTogether.ini";
        // Use the ordinary VFS file stream (not Win32's cached INI API).
        // MCM Helper owns the settings file and may write 0/1 or true/false.
        std::ifstream input(ini,std::ios::binary);
        if (!input) {enabled=true;return enabled;}
        input.seekg(0,std::ios::end);
        const auto length=input.tellg();
        if (length<0||length>65536) return enabled;
        input.seekg(0);
        std::string contents(static_cast<size_t>(length),'\0');
        if (!contents.empty()&&!input.read(contents.data(),static_cast<std::streamsize>(contents.size()))) return enabled;
        CSimpleIni settings;
        if (settings.LoadData(contents.c_str())>=0)
            enabled=settings.GetBoolValue("HUD","bPeerLocator",true);
    }
    catch (...) {} // an unavailable UI preference must never affect play
    return enabled;
}
}

void OverlayService::ClearPeerHud() noexcept
{
    std::lock_guard lock(m_peerHudMutex);
    m_peerHud={};
}

void OverlayService::UpdatePeerHud() noexcept
{
    PeerHudFrame next{};
    const auto& party=m_world.GetPartyService();
    auto* player=PlayerCharacter::Get();
    auto* ui=UI::Get();
    if (!m_transport.IsOnline()||m_world.IsLoadingSave()||!party.IsInParty()||
        !player||!player->GetNiNode()||!ui||!ui->GetMenuOpen(BSFixedString("HUD Menu"))||
        ui->GetMenuOpen(BSFixedString("Loading Menu"))||ui->GetMenuOpen(BSFixedString("Main Menu"))||
        ui->GetMenuOpen(BSFixedString("MapMenu"))||ui->numItemMenus||ui->numPausesGame)
    {ClearPeerHud();return;}
    const auto& members=party.GetPartyMembers();
    if (members.size()!=2) {ClearPeerHud();return;}
    const auto own=m_transport.GetLocalPlayerId();
    uint32_t peer{};
    for (auto id:members) if (id!=own) peer=id;
    if (!peer) {ClearPeerHud();return;}
    next.MarkerEnabled=ReadLocatorEnabled();
    auto* cell=player->GetParentCellEx();
    const auto* world=player->GetWorldSpace();
    for (auto entity:m_world.view<PlayerComponent,FormIdComponent>())
    {
        if (m_world.get<PlayerComponent>(entity).Id!=peer) continue;
        auto* actor=Cast<Actor>(TESForm::GetById(m_world.get<FormIdComponent>(entity).Id));
        if (!actor||actor==player||actor->IsDisabled()||actor->IsDeleted()||actor->IsStillLoading()||
            !actor->GetNiNode()||!cell||!cell->IsAttached()||
            actor->GetWorldSpace()!=world||(!world&&actor->GetParentCellEx()!=cell)) break;
        // Exact animated head world transform, reused from donor (SE/AE ABI).
        static BSFixedString name("NPC Head [Head]");
        if (auto* head=actor->GetNiNode()->GetByName(name))
            next.Head=head->worldPosition;
        else
            next.Head=NiPoint3(static_cast<const glm::vec3&>(actor->position)+glm::vec3(0,0,actor->GetHeight()));
        next.Head.z+=12.f;
        next.Visible=std::isfinite(next.Head.x)&&std::isfinite(next.Head.y)&&std::isfinite(next.Head.z);
        next.DialogueAlpha=m_world.GetCharacterService().GetPeerDialogue(peer,next.Reply);
        break;
    }
    // A native replica always wins. The server snapshot is strictly HUD
    // data, never an instruction to spawn or reposition an actor.
    if (!next.Visible&&next.MarkerEnabled&&m_peerLocation.Player==peer&&
        std::chrono::steady_clock::now()-m_peerLocation.Received<std::chrono::seconds(3))
    {
        auto& mods=m_world.GetModSystem();
        const auto targetCell=mods.GetGameId(m_peerLocation.Cell);
        const auto targetWorld=m_peerLocation.World?mods.GetGameId(m_peerLocation.World):0;
        const auto localWorld=world?world->formID:0;
        if (cell)
        {
            const bool mapped=targetCell&&(!m_peerLocation.World||targetWorld);
            if (mapped&&((localWorld&&localWorld==targetWorld)||
                (!localWorld&&!targetWorld&&cell->formID==targetCell)))
            {
                next.Head=m_peerLocation.Position;
                next.Head.z+=100.f;
                next.Visible=true;
            }
            else
            {
                const auto now=std::chrono::steady_clock::now();
                if (m_peerRoute.LocalCell!=cell->formID||m_peerRoute.LocalWorld!=localWorld||
                    m_peerRoute.TargetCell!=targetCell||m_peerRoute.TargetWorld!=targetWorld||
                    m_peerRoute.Player!=peer||now>=m_peerRoute.Refresh)
                {
                    m_peerRoute={peer,cell->formID,localWorld,targetCell,targetWorld,
                        mapped?FindTransition(player,cell,localWorld,targetCell,targetWorld):0,
                        now+std::chrono::milliseconds(750),KnownLocationName(targetCell,targetWorld)};
                }
                next.Visible=mapped&&TransitionAnchor(m_peerRoute.Door,cell,localWorld,next.Head);
                if (!next.Visible) next.Location=m_peerRoute.Location;
            }
        }
    }
    // Snapshot values only: renderer never holds a game object/registry pointer.
    const bool visible=next.Visible,marker=next.MarkerEnabled,location=!next.Location.empty(),reply=!next.Reply.empty();
    bool changed=false;
    {
        std::lock_guard lock(m_peerHudMutex);
        changed=m_peerHud.Visible!=visible||m_peerHud.MarkerEnabled!=marker||
            m_peerHud.Location.empty()==location||m_peerHud.Reply.empty()==reply;
        m_peerHud=std::move(next);
    }
    if(changed)RuntimeDiagnostics::RecordLazy("peer_hud_projection",[&]{return fmt::format(
        "peer={} visible={} marker={} location={} reply={}",peer,visible,marker,location,reply);});
}

void OverlayService::DrawPeerHud() noexcept
{
    // Draw independently of the connection and peer marker. Same rectangle
    // as the native ContainerMenu mouse hit test; no ImGui input capture.
    if (const auto mode=NativePersonalStorage::HudMode())
    {
        using namespace PersonalStorageHud;
        const auto size=ImGui::GetIO().DisplaySize;
        const ImVec2 lo{Left*size.x,Top*size.y},hi{Right*size.x,Bottom*size.y};
        auto* draw=ImGui::GetForegroundDrawList();
        auto* font=ImGui::GetFont();
        if (font&&size.x>80.f&&size.y>80.f)
        {
            const char* label=mode==Personal?"[F6]  Сделать общим":"[F6]  Сделать личным";
            const float scale=std::clamp(size.y/1080.f,.65f,3.f);
            float pixels=23.f*scale;
            auto text=font->CalcTextSizeA(pixels,FLT_MAX,0.f,label);
            if (text.x>hi.x-lo.x-12.f*scale)
            {pixels*=(hi.x-lo.x-12.f*scale)/text.x;text=font->CalcTextSizeA(pixels,FLT_MAX,0.f,label);}
            // Leave the native footer and Skyrim's software cursor visible.
            if (NativePersonalStorage::Hovered())
            {
                draw->AddLine({lo.x,hi.y},hi,IM_COL32(249,248,239,225),scale);
            }
            draw->AddText(font,pixels,{(lo.x+hi.x-text.x)/2.f,(lo.y+hi.y-text.y)/2.f},IM_COL32(249,248,239,NativePersonalStorage::Hovered()?140:255),label);
        }
    }
    // Separate read-only indicator, including automatic rental access.
    // Draw only the actual home storage mode, never item provenance.
    if (const auto mode=NativePersonalStorage::IndicatorMode())
    {
        const auto size=ImGui::GetIO().DisplaySize;
        if (size.x>80.f&&size.y>80.f)
        {
            const float scale=std::clamp(size.y/1080.f,.65f,3.f);
            const ImVec2 center{size.x*.94f,size.y*.14f};
            auto* draw=ImGui::GetForegroundDrawList();
            const auto at=[&](float x,float y){return ImVec2(center.x+x*scale,center.y+y*scale);};
            draw->AddRectFilled(at(-22,-18),at(22,18),IM_COL32(19,20,23,230),5.f*scale);
            const auto person=[&](float x)
            {
                draw->AddCircleFilled(at(x,-7),4.f*scale,IM_COL32(249,248,239,255));
                draw->AddRectFilled(at(x-6,-1),at(x+6,10),IM_COL32(249,248,239,255),4.f*scale);
            };
            if (mode==PersonalStorageHud::Personal) person(0);
            else {person(-9);person(9);}
        }
    }
    PeerHudFrame frame;
    {std::lock_guard lock(m_peerHudMutex);frame=m_peerHud;}
    if (!frame.Visible&&(!frame.MarkerEnabled||frame.Location.empty())) return;
    const auto screen=ImGui::GetIO().DisplaySize;
    if (screen.x<80.f||screen.y<80.f) return;
    if (!frame.Visible)
    {
        // A known location is useful without a route. Do not project any
        // point or draw a directional arrow for this text-only fallback.
        auto* font=ImGui::GetFont();
        if (!font) return;
        const float scale=std::clamp(screen.y/1080.f,.65f,3.f);
        const float pixels=20.f*scale,pad=8.f*scale;
        const float wrap=std::min(screen.x*.7f,480.f*scale);
        String label="Напарник: ";label+=frame.Location;
        const auto text=font->CalcTextSizeA(pixels,FLT_MAX,wrap,label.c_str());
        const float width=std::min(text.x+2.f*pad,screen.x-2.f*pad);
        const float height=std::min(text.y+2.f*pad,screen.y*.35f);
        const ImVec2 lo{(screen.x-width)*.5f,screen.y*.20f};
        const ImVec2 hi{lo.x+width,lo.y+height};
        auto* draw=ImGui::GetBackgroundDrawList();
        draw->AddRectFilled(lo,hi,IM_COL32(19,20,23,240),5.f*scale);
        const ImVec4 clip{lo.x+pad,lo.y+pad,hi.x-pad,hi.y-pad};
        draw->AddText(font,pixels,{lo.x+pad,lo.y+pad},IM_COL32(249,248,239,255),label.c_str(),nullptr,wrap,&clip);
        return;
    }
    NiPoint3 uv{};
    bool front{};
    if (!HUDMenuUtils::ProjectPeerHud(frame.Head,uv,front)) return;
    const float scale=std::clamp(screen.y/1080.f,.65f,3.f);
    const auto placed=PeerHudLayout::Place(screen.x,screen.y,scale,{uv.x*screen.x,(1.f-uv.y)*screen.y},front);
    const ImVec2 center{placed.Center.X,placed.Center.Y};
    auto* draw=ImGui::GetBackgroundDrawList();
    const auto at=[&](float x,float y){return ImVec2(center.x+x*scale,center.y+y*scale);};
    constexpr ImU32 dark=IM_COL32(19,20,23,240),light=IM_COL32(249,248,239,255);
    // Human silhouette: independent of the reply HUD preference.
    if (frame.MarkerEnabled)
    {
        draw->AddCircleFilled(at(0,-10),5.5f*scale,dark);
        draw->AddCircleFilled(at(0,-10),3.7f*scale,light);
        draw->AddRectFilled(at(-7,-3),at(7,12),dark,6.f*scale);
        draw->AddRectFilled(at(-5,-1),at(5,10),light,4.f*scale);
    }
    if (placed.Edge)
    {
        if (!frame.MarkerEnabled) return;
        const auto arrow=[&](float a,float b){return at(placed.Direction.X*a-placed.Direction.Y*b,
                                                       placed.Direction.Y*a+placed.Direction.X*b);};
        draw->AddTriangleFilled(arrow(28,0),arrow(15,-7),arrow(15,7),dark);
        draw->AddTriangleFilled(arrow(25,0),arrow(17,-4),arrow(17,4),light);
        return; // no text panel for an off-screen character
    }
    if (frame.DialogueAlpha<=0.f) return;
    const auto col=[&](int r,int g,int b,int a){return IM_COL32(r,g,b,static_cast<int>(a*frame.DialogueAlpha));};
    const auto ink=col(19,20,23,242),white=col(249,248,239,255);
    // Speech icon above the locator, both tied to the same head anchor.
    const ImVec2 cloud{center.x,center.y-(frame.MarkerEnabled?32.f:0.f)*scale};
    const auto ca=[&](float x,float y){return ImVec2(cloud.x+x*scale,cloud.y+y*scale);};
    draw->AddTriangleFilled(ca(-7,7),ca(-7,14),ca(3,8),ink);
    draw->AddRectFilled(ca(-15,-10),ca(15,10),ink,8.f*scale);
    draw->AddRectFilled(ca(-13,-8),ca(13,8),white,6.f*scale);
    draw->AddTriangleFilled(ca(-5,7),ca(-5,10),ca(1,7),white);
    for (int i=-1;i<=1;++i) draw->AddCircleFilled(ca(i*6.f,0),1.6f*scale,ink);
    if (frame.Reply.empty()) return;
    // The existing ImGui driver ships Roboto with Cyrillic glyphs.
    auto* font=ImGui::GetFont();
    if (!font) return;
    const float fontSize=20.f*scale;
    const float pad=9.f*scale,margin=14.f*scale;
    const float wrap=std::min(screen.x*.38f,440.f*scale);
    const auto textSize=font->CalcTextSizeA(fontSize,FLT_MAX,wrap,frame.Reply.c_str());
    const float width=std::min(textSize.x+2*pad,screen.x-2*margin);
    const float height=std::min(textSize.y+2*pad,screen.y-2*margin);
    const bool left=cloud.x-width-24.f*scale>=margin||cloud.x>screen.x*.5f;
    const float x=std::clamp(left?cloud.x-width-24.f*scale:cloud.x+24.f*scale,margin,screen.x-width-margin);
    const float y=std::clamp(cloud.y-height-13.f*scale,margin,screen.y-height-margin);
    const ImVec2 lo{x,y},hi{x+width,y+height};
    const float tipX=std::clamp(cloud.x,lo.x+pad,hi.x-pad);
    const auto tailBaseY=cloud.y<lo.y?lo.y:hi.y;
    draw->AddTriangleFilled({tipX-6*scale,tailBaseY},{tipX+6*scale,tailBaseY},cloud,ink);
    draw->AddRectFilled(lo,hi,ink,6.f*scale);
    draw->AddRect(lo,hi,col(230,225,212,105),6.f*scale,0,1.f*scale);
    const ImVec4 clip{lo.x+pad,lo.y+pad,hi.x-pad,hi.y-pad};
    draw->AddText(font,fontSize,{lo.x+pad,lo.y+pad},white,frame.Reply.c_str(),nullptr,wrap,&clip);
}
