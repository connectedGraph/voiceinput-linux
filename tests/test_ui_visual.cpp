#include "clipboard.hpp"
#include "config.hpp"
#include "overlay.hpp"
#include "ui_panel.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <gtk/gtk.h>
#include <iostream>
#include <nlohmann/json.hpp>
#include <unistd.h>

namespace fs = std::filesystem;

namespace {

std::string run_screenshot(GtkWidget* win, const std::string& out_dir, const std::string& name) {
    if (GdkDisplay* dpy = gdk_display_get_default()) {
        if (GdkSeat* seat = gdk_display_get_default_seat(dpy)) {
            if (GdkDevice* ptr = gdk_seat_get_pointer(seat)) {
                gdk_device_warp(ptr, gdk_screen_get_default(), 2, 2);
            }
        }
    }
    for (int k = 0; k < 5; ++k) {
        while (gtk_events_pending()) gtk_main_iteration();
        g_usleep(50000);
    }
    while (gtk_events_pending()) gtk_main_iteration();

    const char* wd = std::getenv("WAYLAND_DISPLAY");
    if ((!wd || !*wd) && win && gtk_widget_get_window(win)) {
        GdkWindow* gw = gtk_widget_get_window(win);
        int w = gdk_window_get_width(gw);
        int h = gdk_window_get_height(gw);
        if (w > 0 && h > 0) {
            if (GdkPixbuf* pb = gdk_pixbuf_get_from_window(gw, 0, 0, w, h)) {
                std::string dst = out_dir + "/" + name;
                gdk_pixbuf_save(pb, dst.c_str(), "png", nullptr, nullptr);
                g_object_unref(pb);
                return dst;
            }
        }
    }

    std::string cmd = "cosmic-screenshot --interactive=false --modal=false --notify=false --save-dir '" + out_dir + "'";
    FILE* fp = ::popen(cmd.c_str(), "r");
    if (!fp) return {};
    char buf[1024];
    std::string path;
    while (fgets(buf, sizeof(buf), fp)) path += buf;
    ::pclose(fp);
    while (!path.empty() && (path.back() == '\n' || path.back() == '\r')) path.pop_back();
    if (!path.empty() && fs::exists(path)) {
        std::string dst = out_dir + "/" + name;
        std::error_code ec;
        fs::rename(path, dst, ec);
        return dst;
    }
    return {};
}

void print_mem(const char* tag) {
    std::ifstream f("/proc/self/smaps_rollup");
    std::string line, rss, pss, priv;
    while (std::getline(f, line)) {
        if (line.rfind("Rss:", 0) == 0) rss = line;
        else if (line.rfind("Pss:", 0) == 0) pss = line;
        else if (line.rfind("Private_Dirty:", 0) == 0) priv = line;
    }
    std::cout << "[mem:" << tag << "] " << rss << " | " << pss << " | " << priv << "\n";
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) return 1;
    std::string out_dir = argv[1];
    fs::create_directories(out_dir);
    ::setenv("XDG_CONFIG_HOME", (out_dir + "/cfg").c_str(), 1);
    ::setenv("XDG_CACHE_HOME", (out_dir + "/cache").c_str(), 1);

    gtk_init(&argc, &argv);

    int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    mimo::ConfigStore cfg_store(MIMO_DEFAULT_PROJECT_DIR);
    cfg_store.save({
        {"apiKey", "sk-visual-test-key"},
        {"theme", "dark"},
        {"uiLang", "zh"},
        {"keepMicWarm", false},
        {"history", {
            {{"text", "把这个接口的超时时间改成三十秒，然后重新跑一遍测试。"}, {"durationMs", 4000}, {"latencyMs", 310}, {"at", now_ms - 60000}},
            {{"text", "Remember to send the invoice to the finance team before Friday."}, {"durationMs", 7000}, {"latencyMs", 420}, {"at", now_ms - 180000}},
            {{"text", "明天上午十点跟产品对齐一下需求边界。"}, {"durationMs", 3000}, {"latencyMs", 280}, {"at", now_ms - 360000}}
        }}
    });

    {
        fs::create_directories(cfg_store.config_dir() + "/clipboard");
        std::ofstream idx(cfg_store.config_dir() + "/clipboard/index.json");
        nlohmann::json arr = {
            {
                {"id", "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"},
                {"text", "把这个接口的超时时间改成三十秒，然后重新跑一遍测试。"},
                {"sourcePath", ""},
                {"at", now_ms - 120000}
            },
            {
                {"id", "fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210"},
                {"text", "curl -s https://api.xiaomimimo.com/v1/models -H \"Authorization: Bearer $MIMO_API_KEY\""},
                {"sourcePath", ""},
                {"at", now_ms - 300000}
            }
        };
        idx << arr.dump();
    }
    mimo::ClipboardStore clip(cfg_store.config_dir());
    std::string err;
    clip.import_image_file(std::string(MIMO_DEFAULT_PROJECT_DIR) + "/assets/icon.png", err);

    mimo::AppState st;
    st.phase = mimo::Phase::Idle;
    st.theme = "dark";
    st.ui_lang = "zh";

    mimo::OverlayHud hud;
    hud.init();
    print_mem("before_panel");

    mimo::MainPanel::Callbacks cb;
    cb.get_config = [&]() { return cfg_store.load(); };
    cb.get_state = [&]() { return st; };
    cb.get_hotkey_status = [&]() { return mimo::HotkeyStatus{true, "", 2}; };
    cb.get_env_status = [&]() { return mimo::EnvCheckStatus{true, hud.ready(), true}; };
    cb.save_config = [&](const std::string& p) { cfg_store.save(nlohmann::json::parse(p)); };
    cb.clipboard_list = [&]() { return clip.items(); };
    cb.clipboard_dir = [&]() { return clip.dir(); };
    cb.load_thumb = [&](const mimo::ClipboardItem& it) { return clip.load_thumbnail(it); };

    mimo::MainPanel panel(cb);
    panel.show("home");
    run_screenshot(panel.widget(), out_dir, "native-panel-dark.png");
    print_mem("panel_home_dark");

    panel.navigate_to("lab");
    st.phase = mimo::Phase::Done;
    st.text = "把这个接口的超时时间改成三十秒，然后重新跑一遍测试。";
    st.latency_ms = 310;
    st.peak = 0.31;
    panel.update_state(st);
    run_screenshot(panel.widget(), out_dir, "native-lab-dark.png");

    panel.navigate_to("settings");
    run_screenshot(panel.widget(), out_dir, "native-settings-dark.png");

    cfg_store.save({{"theme", "light"}});
    st.phase = mimo::Phase::Idle;
    st.theme = "light";
    st.text.clear();
    panel.hide_and_destroy();
    print_mem("after_hide_and_trim");

    panel.show("home");
    run_screenshot(panel.widget(), out_dir, "native-panel-light.png");
    panel.navigate_to("settings");
    run_screenshot(panel.widget(), out_dir, "native-settings-light.png");
    panel.hide_and_destroy();

    // Test Overlay HUD Recording (Dark & Light) & Done states
    st.theme = "dark";
    st.phase = mimo::Phase::Recording;
    st.level = 0.88;
    st.duration_ms = 2000;
    hud.update(st, "bottom");
    hud.update(st, "bottom");
    hud.show();
    run_screenshot(hud.widget(), out_dir, "native-hud-rec.png");

    st.theme = "light";
    hud.update(st, "bottom");
    run_screenshot(hud.widget(), out_dir, "native-hud-rec-light.png");

    st.theme = "dark";
    st.phase = mimo::Phase::Done;
    st.text = "把这个接口的超时时间改成三十秒，然后重新跑一遍测试。";
    hud.update(st, "bottom");
    run_screenshot(hud.widget(), out_dir, "native-hud-done.png");
    hud.hide();
    print_mem("after_hud_hide");

    return 0;
}
