#include <TiltedOnlinePCH.h>

#include <Services/ImguiService.h>
#include <Systems/RenderSystemD3D11.h>
#include <d3d11.h>
#include <DiagnosticSession.h>
#include <imgui/imgui_impl_dx11.h>
#include <imgui/imgui_impl_win32.h>
#include <imgui.h>

// According to imgui documentation we have to do it this way in order to avoid link conflicts with windows.h
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

ImguiService::ImguiService()
    : OnDraw(m_drawSignal)
{
}

ImguiService::~ImguiService() noexcept
{
}

void ImguiService::Create(RenderSystemD3D11* apRenderSystem, HWND aHwnd)
{
    m_renderer=apRenderSystem;
    m_imDriver.Initialize(static_cast<void*>(aHwnd));

    // init platform
    if (!ImGui_ImplWin32_Init(aHwnd))
        spdlog::error("Failed to initialize Imgui-Win32");

    ImGui_ImplDX11_Init(apRenderSystem->GetDevice(), apRenderSystem->GetDeviceContext());
}

void ImguiService::Render() const
{
    ImGui_ImplDX11_NewFrame();

    ImGui_ImplWin32_NewFrame();
    // Win32 reports the client rectangle. Upscaling can present a different
    // DXGI buffer. Keep projection, font sizes and DX11 viewport in buffer pixels.
    auto& io=ImGui::GetIO();
    auto* chain=m_renderer?m_renderer->GetSwapChain():nullptr;
    DXGI_SWAP_CHAIN_DESC desc{};
    if (chain && io.DisplaySize.x>0 && io.DisplaySize.y>0 && SUCCEEDED(chain->GetDesc(&desc)) &&
        desc.BufferDesc.Width && desc.BufferDesc.Height)
    {
        const auto client=io.DisplaySize;
        const ImVec2 buffer{float(desc.BufferDesc.Width),float(desc.BufferDesc.Height)};
        static uint64_t reported{};
        auto& recorder=RuntimeDiagnostics::Recorder();
        if (recorder.Accepting() && reported!=recorder.Id())
        {
            reported=recorder.Id();
            RuntimeDiagnostics::RecordLazy("hud_surface",[&]{return "client="+std::to_string(int(client.x))+"x"+
                std::to_string(int(client.y))+" buffer="+std::to_string(desc.BufferDesc.Width)+"x"+std::to_string(desc.BufferDesc.Height);});
        }
        if (client.x!=buffer.x || client.y!=buffer.y)
        {
            if (ImGui::IsMousePosValid(&io.MousePos))
            {
                io.MousePos.x*=buffer.x/client.x;
                io.MousePos.y*=buffer.y/client.y;
            }
            io.DisplaySize=buffer;
        }
    }
    ImGui::NewFrame();

    m_drawSignal.publish();
    ImGui::Render();

    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
}

void ImguiService::Reset() const
{
    // TODO: idk how imgui handles this
}

LRESULT ImguiService::WndProcHandler(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    return ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam);
}

void ImguiService::RawInputHandler(RAWINPUT& aRawinput)
{
    if (ImGui::GetCurrentContext() == NULL)
        return;

    ImGuiIO& io = ImGui::GetIO();
    if (aRawinput.header.dwType == RIM_TYPEMOUSE)
    {
        const auto mouse = aRawinput.data.mouse;

        if (mouse.usButtonFlags & RI_MOUSE_LEFT_BUTTON_DOWN)
        {
            io.MouseDown[0] = true;
        }

        if (mouse.usButtonFlags & RI_MOUSE_LEFT_BUTTON_UP)
        {
            io.MouseDown[0] = false;
        }

        if (mouse.usButtonFlags & RI_MOUSE_RIGHT_BUTTON_DOWN)
        {
            io.MouseDown[1] = true;
        }

        if (mouse.usButtonFlags & RI_MOUSE_RIGHT_BUTTON_UP)
        {
            io.MouseDown[1] = false;
        }

        if (mouse.usButtonFlags & RI_MOUSE_MIDDLE_BUTTON_DOWN)
        {
            io.MouseDown[2] = true;
        }

        if (mouse.usButtonFlags & RI_MOUSE_MIDDLE_BUTTON_UP)
        {
            io.MouseDown[2] = false;
        }
    }
}
