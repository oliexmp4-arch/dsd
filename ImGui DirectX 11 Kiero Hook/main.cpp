#include "includes.h"
#include <psapi.h>
#include <vector>
#include <string>

#pragma comment(lib, "psapi.lib")

extern LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

Present oPresent;
HWND window = NULL;
WNDPROC oWndProc;
ID3D11Device* pDevice = NULL;
ID3D11DeviceContext* pContext = NULL;
ID3D11RenderTargetView* mainRenderTargetView;

bool init = false;
bool showMenu = false;

typedef void(__fastcall* tSetEventFlag)(uintptr_t eventFlagsPtr, int flagId, bool state);
typedef void(__fastcall* tBonfireWarp)(uintptr_t bonfireWarpPtr, int bonfireId);

tSetEventFlag fnSetEventFlag = nullptr;
tBonfireWarp fnBonfireWarp = nullptr;
uintptr_t* pEventFlags = nullptr;
uintptr_t* pBonfireWarp = nullptr;

// Thread-safe action queue (avoids calling game functions on the DX11 render thread)
volatile int pendingBossIndex = -1;
volatile bool pendingWarp = false;
std::string statusMsg = "Ready";

uintptr_t FindPattern(const char* pattern, const char* mask) {
    MODULEINFO modInfo = { 0 };
    GetModuleInformation(GetCurrentProcess(), GetModuleHandleA(NULL), &modInfo, sizeof(MODULEINFO));
    uintptr_t base = (uintptr_t)modInfo.lpBaseOfDll;
    uintptr_t size = (uintptr_t)modInfo.SizeOfImage;
    size_t len = strlen(mask);

    for (uintptr_t i = 0; i < size - len; i++) {
        bool found = true;
        for (size_t j = 0; j < len; j++) {
            if (mask[j] != '?' && pattern[j] != *(char*)(base + i + j)) {
                found = false;
                break;
            }
        }
        if (found) return base + i;
    }
    return 0;
}

uintptr_t ResolveRelativePtr(uintptr_t addr, int offset, int instrSize) {
    if (!addr) return 0;
    return addr + instrSize + *(int32_t*)(addr + offset);
}

void InitDSRHooks() {
    uintptr_t eventFlagAddr = FindPattern("\x48\x8B\x0D\x00\x00\x00\x00\x48\x85\xC9\x74\x00\x44\x8B\xC2", "xxx????xxxx?xxx");
    if (!eventFlagAddr) {
        eventFlagAddr = FindPattern("\x48\x8B\x0D\x00\x00\x00\x00\x45\x33\xC9\x44\x8B\xC2", "xxx????xxxxxx");
    }

    if (eventFlagAddr) {
        pEventFlags = (uintptr_t*)ResolveRelativePtr(eventFlagAddr, 3, 7);
        for (int i = 7; i < 40; i++) {
            if (*(uint8_t*)(eventFlagAddr + i) == 0xE8) {
                fnSetEventFlag = (tSetEventFlag)ResolveRelativePtr(eventFlagAddr + i, 1, 5);
                break;
            }
        }
    }

    fnBonfireWarp = (tBonfireWarp)FindPattern("\x48\x89\x5C\x24\x08\x57\x48\x83\xEC\x20\x8B\xDA\x48\x8B\xF9", "xxxxxxxxxxxxxxx");

    uintptr_t warpCallAddr = FindPattern("\x48\x8B\x0D\x00\x00\x00\x00\x8B\x53\x10\xE8", "xxx????xxxx");
    if (!warpCallAddr) {
        warpCallAddr = FindPattern("\x48\x8B\x0D\x00\x00\x00\x00\xBA\x00\x00\x00\x00\xE8", "xxx????x????x");
    }
    if (warpCallAddr) {
        pBonfireWarp = (uintptr_t*)ResolveRelativePtr(warpCallAddr, 3, 7);
    }
}

struct BossEntry {
    const char* name;
    int bonfireId;
    std::vector<int> resetFlags;
};

std::vector<BossEntry> bosses = {
    { "Asylum Demon",        1812960, { 16, 11810315, 11810590, 11810591 } },
    { "Bell Gargoyles",      1012961, { 3, 11010590, 11010591, 11010592 } },
    { "Great Grey Wolf Sif", 1202960, { 5, 11200590, 11200591 } },
    { "Ornstein & Smough",   1512960, { 11510001, 11510590, 11510591, 11510592 } },
    { "Knight Artorias",     1212960, { 11210001, 11210590, 11210591, 11210592 } }
};

void ExecuteBossAction(int idx, bool doWarp) {
    if (idx < 0 || idx >= (int)bosses.size()) return;
    const BossEntry& boss = bosses[idx];

    if (!pEventFlags || !*pEventFlags || !fnSetEventFlag) {
        statusMsg = "Error: EventFlags not ready";
        return;
    }

    for (int flag : boss.resetFlags) {
        fnSetEventFlag(*pEventFlags, flag, false);
    }
    statusMsg = std::string("Reset flags for ") + boss.name;

    if (doWarp) {
        if (pBonfireWarp && *pBonfireWarp && fnBonfireWarp) {
            Sleep(100);
            fnBonfireWarp(*pBonfireWarp, boss.bonfireId);
            statusMsg = std::string("Warped to ") + boss.name;
        } else {
            statusMsg = "Error: Warp pointer missing";
        }
    }
}

LRESULT __stdcall WndProc(const HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    if (uMsg == WM_KEYDOWN && wParam == VK_F8) {
        showMenu = !showMenu;
        return 0;
    }
    if (showMenu) {
        ImGui_ImplWin32_WndProcHandler(hWnd, uMsg, wParam, lParam);
        return true;
    }
    return CallWindowProc(oWndProc, hWnd, uMsg, wParam, lParam);
}

HRESULT __stdcall hkPresent(IDXGISwapChain* pSwapChain, UINT SyncInterval, UINT Flags) {
    if (!init) {
        if (SUCCEEDED(pSwapChain->GetDevice(__uuidof(ID3D11Device), (void**)&pDevice))) {
            pDevice->GetImmediateContext(&pContext);
            DXGI_SWAP_CHAIN_DESC sd;
            pSwapChain->GetDesc(&sd);
            window = sd.OutputWindow;
            ID3D11Texture2D* pBackBuffer;
            pSwapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), (LPVOID*)&pBackBuffer);
            pDevice->CreateRenderTargetView(pBackBuffer, NULL, &mainRenderTargetView);
            pBackBuffer->Release();
            oWndProc = (WNDPROC)SetWindowLongPtr(window, GWLP_WNDPROC, (LONG_PTR)WndProc);

            ImGui::CreateContext();
            ImGuiIO& io = ImGui::GetIO();
            io.FontGlobalScale = 1.5f;
            io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
            ImGui::StyleColorsDark();
            ImGui_ImplWin32_Init(window);
            ImGui_ImplDX11_Init(pDevice, pContext);

            InitDSRHooks();
            init = true;
        }
        else return oPresent(pSwapChain, SyncInterval, Flags);
    }

    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();

    ImGuiIO& io = ImGui::GetIO();
    io.MouseDrawCursor = showMenu;
    if (showMenu) {
        ClipCursor(NULL);
        POINT pt;
        if (GetCursorPos(&pt) && ScreenToClient(window, &pt)) {
            io.MousePos = ImVec2((float)pt.x, (float)pt.y);
        }
        io.MouseDown[0] = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    }

    ImGui::NewFrame();

    if (showMenu) {
        ImGui::SetNextWindowFocus();
        ImGui::Begin("DS Revamped - Boss Refight", &showMenu, ImGuiWindowFlags_AlwaysAutoResize);
        ImGui::Text("EventFlags:  %s", (pEventFlags && *pEventFlags) ? "OK" : "MISSING");
        ImGui::Text("SetEvent:    %s", fnSetEventFlag ? "OK" : "MISSING");
        ImGui::Text("Warp Ptr:    %s", (pBonfireWarp && *pBonfireWarp) ? "OK" : "MISSING");
        ImGui::Text("BonfireWarp: %s", fnBonfireWarp ? "OK" : "MISSING");
        ImGui::Separator();

        for (int i = 0; i < (int)bosses.size(); i++) {
            if (ImGui::Button(bosses[i].name, ImVec2(280, 36))) {
                pendingWarp = true;
                pendingBossIndex = i;
                showMenu = false;
            }
            ImGui::SameLine();
            std::string resetLabel = std::string("Reset Only##") + bosses[i].name;
            if (ImGui::Button(resetLabel.c_str(), ImVec2(140, 36))) {
                pendingWarp = false;
                pendingBossIndex = i;
            }
        }

        ImGui::Separator();
        ImGui::Text("Status: %s", statusMsg.c_str());
        ImGui::End();
    }

    ImGui::Render();
    pContext->OMSetRenderTargets(1, &mainRenderTargetView, NULL);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    return oPresent(pSwapChain, SyncInterval, Flags);
}

DWORD WINAPI MainThread(LPVOID lpReserved) {
    bool init_hook = false;
    do {
        if (kiero::init(kiero::RenderType::D3D11) == kiero::Status::Success) {
            kiero::bind(8, (void**)&oPresent, hkPresent);
            init_hook = true;
        }
    } while (!init_hook);

    // Worker loop executes queued boss resets/warps off the DX11 render thread
    while (true) {
        if (pendingBossIndex != -1) {
            int idx = pendingBossIndex;
            bool warp = pendingWarp;
            pendingBossIndex = -1;
            ExecuteBossAction(idx, warp);
        }
        Sleep(20);
    }
    return TRUE;
}

BOOL WINAPI DllMain(HMODULE hMod, DWORD dwReason, LPVOID lpReserved) {
    if (dwReason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hMod);
        CreateThread(nullptr, 0, MainThread, hMod, 0, nullptr);
    }
    return TRUE;
}
