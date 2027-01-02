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
bool showAllBosses = false;

uintptr_t addrGetEventFlag = 0;
uintptr_t addrSetEventFlag = 0;
std::string statusMsg = "Ready";
std::string setBytesDump = "";

uintptr_t FindPattern(const char* pattern, const char* mask, uintptr_t startOffset = 0) {
    MODULEINFO modInfo = { 0 };
    GetModuleInformation(GetCurrentProcess(), GetModuleHandleA(NULL), &modInfo, sizeof(MODULEINFO));
    uintptr_t base = (uintptr_t)modInfo.lpBaseOfDll + startOffset;
    uintptr_t end = (uintptr_t)modInfo.lpBaseOfDll + modInfo.SizeOfImage;
    size_t len = strlen(mask);

    for (uintptr_t i = base; i < end - len; i++) {
        bool found = true;
        for (size_t j = 0; j < len; j++) {
            if (mask[j] != '?' && pattern[j] != *(char*)(i + j)) {
                found = false;
                break;
            }
        }
        if (found) return i;
    }
    return 0;
}

void InitDSRHooks() {
    // 1. Confirmed GetEventFlag wrapper (ends with 74 0A 44 8B C2 E9 ?? ?? ?? ?? 33 C0 C3)
    addrGetEventFlag = FindPattern(
        "\x48\x8B\x0D\x00\x00\x00\x00\x48\x85\xC9\x74\x0A\x44\x8B\xC2\xE9\x00\x00\x00\x00\x33\xC0",
        "xxx????xxxxxxxxx????xx"
    );

    // 2. Real SetEventFlag wrapper (void return: ends with C3 instead of 33 C0, takes flagId in ECX, state in EDX)
    addrSetEventFlag = FindPattern(
        "\x48\x8B\x0D\x00\x00\x00\x00\x48\x85\xC9\x74\x00\x45\x0F\xB6\xC8\x8B\xD1\xE9",
        "xxx????xxxx?xxxxxxx"
    );
    if (!addrSetEventFlag) {
        addrSetEventFlag = FindPattern(
            "\x48\x8B\x0D\x00\x00\x00\x00\x48\x85\xC9\x74\x0A\x44\x8B\xC2\xE9\x00\x00\x00\x00\xC3",
            "xxx????xxxxxxxxx????x"
        );
    }

    if (addrSetEventFlag) {
        char buf[128] = { 0 };
        int pos = 0;
        for (int i = 0; i < 22; i++) {
            pos += sprintf_s(buf + pos, sizeof(buf) - pos, "%02X ", *(uint8_t*)(addrSetEventFlag + i));
        }
        setBytesDump = buf;
    }
}

bool SafeGetEventFlag(int flagId) {
    if (!addrGetEventFlag) return false;
    typedef bool(__fastcall* tGetFlag)(int flagId);
    tGetFlag fn = (tGetFlag)addrGetEventFlag;
    __try {
        return fn(flagId);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SafeSetEventFlag(int flagId, bool state) {
    if (!addrSetEventFlag) return false;
    typedef void(__fastcall* tSetFlag)(int flagId, bool state);
    tSetFlag fn = (tSetFlag)addrSetEventFlag;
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
    int deadFlag;
    int bonfireId;
    std::vector<int> resetFlags;
};

std::vector<BossEntry> bosses = {
    { "Asylum Demon",        16,       1812960, { 16, 11810315, 11810590, 11810591 } },
    { "Taurus Demon",        11010901, 1012962, { 11010901, 11010590, 11010591 } },
    { "Bell Gargoyles",      3,        1012961, { 3, 11010590, 11010591, 11010592 } },
    { "Capra Demon",         11010902, 1012962, { 11010902, 11010593, 11010594 } },
    { "Gaping Dragon",       2,        1002960, { 2, 11000590, 11000591 } },
    { "Chaos Witch Quelaag", 9,        1402961, { 9, 11400590, 11400591 } },
    { "Iron Golem",          11,       1502960, { 11, 11500590, 11500591 } },
    { "Ornstein & Smough",   12,       1512960, { 12, 11510001, 11510590, 11510591, 11510592 } },
    { "Great Grey Wolf Sif", 5,        1202960, { 5, 11200590, 11200591 } },
    { "Knight Artorias",     11210001, 1212960, { 11210001, 11210590, 11210591, 11210592 } }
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
        ImGui::Text("GetFlag: %s | SetFlag: %s",
            addrGetEventFlag ? "OK" : "MISSING",
            addrSetEventFlag ? "OK" : "MISSING");
        if (!setBytesDump.empty()) {
            ImGui::Text("SetBytes: %s", setBytesDump.c_str());
        }
        ImGui::Checkbox("Show All Bosses (Include Unbeaten)", &showAllBosses);
        ImGui::Separator();

        int shownCount = 0;
        for (int i = 0; i < (int)bosses.size(); i++) {
            bool defeated = SafeGetEventFlag(bosses[i].deadFlag);
            if (!defeated && !showAllBosses) continue;

            shownCount++;
            std::string btnLabel = std::string("Reset Boss: ") + bosses[i].name + (defeated ? " [Defeated]" : " [Alive]");
            if (ImGui::Button(btnLabel.c_str(), ImVec2(420, 36))) {
                bool ok = true;
                for (int flag : bosses[i].resetFlags) {
                    if (!SafeSetEventFlag(flag, false)) {
                        ok = false;
                        break;
                    }
                }
                statusMsg = ok ? (std::string("SUCCESS: Reset ") + bosses[i].name + "!")
                               : "BLOCKED CRASH: SetFlag mismatch";
            }
        }

        if (shownCount == 0) {
            ImGui::Text("No defeated bosses detected yet.");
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
