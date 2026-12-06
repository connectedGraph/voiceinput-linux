#pragma once
#include <cstdint>
#include <functional>
#include <gio/gio.h>
#include <string>
#include <vector>

namespace mimo {

class TrayIcon {
public:
    explicit TrayIcon(std::string assets_dir);
    ~TrayIcon();

    TrayIcon(const TrayIcon&) = delete;
    TrayIcon& operator=(const TrayIcon&) = delete;

    std::function<void()> on_open_panel;
    std::function<void()> on_hide_panel;
    std::function<void()> on_toggle_record;
    std::function<void()> on_open_lab;
    std::function<void()> on_open_clipboard;
    std::function<void()> on_copy_latest;
    std::function<void()> on_quit;

    void start();
    void stop();
    void set_state(bool recording, const std::string& ui_lang);

private:
    std::string assets_dir_;
    GDBusConnection* bus_ = nullptr;
    guint sni_reg_id_ = 0;
    guint menu_reg_id_ = 0;
    guint own_name_id_ = 0;
    guint watcher_watch_id_ = 0;
    std::string bus_name_;

    GDBusNodeInfo* sni_node_ = nullptr;
    GDBusNodeInfo* menu_node_ = nullptr;

    bool recording_ = false;
    std::string ui_lang_ = "zh";
    uint32_t menu_revision_ = 1;

    std::vector<uint8_t> idle_argb_;
    std::vector<uint8_t> rec_argb_;
    int idle_w_ = 0, idle_h_ = 0;
    int rec_w_ = 0, rec_h_ = 0;

    void load_icons();
    void register_with_watcher();
    GVariant* build_pixmap_variant() const;
    GVariant* build_tooltip_variant() const;
    GVariant* build_menu_item_props(int32_t id) const;
    GVariant* build_menu_layout(int32_t parent_id, int32_t depth) const;

    static GVariant* sni_get_prop(GDBusConnection*, const gchar*, const gchar*, const gchar*,
                                  const gchar* prop_name, GError**, gpointer user_data);
    static void sni_method_call(GDBusConnection*, const gchar*, const gchar*, const gchar*,
                                const gchar* method_name, GVariant* params,
                                GDBusMethodInvocation* inv, gpointer user_data);
    static GVariant* menu_get_prop(GDBusConnection*, const gchar*, const gchar*, const gchar*,
                                   const gchar* prop_name, GError**, gpointer user_data);
    static void menu_method_call(GDBusConnection*, const gchar*, const gchar*, const gchar*,
                                 const gchar* method_name, GVariant* params,
                                 GDBusMethodInvocation* inv, gpointer user_data);
};

} // namespace mimo
