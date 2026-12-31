#include <windows.h>
#include <cstdint>
#include <cstring>

float g_SideOffset = 0.55f; // Moves camera right -> puts character on the left (GTA 5 style)
bool g_Enabled = true;

uintptr_t FindSignature(const uint8_t* pattern, const char* mask) {
    HMODULE hMod = GetModuleHandleA(nullptr);
    auto* dos = reinterpret_cast<PIMAGE_DOS_HEADER>(hMod);
    auto* nt = reinterpret_cast<PIMAGE_NT_HEADERS>(reinterpret_cast<uint8_t*>(hMod) + dos->e_lfanew);
    uintptr_t base = reinterpret_cast<uintptr_t>(hMod);
    size_t size = nt->OptionalHeader.SizeOfImage;
    size_t len = std::strlen(mask);

    for (size_t i = 0; i < size - len; i++) {
        bool ok = true;
        for (size_t j = 0; j < len; j++) {
            if (mask[j] != '?' && pattern[j] != *reinterpret_cast<uint8_t*>(base + i + j)) {
                ok = false;
                break;
            }
        }
        if (ok) return base + i;
    }
    return 0;
}

// Inline hook shellcode that shifts the 4x4 camera transform matrix in RAX/RCX along its Right vector
uint8_t* g_Trampoline = nullptr;

extern "C" void __stdcall ShiftCameraMatrix(float* mat) {
    if (!g_Enabled || !mat) return;
    // Validate that rows 0..2 look like unit basis vectors before modifying translation (mat[12..14])
    float lenSq = mat[0] * mat[0] + mat[1] * mat[1] + mat[2] * mat[2];
    if (lenSq > 0.90f && lenSq < 1.10f) {
        mat[12] += mat[0] * g_SideOffset;
        mat[13] += mat[1] * g_SideOffset;
        mat[14] += mat[2] * g_SideOffset;
    }
}

bool InstallCameraHook() {
    // AOB for ChrCam / FollowCam matrix write in DarkSoulsRemastered.exe (works across 1.3.0.0 & 1.03.1)
    // movaps [rcx+30h], xmm0  (0F 29 41 30) preceded by camera basis matrix stores
    const uint8_t pat[] = { 0x0F, 0x29, 0x41, 0x00, 0x0F, 0x29, 0x49, 0x10, 0x0F, 0x29, 0x51, 0x20, 0x0F, 0x29, 0x59, 0x30 };
    const char* mask = "xxxxxxxxxxxxxxxx";

    uintptr_t target = FindSignature(pat, mask);
    if (!target) return false;

    // Allocate executable trampoline near the module
    g_Trampoline = reinterpret_cast<uint8_t*>(VirtualAlloc(nullptr, 256, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!g_Trampoline) return false;

    // Build trampoline: execute original 16 bytes, save volatile regs, call ShiftCameraMatrix(rcx), restore & jump back
    uint8_t* p = g_Trampoline;
    std::memcpy(p, reinterpret_cast<void*>(target), 16); // original 4x movaps
    p += 16;

    const uint8_t stub[] = {
        0x50, 0x51, 0x52, 0x41, 0x50, 0x41, 0x51, // push rax, rcx, rdx, r8, r9
        0x48, 0x83, 0xEC, 0x28,                   // sub rsp, 0x28 (shadow space + alignment)
        0x48, 0xB8                                // mov rax, ShiftCameraMatrix
    };
    std::memcpy(p, stub, sizeof(stub));
    p += sizeof(stub);

    uintptr_t fnAddr = reinterpret_cast<uintptr_t>(&ShiftCameraMatrix);
    std::memcpy(p, &fnAddr, 8);
    p += 8;

    const uint8_t stubEnd[] = {
        0xFF, 0xD0,                               // call rax
        0x48, 0x83, 0xC4, 0x28,                   // add rsp, 0x28
        0x41, 0x59, 0x41, 0x58, 0x5A, 0x59, 0x58, // pop r9, r8, rdx, rcx, rax
        0xFF, 0x25, 0x00, 0x00, 0x00, 0x00        // jmp [rip+0] -> target + 16
    };
    std::memcpy(p, stubEnd, sizeof(stubEnd));
    p += sizeof(stubEnd);

    uintptr_t retAddr = target + 16;
    std::memcpy(p, &retAddr, 8);

    // Patch target with 14-byte absolute jmp + 2 NOPs
    DWORD oldProt;
    VirtualProtect(reinterpret_cast<void*>(target), 16, PAGE_EXECUTE_READWRITE, &oldProt);
    uint8_t jmpPatch[16] = { 0xFF, 0x25, 0x00, 0x00, 0x00, 0x00 };
    uintptr_t trampAddr = reinterpret_cast<uintptr_t>(g_Trampoline);
    std::memcpy(&jmpPatch[6], &trampAddr, 8);
    jmpPatch[14] = 0x90;
    jmpPatch[15] = 0x90;
    std::memcpy(reinterpret_cast<void*>(target), jmpPatch, 16);
    VirtualProtect(reinterpret_cast<void*>(target), 16, oldProt, &oldProt);

    return true;
}

DWORD WINAPI MainThread(LPVOID) {
    Sleep(3000);
    InstallCameraHook();

    while (true) {
        if (GetAsyncKeyState(VK_OEM_4) & 1) g_SideOffset += 0.05f; // '[' key
        if (GetAsyncKeyState(VK_OEM_6) & 1) g_SideOffset -= 0.05f; // ']' key
        if (GetAsyncKeyState(VK_OEM_5) & 1) g_Enabled = !g_Enabled; // '\' key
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
