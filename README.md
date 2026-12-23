# SnapTrans

基于 **C++20 / Qt 6 Widgets** 的跨平台（Windows / macOS / Linux）桌面截图、OCR 文字提取与本地翻译工具：截图标注、贴图、离线文字识别、离线大模型翻译、全局热键、系统托盘常驻，以及常驻屏幕右下角的**桌面精灵**（点击展开小窗直接 OCR / 翻译）。界面以中文为主，所有数据与模型均可本地离线运行。

- 截图：全局热键框选 / 窗口识别，单行纯图标工具栏 + 分组二级菜单
- 识别：`lw.PPOCR.C` + PP-OCRv6 官方模型，Tiny / Small / Medium 三档可选，中英文共用、完全离线
- 翻译：默认本地 **腾讯混元 Hy-MT3**（`llama-server` 回环推理，不上传文本），也支持 MyMemory / Google / DeepL / 百度翻译
- 桌面精灵：Q 版精灵常驻右下角（待机漂浮、识别中扫描光效、完成/出错气泡），小窗约 340×460，分「OCR 文字提取」「翻译」两页，带最近历史；截图工具栏的 OCR / 翻译结果直接进入小窗
- 平台：Windows 10/11 x64、macOS（Apple Silicon 优先）、Linux x86_64（X11 全局热键；Wayland 原生会话下全局热键受系统限制，注册失败会明确提示）；单实例运行、便携配置、开机自启、配置自动备份
- OCR 运行时 `lw.PPOCR.C` 源码已 vendor 进 `third_party/lwppocr`（上游 v1.4.0，MIT），三端统一静态链接，无预编译 DLL 依赖

---

## 一、功能框架

```
┌──────────────────────────────────────────────────────────────────────────────┐
│                                交互入口层                                     │
│  全局热键 Ctrl+Alt+A/T/O/P    系统托盘菜单 / 托盘单击     桌面精灵点击 / 右键    │
└───────────────────────────────────────┬──────────────────────────────────────┘
                                        ▼
┌──────────────────────────────────────────────────────────────────────────────┐
│                        AppController 应用总控（appcontroller.*）               │
│  配置加载 / 热键分发 / 截图流程 / 桌面精灵开关 / 设置 / 语言 / 全局代理          │
└──────┬──────────────────┬─────────────────────┬─────────────────────┬────────┘
       ▼                  ▼                     ▼                     ▼
 CaptureOverlay     DesktopSprite       TextTranslateDialog     SettingsDialog
 截图 · 选区 · 标注   精灵 + 精灵小窗      独立「文字翻译」窗口      设置（6 个标签页）
 单行图标工具栏        ├─ OCR 文字提取页
 复制/保存/贴图        └─ 翻译页
 OCR/翻译信号             │
       │                  │
       │  启用精灵：截图 OCR / 翻译结果直接进入小窗并自动切页
       │  关闭精灵：回退到独立结果面板 OcrResultPanel / TranslateResultPanel
       ▼                  ▼
┌──────────────────────────────────────────────────────────────────────────────┐
│                                  核心能力层                                   │
│  OcrEngine（lw.PPOCR.C · PP-OCRv6 tiny / small / medium，QtConcurrent 执行）   │
│  Translator（local / google_free / deepl / baidu / mymemory，异步信号返回）    │
│  LocalServer（llama-server 单实例生命周期管理，127.0.0.1 回环，绕过代理）        │
└──────────────────────────────────────────────────────────────────────────────┘
       ▼
┌──────────────────────────────────────────────────────────────────────────────┐
│                                  基础设施层                                   │
│  AppSettings（config.ini）  HotkeyManager（RegisterHotKey）  SystemOptions     │
│  UiStyle（Fusion + 浅色调色板 + 全局 QSS + 控件工厂）  PinWindow（置顶贴图）      │
│  独立窗口：OcrToolWindow（精灵关闭时的回退）  ResultPanel（回退结果面板）          │
└──────────────────────────────────────────────────────────────────────────────┘
```

### 核心工作流

| 流程 | 路径 |
| --- | --- |
| 启动 | `main.cpp` 单实例互斥 → `UiStyle::apply` → `AppController::start()` 读取配置、设置 OCR 模型、应用语言与代理、注册热键、创建桌面精灵与托盘 → 按 `desktopSprite` 显示精灵 |
| 截图 | 热键 / 托盘 / 精灵右键触发 `snipRequested()` → 在鼠标所在屏幕创建 `CaptureOverlay` → 框选或单击窗口 → 标注 / 复制 / 保存 / 贴图 / OCR / 翻译 |
| 截图 OCR | `CaptureOverlay::onOcr()` → `ocrRequested(image, at)` → 精灵启用时 `DesktopSprite::recognizeImage(img, false)` 切入 OCR 页；否则 `OcrResultPanel` |
| 截图翻译 | `CaptureOverlay::onTranslate()` → `translateRequested(image, at)` → 精灵启用时 `DesktopSprite::recognizeImage(img, true)`：先 OCR 原文，再自动调用翻译；否则 `TranslateResultPanel` |
| 剪贴板 OCR | `Ctrl+Alt+O` / 托盘 / 精灵右键 → `ocrClipboardRequested()` → 精灵启用时 `DesktopSprite::recognizeClipboard()`（展开小窗并切到 OCR 页）；否则独立 `OcrToolWindow` |
| 文字翻译窗口 | `Ctrl+Alt+T` / 托盘 / 精灵右键 → `TextTranslateDialog`（独立窗口，自动填入剪贴板文字） |
| 翻译执行 | `Translator::translate()` 递增请求序号 → 命中缓存直接异步返回；否则本地走 `LocalServer` 获取端口后 POST `/v1/chat/completions`，在线引擎走对应 HTTP 接口；结果通过 `translated` / `failed` 信号回传；新请求自动让旧结果失效，`cancel()` 可中止在途请求 |
| 设置保存 | `SettingsDialog::save()` → 写回 `AppSettings` 并 `sync()` → `AppController::reloadSettings()` 重载配置、切 OCR 模型、刷新精灵/托盘/热键/代理/语言/自启 |

---

## 二、功能详解

### 1. 截图与标注

- **触发**：默认 `Ctrl+Alt+A`；多屏覆盖整个虚拟桌面（选区可跨屏）；托盘单击也可触发。
- **选区精修**：方向键 1px 移动（Shift 加速 ×10，Ctrl+方向调整大小）、**Tab 恢复上次选区**、**宽高比 / 固定尺寸锁定**（1:1 / 4:3 / 16:9 / 9:16 / 锁定当前尺寸）；拖拽框选、单击自动探测窗口/**控件**边界（Windows UI Automation），移动 / 缩放选区；`Esc` 取消（有工具选中时先退回选择工具）。
- **取色放大镜**：选区过程中显示放大镜与坐标、`RGB(r,g,b)`、`#RRGGBB` 色值；独立取色器带**最近拾取颜色历史**（持久化，点击历史色块即复制）。
- **标注工具**（工具栏单行纯图标、无文字，分组按钮带二级下拉菜单）：
  - 形状组：矩形、椭圆
  - 线条组：直线、单向箭头、双向箭头
  - 画笔组：画笔、荧光笔
  - 马赛克、文字、**步骤编号（点击放置 ①②③…，序号自动递增）**
  - **橡皮擦**（点击 / 拖过标注即删除）
  - 颜色：预设色板 + 自定义颜色；线宽 / 字号可调；撤销（`Ctrl+Z`）、重做（`Ctrl+Y` / `Ctrl+Shift+Z`）
  - **按住空格临时隐藏全部标注**，预览原图效果
- **选区工具栏动作**：复制（`Enter` / 双击）、保存（`Ctrl+S`，PNG / JPG / BMP / WebP）、**打印**、贴图、长截图、**录制 GIF**（选区屏幕录像，自含 GIF89a 编码器）、二维码识别、取色、**OCR**、**翻译**、关闭。
- OCR / 翻译使用当前选区的**成品图**（`finalImage()`，含已添加的标注）。
- 可选「截图时自动隐藏桌面精灵与贴图」（设置 → 常规），截完自动恢复。

### 2. 桌面精灵（精灵小窗）

- **精灵本体**：屏幕右下角（可用区域）常驻的原创蓝白小机器人，`QPainter` 矢量绘制，无外部图片资源；带缓慢漂浮、随机眨眼、OCR 识别时眼睛扫描动画；识别时暂停漂浮。
- **交互**：
  - 左键单击：展开 / 收起小窗
  - 按住拖动：移动精灵位置（限制在屏幕可用区域），小窗跟随
  - 鼠标悬停 / 小窗展开：高亮光环
  - 右键菜单：截图、OCR 剪贴板图片、文字翻译窗口、打开/收起精灵小窗、隐藏桌面精灵、设置…、退出
- **小窗**：408×568 独立置顶圆角卡片（`SnapTrans 精灵小窗`），带阴影与淡阴影边距；`Esc` 收起；`Ctrl+Enter` 在翻译页立即翻译。
- **分段切换**：`OCR 文字提取` / `翻译`，两页为独立功能页，共用底部状态行。
- **OCR 页**：
  - `识别剪贴板`：识别剪贴板中的图片（也支持图片文件复制的 URI 列表）
  - `截图 OCR`：进入截图流程，框选后点击工具栏 OCR 图标
  - 当前模型徽标（如 `PP-OCRv6 Small`；模型缺失时显示「模型缺失」）
  - 可编辑结果框 + `行数 · 字数` 统计
  - `复制文字`、`导出 TXT`（UTF-8）、`清空`（识别中清空会丢弃在途结果）
- **翻译页**：
  - 目标语言下拉（8 种语言）、`截图翻译` 入口
  - 可修改原文（`原文（可修改）` + 统计），`翻译` / `粘贴` / `清空`
  - 只读译文（`译文` + 字数），`复制原文` / `复制译文`
  - 修改原文、粘贴、切换目标语言后自动重译
  - 截图翻译时保留 OCR 检测到的源语言；手动改动原文或粘贴后清空记录，按自动检测处理；源语言与目标语言相同时使用 `fallbackLang`
  - 单次翻译上限 5000 字
- **显示开关**：
  - 「设置 → 常规 → 显示桌面精灵（屏幕右下角悬浮小助手…）」
  - 托盘菜单「显示桌面精灵」（可勾选）、「打开精灵小窗」
  - 精灵右键「隐藏桌面精灵」
  - 关闭后：精灵与小窗隐藏，截图 OCR / 翻译回退到独立结果面板，`Ctrl+Alt+O` 回退到独立 OCR 窗口；配置项 `desktopSprite` 持久化（默认 `true`）

### 3. OCR 文字提取（离线）

- **引擎**：`lw.PPOCR.C`（共享库 `lw_ppocr_c.dll`）+ PP-OCRv6 官方模型（检测 / 方向分类 / 识别），中英文共用同一套模型，不依赖 Windows OCR 语言包。
- **模型等级**（「设置 → OCR → 模型等级」，或 `config.ini` 的 `ocrModel`）：

  | 等级 | 值 | 模型目录 | 模型体积 | 特点 |
  | --- | --- | --- | --- | --- |
  | Tiny | `tiny` | `models/ppocrv6-tiny` | 约 7 MB | 最快、体积最小，适合简单清晰文字 |
  | Small（默认） | `small` | `models/ppocrv6-small` | 约 32 MB | 速度与精度均衡 |
  | Medium | `medium` | `models/ppocrv6-medium` | 约 140 MB | 精度优先，单次识别较慢 |

- 模型目录解析规则：优先 `<exe>/models/ppocrv6-<tier>`，兼容上级目录；旧版 `models/ppocrv6` 目录按 Small 处理；模型缺失时界面会给出「模型缺失」提示。
- `OcrEngine::setModelVariant()` 线程安全，切换后释放旧模型，下一次识别时懒加载新模型。
- **独立 OCR 窗口 `OcrToolWindow`**（精灵关闭时）：`Ctrl+Alt+O` 识别剪贴板图片；支持 `Ctrl+V` 粘贴图片、`Ctrl+O` 打开图片、拖入图片；可编辑结果、复制、导出 TXT（`Ctrl+S`）、重新 OCR。
- **回退结果面板 `OcrResultPanel`**（精灵关闭时，截图后点 OCR）：只承载 OCR 结果，无翻译入口。

### 4. 文字翻译

- **独立窗口 `TextTranslateDialog`**（始终保留，与 OCR 窗口相互独立）：`Ctrl+Alt+T` 打开并自动填入剪贴板文字；源语言自动检测 / 手动指定；交换源语言与目标语言；自动翻译（约 0.7 秒防抖，可关闭）；`Ctrl+Enter` 立即翻译；粘贴、清空、复制译文。
- **目标语言**：`zh` 简体中文、`en` English、`ja` 日本語、`ko` 한국어、`fr` Français、`de` Deutsch、`ru` Русский、`es` Español。
- **语言回退**：当源语言与目标语言一致时自动改用 `fallbackLang`（默认 `en`）；本地/在线引擎均按统一语言码映射。
- **引擎**（「设置 → 翻译 → 翻译引擎」或 `config.ini` 的 `translator`）：

  | 引擎 | 值 | 说明 |
  | --- | --- | --- |
  | 本地混元 Hy-MT3（默认） | `local` | 通过随程序附带的 `llama-server` 在本机 `127.0.0.1` 推理 GGUF 模型；离线、无额度限制 |
  | MyMemory | `mymemory` | 免费在线接口，无需密钥；需要显式源语言 |
  | Google 免费接口 | `google_free` | 免密钥在线接口，国内可能需要代理 |
  | DeepL | `deepl` | 需填写 API 密钥（free 版以 `:fx` 结尾） |
  | 百度翻译 | `baidu` | 需填写开放平台 APP ID 与密钥 |

- **本地模型**：默认 `models/Hy-MT3-1.8B-Q4_K_M.gguf`（约 1.3 GB，速度较快），可选 `Hy-MT3-7B-Q4_K_M.gguf`（约 4.9 GB，质量略高但 CPU 推理慢 3~4 倍）；在设置中可浏览选择其他 GGUF；线程数 `localThreads=0` 表示自动（CPU 逻辑线程的一半，限制在 4~12）。
- 翻译结果带内存缓存（同一引擎 / 语言 / 原文不重复请求）；`Translator::cancel()` 用于清空时中止请求并丢弃过期结果。

### 5. 贴图

- `Ctrl+Alt+P` 或截图工具栏贴图按钮：把剪贴板内容贴到屏幕最上层——图像、**纯文本（自动渲染白底卡片）**、**颜色值（#RRGGBB 贴成色块）**。
- 支持拖动、滚轮缩放（以鼠标位置为锚点）、`Alt + 滚轮` 调整窗口不透明度（30%~100%）、旋转（R / Shift+R）、分组与拼接、右键菜单（缩放：100% / 放大 / 缩小；不透明度 100%~50%；点击穿透；复制图像；保存图片…；OCR 识别贴图；关闭贴图）。
- **按住 Ctrl 拖动贴图可拖出保存**：拖到资源管理器 / 聊天窗口即存为 PNG 文件。
- 点击穿透后可用托盘菜单「取消所有贴图穿透」一键恢复；`Esc` / 双击关闭贴图；`关闭所有贴图` 可批量清理。

### 6. 设置（6 个标签页）

| 标签页 | 配置内容 |
| --- | --- |
| 常规 | 显示语言（跟随系统 / 简体中文 / English，作用于系统对话框）、**强调色主题（蓝青 / 靛蓝 / 紫罗兰 / 松绿 / 石墨，运行时即时切换）**、显示桌面精灵、**截图时自动隐藏精灵与贴图**、开机自启动（关闭 / 当前用户注册表 / 计划任务管理员权限）、退出时自动备份配置、立即备份配置、打开备份目录、以管理员身份重启 |
| 快捷键 | 录制 / 恢复默认 4 个全局热键 |
| OCR | 模型等级 Tiny / Small / Medium、模型说明与当前模型状态 |
| 翻译 | 翻译引擎、DeepL 密钥、百度 APP ID / 密钥、本地模型路径与浏览、线程数、目标语言、备用目标语言 |
| 网络 | 代理模式（不使用 / 跟随系统 / SOCKS5 / HTTP）、代理主机、端口 |
| 保存 | 截图保存目录（默认 `图片/SnapTrans`） |

### 7. 系统集成

- **单实例**：命名互斥量 `Local\SnapTrans_SingleInstance`，重复启动时提示已在运行。
- **托盘常驻**：`setQuitOnLastWindowClosed(false)`，关闭所有窗口不退出程序；托盘菜单含截图、文字翻译、OCR 提取剪贴板图片、截图：剪贴板图像、显示桌面精灵、打开精灵小窗、设置…、打开保存目录、编辑并打开 config.ini、重新加载、取消所有贴图穿透、关闭所有贴图、退出。
- **全局热键**：`RegisterHotKey` + 原生事件过滤器；启动时如热键被占用（例如 Snipaste 占用 F1 / F3）会弹托盘消息提示，可在设置中改键。
- **代理**：`AppController::applyProxy()` 在 `proxyMode=system` 时启用 Qt 全局系统代理配置；在线引擎由 `Translator::setProxy()` 按配置设置 SOCKS5 / HTTP 代理；本地 `llama-server` 的请求使用独立的 `NoProxy` 网络管理器，始终绕过代理。
- **配置自动备份**：退出时把 `config.ini` 复制到配置目录下 `backups/config_yyyyMMdd_HHmmss.ini`，只保留最近 10 份。
- **日志**：Qt 消息重定向到配置目录同目录下的 `log.txt`；**崩溃捕获**：闪退时自动写入 `[CRASH]` 行（异常码/地址），并在 `crash/` 目录留下 Windows minidump（`SnapTrans_时间.dmp`，WinDbg / Visual Studio 可直接打开定位到崩溃源码行）或 Unix 下的调用栈回溯。

---

## 三、模块职责与目录结构

```
SnapTrans/
├─ CMakeLists.txt               构建脚本（SnapTrans / selftest / ocrlab 三个目标）
├─ src/
│  ├─ main.cpp                  入口：日志重定向、全局样式、单实例互斥、启动 AppController
│  ├─ appcontroller.*           应用总控：托盘菜单、热键分发、截图与精灵创建、信号路由、设置/代理/语言重载
│  ├─ appsettings.*             配置模型与读写（config.ini 模板、加载、同步、保存目录与日志路径）
│  ├─ captureoverlay.*          全屏截图/选区/放大镜取色/标注/单行图标工具栏；发 finished、ocrRequested、translateRequested
│  ├─ desktopsprite.*           桌面精灵绘制与交互 + 精灵小窗（OCR 页、翻译页、状态行、并发识别、翻译与设置同步）
│  ├─ ocr.*                     OCR 引擎封装（模型等级选择、模型目录解析、懒加载、调用 lw.PPOCR.C）
│  ├─ translator.*              翻译引擎（本地/在线，语言检测与映射、缓存、请求序号、取消、代理）
│  ├─ localserver.*             llama-server 进程生命周期管理（端口探测、健康检查、请求排队、退出清理）
│  ├─ pinwindow.*               置顶贴图窗口（缩放、透明度、点击穿透、菜单）
│  ├─ resultpanel.*             截图后的 OCR / 翻译结果面板（精灵关闭时的回退界面）
│  ├─ ocrtoolwindow.*           独立 OCR 文字提取窗口（精灵关闭时 Ctrl+Alt+O 的回退界面）
│  ├─ texttranslatedialog.*     独立文字翻译窗口（Ctrl+Alt+T）
│  ├─ settingsdialog.*          设置对话框（常规/快捷键/OCR/翻译/网络/保存）
│  ├─ systemoptions.*           开机自启、配置备份、管理员重启等系统集成
│  ├─ hotkeys.*                 全局热键注册与原生消息过滤
│  └─ uistyle.*                 统一风格：Fusion、浅色调色板、全局 QSS、控件工厂、导出文本
├─ selftest/
│  ├─ selftest.cpp              控制台自测（OCR、翻译、自动语言检测、回归样例）
│  └─ ocrlab.cpp                开发用 OCR 实验台（不部署）
├─ resources/icons/             工具栏下拉箭头等小图标（Qt 资源系统内嵌到 exe）
├─ third_party/lwppocr/         lw.PPOCR.C 头文件、导入库、运行时 DLL 与许可证
└─ models/ppocrv6-{tiny,small,medium}/  PP-OCRv6 三档模型（检测/方向/识别/字典/校验清单）
```

### 模块接口摘要

| 模块 | 关键类型 / 信号 | 说明 |
| --- | --- | --- |
| `AppController` | `start()`、`setSpriteEnabled()`、`reloadSettings()` | 负责用 `QPointer` 管理独立窗口，用 `QSignalBlocker` 同步托盘勾选状态，避免递归触发 |
| `DesktopSprite` | `showSprite()`、`openPanel()`、`collapsePanel()`、`recognizeClipboard()`、`recognizeImage(image, thenTranslate)`、`refreshSettings()`；信号 `screenshotRequested` / `ocrClipboardRequested` / `textWindowRequested` / `settingsRequested` / `hideRequested` / `quitRequested` | 小窗为独立 `Qt::Tool` 置顶 `QFrame`；OCR 用 `QtConcurrent::run` + `QFutureWatcher<OcrResult>`，请求序号 `m_ocrSeq` 防止过期结果覆盖；翻译通过 `Translator` 信号回调 |
| `CaptureOverlay` | 信号 `finished()`、`ocrRequested(const QImage&, const QPoint&)`、`translateRequested(...)` | 与具体结果界面解耦：由 `AppController` 决定把结果送到精灵小窗还是回退面板 |
| `OcrEngine` | `recognize(QImage)`、`setModelVariant()`、`modelDisplayName()`、`modelDir()`、`accuracyTip()` | 静态接口、线程安全；返回 `OcrResult{ok, error, lang, lines, joined()}` |
| `Translator` | `translate(text, src, target, fallback)`、`cancel()`、`setProxy()`；信号 `translated` / `failed` | 多引擎统一接口；语言检测 `detectLang()`，规范化 `normalizeLang()` |
| `LocalServer` | `instance()`、`acquire(modelPath, threads, callback)`、`shutdown()` | 单实例管理 `llama-server.exe`，首次翻译自动启动并等待健康检查，后续请求复用端口 |
| `AppSettings` | 字段 + `load()` / `sync()` / `ensureDefaultFile()` / `configPath()` / `logPath()` / `resolvedSaveDir()` | 值类型配置对象，按需从 `AppController` 传给界面 |

### 并发与线程模型

- **UI 线程**：全部窗口与控件操作。OCR 通过 `QtConcurrent::run(&OcrEngine::recognize, image)` 投递到全局线程池，`QFutureWatcher` 回到 UI 线程更新结果。
- **翻译**：`Translator` 基于 `QNetworkAccessManager` 异步请求；本地推理需要先通过 `LocalServer::acquire()` 排队等待服务就绪；回调统一通过 Qt 信号或队列连接回到 UI 线程。
- **防过期**：OCR 使用递增 `m_ocrSeq`；翻译在 `Translator` 内部使用 `m_seq` 并在 `cancel()` 时递增 + 中止在途 `QNetworkReply`；界面在切页、清空、重载设置时正确维护忙碌状态。

---

## 四、全局热键（默认）

| 功能 | 默认热键 | 说明 |
| --- | --- | --- |
| 截图 | `Ctrl+Alt+A` | 全屏选区 / 窗口截图，工具栏支持复制、保存、贴图、OCR、翻译 |
| 文字翻译窗口 | `Ctrl+Alt+T` | 打开独立文字翻译窗口并自动填入剪贴板文字 |
| OCR 提取剪贴板图片 | `Ctrl+Alt+O` | 精灵启用时在精灵小窗 OCR 页显示；否则打开独立 OCR 窗口 |
| 剪贴板贴图 | `Ctrl+Alt+P` | 把剪贴板图像贴到屏幕最上层 |

热键在「设置 → 快捷键」中点击录制修改；也可直接编辑 `config.ini` 后托盘菜单「重新加载」。

---

## 五、配置文件（`config.ini`）

### 路径与读写规则

- **便携模式**：若 `SnapTrans.exe` 同目录存在 `config.ini`，直接读写该文件；否则使用 `%APPDATA%` 下的用户配置目录 `config.ini`。
- 首次运行自动生成带注释的模板文件。
- 「编辑并打开 config.ini」修改后，托盘菜单「重新加载」即时生效；退出时自动备份到 `backups/`。
- 日志 `log.txt` 写在配置文件同目录。

### 配置项

```ini
[General]
hotkeySnip=Ctrl+Alt+A
hotkeyPinClipboard=Ctrl+Alt+P
hotkeyTextTrans=Ctrl+Alt+T
hotkeyOcrClipboard=Ctrl+Alt+O
saveDir=
ocrModel=small
translator=local
targetLang=zh
fallbackLang=en
deeplKey=
baiduAppId=
baiduKey=
localModelPath=models/Hy-MT3-1.8B-Q4_K_M.gguf
localThreads=0

[System]
language=system
desktopSprite=true
autoStart=off
autoBackupConfig=true

[Network]
proxyMode=none
proxyHost=127.0.0.1
proxyPort=10808
```

| 配置项 | 默认值 | 取值 / 说明 |
| --- | --- | --- |
| `hotkeySnip` | `Ctrl+Alt+A` | 截图热键 |
| `hotkeyPinClipboard` | `Ctrl+Alt+P` | 剪贴板贴图热键 |
| `hotkeyTextTrans` | `Ctrl+Alt+T` | 打开文字翻译窗口 |
| `hotkeyOcrClipboard` | `Ctrl+Alt+O` | OCR 提取剪贴板图片 |
| `saveDir` | 空 | 空 = 系统「图片/SnapTrans」；可填绝对目录 |
| `ocrModel` | `small` | `tiny` / `small` / `medium`，非法值回退为 `small` |
| `translator` | `local` | `local` / `google_free` / `deepl` / `baidu` / `mymemory` |
| `targetLang` | `zh` | 目标语言：`zh` `en` `ja` `ko` `fr` `de` `ru` `es` |
| `fallbackLang` | `en` | 源语言与目标语言相同时的备用目标语言 |
| `deeplKey` | 空 | DeepL API 密钥（free 版以 `:fx` 结尾） |
| `baiduAppId` / `baiduKey` | 空 | 百度翻译开放平台 APP ID / 密钥 |
| `localModelPath` | `models/Hy-MT3-1.8B-Q4_K_M.gguf` | 本地 GGUF 模型路径（相对路径基于程序目录） |
| `localThreads` | `0` | 本地推理线程数；`0` = 自动（CPU 逻辑线程一半，限制 4~12） |
| `language` | `system` | 界面语言：`system` / `zh` / `en`（作用于 Qt 内置对话框） |
| `desktopSprite` | `true` | 是否显示桌面精灵 |
| `autoStart` | `off` | 开机自启：`off` / `user`（当前用户 Run 注册表）/ `admin`（计划任务，登录时免 UAC） |
| `autoBackupConfig` | `true` | 退出时自动备份配置，保留最近 10 份 |
| `proxyMode` | `none` | `none` / `system` / `socks5` / `http`（主要作用于在线翻译引擎） |
| `proxyHost` | `127.0.0.1` | 代理主机 |
| `proxyPort` | `10808` | 代理端口（本地 v2ray/xray 常见端口） |

---

## 六、构建与部署

### 环境要求

- Windows 10 / 11 x64
- Visual Studio 2022 / 2026（MSVC，C++20）
- CMake ≥ 3.21 + Ninja
- Qt 6.8（Widgets / Network / Concurrent，MSVC 2022 64-bit 套件）

### 构建命令

```bat
call "C:\Program Files\Microsoft Visual Studio\18\Professional\VC\Auxiliary\Build\vcvarsall.bat" x64
cmake -G Ninja -S C:\apps\SnapTrans -B C:\apps\SnapTrans\build ^
      -DCMAKE_PREFIX_PATH=C:\Qt\6.8.3\msvc2022_64 ^
      -DCMAKE_BUILD_TYPE=Release
cmake --build C:\apps\SnapTrans\build
```

### CMake 目标

| 目标 | 说明 |
| --- | --- |
| `SnapTrans` | 主程序（WIN32 GUI，不弹控制台）；链接 `Qt6::Widgets` `Qt6::Network` `Qt6::Concurrent` `dwmapi` 与 `lw_ppocr_c.lib` |
| `selftest` | 控制台自测程序（Qt Gui / Network / Concurrent + OCR 引擎） |
| `ocrlab` | 仅开发用 OCR 实验台（旧的 Windows.Media.Ocr 对比工具，不部署） |

构建后 `POST_BUILD` 自动把 `lw_ppocr_c.dll` 与 `models/ppocrv6-{tiny,small,medium}` 复制到输出目录，`build\` 下可直接运行或自测。部署到 `dist\` 时复制 `SnapTrans.exe` / `selftest.exe` 即可，前提是 `dist\` 已有 Qt 运行库、`lw_ppocr_c.dll` 与 `models\ppocrv6-*`。

### 运行目录（`dist/`）示例

```
dist/
├─ SnapTrans.exe
├─ selftest.exe
├─ config.ini
├─ lw_ppocr_c.dll
├─ Qt6*.dll、platforms/、styles/、imageformats/、tls/ ...  # Qt 运行库
├─ models/
│  ├─ ppocrv6-tiny/                  # PP-OCRv6 Tiny（约 7 MB）
│  ├─ ppocrv6-small/                 # PP-OCRv6 Small（约 32 MB）
│  ├─ ppocrv6-medium/                # PP-OCRv6 Medium（约 140 MB）
│  └─ Hy-MT3-1.8B-Q4_K_M.gguf        # 本地翻译模型（约 1.3 GB，未纳入仓库）
└─ llama/
   └─ llama-server.exe (+ DLL)       # llama.cpp Windows CPU 预编译运行时，未纳入仓库
```

### 本地翻译模型与运行时（未纳入仓库）

本地翻译需要 `llama/llama-server.exe`（llama.cpp Windows CPU 预编译运行时，b13599 或更新）以及 `models/Hy-MT3-1.8B-Q4_K_M.gguf`（可选 `Hy-MT3-7B-Q4_K_M.gguf`）：

- 模型可在 ModelScope / Hugging Face 搜索 `Hy-MT3` 获取对应 GGUF；在「设置 → 翻译 → 本地模型」选择 `models/Hy-MT3-xxx.gguf` 可切换。
- 翻译引擎选为在线接口时无需本地模型与 `llama-server`。
- 本地服务在首次翻译时自动启动并常驻，程序退出时自动关闭；下次启动会清理同目录残留的 `llama-server.exe`。
- 本地请求只访问 `127.0.0.1` 并绕过系统代理。

---

## 七、自测与回归

`selftest.exe` 用于验证 OCR 与翻译链路（在 `dist\` 目录或带 Qt DLL 的环境中运行）：

```bat
cd dist
selftest.exe                        :: OCR 一张渲染文字图片并翻译成中文
selftest.exe auto                   :: 测试自动语言检测（英 → 中）
selftest.exe mixed                  :: 回归：中英混排“翻译 Ctrl+Enter”检测为中文并译为英文
selftest.exe file a.png             :: 识别指定图片（默认 Small）
selftest.exe file a.png tiny        :: 指定模型等级识别（tiny / small / medium）
```

参考结果（`crop_code_sel.png` 样例，本机验证）：

| 用例 | 结果 |
| --- | --- |
| `selftest.exe file … tiny` | `ok=1 lang=en ms≈89` |
| `selftest.exe file … small` | `ok=1 lang=en ms≈763` |
| `selftest.exe file … medium` | `ok=1 lang=en ms≈3823` |
| `selftest.exe mixed` | `DETECT: zh`，`TRANSLATE src=zh: Translate Ctrl+Enter` |

---

## 八、第三方组件与声明

- [Qt 6](https://www.qt.io/)（LGPLv3 / 商业许可）
- [lw.PPOCR.C](https://github.com/lxw112190/lw.PPOCR.C)（许可证见 `third_party/lwppocr/LICENSE`）与 PP-OCRv6 模型
- [llama.cpp](https://github.com/ggml-org/llama.cpp)（MIT）
- 腾讯混元 Hy-MT3 翻译模型（遵循其模型许可）

本仓库不包含上述第三方运行时 / 模型之外的其他二进制分发；请遵循各自许可证使用。本地翻译模型、llama-server 运行时应由使用者按各自许可证自行获取与放置。
