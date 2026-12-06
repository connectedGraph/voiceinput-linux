#include "tray.hpp"
#include <cstring>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <unistd.h>

namespace mimo {

namespace {

const char* SNI_XML = R"XML(
<node>
  <interface name="org.kde.StatusNotifierItem">
    <method name="ContextMenu">
      <arg name="x" type="i" direction="in"/>
      <arg name="y" type="i" direction="in"/>
    </method>
    <method name="Activate">
      <arg name="x" type="i" direction="in"/>
      <arg name="y" type="i" direction="in"/>
    </method>
    <method name="SecondaryActivate">
      <arg name="x" type="i" direction="in"/>
      <arg name="y" type="i" direction="in"/>
    </method>
    <method name="Scroll">
      <arg name="delta" type="i" direction="in"/>
      <arg name="orientation" type="s" direction="in"/>
    </method>
    <method name="ProvideXdgActivationToken">
      <arg name="token" type="s" direction="in"/>
    </method>
    <signal name="NewTitle"/>
    <signal name="NewIcon"/>
    <signal name="NewAttentionIcon"/>
    <signal name="NewOverlayIcon"/>
    <signal name="NewMenu"/>
    <signal name="NewToolTip"/>
    <signal name="NewStatus">
      <arg name="status" type="s"/>
    </signal>
    <property name="Category" type="s" access="read"/>
    <property name="Id" type="s" access="read"/>
    <property name="Title" type="s" access="read"/>
    <property name="Status" type="s" access="read"/>
    <property name="WindowId" type="i" access="read"/>
    <property name="IconThemePath" type="s" access="read"/>
    <property name="Menu" type="o" access="read"/>
    <property name="ItemIsMenu" type="b" access="read"/>
    <property name="IconName" type="s" access="read"/>
    <property name="IconPixmap" type="a(iiay)" access="read"/>
    <property name="OverlayIconName" type="s" access="read"/>
    <property name="OverlayIconPixmap" type="a(iiay)" access="read"/>
    <property name="AttentionIconName" type="s" access="read"/>
    <property name="AttentionIconPixmap" type="a(iiay)" access="read"/>
    <property name="AttentionMovieName" type="s" access="read"/>
    <property name="ToolTip" type="(sa(iiay)ss)" access="read"/>
  </interface>
</node>
)XML";

const char* DBUSMENU_XML = R"XML(
<node>
  <interface name="com.canonical.dbusmenu">
    <method name="GetLayout">
      <arg name="parentId" type="i" direction="in"/>
      <arg name="recursionDepth" type="i" direction="in"/>
      <arg name="propertyNames" type="as" direction="in"/>
      <arg name="revision" type="u" direction="out"/>
      <arg name="layout" type="(ia{sv}av)" direction="out"/>
    </method>
    <method name="GetGroupProperties">
      <arg name="ids" type="ai" direction="in"/>
      <arg name="propertyNames" type="as" direction="in"/>
      <arg name="properties" type="a(ia{sv})" direction="out"/>
    </method>
    <method name="GetProperty">
      <arg name="id" type="i" direction="in"/>
      <arg name="name" type="s" direction="in"/>
      <arg name="value" type="v" direction="out"/>
    </method>
    <method name="Event">
      <arg name="id" type="i" direction="in"/>
      <arg name="eventId" type="s" direction="in"/>
      <arg name="data" type="v" direction="in"/>
      <arg name="timestamp" type="u" direction="in"/>
    </method>
    <method name="EventGroup">
      <arg name="events" type="a(isvu)" direction="in"/>
      <arg name="idErrors" type="ai" direction="out"/>
    </method>
    <method name="AboutToShow">
      <arg name="id" type="i" direction="in"/>
      <arg name="needUpdate" type="b" direction="out"/>
    </method>
    <method name="AboutToShowGroup">
      <arg name="ids" type="ai" direction="in"/>
      <arg name="updatesNeeded" type="ai" direction="out"/>
      <arg name="idErrors" type="ai" direction="out"/>
    </method>
    <signal name="ItemsPropertiesUpdated">
      <arg name="updatedProps" type="a(ia{sv})"/>
      <arg name="removedProps" type="a(ias)"/>
    </signal>
    <signal name="LayoutUpdated">
      <arg name="revision" type="u"/>
      <arg name="parent" type="i"/>
    </signal>
    <signal name="ItemActivationRequested">
      <arg name="id" type="i"/>
      <arg name="timestamp" type="u"/>
    </signal>
    <property name="Version" type="u" access="read"/>
    <property name="TextDirection" type="s" access="read"/>
    <property name="Status" type="s" access="read"/>
    <property name="IconThemePath" type="as" access="read"/>
  </interface>
</node>
)XML";

void load_argb32_png(const std::string& path, std::vector<uint8_t>& out, int& out_w, int& out_h) {
    GError* err = nullptr;
    GdkPixbuf* pb = gdk_pixbuf_new_from_file(path.c_str(), &err);
    if (!pb) {
        if (err) g_error_free(err);
        return;
    }
    int w = gdk_pixbuf_get_width(pb);
    int h = gdk_pixbuf_get_height(pb);
    int ch = gdk_pixbuf_get_n_channels(pb);
    int rs = gdk_pixbuf_get_rowstride(pb);
    const guchar* px = gdk_pixbuf_get_pixels(pb);

    out.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
    for (int y = 0; y < h; ++y) {
        const guchar* row = px + y * rs;
        for (int x = 0; x < w; ++x) {
            const guchar* s = row + x * ch;
            uint8_t r = s[0], g = s[1], b = s[2], a = (ch >= 4) ? s[3] : 255;
            size_t di = (static_cast<size_t>(y) * w + x) * 4;
            // SNI IconPixmap is network-order ARGB32
            out[di + 0] = a;
            out[di + 1] = r;
            out[di + 2] = g;
            out[di + 3] = b;
        }
    }
    out_w = w;
    out_h = h;
    g_object_unref(pb);
}

} // namespace

TrayIcon::TrayIcon(std::string assets_dir) : assets_dir_(std::move(assets_dir)) {
    bus_name_ = "org.kde.StatusNotifierItem-" + std::to_string(::getpid()) + "-1";
    load_icons();
}

TrayIcon::~TrayIcon() {
    stop();
}

void TrayIcon::load_icons() {
    load_argb32_png(assets_dir_ + "/tray-idle.png", idle_argb_, idle_w_, idle_h_);
    load_argb32_png(assets_dir_ + "/tray-rec.png", rec_argb_, rec_w_, rec_h_);
}

void TrayIcon::start() {
    if (bus_) return;
    GError* err = nullptr;
    bus_ = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, &err);
    if (!bus_) {
        if (err) {
            g_warning("[tray] session bus unavailable: %s", err->message);
            g_error_free(err);
        }
        return;
    }

    sni_node_ = g_dbus_node_info_new_for_xml(SNI_XML, nullptr);
    menu_node_ = g_dbus_node_info_new_for_xml(DBUSMENU_XML, nullptr);

    static const GDBusInterfaceVTable sni_vtable = { sni_method_call, sni_get_prop, nullptr, {nullptr} };
    static const GDBusInterfaceVTable menu_vtable = { menu_method_call, menu_get_prop, nullptr, {nullptr} };

    sni_reg_id_ = g_dbus_connection_register_object(
        bus_, "/StatusNotifierItem", sni_node_->interfaces[0], &sni_vtable, this, nullptr, nullptr);
    menu_reg_id_ = g_dbus_connection_register_object(
        bus_, "/MenuBar", menu_node_->interfaces[0], &menu_vtable, this, nullptr, nullptr);

    own_name_id_ = g_bus_own_name_on_connection(
        bus_, bus_name_.c_str(), G_BUS_NAME_OWNER_FLAGS_NONE,
        +[](GDBusConnection*, const gchar*, gpointer ud) {
            static_cast<TrayIcon*>(ud)->register_with_watcher();
        },
        nullptr, this, nullptr);

    watcher_watch_id_ = g_bus_watch_name_on_connection(
        bus_, "org.kde.StatusNotifierWatcher", G_BUS_NAME_WATCHER_FLAGS_NONE,
        +[](GDBusConnection*, const gchar*, const gchar*, gpointer ud) {
            static_cast<TrayIcon*>(ud)->register_with_watcher();
        },
        nullptr, this, nullptr);
}

void TrayIcon::stop() {
    if (watcher_watch_id_) { g_bus_unwatch_name(watcher_watch_id_); watcher_watch_id_ = 0; }
    if (own_name_id_) { g_bus_unown_name(own_name_id_); own_name_id_ = 0; }
    if (bus_) {
        if (sni_reg_id_) { g_dbus_connection_unregister_object(bus_, sni_reg_id_); sni_reg_id_ = 0; }
        if (menu_reg_id_) { g_dbus_connection_unregister_object(bus_, menu_reg_id_); menu_reg_id_ = 0; }
        g_object_unref(bus_);
        bus_ = nullptr;
    }
    if (sni_node_) { g_dbus_node_info_unref(sni_node_); sni_node_ = nullptr; }
    if (menu_node_) { g_dbus_node_info_unref(menu_node_); menu_node_ = nullptr; }
}

void TrayIcon::register_with_watcher() {
    if (!bus_) return;
    g_dbus_connection_call(
        bus_,
        "org.kde.StatusNotifierWatcher",
        "/StatusNotifierWatcher",
        "org.kde.StatusNotifierWatcher",
        "RegisterStatusNotifierItem",
        g_variant_new("(s)", bus_name_.c_str()),
        nullptr,
        G_DBUS_CALL_FLAGS_NO_AUTO_START,
        1500, nullptr, nullptr, nullptr);
}

void TrayIcon::set_state(bool recording, const std::string& ui_lang) {
    bool rec_changed = (recording_ != recording);
    bool lang_changed = (ui_lang_ != ui_lang);
    recording_ = recording;
    ui_lang_ = ui_lang;
    if (!bus_) return;
    if (rec_changed) {
        g_dbus_connection_emit_signal(bus_, nullptr, "/StatusNotifierItem",
                                      "org.kde.StatusNotifierItem", "NewIcon", nullptr, nullptr);
        g_dbus_connection_emit_signal(bus_, nullptr, "/StatusNotifierItem",
                                      "org.kde.StatusNotifierItem", "NewToolTip", nullptr, nullptr);
    }
    if (rec_changed || lang_changed) {
        menu_revision_++;
        g_dbus_connection_emit_signal(bus_, nullptr, "/MenuBar",
                                      "com.canonical.dbusmenu", "LayoutUpdated",
                                      g_variant_new("(ui)", menu_revision_, 0), nullptr);
    }
}

GVariant* TrayIcon::build_pixmap_variant() const {
    const auto& bytes = (recording_ && !rec_argb_.empty()) ? rec_argb_ : idle_argb_;
    int w = (recording_ && rec_w_ > 0) ? rec_w_ : idle_w_;
    int h = (recording_ && rec_h_ > 0) ? rec_h_ : idle_h_;

    GVariantBuilder arr;
    g_variant_builder_init(&arr, G_VARIANT_TYPE("a(iiay)"));
    if (!bytes.empty() && w > 0 && h > 0) {
        GVariantBuilder ay;
        g_variant_builder_init(&ay, G_VARIANT_TYPE("ay"));
        for (uint8_t b : bytes) g_variant_builder_add(&ay, "y", b);
        g_variant_builder_add(&arr, "(ii@ay)", w, h, g_variant_builder_end(&ay));
    }
    return g_variant_builder_end(&arr);
}

GVariant* TrayIcon::build_tooltip_variant() const {
    const char* title = recording_ ? "MiMo ASR · 正在录音" : "MiMo ASR";
    GVariantBuilder empty_pix;
    g_variant_builder_init(&empty_pix, G_VARIANT_TYPE("a(iiay)"));
    return g_variant_new("(s@a(iiay)ss)", "", g_variant_builder_end(&empty_pix), title, "");
}

GVariant* TrayIcon::sni_get_prop(GDBusConnection*, const gchar*, const gchar*, const gchar*,
                                 const gchar* prop, GError**, gpointer user_data) {
    auto* self = static_cast<TrayIcon*>(user_data);
    std::string p(prop);
    if (p == "Category") return g_variant_new_string("ApplicationStatus");
    if (p == "Id") return g_variant_new_string("mimo-asr");
    if (p == "Title") return g_variant_new_string("MiMo ASR");
    if (p == "Status") return g_variant_new_string("Active");
    if (p == "WindowId") return g_variant_new_int32(0);
    if (p == "IconThemePath") return g_variant_new_string("");
    if (p == "Menu") return g_variant_new_object_path("/MenuBar");
    if (p == "ItemIsMenu") return g_variant_new_boolean(FALSE);
    if (p == "IconName") return g_variant_new_string("");
    if (p == "IconPixmap") return self->build_pixmap_variant();
    if (p == "OverlayIconName") return g_variant_new_string("");
    if (p == "OverlayIconPixmap") return g_variant_new("a(iiay)", nullptr);
    if (p == "AttentionIconName") return g_variant_new_string("");
    if (p == "AttentionIconPixmap") return g_variant_new("a(iiay)", nullptr);
    if (p == "AttentionMovieName") return g_variant_new_string("");
    if (p == "ToolTip") return self->build_tooltip_variant();
    return nullptr;
}

void TrayIcon::sni_method_call(GDBusConnection*, const gchar*, const gchar*, const gchar*,
                               const gchar* method, GVariant*,
                               GDBusMethodInvocation* inv, gpointer user_data) {
    auto* self = static_cast<TrayIcon*>(user_data);
    std::string m(method);
    if (m == "Activate") {
        if (self->on_open_panel) self->on_open_panel();
    } else if (m == "SecondaryActivate") {
        if (self->on_toggle_record) self->on_toggle_record();
    }
    g_dbus_method_invocation_return_value(inv, nullptr);
}

GVariant* TrayIcon::build_menu_item_props(int32_t id) const {
    bool zh = (ui_lang_ != "en");
    GVariantBuilder props;
    g_variant_builder_init(&props, G_VARIANT_TYPE("a{sv}"));
    auto add_s = [&](const char* k, const char* v) {
        g_variant_builder_add(&props, "{sv}", k, g_variant_new_string(v));
    };
    auto add_b = [&](const char* k, gboolean v) {
        g_variant_builder_add(&props, "{sv}", k, g_variant_new_boolean(v));
    };
    if (id == 0) {
        add_s("children-display", "submenu");
    } else if (id == 3 || id == 8) {
        add_s("type", "separator");
        add_b("visible", TRUE);
    } else {
        const char* label = "";
        switch (id) {
            case 1: label = zh ? "打开面板" : "Open panel"; break;
            case 2: label = zh ? "隐藏到后台" : "Hide to background"; break;
            case 4: label = recording_ ? (zh ? "结束录音" : "Stop") : (zh ? "开始录音" : "Start recording"); break;
            case 5: label = zh ? "尝试页" : "Playground"; break;
            case 6: label = zh ? "剪贴板" : "Clipboard"; break;
            case 7: label = zh ? "复制最近识别结果" : "Copy latest transcription"; break;
            case 9: label = zh ? "退出" : "Quit"; break;
        }
        add_s("label", label);
        add_b("enabled", TRUE);
        add_b("visible", TRUE);
    }
    return g_variant_builder_end(&props);
}

GVariant* TrayIcon::build_menu_layout(int32_t parent_id, int32_t depth) const {
    GVariantBuilder children;
    g_variant_builder_init(&children, G_VARIANT_TYPE("av"));
    if (parent_id == 0 && depth != 0) {
        for (int32_t id = 1; id <= 9; ++id) {
            GVariant* child_layout = build_menu_layout(id, depth > 0 ? depth - 1 : -1);
            g_variant_builder_add(&children, "v", child_layout);
        }
    }
    return g_variant_new("(i@a{sv}@av)", parent_id, build_menu_item_props(parent_id),
                         g_variant_builder_end(&children));
}

GVariant* TrayIcon::menu_get_prop(GDBusConnection*, const gchar*, const gchar*, const gchar*,
                                  const gchar* prop, GError**, gpointer) {
    std::string p(prop);
    if (p == "Version") return g_variant_new_uint32(4);
    if (p == "TextDirection") return g_variant_new_string("ltr");
    if (p == "Status") return g_variant_new_string("normal");
    if (p == "IconThemePath") {
        GVariantBuilder b;
        g_variant_builder_init(&b, G_VARIANT_TYPE("as"));
        return g_variant_builder_end(&b);
    }
    return nullptr;
}

void TrayIcon::menu_method_call(GDBusConnection*, const gchar*, const gchar*, const gchar*,
                                const gchar* method, GVariant* params,
                                GDBusMethodInvocation* inv, gpointer user_data) {
    auto* self = static_cast<TrayIcon*>(user_data);
    std::string m(method);

    if (m == "GetLayout") {
        int32_t parent_id = 0, depth = -1;
        GVariantIter* prop_iter = nullptr;
        g_variant_get(params, "(iias)", &parent_id, &depth, &prop_iter);
        if (prop_iter) g_variant_iter_free(prop_iter);
        GVariant* layout = self->build_menu_layout(parent_id, depth);
        g_dbus_method_invocation_return_value(inv, g_variant_new("(u@*)", self->menu_revision_, layout));
        return;
    }

    if (m == "GetGroupProperties") {
        GVariantIter* id_iter = nullptr;
        GVariantIter* prop_iter = nullptr;
        g_variant_get(params, "(aias)", &id_iter, &prop_iter);
        GVariantBuilder arr;
        g_variant_builder_init(&arr, G_VARIANT_TYPE("a(ia{sv})"));
        int32_t id = 0;
        while (id_iter && g_variant_iter_next(id_iter, "i", &id)) {
            g_variant_builder_add(&arr, "(i@a{sv})", id, self->build_menu_item_props(id));
        }
        if (id_iter) g_variant_iter_free(id_iter);
        if (prop_iter) g_variant_iter_free(prop_iter);
        g_dbus_method_invocation_return_value(inv, g_variant_new("(@a(ia{sv}))", g_variant_builder_end(&arr)));
        return;
    }

    if (m == "GetProperty") {
        int32_t id = 0;
        const char* name = nullptr;
        g_variant_get(params, "(i&s)", &id, &name);
        GVariant* props = self->build_menu_item_props(id);
        GVariant* found = g_variant_lookup_value(props, name ? name : "", nullptr);
        g_variant_unref(props);
        if (!found) found = g_variant_new_string("");
        g_dbus_method_invocation_return_value(inv, g_variant_new("(v)", found));
        return;
    }

    if (m == "AboutToShow") {
        g_dbus_method_invocation_return_value(inv, g_variant_new("(b)", FALSE));
        return;
    }

    if (m == "AboutToShowGroup") {
        GVariantBuilder empty1, empty2;
        g_variant_builder_init(&empty1, G_VARIANT_TYPE("ai"));
        g_variant_builder_init(&empty2, G_VARIANT_TYPE("ai"));
        g_dbus_method_invocation_return_value(inv, g_variant_new("(@ai@ai)",
            g_variant_builder_end(&empty1), g_variant_builder_end(&empty2)));
        return;
    }

    auto dispatch_click = [&](int32_t id) {
        switch (id) {
            case 1: if (self->on_open_panel) self->on_open_panel(); break;
            case 2: if (self->on_hide_panel) self->on_hide_panel(); break;
            case 4: if (self->on_toggle_record) self->on_toggle_record(); break;
            case 5: if (self->on_open_lab) self->on_open_lab(); break;
            case 6: if (self->on_open_clipboard) self->on_open_clipboard(); break;
            case 7: if (self->on_copy_latest) self->on_copy_latest(); break;
            case 9: if (self->on_quit) self->on_quit(); break;
            default: break;
        }
    };

    if (m == "Event") {
        int32_t id = 0;
        const char* ev_id = nullptr;
        GVariant* data = nullptr;
        uint32_t ts = 0;
        g_variant_get(params, "(i&svu)", &id, &ev_id, &data, &ts);
        if (data) g_variant_unref(data);
        if (ev_id && std::string(ev_id) == "clicked") dispatch_click(id);
        g_dbus_method_invocation_return_value(inv, nullptr);
        return;
    }

    if (m == "EventGroup") {
        GVariantIter* iter = nullptr;
        g_variant_get(params, "(a(isvu))", &iter);
        int32_t id = 0;
        const char* ev_id = nullptr;
        GVariant* data = nullptr;
        uint32_t ts = 0;
        while (iter && g_variant_iter_next(iter, "(i&svu)", &id, &ev_id, &data, &ts)) {
            if (ev_id && std::string(ev_id) == "clicked") dispatch_click(id);
            if (data) g_variant_unref(data);
        }
        if (iter) g_variant_iter_free(iter);
        GVariantBuilder empty;
        g_variant_builder_init(&empty, G_VARIANT_TYPE("ai"));
        g_dbus_method_invocation_return_value(inv, g_variant_new("(@ai)", g_variant_builder_end(&empty)));
        return;
    }

    g_dbus_method_invocation_return_value(inv, nullptr);
}

} // namespace mimo
