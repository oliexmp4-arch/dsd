#include <windows.h>
#include <d3d11.h>
#include <cstdio>
#include <cstring>

float g_SideOffset = -0.22f; // Clip-space X shift (-0.22 puts character on the left like GTA 5)
bool g_Enabled = true;

void WriteLog(const char* msg) {
    FILE* f = nullptr;
    fopen_s(&f, "shoulder_debug.log", "a");
    if (f) {
        fprintf(f, "%s\n", msg);
        fclose(f);
    }
}

typedef HRESULT(WINAPI* Map_t)(ID3D11DeviceContext*, ID3D11Resource*, UINT, D3D11_MAP, UINT, D3D11_MAPPED_SUBRESOURCE*);
typedef void(WINAPI* Unmap_t)(ID3D11DeviceContext*, ID3D11Resource*, UINT);

Map_t fpMap = nullptr;
Unmap_t fpUnmap = nullptr;

ID3D11Resource* g_LastRes = nullptr;
void* g_LastData = nullptr;
bool g_LoggedBuffer = false;

HRESULT WINAPI DetourMap(ID3D11DeviceContext* ctx, ID3D11Resource* res, UINT sub, D3D11_MAP type, UINT flags, D3D11_MAPPED_SUBRESOURCE* mapped) {
    HRESULT hr = fpMap(ctx, res, sub, type, flags, mapped);
    if (SUCCEEDED(hr) && mapped && mapped->pData && type == D3D11_MAP_WRITE_DISCARD) {
        g_LastRes = res;
        g_LastData = mapped->pData;
    }
    return hr;
}

void WINAPI DetourUnmap(ID3D11DeviceContext* ctx, ID3D11Resource* res, UINT sub) {
    if (g_Enabled && res == g_LastRes && g_LastData) {
        D3D11_RESOURCE_DIMENSION dim;
        res->GetType(&dim);
        if (dim == D3D11_RESOURCE_DIMENSION_BUFFER) {
            D3D11_BUFFER_DESC desc;
            static_cast<ID3D11Buffer*>(res)->GetDesc(&desc);
            if (desc.ByteWidth >= 256 && desc.ByteWidth <= 2048) {
                float* f = reinterpret_cast<float*>(g_LastData);
                for (int offset = 0; offset <= 32; offset += 16) {
                    if (f[offset + 11] == 1.0f && f[offset + 15] == 0.0f && f[offset + 0] > 0.5f && f[offset + 5] > 0.5f) {
                        if (!g_LoggedBuffer) {
                            WriteLog("Found DSR Projection Matrix! Applying GTA 5 shoulder shift.");
                            g_LoggedBuffer = true;
                        }
                        f[offset + 8] += g_SideOffset;
                        break;
                    }
                }
            }
        }
    }
    g_LastRes = nullptr;
    g_LastData = nullptr;
    fpUnmap(ctx, res, sub);
}

DWORD WINAPI MainThread(LPVOID) {
    WriteLog("ShoulderOffset DLL attached!");
    Sleep(2500);

    WNDCLASSEXA wc = { sizeof(WNDCLASSEXA), CS_CLASSDC, DefWindowProcA, 0, 0, GetModuleHandleA(nullptr), nullptr, nullptr, nullptr, nullptr, "DummyDX11_2", nullptr };
    RegisterClassExA(&wc);
    HWND hwnd = CreateWindowA("DummyDX11_2", "", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, nullptr, nullptr, wc.hInstance, nullptr);

    DXGI_SWAP_CHAIN_DESC sd = {};
    sd.BufferCount = 1;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;

    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    IDXGISwapChain* sc = nullptr;
    D3D_FEATURE_LEVEL fl;

    if (SUCCEEDED(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &sd, &sc, &dev, &fl, &ctx))) {
        void** vtable = *reinterpret_cast<void***>(ctx);
        DWORD oldProt;
        VirtualProtect(&vtable[14], sizeof(void*) * 2, PAGE_EXECUTE_READWRITE, &oldProt);
        fpMap = reinterpret_cast<Map_t>(vtable[14]);
        fpUnmap = reinterpret_cast<Unmap_t>(vtable[15]);
        vtable[14] = reinterpret_cast<void*>(&DetourMap);
        vtable[15] = reinterpret_cast<void*>(&DetourUnmap);
        VirtualProtect(&vtable[14], sizeof(void*) * 2, oldProt, &oldProt);
        WriteLog("D3D11 Map/Unmap hooked!");
        sc->Release();
        ctx->Release();
        dev->Release();
    }
    DestroyWindow(hwnd);

    while (true) {
        if (GetAsyncKeyState(VK_OEM_4) & 1) g_SideOffset -= 0.03f; // '[' shift character further left
        if (GetAsyncKeyState(VK_OEM_6) & 1) g_SideOffset += 0.03f; // ']' shift character right
        if (GetAsyncKeyState(VK_OEM_5) & 1) g_Enabled = !g_Enabled; // '\' toggle on/off
        Sleep(50);
    }
    return 0;
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
        CreateThread(nullptr, 0, MainThread, nullptr, 0, nullptr);
    }
    return TRUE;
}
