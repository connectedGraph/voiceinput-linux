#pragma once
#include "asr.hpp"
#include "clipboard.hpp"
#include "evdev.hpp"
#include "state.hpp"
#include <functional>
#include <gtk/gtk.h>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace mimo {

struct EnvCheckStatus {
    bool input_bridge = false;
    bool layer_shell = false;
    bool parec = false;
};

class MainPanel {
public:
    struct Callbacks {
        std::function<AppConfig()> get_config;
        std::function<AppState()> get_state;
        std::function<HotkeyStatus()> get_hotkey_status;
        std::function<EnvCheckStatus()> get_env_status;
        std::function<void(const std::string& patch_json)> save_config;
        std::function<void()> reset_history;
        std::function<void(std::function<void(PingResult)>)> test_connection;
        std::function<bool()> lab_start;
        std::function<void()> lab_stop;
        std::function<void(const std::string& text)> copy_text;
        std::function<std::vector<ClipboardItem>()> clipboard_list;
        std::function<bool(const std::string& id, const std::string& mode, std::string& err)> clipboard_copy;
        std::function<bool(const std::string& path, std::string& err)> clipboard_import;
        std::function<void()> clipboard_clear;
        std::function<std::string()> clipboard_dir;
        std::function<GdkPixbuf*(const ClipboardItem&)> load_thumb;
        std::function<void()> open_config_dir;
        std::function<void()> hide_panel;
        std::function<void()> quit_app;
    };

    explicit MainPanel(Callbacks cb);
    ~MainPanel();

    MainPanel(const MainPanel&) = delete;
    MainPanel& operator=(const MainPanel&) = delete;

    void show(const std::string& page = "");
    void hide_and_destroy();
    bool is_open() const { return window_ != nullptr; }

    void update_state(const AppState& st);
    void update_history();
    void update_hotkey_status(const HotkeyStatus& st);
    void refresh_clipboard_if_visible();
    void navigate_to(const std::string& page);

    GtkWidget* widget() const { return window_; }

private:
    Callbacks cb_;
    GtkWidget* window_ = nullptr;
    GtkCssProvider* css_provider_ = nullptr;

    std::string active_page_ = "home";
    AppState state_;
    HotkeyStatus hk_status_;
    bool light_theme_ = false;
    bool zh_ = true;

    // Navigation & Shell
    GtkWidget* stack_ = nullptr;
    GtkWidget* nav_home_ = nullptr;
    GtkWidget* nav_lab_ = nullptr;
    GtkWidget* nav_settings_ = nullptr;
    GtkWidget* svc_dot_btn_ = nullptr;
    GtkWidget* svc_dot_ = nullptr;
    GtkWidget* theme_toggle_btn_ = nullptr;
    GtkWidget* theme_icon_da_ = nullptr;
    GtkWidget* lang_code_lbl_ = nullptr;
    GtkWidget* brand_ver_lbl_ = nullptr;
    guint toast_timer_id_ = 0;

    // Overview + Integrated Clipboard page
    GtkWidget* hero_box_ = nullptr;
    GtkWidget* orb_area_ = nullptr;
    GtkWidget* hero_status_lbl_ = nullptr;
    GtkWidget* hero_sub_lbl_ = nullptr;
    GtkWidget* hero_keys_box_ = nullptr;
    GtkWidget* hero_hint_lbl_ = nullptr;
    GtkWidget* perm_notice_lbl_ = nullptr;
    GtkWidget* st_count_lbl_ = nullptr;
    GtkWidget* st_chars_lbl_ = nullptr;
    GtkWidget* st_time_lbl_ = nullptr;
    GtkWidget* rec_list_box_ = nullptr;
    GtkWidget* clip_list_box_ = nullptr;
    GtkWidget* clip_quota_lbl_ = nullptr;

    // Lab page
    GtkWidget* mic_area_ = nullptr;
    GtkWidget* wave_area_ = nullptr;
    GtkWidget* lab_hint_lbl_ = nullptr;
    GtkWidget* out_stat_lbl_ = nullptr;
    GtkWidget* out_text_lbl_ = nullptr;
    GtkWidget* meta_model_lbl_ = nullptr;
    GtkWidget* meta_lang_lbl_ = nullptr;
    GtkWidget* meta_lat_lbl_ = nullptr;
    GtkWidget* btn_replay_ = nullptr;
    GtkWidget* btn_replay_ic_ = nullptr;
    GtkWidget* peak_tip_lbl_ = nullptr;
    GtkWidget* lab_endpoint_lbl_ = nullptr;
    bool lab_held_ = false;
    GPid replay_pid_ = 0;
    guint replay_watch_id_ = 0;

    // Settings page
    GtkWidget* in_key_ = nullptr;
    GtkWidget* in_url_ = nullptr;
    GtkWidget* in_model_ = nullptr;
    GtkWidget* test_msg_lbl_ = nullptr;
    GtkWidget* btn_test_ = nullptr;
    GtkWidget* asr_lang_cap_ = nullptr;
    GtkWidget* asr_lang_chips_[3] = {nullptr, nullptr, nullptr};
    GtkWidget* sw_toggle_ = nullptr;
    GtkWidget* hotkey_keys_box_ = nullptr;
    GtkWidget* btn_bind_ = nullptr;
    GtkWidget* sw_autostart_ = nullptr;
    GtkWidget* inject_cap_ = nullptr;
    GtkWidget* inject_chips_[2] = {nullptr, nullptr};
    GtkWidget* sw_mic_ = nullptr;
    GtkWidget* sw_strip_ = nullptr;
    GtkWidget* sw_auto_theme_ = nullptr;
    GtkWidget* pos_cap_ = nullptr;
    GtkWidget* pos_chips_[2] = {nullptr, nullptr};
    GtkWidget* env_msg_lbl_ = nullptr;

    // Keybinding capture state
    bool capturing_keys_ = false;
    std::set<std::string> held_keys_;
    std::set<std::string> seen_mods_;

    // Animation state (runs ONLY when window is visible & recording/orb live)
    guint anim_timer_id_ = 0;
    guint key_save_timer_id_ = 0;
    double anim_phase_ = 0.0;

    void build_window();
    void apply_css(const std::string& theme);
    bool resolve_light_theme(const std::string& theme) const;
    void populate_from_config();
    void sync_state_views(bool force);
    void sync_history_view();
    void sync_hotkey_status_view();
    void sync_env_view();
    void populate_clipboard_list();
    void clear_clipboard_widgets();
    void render_keycaps(GtkWidget* box, const std::vector<std::string>& keys, bool show_edit_icon = false);
    void start_key_capture();
    void finish_bind(const std::vector<std::string>& keys);
    void update_anim_timer();
    void stop_replay();
    void toggle_replay();
    void show_toast(const std::string& msg);

    GtkWidget* build_titlebar();
    GtkWidget* build_rail();
    GtkWidget* build_overview_page();
    GtkWidget* build_lab_page();
    GtkWidget* build_settings_page();

    static gboolean on_window_key_press(GtkWidget* w, GdkEventKey* ev, gpointer ud);
    static gboolean on_window_key_release(GtkWidget* w, GdkEventKey* ev, gpointer ud);
    static gboolean on_window_button_press(GtkWidget* w, GdkEventButton* ev, gpointer ud);
    static gboolean on_window_motion(GtkWidget* w, GdkEventMotion* ev, gpointer ud);
    static gboolean on_anim_tick(gpointer ud);
};

} // namespace mimo
