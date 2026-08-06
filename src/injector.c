/*
 * ForegroundKeeper - Injector
 * 
 * 启动目标应用程序，并通过 CreateRemoteThread + LoadLibrary 将 Hook DLL 注入目标进程。
 * 目标进程加载 Hook DLL 后，IAT Hook 自动生效，GetForegroundWindow 将永远返回目标窗口句柄。
 * 
 * 编译: gcc -o ForegroundKeeper.exe injector.c -lpsapi -lkernel32 -luser32 -Wall -O2
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <tlhelp32.h>
#include <psapi.h>

// ============================================================================
// 配置 - 修改这里以适配你的目标应用
// ============================================================================

// 目标应用路径
static const char* TARGET_APP_PATH = "D:\\Program\\有道领世.exe";

// Hook DLL 路径（必须与 Injector 同目录，或使用绝对路径）
static const char* HOOK_DLL_NAME = "ForegroundKeeperHook.dll";

// 轮询窗口找到后等待的额外时间（ms），给 Chromium 渲染进程留出启动时间
static const int WINDOW_READY_WAIT_MS = 3000;

// 目标窗口标题关键字
static const char* TARGET_TITLE_KEYWORD = "有道领世";

// ============================================================================
// 前向声明
// ============================================================================
static BOOL CALLBACK EnumWindowsFindByPidAndTitle(HWND hwnd, LPARAM lp);

// ============================================================================
// 工具函数
// ============================================================================

// 获取进程的主窗口句柄（支持 Chromium 多进程）
static HWND FindMainWindow(DWORD pid)
{
    // 从当前桌面所有窗口中找匹配进程 + 标题的
    struct Context {
        DWORD pid;
        const char* kw;
        HWND result;
    } ctx = { pid, TARGET_TITLE_KEYWORD, NULL };

    EnumWindows(EnumWindowsFindByPidAndTitle, (LPARAM)&ctx);
    return ctx.result;
}

static BOOL CALLBACK EnumWindowsFindByPidAndTitle(HWND hwnd, LPARAM lp)
{
    struct Context {
        DWORD pid;
        const char* kw;
        HWND result;
    } *c = (struct Context*)lp;

    DWORD wndPid = 0;
    GetWindowThreadProcessId(hwnd, &wndPid);
    if (wndPid != c->pid) return TRUE; // 继续枚举

    char title[512] = {0};
    GetWindowTextA(hwnd, title, sizeof(title));

    if (c->kw[0] == '\0' || strstr(title, c->kw) != NULL) {
        c->result = hwnd;
        return FALSE; // 停止枚举
    }
    return TRUE;
}

// 使用 Toolhelp32 遍历进程
static DWORD FindProcessByName(const char* name)
{
    PROCESSENTRY32W pe = { sizeof(PROCESSENTRY32W) };
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;

    DWORD pid = 0;
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
        if (_wcsicmp(pe.szExeFile, L"有道领世.exe") == 0) {
            pid = pe.th32ProcessID;
            break;
        }
    }
    CloseHandle(snap);
    return pid;
}

// ============================================================================
// 注入核心
// ============================================================================

static BOOL InjectDll(DWORD pid, const char* dllPath)
{
    // 1. 打开目标进程
    HANDLE hProcess = OpenProcess(
        PROCESS_QUERY_INFORMATION | PROCESS_CREATE_THREAD | PROCESS_VM_OPERATION | PROCESS_VM_WRITE,
        FALSE, pid);
    if (!hProcess) {
        printf("[-] 无法打开目标进程 (PID %lu): 错误码 %lu\n", pid, GetLastError());
        printf("    提示: 请以管理员权限运行本程序\n");
        return FALSE;
    }

    // 2. 在目标进程分配内存，存放 DLL 路径字符串
    size_t pathLen = strlen(dllPath) + 1;
    LPVOID remotePath = VirtualAllocEx(hProcess, NULL, pathLen, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remotePath) {
        printf("[-] VirtualAllocEx 失败: %lu\n", GetLastError());
        CloseHandle(hProcess);
        return FALSE;
    }

    // 3. 写入 DLL 路径
    if (!WriteProcessMemory(hProcess, remotePath, dllPath, pathLen, NULL)) {
        printf("[-] WriteProcessMemory 失败: %lu\n", GetLastError());
        VirtualFreeEx(hProcess, remotePath, 0, MEM_RELEASE);
        CloseHandle(hProcess);
        return FALSE;
    }

    // 4. 获取 LoadLibraryA 地址
    LPTHREAD_START_ROUTINE loadLibAddr = (LPTHREAD_START_ROUTINE)GetProcAddress(
        GetModuleHandleA("kernel32.dll"), "LoadLibraryA");
    if (!loadLibAddr) {
        printf("[-] GetProcAddress 失败: %lu\n", GetLastError());
        VirtualFreeEx(hProcess, remotePath, 0, MEM_RELEASE);
        CloseHandle(hProcess);
        return FALSE;
    }

    // 5. 创建远程线程执行 LoadLibrary
    HANDLE hThread = CreateRemoteThread(hProcess, NULL, 0, loadLibAddr, remotePath, 0, NULL);
    if (!hThread) {
        printf("[-] CreateRemoteThread 失败: %lu\n", GetLastError());
        VirtualFreeEx(hProcess, remotePath, 0, MEM_RELEASE);
        CloseHandle(hProcess);
        return FALSE;
    }

    // 6. 等待线程执行完毕
    WaitForSingleObject(hThread, INFINITE);

    // 获取线程返回值（即模块句柄）
    DWORD exitCode = 0;
    GetExitCodeThread(hThread, &exitCode);

    CloseHandle(hThread);
    VirtualFreeEx(hProcess, remotePath, 0, MEM_RELEASE);
    CloseHandle(hProcess);

    if (exitCode == 0) {
        printf("[-] LoadLibrary 返回 NULL，DLL 加载可能失败\n");
        return FALSE;
    }

    printf("[+] DLL 已成功注入进程 %lu，模块句柄: 0x%llX\n", pid, (unsigned long long)exitCode);
    return TRUE;
}

// ============================================================================
// 主程序
// ============================================================================

int main(int argc, char* argv[])
{
    printf("==================================================================\n");
    printf("  ForegroundKeeper - 窗口前台保活工具\n");
    printf("  通过 IAT Hook 劫持 GetForegroundWindow\n");
    printf("==================================================================\n\n");

    // 解析命令行参数
    const char* appPath = TARGET_APP_PATH;
    const char* dllPath = HOOK_DLL_NAME;

    if (argc >= 2) appPath = argv[1];
    if (argc >= 3) dllPath = argv[2];

    // 检查 Hook DLL 是否存在
    if (GetFileAttributesA(dllPath) == INVALID_FILE_ATTRIBUTES) {
        printf("[-] Hook DLL 不存在: %s\n", dllPath);
        printf("    请确保 ForegroundKeeperHook.dll 与本程序在同一目录下\n");
        return 1;
    }

    // 检查目标应用是否存在
    if (GetFileAttributesA(appPath) == INVALID_FILE_ATTRIBUTES) {
        printf("[-] 目标应用不存在: %s\n", appPath);
        return 1;
    }

    printf("[*] 目标应用: %s\n", appPath);
    printf("[*] Hook DLL: %s\n", dllPath);

    // 尝试查找是否已在运行
    DWORD existingPid = FindProcessByName("有道领世.exe");
    if (existingPid != 0) {
        printf("[*] 检测到目标应用已在运行 (PID: %lu)，直接注入...\n", existingPid);
        if (InjectDll(existingPid, dllPath)) {
            printf("\n[OK] 注入成功！应用现已认为自己在前台。\n");
            printf("     按 Enter 退出（进程将继续运行）\n");
            getchar();
        }
        return 0;
    }

    // 启动目标应用
    printf("\n[*] 正在启动目标应用...\n");

    STARTUPINFOA si = { sizeof(STARTUPINFOA) };
    PROCESS_INFORMATION pi = { 0 };

    BOOL ok = CreateProcessA(
        appPath,
        NULL,
        NULL, NULL,
        FALSE,
        CREATE_NEW_CONSOLE | CREATE_DEFAULT_ERROR_MODE,
        NULL, NULL,
        &si, &pi
    );

    if (!ok) {
        printf("[-] CreateProcess 失败: %lu\n", GetLastError());
        return 1;
    }

    printf("[+] 进程已启动 (PID: %lu)\n", pi.dwProcessId);
    CloseHandle(pi.hThread);

    // 等待应用创建窗口
    printf("[*] 等待窗口创建...");
    fflush(stdout);

    HWND hwnd = NULL;
    int waited = 0;
    const int TOTAL_WAIT = 20000; // 最多等 20 秒
    const int INTERVAL = 500;

    while (waited < TOTAL_WAIT) {
        hwnd = FindMainWindow(pi.dwProcessId);
        if (hwnd != NULL) break;
        Sleep(INTERVAL);
        waited += INTERVAL;
        printf(".");
        fflush(stdout);
    }
    printf("\n");

    if (hwnd == NULL) {
        printf("[-] 等待超时，未找到目标窗口，仍继续注入...\n");
    } else {
        char title[512], cls[256];
        GetWindowTextA(hwnd, title, sizeof(title));
        GetClassNameA(hwnd, cls, sizeof(cls));
        printf("[+] 找到窗口: [%s] %s (0x%llX)\n", cls, title, (unsigned long long)(DWORD_PTR)hwnd);
        printf("[*] 等待 %dms 让渲染进程初始化...\n", WINDOW_READY_WAIT_MS);
        Sleep(WINDOW_READY_WAIT_MS);
    }

    // 注入 DLL
    if (InjectDll(pi.dwProcessId, dllPath)) {
        printf("\n==================================================================\n");
        printf("  [OK] 注入成功！\n");
        printf("==================================================================\n");
        printf("     应用现已认为自己在前台。\n");
        printf("     切换桌面后，应用仍将认为自己在前台。\n");
        printf("\n");
        printf("     按 Enter 退出（目标应用将继续运行）\n");
        printf("==================================================================\n");
        getchar();
    } else {
        printf("\n[-] 注入失败，请尝试以管理员权限运行。\n");
    }

    // 监控目标进程，崩溃后自动重启
    printf("\n[*] 监控目标进程运行状态...\n");
    while (1) {
        HANDLE hProc = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, pi.dwProcessId);
        if (hProc == NULL) {
            // 进程已退出
            printf("\n[!] 目标进程已退出，5秒后重启...\n");
            CloseHandle(pi.hProcess);
            Sleep(5000);
            // 重新启动
            ok = CreateProcessA(appPath, NULL, NULL, NULL, FALSE,
                CREATE_NEW_CONSOLE | CREATE_DEFAULT_ERROR_MODE, NULL, NULL, &si, &pi);
            if (!ok) {
                printf("[-] 重启失败: %lu\n", GetLastError());
                return 1;
            }
            printf("[+] 新进程已启动 (PID: %lu)，正在注入...\n", pi.dwProcessId);
            InjectDll(pi.dwProcessId, dllPath);
        } else {
            CloseHandle(hProc);
        }
        Sleep(3000);
    }

    return 0;
}
