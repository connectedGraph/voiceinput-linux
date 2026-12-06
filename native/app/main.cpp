#include "asr.hpp"
#include "clipboard.hpp"
#include "config.hpp"
#include "diagnostics.hpp"
#include "evdev.hpp"
#include "inject.hpp"
#include "overlay.hpp"
#include "panel_ipc.hpp"
#include "recorder.hpp"
#include "state.hpp"
#include "tray.hpp"
#include "ui_panel.hpp"

#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <gio/gio.h>
#include <gtk/gtk.h>
#include <iostream>
#include <memory>
#include <nlohmann/json.hpp>
#include <sys/stat.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace {

int64_t steady_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string executable_path() {
    char buf[4096];
    ssize_t n = ::readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n > 0) {
        buf[n] = '\0';
        std::error_code ec;
        auto can = fs::weakly_canonical(buf, ec);
        return ec ? std::string(buf) : can.string();
    }
    return "mimo-asr";
}

std::string resolve_project_dir(const std::string& exe) {
    if (const char* env = std::getenv("MIMO_PROJECT_DIR"); env && *env) return env;
    fs::path p(exe);
    for (int up = 1; up <= 3; ++up) {
        p = p.parent_path();
        if (p.empty()) break;
        if (fs::exists(p / "assets") && fs::exists(p / "native")) return p.string();
    }
#ifdef MIMO_DEFAULT_PROJECT_DIR
    if (fs::exists(fs::path(MIMO_DEFAULT_PROJECT_DIR) / "assets")) {
        return MIMO_DEFAULT_PROJECT_DIR;
    }
#endif
    return fs::current_path().string();
}

std::string resolve_assets_dir(const std::string& project_dir) {
    if (const char* env = std::getenv("MIMO_ASSETS_DIR"); env && *env) return env;
    fs::path a = fs::path(project_dir) / "assets";
    if (fs::exists(a)) return a.string();
    return "/usr/share/mimo-asr/assets";
}

std::string strip_trailing_punct_utf8(std::string s) {
    auto ends_with = [&](const char* suf) -> size_t {
        size_t slen = std::strlen(suf);
        if (s.size() >= slen && s.compare(s.size() - slen, slen, suf) == 0) return slen;
        return 0;
    };
    while (!s.empty()) {
        unsigned char c = static_cast<unsigned char>(s.back());
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '.' || c == ',') {
            s.pop_back();
            continue;
        }
        if (size_t n = ends_with("。")) { s.erase(s.size() - n); continue; }
        if (size_t n = ends_with("、")) { s.erase(s.size() - n); continue; }
        if (size_t n = ends_with("，")) { s.erase(s.size() - n); continue; }
        break;
    }
    return s;
}

void print_usage() {
    std::cout <<
R"(mimo-asr — MiMo-V2.5-ASR 桌面与命令行语音助手

用法:
  mimo-asr                             启动桌面应用并显示主面板
  mimo-asr --hidden                    后台常驻（托盘 + 全局热键 + 悬浮窗）
  mimo-asr --transcribe <file.wav> [--lang zh|en|auto] [--json]
  mimo-asr --ping                      测试连接
  mimo-asr --config                    打印当前配置（API Key 打码）
)";
}

int run_cli(int argc, char** argv, mimo::ConfigStore& cfg_store) {
    auto has_flag = [&](const char* flag) {
        for (int i = 1; i < argc; ++i) {
            if (std::strcmp(argv[i], flag) == 0) return true;
        }
        return false;
    };
    auto val_flag = [&](const char* flag) -> std::string {
        for (int i = 1; i + 1 < argc; ++i) {
            if (std::strcmp(argv[i], flag) == 0) return argv[i + 1];
        }
        return {};
    };

    if (has_flag("--help") || has_flag("-h")) {
        print_usage();
        return 0;
    }

    const auto& cfg = cfg_store.load();

    if (has_flag("--config")) {
        auto j = mimo::ConfigStore::to_json(cfg);
        if (!cfg.api_key.empty()) {
            j["apiKey"] = cfg.api_key.substr(0, std::min<size_t>(6, cfg.api_key.size())) + "…";
        }
        j["history"] = "(" + std::to_string(cfg.history.size()) + " 条)";
        std::cout << j.dump(2) << "\n";
        return 0;
    }

    if (!has_flag("--ping") && !has_flag("--transcribe")) {
        return -1;
    }

    if (cfg.api_key.empty()) {
        std::cerr << "未配置 API Key。先在面板里填，或写 ~/.config/mimo-asr/config.json / .env\n";
        return 1;
    }

    if (has_flag("--ping")) {
        auto r = mimo::ping_sync({cfg.api_key, cfg.base_url, cfg.model, "auto"});
        if (!r.ok) {
            std::cerr << "错误: " << r.error << "\n";
            return 1;
        }
        nlohmann::json out = {{"ok", true}, {"latencyMs", r.latency_ms}, {"empty", r.empty}};
        std::cout << out.dump() << "\n";
        return 0;
    }

    std::string file = val_flag("--transcribe");
    if (file.empty()) {
        std::cerr << "错误: --transcribe 需要指定音频文件路径\n";
        return 1;
    }
    std::string lang = val_flag("--lang");
    if (lang.empty()) lang = cfg.asr_language;
    bool json_out = has_flag("--json");

    std::error_code ec;
    std::string abs_file = fs::weakly_canonical(file, ec).string();
    if (abs_file.empty()) abs_file = file;

    auto r = mimo::transcribe_file_sync(
        {cfg.api_key, cfg.base_url, cfg.model, lang},
        abs_file,
        [&](const std::string&, const std::string& full) {
            if (!json_out) {
                std::string tail = full;
                if (tail.size() > 70) {
                    const char* p = tail.c_str() + (tail.size() - 70);
                    while (*p && (static_cast<unsigned char>(*p) & 0xC0) == 0x80) ++p;
                    tail = std::string(p);
                }
                std::cerr << "\r" << tail << std::flush;
            }
        });
    if (!json_out) std::cerr << "\n";
    if (!r.ok) {
        std::cerr << "错误: " << r.error << "\n";
        return 1;
    }
    if (json_out) {
        nlohmann::json out = {{"text", r.text}, {"frames", r.frames}, {"latencyMs", r.latency_ms}};
        std::cout << out.dump(2) << "\n";
    } else {
        std::cout << r.text << "\n";
    }
    return 0;
}

/* ---------------- 短生命期面板客户端 (--panel) ---------------- */
// Runs MainPanel in an on-demand process so closing the window exits cleanly and
// returns 100% of GTK3/Fontconfig/Pango/Pixbuf memory to the kernel.
int run_panel_client(int argc, char** argv, const std::string& page, const std::string& project_dir) {
    gtk_init(&argc, &argv);

    GError* err = nullptr;
    GDBusConnection* bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, &err);
    if (!bus) {
        if (err) {
            std::cerr << "[panel] D-Bus error: " << err->message << "\n";
            g_error_free(err);
        }
        return 1;
    }

    struct PanelState {
        GDBusConnection* bus = nullptr;
        mimo::ConfigStore cfg_store;
        mimo::ClipboardStore thumb_loader;
        mimo::AppConfig cfg;
        mimo::AppState state;
        mimo::HotkeyStatus hk;
        mimo::EnvCheckStatus env;
        std::vector<mimo::ClipboardItem> clips;
        std::string clip_dir;
        std::unique_ptr<mimo::MainPanel> panel;
    } ps{bus, mimo::ConfigStore(project_dir), mimo::ClipboardStore(), {}, {}, {}, {}, {}, "", nullptr};

    auto load_snapshot = [&]() {
        GError* e = nullptr;
        GVariant* r = g_dbus_connection_call_sync(
            ps.bus, mimo::DAEMON_BUS_NAME, mimo::DAEMON_OBJ_PATH, mimo::DAEMON_IFACE,
            "GetSnapshot", nullptr, G_VARIANT_TYPE("(s)"),
            G_DBUS_CALL_FLAGS_NO_AUTO_START, 3000, nullptr, &e);
        if (!r) {
            if (e) {
                std::cerr << "[panel] GetSnapshot failed: " << e->message << "\n";
                g_error_free(e);
            }
            return false;
        }
        const char* s = nullptr;
        g_variant_get(r, "(&s)", &s);
        try {
            auto j = nlohmann::json::parse(s ? s : "{}");
            ps.cfg = mimo::ConfigStore::from_json(j.value("config", nlohmann::json::object()));
            ps.state = mimo::state_from_json(j.value("state", nlohmann::json::object()));
            ps.hk = mimo::hotkey_from_json(j.value("hotkeyStatus", nlohmann::json::object()));
            ps.env = mimo::env_from_json(j.value("envStatus", nlohmann::json::object()));
            ps.clips = mimo::clip_items_from_json(j.value("clipboardItems", nlohmann::json::array()));
            ps.clip_dir = j.value("clipboardDir", std::string(""));
        } catch (...) {}
        g_variant_unref(r);
        return true;
    };

    if (!load_snapshot()) {
        g_object_unref(bus);
        return 1;
    }

    auto call_void = [&](const char* method, GVariant* params = nullptr) {
        GError* e = nullptr;
        GVariant* r = g_dbus_connection_call_sync(
            ps.bus, mimo::DAEMON_BUS_NAME, mimo::DAEMON_OBJ_PATH, mimo::DAEMON_IFACE,
            method, params, nullptr, G_DBUS_CALL_FLAGS_NO_AUTO_START, 3000, nullptr, &e);
        if (e) g_error_free(e);
        if (r) g_variant_unref(r);
    };

    mimo::MainPanel::Callbacks cb;
    cb.get_config = [&]() { return ps.cfg; };
    cb.get_state = [&]() { return ps.state; };
    cb.get_hotkey_status = [&]() { return ps.hk; };
    cb.get_env_status = [&]() { return ps.env; };
    cb.save_config = [&](const std::string& patch_json) {
        GError* e = nullptr;
        GVariant* r = g_dbus_connection_call_sync(
            ps.bus, mimo::DAEMON_BUS_NAME, mimo::DAEMON_OBJ_PATH, mimo::DAEMON_IFACE,
            "SaveConfig", g_variant_new("(s)", patch_json.c_str()), G_VARIANT_TYPE("(s)"),
            G_DBUS_CALL_FLAGS_NO_AUTO_START, 3000, nullptr, &e);
        if (r) {
            const char* s = nullptr;
            g_variant_get(r, "(&s)", &s);
            try { ps.cfg = mimo::ConfigStore::from_json(nlohmann::json::parse(s ? s : "{}")); } catch (...) {}
            g_variant_unref(r);
        } else if (e) {
            g_error_free(e);
        }
    };
    cb.reset_history = [&]() {
        call_void("ResetHistory");
        ps.cfg.history.clear();
    };
    cb.test_connection = [&](std::function<void(mimo::PingResult)> done) {
        auto* fn = new std::function<void(mimo::PingResult)>(std::move(done));
        g_dbus_connection_call(
            ps.bus, mimo::DAEMON_BUS_NAME, mimo::DAEMON_OBJ_PATH, mimo::DAEMON_IFACE,
            "TestConnection", nullptr, G_VARIANT_TYPE("(s)"),
            G_DBUS_CALL_FLAGS_NO_AUTO_START, 95000, nullptr,
            +[](GObject* src, GAsyncResult* res, gpointer ud) {
                auto* f = static_cast<std::function<void(mimo::PingResult)>*>(ud);
                GError* e = nullptr;
                GVariant* r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &e);
                mimo::PingResult pr;
                if (!r) {
                    pr.ok = false;
                    pr.error = e ? e->message : "D-Bus error";
                    if (e) g_error_free(e);
                } else {
                    const char* s = nullptr;
                    g_variant_get(r, "(&s)", &s);
                    try {
                        auto j = nlohmann::json::parse(s ? s : "{}");
                        pr.ok = j.value("ok", false);
                        pr.latency_ms = j.value("latencyMs", 0);
                        pr.empty = j.value("empty", true);
                        pr.error = j.value("error", std::string(""));
                    } catch (...) {}
                    g_variant_unref(r);
                }
                if (*f) (*f)(std::move(pr));
                delete f;
            },
            fn);
    };
    cb.lab_start = [&]() -> bool {
        GError* e = nullptr;
        GVariant* r = g_dbus_connection_call_sync(
            ps.bus, mimo::DAEMON_BUS_NAME, mimo::DAEMON_OBJ_PATH, mimo::DAEMON_IFACE,
            "LabStart", nullptr, G_VARIANT_TYPE("(b)"),
            G_DBUS_CALL_FLAGS_NO_AUTO_START, 3000, nullptr, &e);
        if (!r) { if (e) g_error_free(e); return false; }
        gboolean ok = FALSE;
        g_variant_get(r, "(b)", &ok);
        g_variant_unref(r);
        return ok != FALSE;
    };
    cb.lab_stop = [&]() { call_void("LabStop"); };
    cb.copy_text = [&](const std::string& t) { call_void("CopyText", g_variant_new("(s)", t.c_str())); };
    cb.clipboard_list = [&]() {
        load_snapshot();
        return ps.clips;
    };
    cb.clipboard_copy = [&](const std::string& id, const std::string& mode, std::string& out_err) -> bool {
        GError* e = nullptr;
        GVariant* r = g_dbus_connection_call_sync(
            ps.bus, mimo::DAEMON_BUS_NAME, mimo::DAEMON_OBJ_PATH, mimo::DAEMON_IFACE,
            "ClipboardCopy", g_variant_new("(ss)", id.c_str(), mode.c_str()), G_VARIANT_TYPE("(bs)"),
            G_DBUS_CALL_FLAGS_NO_AUTO_START, 3000, nullptr, &e);
        if (!r) { out_err = e ? e->message : "error"; if (e) g_error_free(e); return false; }
        gboolean ok = FALSE;
        const char* es = nullptr;
        g_variant_get(r, "(b&s)", &ok, &es);
        if (es) out_err = es;
        g_variant_unref(r);
        return ok != FALSE;
    };
    cb.clipboard_import = [&](const std::string& path, std::string& out_err) -> bool {
        GError* e = nullptr;
        GVariant* r = g_dbus_connection_call_sync(
            ps.bus, mimo::DAEMON_BUS_NAME, mimo::DAEMON_OBJ_PATH, mimo::DAEMON_IFACE,
            "ClipboardImport", g_variant_new("(s)", path.c_str()), G_VARIANT_TYPE("(bs)"),
            G_DBUS_CALL_FLAGS_NO_AUTO_START, 5000, nullptr, &e);
        if (!r) { out_err = e ? e->message : "error"; if (e) g_error_free(e); return false; }
        gboolean ok = FALSE;
        const char* es = nullptr;
        g_variant_get(r, "(b&s)", &ok, &es);
        if (es) out_err = es;
        g_variant_unref(r);
        return ok != FALSE;
    };
    cb.clipboard_clear = [&]() {
        call_void("ClipboardClear");
        ps.clips.clear();
    };
    cb.clipboard_dir = [&]() { return ps.clip_dir; };
    cb.load_thumb = [&](const mimo::ClipboardItem& item) { return ps.thumb_loader.load_thumbnail(item); };
    cb.open_config_dir = [&]() { call_void("OpenConfigDir"); };
    cb.hide_panel = [&]() {
        if (ps.panel) ps.panel->hide_and_destroy();
        gtk_main_quit();
    };
    cb.quit_app = [&]() {
        call_void("Quit");
        if (ps.panel) ps.panel->hide_and_destroy();
        gtk_main_quit();
    };

    ps.panel = std::make_unique<mimo::MainPanel>(std::move(cb));

    guint sub_id = g_dbus_connection_signal_subscribe(
        ps.bus, mimo::DAEMON_BUS_NAME, mimo::DAEMON_IFACE, nullptr, mimo::DAEMON_OBJ_PATH, nullptr,
        G_DBUS_SIGNAL_FLAGS_NONE,
        +[](GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar* sig_name,
             GVariant* params, gpointer ud) {
            auto* st = static_cast<PanelState*>(ud);
            std::string sig(sig_name ? sig_name : "");
            if (sig == "StateChanged") {
                const char* s = nullptr;
                g_variant_get(params, "(&s)", &s);
                try { st->state = mimo::state_from_json(nlohmann::json::parse(s ? s : "{}")); } catch (...) {}
                if (st->panel) st->panel->update_state(st->state);
            } else if (sig == "HistoryChanged") {
                GError* e = nullptr;
                GVariant* r = g_dbus_connection_call_sync(
                    st->bus, mimo::DAEMON_BUS_NAME, mimo::DAEMON_OBJ_PATH, mimo::DAEMON_IFACE,
                    "GetSnapshot", nullptr, G_VARIANT_TYPE("(s)"),
                    G_DBUS_CALL_FLAGS_NO_AUTO_START, 2000, nullptr, &e);
                if (r) {
                    const char* s = nullptr;
                    g_variant_get(r, "(&s)", &s);
                    try {
                        auto j = nlohmann::json::parse(s ? s : "{}");
                        st->cfg = mimo::ConfigStore::from_json(j.value("config", nlohmann::json::object()));
                    } catch (...) {}
                    g_variant_unref(r);
                } else if (e) {
                    g_error_free(e);
                }
                if (st->panel) st->panel->update_history();
            } else if (sig == "HotkeyStatusChanged") {
                const char* s = nullptr;
                g_variant_get(params, "(&s)", &s);
                try { st->hk = mimo::hotkey_from_json(nlohmann::json::parse(s ? s : "{}")); } catch (...) {}
                if (st->panel) st->panel->update_hotkey_status(st->hk);
            } else if (sig == "ClipboardChanged") {
                if (st->panel) st->panel->refresh_clipboard_if_visible();
            } else if (sig == "PanelCommand") {
                const char* cmd = nullptr;
                const char* arg = nullptr;
                g_variant_get(params, "(&s&s)", &cmd, &arg);
                std::string c(cmd ? cmd : "");
                if (c == "quit" || c == "hide") {
                    if (st->panel) st->panel->hide_and_destroy();
                    gtk_main_quit();
                } else if (c == "show") {
                    if (st->panel) st->panel->show(arg ? arg : "home");
                }
            }
        },
        &ps, nullptr);

    guint watch_id = g_bus_watch_name_on_connection(
        ps.bus, mimo::DAEMON_BUS_NAME, G_BUS_NAME_WATCHER_FLAGS_NONE, nullptr,
        +[](GDBusConnection*, const gchar*, gpointer ud) {
            auto* st = static_cast<PanelState*>(ud);
            if (st->panel) st->panel->hide_and_destroy();
            gtk_main_quit();
        },
        &ps, nullptr);

    ps.panel->show(page.empty() ? "home" : page);
    gtk_main();

    g_bus_unwatch_name(watch_id);
    g_dbus_connection_signal_unsubscribe(ps.bus, sub_id);
    ps.panel.reset();
    g_object_unref(bus);
    return 0;
}

/* ---------------- 常驻后台守护进程 ---------------- */
struct TargetFuture {
    bool done = false;
    mimo::CaptureResult result;
    std::function<void(const mimo::CaptureResult&)> on_ready;
};

class AppController {
public:
    AppController(std::string exe_path, std::string project_dir, std::string assets_dir)
        : exe_path_(std::move(exe_path)),
          project_dir_(std::move(project_dir)),
          assets_dir_(std::move(assets_dir)),
          config_(project_dir_),
          clipboard_(config_.config_dir()),
          tray_(assets_dir_) {}

    ~AppController() {
        shutdown();
    }

    void init(GtkApplication* app) {
        app_ = app;
        g_application_hold(G_APPLICATION(app_));

        const auto& cfg = config_.load();
        state_.theme = cfg.theme;
        state_.ui_lang = cfg.ui_lang;

        diag_.trace("startup", {
            {"pid", ::getpid()},
            {"version", "2.0.0-native"},
            {"display", std::getenv("DISPLAY") ? std::getenv("DISPLAY") : ""},
            {"wayland", std::getenv("WAYLAND_DISPLAY") ? std::getenv("WAYLAND_DISPLAY") : ""}
        });

        clipboard_.on_changed = [this]() {
            emit_signal("ClipboardChanged", nullptr);
        };
        clipboard_.start();

        overlay_.init();

        tray_.on_open_panel = [this]() { show_panel("home"); };
        tray_.on_hide_panel = [this]() { hide_panel(); };
        tray_.on_toggle_record = [this]() { toggle_manual(); };
        tray_.on_open_lab = [this]() { show_panel("lab"); };
        tray_.on_open_clipboard = [this]() { show_panel("clipboard"); };
        tray_.on_copy_latest = [this]() {
            const auto& c = config_.load();
            std::string txt = !state_.text.empty() ? state_.text : (!c.history.empty() ? c.history[0].text : "");
            if (!txt.empty()) clipboard_.copy_text(txt);
        };
        tray_.on_quit = [this]() { quit(); };
        tray_.start();
        tray_.set_state(false, cfg.ui_lang);

        recorder_.on_level = [this](double rms, double /*peak*/) {
            state_.level = std::min(1.0, rms * 6.0);
            push_state_only();
        };
        recorder_.idle_shutdown_ms = cfg.keep_mic_warm ? 0 : 120000;
        if (cfg.keep_mic_warm) recorder_.warm_up(cfg.audio_source);

        sync_autostart(cfg.autostart);
        restart_hotkey();
        register_daemon_dbus();
    }

    void show_panel(const std::string& page = "home") {
        std::string pg = page.empty() ? "home" : page;
        if (panel_pid_ > 0) {
            emit_signal("PanelCommand", g_variant_new("(ss)", "show", pg.c_str()));
            return;
        }
        const char* argv[] = {exe_path_.c_str(), "--panel", pg.c_str(), nullptr};
        GPid child = 0;
        GError* err = nullptr;
        if (g_spawn_async(nullptr, const_cast<gchar**>(argv), nullptr,
                          static_cast<GSpawnFlags>(G_SPAWN_DO_NOT_REAP_CHILD),
                          nullptr, nullptr, &child, &err)) {
            panel_pid_ = child;
            panel_watch_id_ = g_child_watch_add(child, +[](GPid pid, gint, gpointer ud) {
                auto* self = static_cast<AppController*>(ud);
                if (self->panel_pid_ == pid) {
                    self->panel_pid_ = 0;
                    self->panel_watch_id_ = 0;
                }
                g_spawn_close_pid(pid);
            }, this);
        } else if (err) {
            g_warning("[panel] spawn failed: %s", err->message);
            g_error_free(err);
        }
    }

    void hide_panel() {
        if (panel_pid_ > 0) {
            emit_signal("PanelCommand", g_variant_new("(ss)", "hide", ""));
        }
    }

    void quit() {
        if (quitting_) return;
        quitting_ = true;
        shutdown();
        if (app_) g_application_quit(G_APPLICATION(app_));
    }

    void shutdown() {
        if (text_push_timer_) {
            g_source_remove(text_push_timer_);
            text_push_timer_ = 0;
        }
        if (asr_cancel_) {
            asr_cancel_->store(true);
            asr_cancel_.reset();
        }
        if (watcher_) {
            watcher_->stop();
            watcher_.reset();
        }
        if (panel_pid_ > 0) {
            emit_signal("PanelCommand", g_variant_new("(ss)", "quit", ""));
            ::kill(panel_pid_, SIGTERM);
            if (panel_watch_id_) { g_source_remove(panel_watch_id_); panel_watch_id_ = 0; }
            g_spawn_close_pid(panel_pid_);
            panel_pid_ = 0;
        }
        if (dbus_bus_ && daemon_reg_id_) {
            g_dbus_connection_unregister_object(dbus_bus_, daemon_reg_id_);
            daemon_reg_id_ = 0;
        }
        if (daemon_node_) {
            g_dbus_node_info_unref(daemon_node_);
            daemon_node_ = nullptr;
        }
        recorder_.shutdown();
        overlay_.destroy();
        clipboard_.stop();
        tray_.stop();
    }

private:
    std::string exe_path_;
    std::string project_dir_;
    std::string assets_dir_;

    GtkApplication* app_ = nullptr;
    GDBusConnection* dbus_bus_ = nullptr;
    GDBusNodeInfo* daemon_node_ = nullptr;
    guint daemon_reg_id_ = 0;
    GPid panel_pid_ = 0;
    guint panel_watch_id_ = 0;

    mimo::ConfigStore config_;
    mimo::Diagnostics diag_;
    mimo::ClipboardStore clipboard_;
    mimo::InputBridge bridge_;
    mimo::Recorder recorder_;
    mimo::OverlayHud overlay_;
    mimo::TrayIcon tray_;
    std::unique_ptr<mimo::HotkeyWatcher> watcher_;

    mimo::AppState state_;
    std::shared_ptr<TargetFuture> target_future_;
    std::shared_ptr<std::atomic<bool>> asr_cancel_;
    bool preview_only_ = false;
    bool hud_enabled_ = true;
    bool quitting_ = false;

    guint text_push_timer_ = 0;
    int64_t last_text_push_ms_ = 0;
    std::string pending_text_;

    void emit_signal(const char* name, GVariant* params) {
        if (!dbus_bus_ || !daemon_reg_id_) {
            if (params) g_variant_unref(g_variant_ref_sink(params));
            return;
        }
        g_dbus_connection_emit_signal(dbus_bus_, nullptr, mimo::DAEMON_OBJ_PATH,
                                      mimo::DAEMON_IFACE, name, params, nullptr);
    }

    std::string build_snapshot_json() {
        const auto& cfg = config_.load();
        mimo::HotkeyStatus hk = watcher_ ? watcher_->status() : mimo::HotkeyStatus{};
        mimo::EnvCheckStatus env{bridge_.bridge_ready(), overlay_.ready(), mimo::Recorder::has_parec()};
        nlohmann::json j = {
            {"config", mimo::ConfigStore::to_json(cfg)},
            {"state", mimo::state_to_json(state_)},
            {"hotkeyStatus", mimo::hotkey_to_json(hk)},
            {"envStatus", mimo::env_to_json(env)},
            {"clipboardItems", mimo::clip_items_to_json(clipboard_.items())},
            {"clipboardDir", clipboard_.dir()}
        };
        return j.dump();
    }

    void register_daemon_dbus() {
        dbus_bus_ = g_application_get_dbus_connection(G_APPLICATION(app_));
        if (!dbus_bus_) return;
        bridge_.set_bus(dbus_bus_);
        daemon_node_ = g_dbus_node_info_new_for_xml(mimo::DAEMON_DBUS_XML, nullptr);
        static const GDBusInterfaceVTable vt = {
            +[](GDBusConnection*, const gchar*, const gchar*, const gchar*,
                 const gchar* method, GVariant* params, GDBusMethodInvocation* inv, gpointer ud) {
                auto* self = static_cast<AppController*>(ud);
                std::string m(method);

                if (m == "GetSnapshot") {
                    std::string snap = self->build_snapshot_json();
                    g_dbus_method_invocation_return_value(inv, g_variant_new("(s)", snap.c_str()));
                    return;
                }
                if (m == "SaveConfig") {
                    const char* patch = nullptr;
                    g_variant_get(params, "(&s)", &patch);
                    self->save_config_patch(patch ? patch : "{}");
                    std::string out = mimo::ConfigStore::to_json(self->config_.load()).dump();
                    g_dbus_method_invocation_return_value(inv, g_variant_new("(s)", out.c_str()));
                    return;
                }
                if (m == "ResetHistory") {
                    self->config_.save({{"history", nlohmann::json::array()}});
                    self->emit_signal("HistoryChanged", nullptr);
                    g_dbus_method_invocation_return_value(inv, nullptr);
                    return;
                }
                if (m == "TestConnection") {
                    const auto& c = self->config_.load();
                    if (c.api_key.empty()) {
                        nlohmann::json r = {{"ok", false}, {"error", "NO_API_KEY"}};
                        g_dbus_method_invocation_return_value(inv, g_variant_new("(s)", r.dump().c_str()));
                        return;
                    }
                    g_object_ref(inv);
                    mimo::ping_async({c.api_key, c.base_url, c.model, "auto"}, [inv](mimo::PingResult pr) {
                        nlohmann::json j = {
                            {"ok", pr.ok},
                            {"latencyMs", pr.latency_ms},
                            {"empty", pr.empty},
                            {"error", pr.error}
                        };
                        g_dbus_method_invocation_return_value(inv, g_variant_new("(s)", j.dump().c_str()));
                        g_object_unref(inv);
                    });
                    return;
                }
                if (m == "LabStart") {
                    bool ok = self->start_recording(false, true);
                    g_dbus_method_invocation_return_value(inv, g_variant_new("(b)", ok ? TRUE : FALSE));
                    return;
                }
                if (m == "LabStop") {
                    self->stop_and_transcribe();
                    g_dbus_method_invocation_return_value(inv, nullptr);
                    return;
                }
                if (m == "CopyText") {
                    const char* t = nullptr;
                    g_variant_get(params, "(&s)", &t);
                    if (t) self->clipboard_.copy_text(t);
                    g_dbus_method_invocation_return_value(inv, nullptr);
                    return;
                }
                if (m == "ClipboardCopy") {
                    const char* id = nullptr;
                    const char* mode = nullptr;
                    g_variant_get(params, "(&s&s)", &id, &mode);
                    std::string err;
                    bool ok = self->clipboard_.copy_item(id ? id : "", mode ? mode : "", err);
                    g_dbus_method_invocation_return_value(inv, g_variant_new("(bs)", ok ? TRUE : FALSE, err.c_str()));
                    return;
                }
                if (m == "ClipboardImport") {
                    const char* path = nullptr;
                    g_variant_get(params, "(&s)", &path);
                    std::string err;
                    bool ok = self->clipboard_.import_image_file(path ? path : "", err);
                    g_dbus_method_invocation_return_value(inv, g_variant_new("(bs)", ok ? TRUE : FALSE, err.c_str()));
                    return;
                }
                if (m == "ClipboardClear") {
                    self->clipboard_.clear();
                    g_dbus_method_invocation_return_value(inv, nullptr);
                    return;
                }
                if (m == "OpenConfigDir") {
                    std::string uri = "file://" + self->config_.config_dir();
                    g_app_info_launch_default_for_uri(uri.c_str(), nullptr, nullptr);
                    g_dbus_method_invocation_return_value(inv, nullptr);
                    return;
                }
                if (m == "Quit") {
                    g_dbus_method_invocation_return_value(inv, nullptr);
                    self->quit();
                    return;
                }
                g_dbus_method_invocation_return_value(inv, nullptr);
            },
            nullptr, nullptr, {nullptr}
        };
        daemon_reg_id_ = g_dbus_connection_register_object(
            dbus_bus_, mimo::DAEMON_OBJ_PATH, daemon_node_->interfaces[0], &vt, this, nullptr, nullptr);
    }

    void push_state_only() {
        const auto& cfg = config_.load();
        state_.ui_lang = cfg.ui_lang;
        state_.theme = cfg.theme;
        overlay_.update(state_, cfg.overlay_position);
        if (panel_pid_ > 0) {
            std::string sj = mimo::state_to_json(state_).dump();
            emit_signal("StateChanged", g_variant_new("(s)", sj.c_str()));
        }
    }

    void broadcast(mimo::Phase next_phase) {
        auto prev = state_.phase;
        state_.phase = next_phase;
        push_state_only();
        if (next_phase != prev) {
            diag_.trace("phase", {
                {"from", mimo::phase_name(prev)},
                {"to", mimo::phase_name(next_phase)},
                {"chars", static_cast<int64_t>(g_utf8_strlen(state_.text.c_str(), -1))},
                {"error", state_.error},
                {"copiedFallback", state_.copied_fallback}
            });
            tray_.set_state(next_phase == mimo::Phase::Recording, config_.load().ui_lang);
        }
    }

    void push_text(const std::string& full) {
        pending_text_ = full;
        int64_t now = steady_ms();
        int64_t wait = 50 - (now - last_text_push_ms_);
        if (wait <= 0) {
            last_text_push_ms_ = now;
            state_.text = full;
            push_state_only();
            return;
        }
        if (!text_push_timer_) {
            text_push_timer_ = g_timeout_add(static_cast<guint>(wait), +[](gpointer ud) -> gboolean {
                auto* self = static_cast<AppController*>(ud);
                self->text_push_timer_ = 0;
                self->last_text_push_ms_ = steady_ms();
                self->state_.text = self->pending_text_;
                self->push_state_only();
                return G_SOURCE_REMOVE;
            }, this);
        }
    }

    void flush_text() {
        if (text_push_timer_) {
            g_source_remove(text_push_timer_);
            text_push_timer_ = 0;
        }
        if (!pending_text_.empty()) {
            last_text_push_ms_ = steady_ms();
            state_.text = pending_text_;
            push_state_only();
        }
    }

    void sync_autostart(bool enabled) {
        const char* x = std::getenv("XDG_CONFIG_HOME");
        const char* h = std::getenv("HOME");
        std::string autostart_dir = ((x && *x) ? std::string(x) : (std::string(h && *h ? h : "/tmp") + "/.config")) + "/autostart";
        std::string autostart_file = autostart_dir + "/mimo-asr.desktop";
        std::error_code ec;
        if (!enabled) {
            fs::remove(autostart_file, ec);
            return;
        }
        fs::create_directories(autostart_dir, ec);
        std::string body =
            "[Desktop Entry]\n"
            "Type=Application\n"
            "Name=MiMo ASR\n"
            "Comment=语音输入助手（后台常驻）\n"
            "Exec=\"" + exe_path_ + "\" --hidden\n"
            "Icon=" + assets_dir_ + "/icon.png\n"
            "Terminal=false\n"
            "X-GNOME-Autostart-enabled=true\n"
            "StartupWMClass=MiMo ASR\n";
        std::ofstream f(autostart_file, std::ios::trunc);
        f.write(body.data(), static_cast<std::streamsize>(body.size()));
        ::chmod(autostart_file.c_str(), 0644);
    }

    void save_config_patch(const std::string& patch_str) {
        nlohmann::json patch;
        try {
            patch = nlohmann::json::parse(patch_str);
        } catch (...) {
            return;
        }
        const auto& next = config_.save(patch);
        if (patch.contains("keepMicWarm")) {
            recorder_.idle_shutdown_ms = next.keep_mic_warm ? 0 : 120000;
            if (next.keep_mic_warm) recorder_.warm_up(next.audio_source);
            else if (state_.phase != mimo::Phase::Recording) recorder_.shutdown();
        }
        if (patch.contains("autostart")) sync_autostart(next.autostart);
        if (patch.contains("hotkey") || patch.contains("mode") || patch.contains("uiLang")) {
            if (patch.contains("hotkey")) restart_hotkey();
            tray_.set_state(state_.phase == mimo::Phase::Recording, next.ui_lang);
        }
        if (patch.contains("theme") || patch.contains("uiLang") || patch.contains("overlayPosition")) {
            push_state_only();
        }
    }

    void restart_hotkey() {
        const auto& cfg = config_.load();
        if (watcher_) {
            watcher_->stop();
            watcher_.reset();
        }
        watcher_ = std::make_unique<mimo::HotkeyWatcher>(cfg.hotkey);
        watcher_->on_press = [this]() {
            if (config_.load().mode == "toggle") {
                if (state_.phase == mimo::Phase::Recording) stop_and_transcribe();
                else if (state_.phase == mimo::Phase::Idle || state_.phase == mimo::Phase::Done || state_.phase == mimo::Phase::Error) {
                    start_recording(true, false);
                }
            } else {
                start_recording(true, false);
            }
        };
        watcher_->on_release = [this]() {
            if (config_.load().mode == "hold") stop_and_transcribe();
        };
        watcher_->on_cancel = [this]() {
            if (state_.phase == mimo::Phase::Recording) cancel_recording();
        };
        watcher_->on_status = [this](const mimo::HotkeyStatus& st) {
            if (panel_pid_ > 0) {
                std::string s = mimo::hotkey_to_json(st).dump();
                emit_signal("HotkeyStatusChanged", g_variant_new("(s)", s.c_str()));
            }
        };
        watcher_->start();
    }

    bool start_recording(bool show_hud, bool preview_only) {
        if (state_.phase == mimo::Phase::Recording ||
            state_.phase == mimo::Phase::Transcribing ||
            state_.phase == mimo::Phase::Injecting) {
            return false;
        }
        const auto& cfg = config_.load();
        if (cfg.api_key.empty()) {
            state_.error = "NO_API_KEY";
            state_.hint = "config";
            broadcast(mimo::Phase::Error);
            show_panel("settings");
            return false;
        }

        if (text_push_timer_) { g_source_remove(text_push_timer_); text_push_timer_ = 0; }
        pending_text_.clear();
        last_text_push_ms_ = 0;
        hud_enabled_ = show_hud;
        preview_only_ = preview_only || (cfg.inject_method == "preview");

        target_future_.reset();
        if (!preview_only_) {
            auto tf = std::make_shared<TargetFuture>();
            target_future_ = tf;
            bridge_.capture_target_async([this, tf](mimo::CaptureResult cr) {
                tf->result = cr;
                tf->done = true;
                if (cr.ok) diag_.trace("focus-captured", {{"target", cr.token}});
                else diag_.trace("focus-failed", {{"error", cr.error}});
                if (tf->on_ready) tf->on_ready(cr);
            });
        }

        recorder_.warm_up(cfg.audio_source);
        recorder_.begin();

        state_.text.clear();
        state_.error.clear();
        state_.copied_fallback = false;
        state_.duration_ms = 0;
        state_.level = 0.0;
        state_.peak = -1.0;
        state_.preview_only = preview_only_;

        if (hud_enabled_) overlay_.show();
        broadcast(mimo::Phase::Recording);
        return true;
    }

    void stop_and_transcribe() {
        if (state_.phase != mimo::Phase::Recording) return;
        const auto& cfg = config_.load();
        auto rec = recorder_.end();
        if (!cfg.keep_mic_warm) recorder_.shutdown();

        if (!rec.ok) {
            broadcast(mimo::Phase::Idle);
            overlay_.hide_soon(300);
            return;
        }

        state_.text.clear();
        state_.duration_ms = rec.duration_ms;
        state_.peak = rec.peak;
        if (hud_enabled_) overlay_.show();
        broadcast(mimo::Phase::Transcribing);

        if (asr_cancel_) asr_cancel_->store(true);

        asr_cancel_ = mimo::transcribe_buffer_async(
            {cfg.api_key, cfg.base_url, cfg.model, cfg.asr_language},
            std::move(rec.wav_data),
            "audio/wav",
            [this](const std::string&, const std::string& full) {
                push_text(full);
            },
            [this, dur = rec.duration_ms, pk = rec.peak](mimo::AsrResult res) {
                asr_cancel_.reset();
                flush_text();

                if (!res.ok) {
                    state_.error = res.error;
                    broadcast(mimo::Phase::Error);
                    overlay_.hide_soon(2600);
                    return;
                }

                if (res.text.empty()) {
                    state_.error = "EMPTY_RESULT";
                    broadcast(mimo::Phase::Error);
                    overlay_.hide_soon(1800);
                    return;
                }

                std::string text = res.text;
                if (config_.load().strip_trailing_punct) {
                    text = strip_trailing_punct_utf8(std::move(text));
                }

                config_.push_history({text, dur, res.latency_ms, 0});
                emit_signal("HistoryChanged", nullptr);

                state_.text = text;
                state_.latency_ms = res.latency_ms;
                push_state_only();

                if (preview_only_) {
                    state_.duration_ms = dur;
                    state_.peak = pk;
                    broadcast(mimo::Phase::Done);
                    overlay_.hide_soon(1200);
                    target_future_.reset();
                    return;
                }

                auto do_commit = [this, text, dur, pk](const mimo::CaptureResult& cr) {
                    broadcast(mimo::Phase::Injecting);
                    if (!cr.ok) {
                        diag_.trace("input-method-reply", {{"previewOnly", false}, {"accepted", false}, {"reason", cr.error}});
                        state_.copied_fallback = clipboard_.copy_text(text);
                        state_.error = cr.error;
                        broadcast(mimo::Phase::Error);
                        overlay_.hide_soon(2400);
                        return;
                    }
                    bridge_.commit_async(text, cr.token, [this, text, dur, pk](mimo::InjectResult ir) {
                        diag_.trace("input-method-reply", {
                            {"previewOnly", false},
                            {"accepted", ir.ok},
                            {"method", ir.method},
                            {"reason", ir.reason}
                        });
                        if (!ir.ok) {
                            state_.copied_fallback = clipboard_.copy_text(text);
                            state_.error = ir.reason.empty() ? "INJECT_FAILED" : ir.reason;
                            broadcast(mimo::Phase::Error);
                            overlay_.hide_soon(2400);
                            return;
                        }
                        state_.duration_ms = dur;
                        state_.peak = pk;
                        broadcast(mimo::Phase::Done);
                        overlay_.hide_soon(1200);
                    });
                };

                auto tf = target_future_;
                target_future_.reset();
                if (!tf) {
                    do_commit({false, "", "NO_INPUT_FOCUS"});
                } else if (tf->done) {
                    do_commit(tf->result);
                } else {
                    tf->on_ready = [do_commit](const mimo::CaptureResult& cr) {
                        do_commit(cr);
                    };
                }
            });
    }

    void cancel_recording() {
        recorder_.cancel();
        if (!config_.load().keep_mic_warm) recorder_.shutdown();
        target_future_.reset();
        broadcast(mimo::Phase::Idle);
        overlay_.hide_soon(200);
    }

    void toggle_manual() {
        if (state_.phase == mimo::Phase::Recording) stop_and_transcribe();
        else start_recording(true, false);
    }
};

} // namespace

int main(int argc, char** argv) {
    std::signal(SIGPIPE, SIG_IGN);

    std::string exe = executable_path();
    std::string proj = resolve_project_dir(exe);
    std::string assets = resolve_assets_dir(proj);

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--panel") == 0) {
            std::string page = (i + 1 < argc && argv[i + 1][0] != '-') ? argv[i + 1] : "home";
            return run_panel_client(argc, argv, page, proj);
        }
    }

    {
        mimo::ConfigStore cli_cfg(proj);
        int cli_rc = run_cli(argc, argv, cli_cfg);
        if (cli_rc >= 0) return cli_rc;
    }

    GtkApplication* app = gtk_application_new(mimo::DAEMON_BUS_NAME, G_APPLICATION_HANDLES_COMMAND_LINE);
    std::unique_ptr<AppController> ctrl = std::make_unique<AppController>(exe, proj, assets);
    bool initialized = false;
    std::pair<std::unique_ptr<AppController>*, bool*> cb_ctx{&ctrl, &initialized};

    auto on_cmdline = +[](GApplication* gapp, GApplicationCommandLine* cmd, gpointer ud) -> gint {
        auto* ctx = static_cast<std::pair<std::unique_ptr<AppController>*, bool*>*>(ud);
        gint n = 0;
        gchar** args = g_application_command_line_get_arguments(cmd, &n);
        bool hidden = false;
        for (int i = 1; i < n; ++i) {
            if (std::strcmp(args[i], "--hidden") == 0 || std::strcmp(args[i], "--background") == 0) {
                hidden = true;
            }
        }
        g_strfreev(args);

        if (!*(ctx->second)) {
            *(ctx->second) = true;
            (*ctx->first)->init(GTK_APPLICATION(gapp));
        }
        if (!hidden) {
            (*ctx->first)->show_panel("home");
        }
        return 0;
    };
    g_signal_connect(app, "command-line", G_CALLBACK(on_cmdline), &cb_ctx);

    g_signal_connect(app, "shutdown", G_CALLBACK(+[](GApplication*, gpointer ud) {
        auto* p = static_cast<std::unique_ptr<AppController>*>(ud);
        if (*p) (*p)->shutdown();
    }), &ctrl);

    std::vector<char*> filtered;
    filtered.push_back(argv[0]);
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--no-sandbox") == 0 ||
            std::strncmp(argv[i], "--user-data-dir", 15) == 0 ||
            std::strncmp(argv[i], "--ozone-platform", 16) == 0 ||
            std::strcmp(argv[i], "--disable-gpu") == 0) {
            continue;
        }
        filtered.push_back(argv[i]);
    }
    int fargc = static_cast<int>(filtered.size());
    int status = g_application_run(G_APPLICATION(app), fargc, filtered.data());
    ctrl.reset();
    g_object_unref(app);
    return status;
}
