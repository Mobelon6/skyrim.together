#include <TiltedOnlinePCH.h>
#include <Services/OverlayService.h>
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
    const auto* cell=player->GetParentCellEx();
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
    // Snapshot values only: renderer never holds a game object/registry pointer.
    std::lock_guard lock(m_peerHudMutex);
    m_peerHud=std::move(next);
}

void OverlayService::DrawPeerHud() noexcept
{
    PeerHudFrame frame;
    {std::lock_guard lock(m_peerHudMutex);frame=m_peerHud;}
    if (!frame.Visible) return;
    const auto screen=ImGui::GetIO().DisplaySize;
    if (screen.x<80.f||screen.y<80.f) return;
    NiPoint3 uv{};
    bool front{};
    if (!HUDMenuUtils::ProjectPeerHud(frame.Head,uv,front)) return;
    const float scale=std::clamp(screen.y/1080.f,.65f,3.f);
    const auto placed=PeerHudLayout::Place(screen.x,screen.y,scale,{uv.x*screen.x,(1.f-uv.y)*screen.y},front);
    const ImVec2 center{placed.Center.X,placed.Center.Y};
    auto* draw=ImGui::GetBackgroundDrawList();
    const auto at=[&](float x,float y){return ImVec2(center.x+x*scale,center.y+y*scale);};
    constexpr ImU32 dark=IM_COL32(19,20,23,240),light=IM_COL32(249,248,239,255);
    // Human silhouette: independent of whether the peer is talking.
    draw->AddCircleFilled(at(0,-10),5.5f*scale,dark);
    draw->AddCircleFilled(at(0,-10),3.7f*scale,light);
    draw->AddRectFilled(at(-7,-3),at(7,12),dark,6.f*scale);
    draw->AddRectFilled(at(-5,-1),at(5,10),light,4.f*scale);
    if (placed.Edge)
    {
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
    const ImVec2 cloud{center.x,center.y-32.f*scale};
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
