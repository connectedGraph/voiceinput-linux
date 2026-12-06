<div align="center">

# voiceinput-linux

**MiMo 语音输入法 · 原生 C++20 / GTK3 高性能版 for Linux · 支持自配置 ASR API**

按住快捷键说话，松手把整段文字注入到当前焦点窗口。

<img src="docs/screenshots/panel-dark.png" width="760" alt="主界面">

</div>

<br>

<div align="center">
<img src="docs/screenshots/overlay-rec.png" width="760" alt="悬浮窗">
</div>

## 它是什么

一个纯原生（**无 Electron / 无 Chromium / 无 Node.js**）常驻托盘的桌面语音输入工具。按住 `Ctrl + Win` 说话，界面底部通过 Wayland `layer-shell` 浮出一条窄窗实时出字，松手后整段文字直接打进你正在编辑的地方——编辑器、终端、浏览器输入框都行。

识别走小米 **MiMo-V2.5-ASR**，API Key 自己填，也可以换成任何 OpenAI 兼容的 ASR 端点。

原生支持 Wayland（COSMIC / GNOME / KDE），X11 同样可用。

## 性能架构亮点（相比旧 Electron 版提升 20–100×）

- **常驻内存 ~8–10 MB PSS（~29 MB RSS）**：旧 Electron 版空闲常驻 9 个进程、258 MB PSS（696 MB RSS，长跑峰值 1.2 GB）；升级为原生 C++20 + 按需短生命期 `--panel` 子进程架构，关闭设置面板即释放全部窗口/字体/Pixbuf 内存，后台守护始终保持 ~8–10 MB PSS
- **零空闲轮询 CPU（0.00%）**：
  - 全局热键通过 `g_unix_fd_add`（epoll）直接阻塞监听 `/dev/input/event*`，热插拔走 `libudev` netlink 事件（彻底取消 20ms 定时器轮询）
  - 剪贴板历史在 Wayland 上走 `ext_data_control_manager_v1` 事件通知（X11 走 `GtkClipboard::owner-change`），彻底消除 1.5 秒一次的 PNG 编码与轮询
- **零复制悬浮窗**：`gtk-layer-shell` + Cairo + Pango 进程内直接绘制，无需 Chromium 离屏合成与跨进程位图拷贝
- **进程内 D-Bus 注入**：直接通过 `GDBus` 调用 Fcitx5 插件 `org.voiceinput.MimoASR1`，无需每次录音 fork `bridge-client` 子进程
- **磁盘占用 < 1 MB**：单 ELF 可执行文件约 860 KB，无需 259 MB 的 `node_modules` / Chromium 运行时

## 特性

- **两种触发**：长按说话松手输入，或按一下开始、再按一下结束
- **任意快捷键**，包括 `Ctrl + Win` 这种纯修饰键组合
- **流式出字**：识别结果逐字浮现在悬浮窗，松手后整段一次注入，不做打字机模拟
- **回听原始录音**：每次录音留一份 wav，配合峰值电平判断到底是没录到还是识别不准
- **失败自动复制**：输入桥接报错、无输入焦点或焦点变化时，自动复制完整识别结果，提示手动粘贴；不发送合成键
- **剪贴板**：直接集成在主页右栏，不限条数（文本按 20 MB 滚动淘汰，图片独立按 3 天滚动清理）；支持导入图片、复制图像或文件路径，缩略图按需磁盘缓存
- **实时电平**：悬浮窗波形由真实音频驱动
- **纯平质感简约 UI**：纯黑 / 纯白无渐变无灰色块界面，标题栏单键日夜切换（设置中可开启跟随系统），全图标微交互
- **中英双语**界面
- **录音边界精确**：常驻采集 + 固定 160 KB 环形缓冲，按下那一刻就是起点，松手那一刻就是终点
- **配置可复用**：`~/.config/mimo-asr/config.json`，也认 `MIMO_API_KEY` 环境变量，同二进制内置 CLI

## 安装

```bash
git clone https://github.com/connectedGraph/voiceinput-linux.git
cd voiceinput-linux

./install.sh                       # 检查/安装原生依赖、编译并安装启动器
sudo ./install.sh --grant-input    # 全局热键所需的键盘读取权限
```

`--grant-input` 会装一条 udev 规则，给当前用户 `/dev/input/event*` 的**读**权限，立即生效，不需要重新登录。撤销：`sudo ./install.sh --revoke-input`。

> 这条权限意味着该用户能读到所有键盘输入事件（包括密码）。所有 Linux 全局热键工具都是这个做法——Wayland 没有别的合法途径，COSMIC 的 portal 也没实现 GlobalShortcuts。不想给的话，托盘菜单和面板里的按钮仍然能触发录音，只是全局快捷键失效。

启动后到 **设置 → 接口** 填上 MiMo 的 API Key，点击连接测试脉冲图标确认通畅。

## 使用

| 操作 | 效果 |
|---|---|
| 按住 `Ctrl + Win` | 开始录音，悬浮窗出现 |
| 松开 | 立即停止，上传识别，结果整段注入 |
| 点按切换模式 | 按一下开始，再按一下结束 |
| 面板右上角叉叉 | 退出面板进程，后台守护继续常驻（托盘、热键、悬浮窗都在） |
| 再次打开应用 / 左键托盘图标 | 瞬间拉起面板 |
| 托盘右键 | 打开面板 / 隐藏到后台 / 开始录音 / 尝试页 / 剪贴板 / 复制最近结果 / 退出 |
| 侧栏左下角 / 设置 → 运行环境 电源图标（二次确认） | 彻底退出后台守护进程 |

## 命令行

```bash
mimo-asr                             # 启动桌面应用并显示主面板
mimo-asr --hidden                    # 后台常驻（托盘 + 全局热键 + 悬浮窗）
mimo-asr --config                    # 看配置（key 打码）
mimo-asr --ping                      # 测连接
mimo-asr --transcribe a.wav          # 识别任意 wav
mimo-asr --transcribe a.wav --json   # 结构化输出
```

## 测试

```bash
bash tests/run_all.sh
```

## 结构

```
native/app/
  main.cpp         CLI 入口、后台守护状态机、D-Bus 服务与 --panel 按需前端
  config.cpp       配置读写、环境变量与历史记录（原子落盘、0600 权限）
  evdev.cpp        全局热键（epoll 监听 /dev/input + libudev 热插拔）
  recorder.cpp     常驻采集 + 固定 160 KB 环形缓冲
  asr.cpp          libcurl HTTP/2 连接复用 + MiMo 流式 SSE 识别
  inject.cpp       进程内 GDBus 调用 Fcitx5 文本提交桥接
  clipboard.cpp    事件驱动剪贴板历史（Wayland ext-data-control / X11）
  tray.cpp         原生 StatusNotifierItem + DBusMenu 托盘
  overlay.cpp      进程内 gtk-layer-shell + Cairo/Pango 悬浮窗
  ui_panel.cpp     GTK3 CSS + Cairo 主面板（主页概览与剪贴板 / 尝试 / 设置）
  diagnostics.cpp  events.jsonl 异步非阻塞诊断日志
native/fcitx-bridge.cpp  Fcitx5 插件（ReplaceExisting + AllowReplacement）
scripts/build-native.sh  原生编译脚本
tests/                   单元测试、Xvfb 隔离测试与内存/CPU 基准
```

## 更新日志

### 2026-12-06（稳定性与编码修复）
- **修复 Wayland 回退复制触发闪退（SIGSEGV）**：修复 [native/app/clipboard.cpp](native/app/clipboard.cpp) 中 `ext_data_control_device_v1::primary_selection` 释放 `offer` 后未清理 `pending_offer_` 的问题，避免无输入焦点或外部复制触发下一个 `data_offer` 时发生 `wl_proxy_marshal_flags` 悬空解引用崩溃；同时改用 `application/x-mimo-self` 识别自身选区，并将大载荷 `src_send` 改为异步非阻塞写入。
- **修复多字节 UTF-8 截断告警**：统一在 [ui_panel.cpp](native/app/ui_panel.cpp)、[overlay.cpp](native/app/overlay.cpp) 与 [main.cpp](native/app/main.cpp) 改用 `g_utf8_make_valid` 与按字符边界截断，消除长中文剪贴板条目的 `Invalid UTF-8 string passed to pango_layout_set_text()` 警告。
- **补充 Wayland 回归测试**：在 [tests/test_core.cpp](tests/test_core.cpp) 与 [tests/run_all.sh](tests/run_all.sh) 增加真实 `wayland-1` 环境下 `primary_selection` 切换与 `copy_text()` 回读测试。

### 2026-12-06（原生 C++20 / GTK3 重构）
- 彻底移除 Electron / Chromium / Node.js，重写为纯原生 C++20 + GTK3 + `gtk-layer-shell` + Cairo/Pango + `libcurl` + `libudev` + `GDBus`。
- 采用 `daemon + --panel` 按需双进程拆分，空闲后台内存由 258 MB PSS（峰值 1.2 GB）降至 **8.5–9.8 MB PSS**，关闭面板即 100% 释放 GUI 缓存，空闲 CPU **0.00%**。
- 全局热键改 `epoll` + `libudev` netlink 事件驱动，剪贴板历史改 Wayland `ext-data-control-v1` / X11 `owner-change` 并并入主页（文本 20 MB / 图片 3 天滚动淘汰），悬浮窗与 Fcitx5 桥接均改为进程内直连。

### 2026-11（初版迭代）
- 新增 Fcitx5 插件桥接输入（`fcitx-bridge`）、`layer-shell` 流式悬浮窗与光标、剪贴板历史、叉叉退到后台与开机自启支持。

## License

MIT
