#include "includes.h"
#include <psapi.h>
#include <vector>
#include <string>
#include <cstdio>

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

uintptr_t* pEventFlags = nullptr;
uintptr_t addrEventWrapper = 0;
uintptr_t addrSetEventCall = 0;
uintptr_t addrBonfireWarp = 0;
std::string statusMsg = "Ready (Safe Mode)";
std::string asmDump = "";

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
    addrEventWrapper = FindPattern("\x48\x8B\x0D\x00\x00\x00\x00\x48\x85\xC9\x74\x00\x44\x8B\xC2", "xxx????xxxx?xxx");
    if (!addrEventWrapper) {
        addrEventWrapper = FindPattern("\x48\x8B\x0D\x00\x00\x00\x00\x45\x33\xC9\x44\x8B\xC2", "xxx????xxxxxx");
    }

    if (addrEventWrapper) {
        pEventFlags = (uintptr_t*)ResolveRelativePtr(addrEventWrapper, 3, 7);

        // Dump 24 bytes of the wrapper so we see the exact registers & call
        char buf[128] = { 0 };
        int pos = 0;
        for (int i = 0; i < 24; i++) {
            pos += sprintf_s(buf + pos, sizeof(buf) - pos, "%02X ", *(uint8_t*)(addrEventWrapper + i));
        }
        asmDump = buf;

        for (int i = 7; i < 40; i++) {
            if (*(uint8_t*)(addrEventWrapper + i) == 0xE8) {
                addrSetEventCall = ResolveRelativePtr(addrEventWrapper + i, 1, 5);
                break;
            }
        }
    }

    addrBonfireWarp = FindPattern("\x48\x89\x5C\x24\x08\x57\x48\x83\xEC\x20\x8B\xDA\x48\x8B\xF9", "xxxxxxxxxxxxxxx");
}

// SEH-protected call tester (catches access violations instead of crashing the game)
bool SafeCallWrapper(uintptr_t fnAddr, int flagId, bool state) {
    if (!fnAddr) return false;
    typedef void(__fastcall* tWrapper)(int flagId, bool state);
    tWrapper fn = (tWrapper)fnAddr;
    __try {
        fn(flagId, state);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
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
            io.FontGlobalScale = 1.4f;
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
        ImGui::Text("Wrapper: %p | EventFlags: %p", (void*)addrEventWrapper, pEventFlags ? (void*)*pEventFlags : nullptr);
        ImGui::Text("Bytes: %s", asmDump.c_str());
        ImGui::Separator();

        for (int i = 0; i < (int)bosses.size(); i++) {
            std::string resetLabel = std::string("Test Reset: ") + bosses[i].name;
            if (ImGui::Button(resetLabel.c_str(), ImVec2(360, 36))) {
                // Call the wrapper directly (it loads pEventFlags into RCX itself!)
                bool ok = true;
                for (int flag : bosses[i].resetFlags) {
                    if (!SafeCallWrapper(addrEventWrapper, flag, false)) {
                        ok = false;
                        break;
                    }
                }
                statusMsg = ok ? (std::string("SUCCESS: Reset ") + bosses[i].name)
                               : "BLOCKED CRASH: Wrapper signature mismatch";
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
    return TRUE;
}

BOOL WINAPI DllMain(HMODULE hMod, DWORD dwReason, LPVOID lpReserved) {
    if (dwReason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hMod);
        CreateThread(nullptr, 0, MainThread, hMod, 0, nullptr);
    }
    return TRUE;
}
