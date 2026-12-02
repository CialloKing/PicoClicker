# PicoClicker

PicoClicker 是一个原生 Windows 鼠标连点器，追求尽可能小的软件体积。普通版和极限精简版各有 x86、x64 两个构建，每个构建都是一份可离线运行的 EXE。高精度计时需要 Windows 10 1803 或更新版本。另为 Windows XP SP3 x86 提供 XP Lite 和 XP Legacy。普通版和极限精简版启动时请求管理员权限，以便向同为管理员权限的窗口发送点击。

（本项目纯AI生成，绝无手写代码）

## 使用

1. 输入点击间隔 `1–60,000 ms`，选择左键、中键或右键。
2. 点击「开始」或按当前快捷键。启动后在当前光标位置连点，光标在 PicoClicker 窗口上时跳过该次点击。
3. 点击「停止」、再按一次当前快捷键，或关闭窗口结束连点。

默认设置为左键和 100 ms。实际点击速度随系统调度和目标窗口而变化。

- **普通版**首次运行使用 F1。点击「快捷键」一栏的按钮，按下单键或组合键，例如 `F8` 或 `Ctrl+Alt+K`。松开主键后应用，按 `Esc` 取消。改绑成功后将快捷键保存到 `%LOCALAPPDATA%\PicoClicker.dat`，下次启动时自动读取。配置缺失、无效或保存的组合被占用时，程序尝试使用 F1。
- **极限精简版**固定使用 F1 作为开始和停止的快捷键。F1 被占用时，可以用窗口按钮启停。
- **实验性极简版**启动时不主动请求提升权限。需要点击以管理员权限运行的窗口时，请先退出正在运行的实验版，再右键实验版 EXE，选择「以管理员身份运行」。[Microsoft SendInput 权限说明](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-sendinput)

## 构建

开发环境需要带 Windows SDK 的 Visual Studio C++ Build Tools、CMake 3.29 或更新版本和 LLVM。把 `clang-cl`、`lld-link` 和 `llvm-readobj` 加入 PATH。

在两个独立的 Visual Studio Developer Command Prompt 中，进入仓库后分别运行下列命令。

```bat
call "%VSINSTALLDIR%VC\Auxiliary\Build\vcvarsall.bat" amd64_x86
cmake --preset release-x86
cmake --build --preset release-x86
```

```bat
call "%VSINSTALLDIR%VC\Auxiliary\Build\vcvarsall.bat" amd64
cmake --fresh --preset release-x64
cmake --build --preset release-x64
```

每个预设都在对应的 `build/release-*` 目录生成普通版 `PicoClicker.exe` 和极限精简版 `PicoClicker-Lite.exe`。单独构建时，可在构建命令末尾加 `--target PicoClicker` 或 `--target PicoClickerLite`。

两个发布预设均由 Windows 加载器初始化普通版和 Lite 的栈保护 Cookie，并让每个 DLL 共用一张导入查找表和地址表。需要比较普通版的 CRT 初始化路径时，可以在独立目录构建。x86 使用对应的预设和目录名。

```bat
cmake --preset release-x64 -B build/crt-cookie-x64 -DPICOCLICKER_STANDARD_LOADER_COOKIE=OFF
cmake --build build/crt-cookie-x64 --target PicoClicker
```

### Windows XP 版

XP Lite 和 XP Legacy 面向 Windows XP SP3 x86，使用 XP 支持的系统 API，并通过软件轮询抑制 F1 长按重复触发。XP Lite 使用等待计时器、CRT 栈 Cookie 初始化并保留常规 PE 布局。XP Legacy 以汇编入口启动，不链接 CRT，不启用 CFG 或栈 Cookie，使用普通 `WM_TIMER` 调度连点，通过系统托管的模态对话框处理消息，采用紧凑导入表和实验性 PE 打包，并省去应用清单资源。其定时精度和最小间隔受系统定时器分辨率及消息队列调度影响。使用 x86 交叉编译环境构建：

```bat
call "%VSINSTALLDIR%VC\Auxiliary\Build\vcvarsall.bat" amd64_x86
cmake --preset release-xp-x86
cmake --build --preset release-xp-x86
```

输出包括 `build/release-xp-x86/PicoClicker-XP-Lite.exe` 和 `build/release-xp-x86/PicoClicker-XP-Legacy.exe`。目前仅提供 x86 构建，实测范围以对应版本的发布说明为准。

### 实验性极简版

先运行上面对应架构的 CMake 配置命令，再显式构建 `PicoClickerExperimental`。该目标需要 clang-cl、LLD 和 PowerShell，并在对应构建目录生成 `PicoClicker-Experimental.exe`。

```bat
cmake --build --preset release-x86 --target PicoClickerExperimental
cmake --build --preset release-x64 --target PicoClickerExperimental
```

实验版沿用 Lite 的固定 F1 快捷键，提供极简英文界面。运行时文本使用 ASCII，窗口和控件消息使用 ANSI Win32 API。

连点时可以编辑间隔和切换鼠标按键，改动在下次启动连点时生效。主窗口省去了 Tab 切换焦点、方向键切换单选项、Enter 激活默认按钮和 Esc 关闭窗口的对话框快捷键。可直接键入数字，用鼠标选择按键，用 F1 或界面按钮启停，点击标题栏关闭按钮退出。[Microsoft 对话框键盘行为](https://learn.microsoft.com/en-us/windows/win32/dlgbox/dlgbox-programming-considerations#dialog-box-keyboard-interface)

现代 Experimental 的 x86 和 x64 构建都从 `clicker.rc` 生成对话框模板，启动时把紧凑编码还原为原始模板，再交由 `CreateDialogIndirectParamA` 创建窗口。成品省去 PE 资源目录。[Microsoft 对话框 API](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-createdialogindirectparama)

实验版由 Windows 加载器初始化栈保护 Cookie，用同一张表查找和接收导入地址。两种架构都用手写汇编处理窗口回调、等待和点击，x64 带有异常展开信息。打包会裁掉磁盘上最后一个节的填充，并可将部分导入名称和重定位表放入 PE 文件头或代码节的填充区。部分 Windows 版本或 PE 工具可能拒绝该布局。使用 LLVM 22.1.8 的 `llvm-readobj` 检查导入表和重定位时，可读取 `PicoClicker-Experimental-linked.exe`。[Microsoft PE 格式规范](https://learn.microsoft.com/en-us/windows/win32/debug/pe-format)

## v0.4.30 成品体积

下表为 v0.4.30 使用 clang-cl 22.1.8 和 LLD 生成的成品大小。XP Legacy 本版通过了 Windows 10 和 Windows XP SP3 x86 虚拟机测试，覆盖启动、间隔边界、按钮与 F1 启停以及三种鼠标键连点。[下载 v0.4.30](https://github.com/CialloKing/PicoClicker/releases/tag/v0.4.30)

| 架构 | 普通版 | Lite | 实验性极简版 | XP Lite | XP Legacy |
| --- | ---: | ---: | ---: | ---: | ---: |
| x86 | 6,144 字节 | 3,072 字节 | 1,994 字节 | 5,632 字节 | 1,349 字节 |
| x64 | 7,168 字节 | 3,584 字节 | 2,389 字节 | — | — |

两种架构构建完成后，在仓库根目录运行打包脚本。发布说明可以附上实测记录。

```powershell
.\scripts\pack.ps1 -VerificationReport '本地验收记录.md'
```

发布预设在链接普通版和 Lite 时为资源树预留空间，打包后窗口和清单位于 PE 的 `.rsrc` 节首。脚本将重定位表原样搬入只读数据节。Lite 在该节放不下时可以使用代码节的现有填充空间。修改窗口资源或清单后，应重新核对预留大小和成品体积。

两个 x64 版本在使用 clang-cl 和 LLD 时都采用紧凑 PE 加载配置。打包脚本会分别检查两个版本的保护标志和链接映射。各项优化的实测收益见[反汇编体积分析](docs/size-analysis-v0.4.5.md)。

脚本核对成品的架构、体积、导入表、资源和 PE 配置，然后在 `dist/v<版本>` 写入 EXE、SHA-256 校验值和发布说明。使用 `-IncludeExperimental -IncludeLegacy` 时，目录中包含八份现代与 XP x86 构建。比对体积时以 `dist` 中的成品为准。

构建两种架构的现代 Experimental 版及 XP x86 两个 Legacy 版后，使用 `-IncludeExperimental -IncludeLegacy` 将八个版本一并纳入发布说明和校验清单。

普通版的体积上限为 x86 9 KiB、x64 13 KiB，极限精简版的上限为 x86 6 KiB、x64 7.5 KiB。

验收时在专用接收窗口验证左、中、右键事件、停止和关闭，并记录 1、10、50 ms 档的实际 CPS 和间隔 P50、P99。普通版额外验证改绑后的后台启停、重启恢复和热键冲突，极限精简版额外验证 F1 和快捷键冲突时的按钮启停。

## 许可证

[GNU GPL v3](LICENSE)
