#include <TiltedOnlinePCH.h>

#include <Systems/RenderSystemD3D11.h>

#include <Services/DebugService.h>
#include <Services/OverlayService.h>
#include <Services/ImguiService.h>

#include <d3d11.h>
#include <DiagnosticSession.h>
#include <algorithm>

RenderSystemD3D11::RenderSystemD3D11(OverlayService& aOverlay, ImguiService& aImguiService)
    : m_pSwapChain(nullptr)
    , m_pDevice(nullptr)
    , m_pDeviceContext(nullptr)
    , m_overlay(aOverlay)
    , m_imguiService(aImguiService)
{
    // Note: D3D11Hook is not utilized in the codebase

    // auto& d3d11 = TiltedPhoques::D3D11Hook::Get();
    // m_createConnection = d3d11.OnCreate.Connect(std::bind(&RenderSystemD3D11::OnDeviceCreation, this, std::placeholders::_2));
    // m_resetConnection = d3d11.OnLost.Connect(std::bind(&RenderSystemD3D11::OnReset, this, std::placeholders::_1));
    // m_renderConnection = d3d11.OnPresent.Connect(std::bind(&RenderSystemD3D11::OnRender, this, std::placeholders::_1));
}

HWND RenderSystemD3D11::GetWindow() const
{
    DXGI_SWAP_CHAIN_DESC desc{};
    desc.OutputWindow = nullptr;

    if (m_pSwapChain)
        m_pSwapChain->GetDesc(&desc);

    return desc.OutputWindow;
}

void RenderSystemD3D11::OnDeviceCreation(IDXGISwapChain* apSwapChain, ID3D11Device* apDevice, ID3D11DeviceContext* apContext)
{
    m_pSwapChain = apSwapChain;
    m_pDevice = apDevice;
    m_pDeviceContext = apContext;

    m_imguiService.Create(this, GetWindow());
    m_overlay.Create(this);
    DebugService::ArrangeGameWindows(GetWindow());
}

namespace
{
struct RenderObservation
{
    using Clock=std::chrono::steady_clock;
    Clock::time_point First{},Last{};
    uint64_t Count{},PreGame{};
    double MaxInterval{},MaxImgui{},MaxCef{},MaxWork{};
    void Add(Clock::time_point start,Clock::time_point middle,Clock::time_point end,bool preGame) noexcept
    {
        const auto ms=[](auto value){return std::chrono::duration<double,std::milli>(value).count();};
        if(!Count)First=start;
        else MaxInterval=(std::max)(MaxInterval,ms(start-Last));
        Last=start;
        ++Count;
        if(preGame)++PreGame;
        MaxImgui=(std::max)(MaxImgui,ms(middle-start));
        MaxCef=(std::max)(MaxCef,ms(end-middle));
        MaxWork=(std::max)(MaxWork,ms(end-start));
    }
    void Publish(const char* stage) const noexcept
    {
        RuntimeDiagnostics::RecordLazy(stage,[&]{return
            "samples="+std::to_string(Count)+" pre_game="+std::to_string(PreGame)+
            " max_interval_ms="+std::to_string(MaxInterval)+" max_imgui_ms="+std::to_string(MaxImgui)+
            " max_cef_ms="+std::to_string(MaxCef)+" max_work_ms="+std::to_string(MaxWork);});
    }
};
}

void RenderSystemD3D11::OnRender()
{
    // One fixed-size startup summary, retained in memory only until the
    // first opt-in report can read it. No perpetual render profiler.
    // The title overlay cannot be opened, so a later report needs this
    // small pre-game observation; it also includes initial loading.
    static bool startupFinished{};
    static RenderObservation startup,window;
    static uint64_t capture{},publishedStartup{};
    auto& recorder=RuntimeDiagnostics::Recorder();
    const auto active=recorder.Accepting()?recorder.Id():0;
    if(!startupFinished&&m_overlay.GetInGame())startupFinished=true;
    if(startupFinished&&!active)
    {
        m_imguiService.Render();
        m_overlay.Render();
        return;
    }
    const auto start=RenderObservation::Clock::now();
    m_imguiService.Render();
    const auto middle=RenderObservation::Clock::now();
    m_overlay.Render();
    const auto end=RenderObservation::Clock::now();
    const bool preGame=!m_overlay.GetInGame();
    if(!startupFinished)
    {
        if(preGame)startup.Add(start,middle,end,true);
        else startupFinished=true;
    }
    if(!active||!recorder.Accepting()||recorder.Id()!=active)return;
    if(startupFinished&&startup.Count&&publishedStartup!=active)
    {
        startup.Publish("startup_render_work");
        publishedStartup=active;
    }
    if(capture!=active){window={};capture=active;}
    window.Add(start,middle,end,preGame);
    if(end-window.First>=std::chrono::seconds(2))
    {
        window.Publish("overlay_render_work");
        window={};
    }
}

void RenderSystemD3D11::OnReset(IDXGISwapChain* apSwapChain)
{
    m_pSwapChain = apSwapChain;

    m_overlay.Reset();
    m_imguiService.Reset();
}
