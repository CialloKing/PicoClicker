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

开发环境需要带 Windows SDK 的 Visual Studio C++ Build Tools、CMake 3.29 或更新版本和 LLVM。把 `clang-cl`、`lld-link` 加入 PATH，打包发布时还需要 Git。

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

#### XP 极限版（可选）

XP 极限版复用 XP Legacy 的对话框和连点逻辑，使用 Crinkler 的压缩链接生成独立 EXE。构建检查成品小于 1,024 字节。使用上面的 x86 开发者命令提示符，指定 Crinkler 3.0b 的可执行文件后单独构建。[Crinkler 3.0b](https://github.com/runestubbe/Crinkler/releases/tag/v3.0b)

```bat
cmake --preset release-xp-x86 "-DPICOCLICKER_CRINKLER=C:/tools/Crinkler.exe"
cmake --build --preset release-xp-x86 --target PicoClickerXPExtreme
```

独立成品为 `build/release-xp-x86/PicoClicker-XP-Extreme.exe`。XP Legacy 仍随默认 XP 预设构建。极限版使用固定加载基址，且运行时存在同时可写和可执行的页面。863 字节的成品在 VirtualBox 的 Windows XP SP3 x86（Build 2600）中通过三轮功能回归。

配置时加上 `-DPICOCLICKER_XP_EXTREME_REPORT=ON`，构建会在 EXE 旁生成对应的 `*-report.html`。报告可查看指令与数据在最终压缩流中的体积贡献。

#### XP Extreme TinyImport（实验）

使用 Crinkler 的压缩导入生成单独的 `PicoClicker-XP-Extreme-TinyImport.exe`。散列冲突取决于目标 Windows 的 DLL 导出集合。常规 XP Extreme 与发布打包继续使用常规导入。[Crinkler 手册](https://github.com/runestubbe/Crinkler/blob/v3.0b/doc/manual.txt)

```bat
cmake --preset release-xp-x86 "-DPICOCLICKER_CRINKLER=C:/tools/Crinkler.exe" -DPICOCLICKER_XP_TINYIMPORT=ON
cmake --build --preset release-xp-x86 --target PicoClickerXPExtremeTinyImport
```

### 实验性极简版

先运行上面对应架构的 CMake 配置命令，再显式构建 `PicoClickerExperimental`。CMake 会编译并调用 C++ 工具 `PicoPE`，在对应构建目录生成 `PicoClicker-Experimental.exe`。XP Legacy 也使用同一工具。

```bat
cmake --build --preset release-x86 --target PicoClickerExperimental
cmake --build --preset release-x64 --target PicoClickerExperimental
```

实验版沿用 Lite 的固定 F1 快捷键，提供极简英文界面。运行时文本使用 ASCII，窗口和控件消息使用 ANSI Win32 API。

连点时可以编辑间隔和切换鼠标按键，改动在下次启动连点时生效。主窗口省去了 Tab 切换焦点、方向键切换单选项、Enter 激活默认按钮和 Esc 关闭窗口的对话框快捷键。可直接键入数字，用鼠标选择按键，用 F1 或界面按钮启停，点击标题栏关闭按钮退出。[Microsoft 对话框键盘行为](https://learn.microsoft.com/en-us/windows/win32/dlgbox/dlgbox-programming-considerations#dialog-box-keyboard-interface)

现代 Experimental 的 x86 和 x64 构建都从 `clicker.rc` 生成对话框模板，启动时把紧凑编码还原为原始模板，再交由 `CreateDialogIndirectParamA` 创建窗口。成品省去 PE 资源目录。[Microsoft 对话框 API](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-createdialogindirectparama)

实验版由 Windows 加载器初始化栈保护 Cookie，用同一张表查找和接收导入地址。两种架构都用手写汇编处理窗口回调、等待和点击，x64 带有异常展开信息。打包会裁掉磁盘上最后一个节的填充，并可将部分导入名称和重定位表放入 PE 文件头或代码节的填充区。部分 Windows 版本或 PE 工具可能拒绝该布局。使用 LLVM 22.1.8 的 `llvm-readobj` 检查导入表和重定位时，可读取 `PicoClicker-Experimental-linked.exe`。[Microsoft PE 格式规范](https://learn.microsoft.com/en-us/windows/win32/debug/pe-format)

## v0.4.43 成品体积

下表为 v0.4.43 的成品大小。XP 极限版使用 clang-cl 22.1.8 和 Crinkler 3.0b，其余版本使用 clang-cl 22.1.8 和 LLD。三款 XP 版的回归范围见发布说明。[下载 v0.4.43](https://github.com/CialloKing/PicoClicker/releases/tag/v0.4.43)

| 架构 | 普通版 | Lite | 实验性极简版 | XP Lite | XP Legacy | XP 极限版 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| x86 | 6,144 字节 | 3,072 字节 | 1,994 字节 | 4,096 字节 | 1,137 字节 | 863 字节 |
| x64 | 7,168 字节 | 3,584 字节 | 2,389 字节 | — | — | — |

## 发布打包

构建两种架构的普通版、Lite、现代 Experimental 以及 XP Lite 和 XP Legacy 后，在仓库根目录运行以下命令。可用 `VERIFICATION_REPORT` 将本地验收记录附到发布说明。

```bat
cmake --build --preset release-x64 --target PicoPE
cmake -DINCLUDE_EXPERIMENTAL=ON -DINCLUDE_LEGACY=ON "-DVERIFICATION_REPORT=本地验收记录.md" -P cmake/Release.cmake
```

CMake 读取当前 Git 提交并调用 PicoPE。省略两个 `INCLUDE_*` 参数时，发布包包含 x86 和 x64 的普通版与 Lite。构建与发布打包均可直接从开发者命令提示符运行。

发布预设在链接普通版和 Lite 时为资源树预留空间，打包后窗口和清单位于 PE 的 `.rsrc` 节首。PicoPE 将重定位表原样搬入只读数据节。Lite 在该节放不下时可以使用代码节的现有填充空间。修改窗口资源或清单后，应重新核对预留大小和成品体积。

PicoPE 直接读取最终 EXE，核对架构、导入、资源、重定位、加载配置和体积，同时检查紧凑 CFG 所需的链接映射。它还会用链接产物重生成 Experimental 和 XP Legacy，检测待打包的文件是否过期。验证通过后，工具在 `dist/v<版本>` 写入 EXE、`SHA256SUMS.txt` 和 `RELEASE_NOTES.md`。各项优化的实测收益见[反汇编体积分析](docs/size-analysis-v0.4.5.md)。

可独立验证压缩后的成品，例如：

```bat
build\release-x64\PicoPE.exe verify xp build\release-xp-x86\PicoClicker-XP-Legacy.exe
```

普通版的体积上限为 x86 9 KiB、x64 13 KiB，极限精简版的上限为 x86 6 KiB、x64 7.5 KiB。

验收时在专用接收窗口验证左、中、右键事件、停止和关闭，并记录 1、10、50 ms 档的实际 CPS 和间隔 P50、P99。普通版额外验证改绑后的后台启停、重启恢复和热键冲突，极限精简版额外验证 F1 和快捷键冲突时的按钮启停。

## 许可证

[GNU GPL v3](LICENSE)

### XP Extreme 发布校验

使用 `PicoPE verify xp-extreme <image.exe>` 校验 Crinkler TINYHEADER 的独立布局约束。此检查不解压代码，也不能代替 Windows XP 实机或虚拟机运行验证。

完整九版本打包使用 `PicoPE pack-release --source-commit <hash> --experimental --legacy --extreme`，或给 `cmake/Release.cmake` 增加 `-DINCLUDE_EXTREME=ON`。Extreme 独立选择，从 `build/release-xp-x86` 读取并纳入发布说明及 SHA256SUMS；构建阶段复用同一校验器，失败时不发布暂存文件。
