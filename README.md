# SnapTrans

基于 **C++ / Qt 6** 的 Windows 桌面截图、OCR 文字提取与本地翻译工具：截图标注、贴图、离线文字识别、离线大模型翻译、全局热键、系统托盘常驻。界面以中文为主，设置与截图工具栏可按需自定义。

## 功能

- **截图与标注**：`Ctrl+Alt+A` 全屏截图，拖拽选区或单击窗口；工具栏单行纯图标，支持矩形 / 椭圆 / 直线 / 单向与双向箭头 / 画笔 / 荧光笔 / 马赛克 / 文字，颜色（含自定义）与笔宽/字号可调，支持撤销 / 重做。
- **截图动作**：复制、保存（PNG/JPG/BMP/WebP）、原位贴图、**OCR 识别图中文字**、**截图翻译**。
- **桌面精灵（精灵小窗）**：屏幕右下角常驻悬浮小精灵（原创蓝白机器人形象，带漂浮 / 眨眼 / 识别扫描动画），可拖动位置；左键单击展开 / 收起置顶小窗，右键可截图、识别剪贴板、打开文字翻译窗口或隐藏精灵。小窗内用分段按钮区分两页：
  - **OCR 文字提取**：`识别剪贴板` 直接识别剪贴板图片，结果可编辑、复制、导出 TXT、清空，并显示当前 PP-OCRv6 模型等级。
  - **翻译**：选择目标语言，`截图翻译`、输入 / 粘贴原文后翻译（`Ctrl+Enter`），译文只读显示，可复制原文 / 译文；修改原文或切换目标语言会自动重译。
  - 截图工具栏的 OCR / 翻译结果会**直接进入精灵小窗**并自动切到对应页；`Ctrl+Alt+O` 也优先显示在小窗里。
  - 可在「设置 → 常规」或托盘 / 精灵右键菜单勾选「显示桌面精灵」随时开关（默认开启，写入 `config.ini` 的 `desktopSprite=true`）；关闭后截图 OCR / 翻译回退到独立结果面板，`Ctrl+Alt+O` 回退到独立 OCR 窗口。
- **OCR 文字提取（独立窗口）**：`Ctrl+Alt+O` 直接识别剪贴板图片；也可粘贴图片（`Ctrl+V`）、打开图片（`Ctrl+O`）或拖入图片。结果可编辑、复制、导出 TXT（`Ctrl+S`）。
- **文字翻译（独立窗口）**：`Ctrl+Alt+T` 打开，自动填入剪贴板文字；支持自动检测源语言、交换语言、自动翻译（防抖）、`Ctrl+Enter` 立即翻译、复制译文。OCR 提取与文字翻译是两个独立窗口、独立功能，互不嵌入。
- **本地离线翻译**：默认使用 **腾讯混元 Hy-MT3** GGUF 模型，由随程序自带的 `llama-server` 在本机回环地址推理，文本不上传、无额度限制；也支持 MyMemory、Google 免费接口、DeepL、百度翻译等在线引擎。
- **离线 OCR**：基于 `lw.PPOCR.C`（PP-OCRv6 模型），中文 / 英文识别，不依赖 Windows OCR 语言包；在「设置 → OCR」可选 **Tiny / Small / Medium** 三档模型（默认 Small），切换后立即生效。
- **贴图**：`Ctrl+Alt+P` 把剪贴板图像贴到屏幕最上层，支持拖拽、滚轮缩放、透明度、点击穿透，右键菜单可复制 / 保存 / 关闭。
- **设置**：常规（显示语言、显示桌面精灵、开机自启、配置自动备份）、快捷键（点击录制 / 恢复默认）、OCR（模型等级 Tiny / Small / Medium）、翻译（引擎、本地模型路径与线程数、目标语言）、网络（代理）、保存（截图保存目录）。
- **其他**：单实例运行、便携配置（`config.ini` 优先放在 exe 同目录）、退出时自动备份配置、日志写入 `SnapTrans.log`。

## 全局热键（默认）

| 功能 | 热键 |
| --- | --- |
| 截图 | `Ctrl+Alt+A` |
| 文字翻译窗口 | `Ctrl+Alt+T` |
| OCR 提取剪贴板图片 | `Ctrl+Alt+O` |
| 剪贴板贴图 | `Ctrl+Alt+P` |

热键在托盘菜单「设置 → 快捷键」中录制修改；亦可直接编辑 `config.ini`。

## 构建

环境要求：

- Windows 10/11 x64
- Visual Studio 2022/2026（MSVC，C++20）
- CMake ≥ 3.21 + Ninja
- Qt 6.8（Widgets / Network / Concurrent，MSVC 2022 64-bit 套件）

```bat
call "C:\Program Files\Microsoft Visual Studio\18\Professional\VC\Auxiliary\Build\vcvarsall.bat" x64
cmake -G Ninja -S C:\apps\SnapTrans -B C:\apps\SnapTrans\build ^
      -DCMAKE_PREFIX_PATH=C:\Qt\6.8.3\msvc2022_64 ^
      -DCMAKE_BUILD_TYPE=Release
cmake --build C:\apps\SnapTrans\build
```

构建后 `build\` 会自动部署 `lw_ppocr_c.dll` 与 `models\ppocrv6-tiny / ppocrv6-small / ppocrv6-medium\`。把 `build\SnapTrans.exe` 复制到 `dist\` 即可运行（`dist\` 需同时包含 Qt 运行库、`lw_ppocr_c.dll` 以及 `models\ppocrv6-*` 模型目录；旧版 `models\ppocrv6` 仍会被识别为 Small）。

### 本地翻译模型与运行时

本地翻译需要以下文件（体积较大，**未纳入仓库**）：

```
dist/
  llama/llama-server.exe (+ 相关 DLL)       # llama.cpp Windows CPU 预编译运行时（b13599 或更新）
  models/Hy-MT3-1.8B-Q4_K_M.gguf            # 默认模型，约 1.3 GB，速度较快
  models/Hy-MT3-7B-Q4_K_M.gguf              # 可选，约 4.9 GB，质量略高但 CPU 推理慢 3~4 倍
```

- 模型可在 ModelScope / Hugging Face 搜索 `Hy-MT3` 获取对应 GGUF；在「设置 → 翻译 → 本地模型」里选择 `models/Hy-MT3-xxx.gguf` 即可切换。
- 翻译引擎选为在线接口时不需要本地模型与 `llama-server`。
- 本地推理请求只访问 `127.0.0.1`，绕过系统代理；本地服务在首次翻译时自动启动并常驻，程序退出时自动关闭，下次启动会清理同目录残留的 `llama-server.exe`。

## 自测

`selftest.exe` 用于验证 OCR 与翻译链路（在 `dist\` 目录或带 Qt DLL 的环境中运行）：

```bat
cd dist
selftest.exe            :: OCR 一张渲染文字图片并翻译成中文
selftest.exe auto       :: 测试自动语言检测（英 → 中）
selftest.exe mixed      :: 回归测试：中英混排文本“翻译 Ctrl+Enter”自动检测为中文并译为英文
selftest.exe file a.png :: 识别指定图片（默认 Small）
selftest.exe file a.png tiny   :: 指定模型等级识别（tiny / small / medium）
```

## 目录结构

```
src/                    主程序源码
  main.cpp              入口：单实例、全局样式、托盘控制器
  uistyle.*             统一界面风格（Fusion + 浅色调色板 + 全局 QSS + 控件工厂）
  appcontroller.*       托盘菜单、热键分发、窗口创建
  captureoverlay.*      截图/选区/标注/工具栏
  desktopsprite.*       桌面精灵与精灵小窗（内嵌 OCR 文字提取 / 翻译）
  pinwindow.*           贴图窗口
  resultpanel.*         截图后的 OCR 结果面板 / 截图翻译结果面板
  ocrtoolwindow.*       独立的 OCR 文字提取窗口
  texttranslatedialog.* 独立的文字翻译窗口
  settingsdialog.*      设置窗口（常规 / 快捷键 / OCR / 翻译 / 网络 / 保存）
  ocr.*                 OCR 引擎（lw.PPOCR.C，可切换 PP-OCRv6 Tiny / Small / Medium）
  translator.*          翻译引擎（本地 Hy-MT3 / 在线接口）
  localserver.*         本地 llama-server 生命周期管理
  hotkeys.*             全局热键
  appsettings.*         配置读写
  systemoptions.*       开机自启、配置备份、管理员重启
selftest/               控制台自测
resources/icons/        工具栏小图标（经 Qt 资源系统内嵌进 exe）
third_party/lwppocr/    lw.PPOCR.C 头文件、导入库、运行时 DLL 与许可证
models/ppocrv6-{tiny,small,medium}/  PP-OCRv6 三档检测/方向/识别模型（Small 为默认）
```

## 第三方组件

- [Qt 6](https://www.qt.io/)（LGPLv3 / 商业许可）
- [lw.PPOCR.C](https://github.com/lxw112190/lw.PPOCR.C)（许可证见 `third_party/lwppocr/LICENSE`）与 PP-OCRv6 模型
- [llama.cpp](https://github.com/ggml-org/llama.cpp)（MIT）
- 腾讯混元 Hy-MT3 翻译模型（遵循其模型许可）

本仓库不包含上述第三方运行时/模型之外的其他二进制分发；请遵循各自许可证使用。
