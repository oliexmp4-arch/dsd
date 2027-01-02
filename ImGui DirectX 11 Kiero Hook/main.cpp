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

// --- DSR Memory & Function Pointers ---
typedef void(__fastcall* tSetEventFlag)(uintptr_t eventFlagsPtr, int flagId, bool state);
typedef void(__fastcall* tBonfireWarp)(uintptr_t bonfireWarpPtr, int bonfireId);

tSetEventFlag fnSetEventFlag = nullptr;
tBonfireWarp fnBonfireWarp = nullptr;
uintptr_t* pEventFlags = nullptr;

uintptr_t FindPattern(const char* pattern, const char* mask) {
    MODULEINFO modInfo = { 0 };
    HMODULE hModule = GetModuleHandleA(NULL);
    GetModuleInformation(GetCurrentProcess(), hModule, &modInfo, sizeof(MODULEINFO));

    uintptr_t base = (uintptr_t)modInfo.lpBaseOfDll;
    uintptr_t size = (uintptr_t)modInfo.SizeOfImage;
    size_t patternLen = strlen(mask);

    for (uintptr_t i = 0; i < size - patternLen; i++) {
        bool found = true;
        for (size_t j = 0; j < patternLen; j++) {
            if (mask[j] != '?' && pattern[j] != *(char*)(base + i + j)) {
                found = false;
                break;
            }
        }
        if (found) return base + i;
    }
    return 0;
}

uintptr_t ResolveRelativePtr(uintptr_t address, int offset, int instrSize) {
    if (!address) return 0;
    int32_t relOffset = *(int32_t*)(address + offset);
    return address + instrSize + relOffset;
}

void InitDSRHooks() {
    // 1. EventFlags Global Pointer (DSR 1.03 / 1.03.1)
    uintptr_t eventFlagAddr = FindPattern(
        "\x48\x8B\x0D\x00\x00\x00\x00\x48\x85\xC9\x74\x00\x44\x8B\xC2",
        "xxx????xxxx?xxx"
    );
    if (!eventFlagAddr) {
        eventFlagAddr = FindPattern(
            "\x48\x8B\x0D\x00\x00\x00\x00\x45\x33\xC9\x44\x8B\xC2",
            "xxx????xxxxxx"
        );
    }
    if (eventFlagAddr) {
        pEventFlags = (uintptr_t*)ResolveRelativePtr(eventFlagAddr, 3, 7);
    }

    // 2. SetEventFlag Function (DSR 1.03 / 1.03.1)
    fnSetEventFlag = (tSetEventFlag)FindPattern(
        "\x48\x89\x5C\x24\x08\x57\x48\x83\xEC\x20\x44\x8B\xC2\x8B\xFA\x48\x8B\xD9",
        "xxxxxxxxxxxxxxxxxx"
    );
    if (!fnSetEventFlag) {
        fnSetEventFlag = (tSetEventFlag)FindPattern(
            "\x48\x89\x5C\x24\x08\x48\x89\x74\x24\x10\x57\x48\x83\xEC\x20\x41\x0F\xB6\xF8\x8B\xF2",
            "xxxxxxxxxxxxxxxxxxxxx"
        );
    }

    // 3. BonfireWarp Function (Already confirmed OK!)
    fnBonfireWarp = (tBonfireWarp)FindPattern(
        "\x48\x89\x5C\x24\x08\x57\x48\x83\xEC\x20\x8B\xDA\x48\x8B\xF9",
        "xxxxxxxxxxxxxxx"
    );
}

struct BossEntry {
    const char* name;
    int bonfireId;
    std::vector<int> resetFlags;
};

std::vector<BossEntry> bosses = {
    { "Knight Artorias",   1212960, { 11210001, 11210590, 11210591, 11210592 } },
    { "Ornstein & Smough", 1512960, { 11510001, 11510590, 11510591, 11510592 } },
    { "Asylum Demon",      1812960, { 16, 11810315, 11810590, 11810591 } },
    { "Bell Gargoyles",    1012961, { 3, 11010590, 11010591, 11010592 } },
    { "Great Grey Wolf Sif", 1202960, { 5, 11200590, 11200591 } }
};

void TriggerBossRefight(const BossEntry& boss) {
    if (!pEventFlags || !*pEventFlags || !fnSetEventFlag || !fnBonfireWarp) return;

    for (int flag : boss.resetFlags) {
        fnSetEventFlag(*pEventFlags, flag, false);
    }
    fnBonfireWarp(0, boss.bonfireId);
    showMenu = false;
    ShowCursor(false);
}

void InitImGui() {
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.FontGlobalScale = 1.5f; // Makes text readable on 1080p/1440p
    ImGui::StyleColorsDark();
    ImGui_ImplWin32_Init(window);
    ImGui_ImplDX11_Init(pDevice, pContext);
}

LRESULT __stdcall WndProc(const HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    if (uMsg == WM_KEYDOWN && wParam == VK_F8) {
        showMenu = !showMenu;
        ShowCursor(showMenu);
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
            InitImGui();
            InitDSRHooks();
            init = true;
        }
        else return oPresent(pSwapChain, SyncInterval, Flags);
    }

    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();

    if (showMenu) {
        ImGui::SetNextWindowSize(ImVec2(380, 320), ImGuiCond_FirstUseEver);
        ImGui::Begin("DS Revamped - Boss Refight", &showMenu);
        ImGui::Text("EventFlags Ptr: %s", (pEventFlags && *pEventFlags) ? "OK" : "MISSING");
        ImGui::Text("SetEventFlag:   %s", fnSetEventFlag ? "OK" : "MISSING");
        ImGui::Text("BonfireWarp:    %s", fnBonfireWarp ? "OK" : "MISSING");
        ImGui::Separator();

        for (const auto& boss : bosses) {
            if (ImGui::Button(boss.name, ImVec2(340, 38))) {
                TriggerBossRefight(boss);
            }
        }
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
    return TRUE;
}

BOOL WINAPI DllMain(HMODULE hMod, DWORD dwReason, LPVOID lpReserved) {
    if (dwReason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hMod);
        CreateThread(nullptr, 0, MainThread, hMod, 0, nullptr);
    }
    return TRUE;
}
