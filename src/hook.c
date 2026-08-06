/*
 * ForegroundKeeper - Hook DLL
 * 
 * 通过 IAT (Import Address Table) Hook 劫持 user32.dll 的 GetForegroundWindow，
 * 让目标窗口始终返回自己的 HWND，从而欺骗应用使其认为自己在前台。
 * 
 * 编译: gcc -shared -o ForegroundKeeperHook.dll hook.c -Wall -O2
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <psapi.h>

// ============================================================================
// 配置区 - 修改这里以适配不同目标应用
// ============================================================================

// 默认目标窗口类名（留空则使用进程名匹配）
static const char* TARGET_CLASS_NAME = "Chrome_WidgetWin_1";  // Chromium/Electron 应用
static const char* TARGET_WINDOW_TITLE = "有道领世";           // 窗口标题关键字

// ============================================================================
// 全局状态
// ============================================================================

// g_origModule 已移除，使用 GetModuleHandle 替代
static HANDLE    g_heap         = NULL;
static HWND      g_targetHwnd   = NULL;    // 目标窗口句柄
static BOOL      g_hooked       = FALSE;   // Hook 是否已激活

// 原始 GetForegroundWindow 函数指针
typedef HWND(WINAPI* PFN_GetForegroundWindow)(void);
static PFN_GetForegroundWindow TrueGetForegroundWindow = NULL;

// 原始 GetActiveWindow 函数指针
typedef HWND(WINAPI* PFN_GetActiveWindow)(void);
static PFN_GetActiveWindow TrueGetActiveWindow = NULL;

// ============================================================================
// 工具函数
// ============================================================================

// 查找目标窗口句柄
static HWND FindTargetWindow(void)
{
    HWND hwnd = NULL;

    if (TARGET_WINDOW_TITLE[0] != '\0') {
        // 按窗口标题模糊匹配
        hwnd = FindWindowA(NULL, NULL);
        while (hwnd != NULL) {
            char title[512];
            if (GetWindowTextA(hwnd, title, sizeof(title)) > 0) {
                if (strstr(title, TARGET_WINDOW_TITLE) != NULL) {
                    // 检查类名（如果配置了的话）
                    if (TARGET_CLASS_NAME[0] != '\0') {
                        char className[256];
                        if (GetClassNameA(hwnd, className, sizeof(className)) > 0) {
                            if (strcmp(className, TARGET_CLASS_NAME) == 0)
                                return hwnd;
                        }
                    } else {
                        return hwnd;
                    }
                }
            }
            hwnd = GetWindow(hwnd, GW_HWNDNEXT);
        }
    }

    // 按类名查找
    if (TARGET_CLASS_NAME[0] != '\0') {
        hwnd = FindWindowA(TARGET_CLASS_NAME, NULL);
    }

    return hwnd;
}

// 在当前进程中定位 user32.dll 的 GetForegroundWindow 地址
static void* GetImportAddr(const char* dllName, const char* funcName)
{
    // 获取模块基址
    HMODULE hMod = GetModuleHandleA(dllName);
    if (!hMod) return NULL;

    PIMAGE_DOS_HEADER       dosHdr  = (PIMAGE_DOS_HEADER)hMod;
    PIMAGE_NT_HEADERS      ntHdr   = (PIMAGE_NT_HEADERS)((BYTE*)hMod + dosHdr->e_lfanew);
    PIMAGE_OPTIONAL_HEADER  optHdr  = &ntHdr->OptionalHeader;
    PIMAGE_IMPORT_DESCRIPTOR impDesc = (PIMAGE_IMPORT_DESCRIPTOR)((BYTE*)hMod + optHdr->DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);

    if (impDesc == NULL || impDesc->Characteristics == 0)
        return NULL;

    // 遍历导入表
    for (; impDesc->Name != 0; impDesc++) {
        const char* name = (const char*)((BYTE*)hMod + impDesc->Name);
        if (_stricmp(name, dllName) != 0)
            continue;

        PIMAGE_THUNK_DATA originalThunk = (PIMAGE_THUNK_DATA)((BYTE*)hMod + impDesc->OriginalFirstThunk);
        PIMAGE_THUNK_DATA firstThunk    = (PIMAGE_THUNK_DATA)((BYTE*)hMod + impDesc->FirstThunk);

        for (; originalThunk->u1.AddressOfData != 0; originalThunk++, firstThunk++) {
            if (IMAGE_SNAP_BY_ORDINAL(originalThunk->u1.Ordinal))
                continue;

            PIMAGE_IMPORT_BY_NAME nameInfo = (PIMAGE_IMPORT_BY_NAME)((BYTE*)hMod + originalThunk->u1.AddressOfData);
            if (nameInfo && nameInfo->Name) {
                if (_stricmp(nameInfo->Name, funcName) == 0) {
                    return (void*)&firstThunk->u1.Function;
                }
            }
        }
    }
    return NULL;
}

// ============================================================================
// Hook 实现
// ============================================================================

// 自定义的 GetForegroundWindow - 永远返回目标窗口
static HWND WINAPI Hook_GetForegroundWindow(void)
{
    if (g_targetHwnd != NULL && IsWindow(g_targetHwnd)) {
        return g_targetHwnd;
    }
    // 目标窗口失效，尝试重新查找
    g_targetHwnd = FindTargetWindow();
    if (g_targetHwnd != NULL) {
        return g_targetHwnd;
    }
    return TrueGetForegroundWindow ? TrueGetForegroundWindow() : NULL;
}

// 自定义的 GetActiveWindow
static HWND WINAPI Hook_GetActiveWindow(void)
{
    if (g_targetHwnd != NULL && IsWindow(g_targetHwnd)) {
        return g_targetHwnd;
    }
    g_targetHwnd = FindTargetWindow();
    if (g_targetHwnd != NULL) {
        return g_targetHwnd;
    }
    return TrueGetActiveWindow ? TrueGetActiveWindow() : NULL;
}

// IAT Patch: 将原始函数地址替换为 Hook 函数地址
static BOOL PatchIAT(void* origFunc, void* hookFunc, void** oldFuncPtr)
{
    // 在所有已加载的模块中搜索 IAT 表
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, GetCurrentProcessId());
    if (snap == INVALID_HANDLE_VALUE)
        return FALSE;

    BOOL found = FALSE;
    MODULEENTRY32W me = { sizeof(MODULEENTRY32W) };

    for (BOOL ok = Module32FirstW(snap, &me); ok; ok = Module32NextW(snap, &me)) {
        HMODULE hMod = me.hModule;

        PIMAGE_DOS_HEADER       dosHdr  = (PIMAGE_DOS_HEADER)hMod;
        if (!dosHdr || dosHdr->e_magic != IMAGE_DOS_SIGNATURE)
            continue;

        PIMAGE_NT_HEADERS ntHdr = (PIMAGE_NT_HEADERS)((BYTE*)hMod + dosHdr->e_lfanew);
        if (ntHdr->Signature != IMAGE_NT_SIGNATURE)
            continue;

        PIMAGE_OPTIONAL_HEADER optHdr = &ntHdr->OptionalHeader;
        PIMAGE_IMPORT_DESCRIPTOR impDesc = (PIMAGE_IMPORT_DESCRIPTOR)((BYTE*)hMod 
            + optHdr->DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);

        if (!impDesc || impDesc->Characteristics == 0)
            continue;

        for (; impDesc->Name != 0; impDesc++) {
            const char* name = (const char*)((BYTE*)hMod + impDesc->Name);
            if (_stricmp(name, "user32.dll") != 0)
                continue;

            PIMAGE_THUNK_DATA originalThunk = (PIMAGE_THUNK_DATA)((BYTE*)hMod + impDesc->OriginalFirstThunk);
            PIMAGE_THUNK_DATA firstThunk    = (PIMAGE_THUNK_DATA)((BYTE*)hMod + impDesc->FirstThunk);

            for (; originalThunk->u1.AddressOfData != 0; originalThunk++, firstThunk++) {
                if (IMAGE_SNAP_BY_ORDINAL(originalThunk->u1.Ordinal))
                    continue;

                PIMAGE_IMPORT_BY_NAME nameInfo = (PIMAGE_IMPORT_BY_NAME)((BYTE*)hMod + originalThunk->u1.AddressOfData);
                if (!nameInfo || !nameInfo->Name)
                    continue;

                // 匹配函数名
                const char* targetName = NULL;
                if ((DWORD_PTR)origFunc == (DWORD_PTR)GetForegroundWindow)
                    targetName = "GetForegroundWindow";
                else if ((DWORD_PTR)origFunc == (DWORD_PTR)GetActiveWindow)
                    targetName = "GetActiveWindow";

                if (targetName && _stricmp(nameInfo->Name, targetName) == 0) {
                    // 保存原始函数地址
                    MEMORY_BASIC_INFORMATION mbi;
                    VirtualQuery(firstThunk, &mbi, sizeof(mbi));
                    if (VirtualProtect(mbi.BaseAddress, mbi.RegionSize, PAGE_READWRITE, &mbi.Protect)) {
                        if (oldFuncPtr && *oldFuncPtr == NULL)
                            *oldFuncPtr = (void*)firstThunk->u1.Function;
                        firstThunk->u1.Function = (ULONG_PTR)hookFunc;
                        VirtualProtect(mbi.BaseAddress, mbi.RegionSize, mbi.Protect, &mbi.Protect);
                        found = TRUE;
                    }
                }
            }
        }
    }

    CloseHandle(snap);
    return found;
}

// ============================================================================
// DLL 入口
// ============================================================================

BOOL WINAPI DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID lpvReserved)
{
    (void)hinstDLL;
    (void)lpvReserved;

    if (fdwReason == DLL_PROCESS_ATTACH) {
        // 首次加载，初始化 Hook
        g_heap = GetProcessHeap();
        g_targetHwnd = FindTargetWindow();

        if (g_targetHwnd == NULL) {
            // 窗口还没创建，等待一会儿
            Sleep(2000);
            g_targetHwnd = FindTargetWindow();
        }

        // Patch GetForegroundWindow
        void* pGFW = GetImportAddr("user32.dll", "GetForegroundWindow");
        if (pGFW) {
            PatchIAT(GetForegroundWindow, Hook_GetForegroundWindow, (void**)&TrueGetForegroundWindow);
        }

        // Patch GetActiveWindow
        void* pGAW = GetImportAddr("user32.dll", "GetActiveWindow");
        if (pGAW) {
            PatchIAT(GetActiveWindow, Hook_GetActiveWindow, (void**)&TrueGetActiveWindow);
        }

        g_hooked = TRUE;

    } else if (fdwReason == DLL_PROCESS_DETACH) {
        // 卸载时恢复（实际场景中 DLL 很少被卸载）
        // ...恢复逻辑略
    }

    return TRUE;
}

// ============================================================================
// 导出函数（供 Injector 调用）
// ============================================================================

#ifdef HOOK_EXPORTS
__declspec(dllexport)
#endif
BOOL IsHookActive(void)
{
    return g_hooked;
}

#ifdef HOOK_EXPORTS
__declspec(dllexport)
#endif
HWND GetTargetHwnd(void)
{
    return g_targetHwnd;
}

#ifdef HOOK_EXPORTS
__declspec(dllexport)
#endif
void RefreshTargetWindow(void)
{
    g_targetHwnd = FindTargetWindow();
}
