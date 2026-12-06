# 实现说明（原生 C++20 / GTK3 架构）

这份文档说明升级为纯原生架构后的关键设计与性能工程决策。

## 整体结构

```
热键 (epoll evdev + udev) ──┐
                            ├──> 守护状态机 (main.cpp) ──> 环形录音 (recorder.cpp) ──> 流式 ASR (libcurl) ──> GDBus 注入 (fcitx-bridge)
原生 SNI 托盘 (tray.cpp) ───┘          │                                                    │
                                       ├──> 进程内 Cairo 悬浮窗 (overlay.cpp, gtk-layer-shell)
                                       └──> D-Bus 按需拉起短生命期面板进程 (mimo-asr --panel)
```

### 为什么把主面板拆成短生命期 `--panel` 进程

GTK3 一旦构建 `872×604` 主面板，会触发 Fontconfig、HarfBuzz、Pango、GTK 主题 CSS 与 Pixbuf 缓存常驻，即使销毁窗口、`malloc_trim(0)` 之后进程仍可能保留 ~25–30 MB 的库内缓存。

因此：
- **后台守护进程 (`mimo-asr --hidden`)** 永远不实例化 `MainPanel`，只保留热键监听、托盘 SNI、环形录音、剪贴板事件监听与极简 Cairo 悬浮窗，PSS 常驻仅 **~8.3–9.9 MB**（RSS ~29–35 MB）。
- **主面板 (`mimo-asr --panel`)** 通过会话 D-Bus (`org.voiceinput.MimoASR.App /org/voiceinput/MimoASR/Daemon`) 与守护同步快照和实时状态；点右上角叉叉即退出 `--panel` 进程，**100% 归还面板占用内存**。

## 性能关键路径（对比原 Electron 版）

| 维度 | 旧 Electron 版 | 原生 C++20 / GTK3 版 | 提升倍数 |
|---|---|---|---|
| 空闲后台内存 (PSS) | 257.9 MB（峰值 1.2 GB） | **8.3–9.9 MB** | **26× – 120×** |
| 空闲后台内存 (RSS) | 696.0 MB（9 进程） | **29.4–35.2 MB**（1–2 进程） | **20× – 24×** |
| 空闲 CPU | 持续轮询（长跑累计 43 分钟） | **0.00%**（纯事件驱动） | **∞（归零）** |
| 磁盘占用 | 259 MB（`node_modules`） | **719 KB** 单二进制 | **~360×** |
| CLI / 面板冷激活 | ~2.5 s | **~10–16 ms** | **150×+** |

## 各模块关键细节

1. **热键 (`evdev.cpp`)**：不再使用 `20ms` 定时轮询和 `1s` 设备重扫，改为 `g_unix_fd_add` 挂入 GLib `epoll` 事件循环 + `libudev` netlink 监听 `input` 子系统热插拔，空闲 **0 次唤醒/秒**，触发延迟 **< 1 ms**。
2. **剪贴板 (`clipboard.cpp`)**：Wayland 下直接绑定 `ext_data_control_manager_v1` 监听 `selection` 事件（X11 下走 `GtkClipboard::owner-change`），彻底取消 1.5s 定时器轮询与重复 PNG 重编码。非 PNG 图片才按需转码；缩略图按需生成于 `$XDG_CACHE_HOME/mimo-asr/thumbs/`，主面板未打开时不占用内存。
3. **录音 (`recorder.cpp`)**：固定预分配 160,000 字节（5s × 32KB/s）环形数组，空闲采集期间零堆内存分配；按下时从环形尾部精确回补 350ms（11,200 字节），松手直接在内存构建 WAV 送入 `libcurl`。
4. **ASR (`asr.cpp`)**：使用持久化 `CURLSH*` 共享 TLS 会话与 DNS 缓存，工作线程流式解析 SSE 增量，并以 50ms（20Hz）合并节流推送到界面与悬浮窗。
5. **输入法桥接 (`fcitx-bridge.cpp` + `inject.cpp`)**：修复 `fcitx5 -r -d` 重启时旧实例尚未释放 D-Bus 名称导致 `RequestNameFlag::None` 抛异常的问题，改为 `ReplaceExisting | AllowReplacement`；主程序通过 `GDBusConnection` 进程内直接异步调用 `Capture`/`Commit`，不再每次录音派生 `bridge-client` 子进程。
6. **悬浮窗 (`overlay.cpp`)**：在主进程内使用 `gtk-layer-shell` + Cairo + Pango 直接绘制 560×96 透明层，仅在 `Recording`/`Transcribing` 可见期间以 30fps 刷新动画，隐藏后立即停止定时器与重绘。
