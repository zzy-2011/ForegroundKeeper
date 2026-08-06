# ForegroundKeeper

> 让 Windows 应用程序在切换虚拟桌面后仍然"认为"自己运行在前台。

## 原理

通过 **IAT (Import Address Table) Hook** 劫持 `user32.dll` 中的两个关键 Win32 API：

| API | 作用 |
|-----|------|
| `GetForegroundWindow()` | 返回当前前台窗口句柄 |
| `GetActiveWindow()` | 返回当前活动窗口句柄 |

Hook 生效后，无论用户在哪个虚拟桌面，这两个 API 都**始终返回目标窗口句柄**，从而让目标应用认为自己在前台运行。

## 编译

### 环境要求

- Windows 10/11 (x64)
- **MinGW-w64** (GCC 12+) — [MSYS2 下载](https://www.msys2.org/)，安装后运行 `pacman -S mingw-w64-ucrt-x86_64-gcc`
- 或 **MSVC** (Visual Studio Build Tools)

### MSYS2 / MinGW 编译

```bash
# 克隆仓库后
mkdir build && cd build

gcc -shared -o bin/ForegroundKeeperHook.dll ../src/hook.c -lpsapi -Wall -O2
gcc -o bin/ForegroundKeeper.exe ../src/injector.c -lpsapi -lkernel32 -luser32 -Wall -O2
```

### Windows 命令行 (MinGW)

```bat
mkdir build\bin
gcc -shared -o build\bin\ForegroundKeeperHook.dll src\hook.c -lpsapi -Wall -O2
gcc -o build\bin\ForegroundKeeper.exe src\injector.c -lpsapi -lkernel32 -luser32 -Wall -O2
```

### CMake (可选)

```bat
mkdir build && cd build
cmake .. -G "MinGW Makefiles"
cmake --build . --config Release
```

## 使用

### 1. 修改目标应用路径

编辑 `src/injector.c`，修改以下两行：

```c
// 目标应用路径
static const char* TARGET_APP_PATH = "D:\\Program\\有道领世.exe";

// 窗口标题关键字（用于查找窗口句柄）
static const char* TARGET_TITLE_KEYWORD = "有道领世";
```

**通用配置**（适用于大多数 Chromium/Electron 应用）：

```c
static const char* TARGET_APP_PATH = "C:\\Path\\To\\YourApp.exe";
static const char* TARGET_WINDOW_TITLE = "你的应用窗口标题";
static const char* TARGET_CLASS_NAME = "Chrome_WidgetWin_1";  // Chromium 应用用这个
```

### 2. 编译并运行

```bat
build.bat
cd build\bin
ForegroundKeeper.exe
```

### 3. 验证效果

- 运行后，程序会显示 `[✓] 注入成功`
- 此时切换到其他虚拟桌面，目标应用仍将认为自己在前台
- 程序会自动监控目标进程，崩溃后 5 秒重启并重新注入

### 以服务/自启方式运行

使用 Windows 服务管理器（NSSM）实现开机自启：

```bat
nssm install ForegroundKeeper C:\Tools\ForegroundKeeper\ForegroundKeeper.exe
nssm set ForegroundKeeper AppDirectory C:\Tools\ForegroundKeeper
nssm set ForegroundKeeper DisplayName "ForegroundKeeper"
nssm set ForegroundKeeper start SERVICE_AUTO_START
nssm start ForegroundKeeper
```

## 文件说明

| 文件 | 说明 |
|------|------|
| `src/hook.c` | Hook DLL 源码，IAT Hook 核心实现 |
| `src/injector.c` | 注入器，启动目标进程并注入 Hook DLL |
| `build.bat` | Windows 一键构建脚本 |
| `CMakeLists.txt` | CMake 构建配置 |

## 工作流程

```
用户运行 ForegroundKeeper.exe
    │
    ├── 启动目标应用 (CreateProcess)
    │
    ├── 等待窗口创建 (FindWindow)
    │
    ├── 注入 ForegroundKeeperHook.dll (CreateRemoteThread + LoadLibrary)
    │
    └── Hook DLL 加载后：
            ├── 遍历进程 IAT 表
            ├── 找到 user32.dll 的 GetForegroundWindow
            ├── Patch IAT，替换为 Hook 函数
            │
            └── 后续所有 GetForegroundWindow() 调用 → 返回目标窗口句柄
```

## 支持的系统

| 系统 | 状态 | 备注 |
|------|------|------|
| Windows 10/11 x64 | ✅ 完全支持 | 推荐 |
| Windows 32-bit | ⚠️ 未测试 | 需要修改编译参数 |
| Windows Server | ⚠️ 未测试 | 理论兼容 |

## 局限性

1. **UAC 权限**：部分受保护进程（如浏览器内核）需要提升权限才能注入
2. **Chromium 子进程**：Chromium/Electron 应用有多个子进程，Hook 对所有子进程生效（IAT Hook 的优势）
3. **游戏反作弊**：部分游戏有反 Hook 检测，可能被封号
4. **EAAccessibility**：`AccessibleObjectFromWindow` 等无障碍 API 不受影响

## License

MIT License - 可自由使用、修改、分发。
