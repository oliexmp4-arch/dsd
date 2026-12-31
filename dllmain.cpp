#include <windows.h>

HCURSOR g_CustomCursor = nullptr;
typedef HCURSOR(WINAPI* SetCursor_t)(HCURSOR);
SetCursor_t fpSetCursor = nullptr;

HCURSOR WINAPI DetourSetCursor(HCURSOR hCursor) {
    if (hCursor != nullptr && g_CustomCursor != nullptr) {
        return fpSetCursor(g_CustomCursor);
    }
    return fpSetCursor(hCursor);
}

void HookSetCursor() {
    HMODULE hMod = GetModuleHandleA(nullptr);
    PIMAGE_DOS_HEADER dos = (PIMAGE_DOS_HEADER)hMod;
    PIMAGE_NT_HEADERS nt = (PIMAGE_NT_HEADERS)((BYTE*)hMod + dos->e_lfanew);
    PIMAGE_IMPORT_DESCRIPTOR imp = (PIMAGE_IMPORT_DESCRIPTOR)((BYTE*)hMod +
        nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);

    for (; imp->Name; imp++) {
        const char* modName = (const char*)((BYTE*)hMod + imp->Name);
        if (_stricmp(modName, "user32.dll") == 0) {
            PIMAGE_THUNK_DATA orig = (PIMAGE_THUNK_DATA)((BYTE*)hMod + imp->OriginalFirstThunk);
            PIMAGE_THUNK_DATA iat = (PIMAGE_THUNK_DATA)((BYTE*)hMod + imp->FirstThunk);
            for (; orig->u1.AddressOfData; orig++, iat++) {
                if (!(orig->u1.Ordinal & IMAGE_ORDINAL_FLAG)) {
                    PIMAGE_IMPORT_BY_NAME fn = (PIMAGE_IMPORT_BY_NAME)((BYTE*)hMod + orig->u1.AddressOfData);
                    if (strcmp((char*)fn->Name, "SetCursor") == 0) {
                        DWORD oldProtect;
                        VirtualProtect(&iat->u1.Function, sizeof(void*), PAGE_READWRITE, &oldProtect);
                        fpSetCursor = (SetCursor_t)iat->u1.Function;
                        iat->u1.Function = (ULONG_PTR)DetourSetCursor;
                        VirtualProtect(&iat->u1.Function, sizeof(void*), oldProtect, &oldProtect);
                        return;
                    }
                }
            }
        }
    }
}

DWORD WINAPI InitThread(LPVOID) {
    Sleep(2000);
    g_CustomCursor = LoadCursorFromFileA("dsr_cursor.cur");
    if (g_CustomCursor) {
        HookSetCursor();
    }
    return 0;
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
        CreateThread(nullptr, 0, InitThread, nullptr, 0, nullptr);
    }
    return TRUE;
}
