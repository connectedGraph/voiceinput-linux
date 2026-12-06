#include "ui_panel.hpp"
#include "recorder.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <malloc.h>
#include <nlohmann/json.hpp>
#include <sstream>

namespace fs = std::filesystem;

namespace mimo {

namespace {

template <typename Fn>
gulong connect_sig(gpointer obj, const char* sig, Fn fn, gpointer data = nullptr) {
    return g_signal_connect_data(
        obj, sig, reinterpret_cast<GCallback>(+fn), data, nullptr, static_cast<GConnectFlags>(0));
}

void clear_container(GtkWidget* box) {
    GList* children = gtk_container_get_children(GTK_CONTAINER(box));
    for (GList* l = children; l != nullptr; l = l->next) {
        gtk_widget_destroy(GTK_WIDGET(l->data));
    }
    g_list_free(children);
}

void set_class(GtkWidget* w, const char* cls, bool on) {
    if (!w) return;
    GtkStyleContext* ctx = gtk_widget_get_style_context(w);
    if (on) gtk_style_context_add_class(ctx, cls);
    else gtk_style_context_remove_class(ctx, cls);
}

GtkWidget* make_label(const char* text, const char* cls = nullptr, double xalign = 0.0) {
    GtkWidget* l = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(l), static_cast<gfloat>(xalign));
    if (cls) set_class(l, cls, true);
    return l;
}

void rounded_rect(cairo_t* cr, double x, double y, double w, double h, double r) {
    r = std::min(r, std::min(w, h) * 0.5);
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -G_PI_2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI_2);
    cairo_arc(cr, x + r, y + h - r, r, G_PI_2, G_PI);
    cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI_2);
    cairo_close_path(cr);
}

std::string make_valid_utf8(const std::string& s) {
    if (s.empty()) return s;
    gchar* valid = g_utf8_make_valid(s.data(), static_cast<gssize>(s.size()));
    std::string out = valid ? valid : "";
    g_free(valid);
    return out;
}

std::string truncate_utf8_bytes(const std::string& s, size_t max_bytes, const char* suffix = "") {
    std::string clean = make_valid_utf8(s);
    if (clean.size() <= max_bytes) return clean;
    const char* p = clean.c_str();
    const char* end = p + max_bytes;
    const char* cur = p;
    while (cur < end) {
        const char* next = g_utf8_next_char(cur);
        if (next > end) break;
        cur = next;
    }
    return clean.substr(0, static_cast<size_t>(cur - p)) + (suffix ? suffix : "");
}

std::string format_bytes(size_t b) {
    char buf[32];
    if (b < 1024) {
        std::snprintf(buf, sizeof(buf), "%zu B", b);
    } else if (b < 1024 * 1024) {
        std::snprintf(buf, sizeof(buf), "%.1f KB", static_cast<double>(b) / 1024.0);
    } else {
        std::snprintf(buf, sizeof(buf), "%.1f MB", static_cast<double>(b) / (1024.0 * 1024.0));
    }
    return buf;
}

std::string build_panel_css(bool light) {
    // Pure ink-black / pure-white + warm-amber tokens — zero grey tokens, zero gradients
    std::string bg = light ? "#FFFFFF" : "#090807";
    std::string ink = light ? "#17120C" : "#FAF6EE";
    std::string ink2 = light ? "rgba(23,18,12,0.74)" : "rgba(250,246,238,0.74)";
    std::string ink3 = light ? "rgba(23,18,12,0.54)" : "rgba(250,246,238,0.50)";
    std::string line = light ? "rgba(23,18,12,0.09)" : "rgba(250,246,238,0.09)";
    std::string line2 = light ? "rgba(23,18,12,0.17)" : "rgba(250,246,238,0.17)";
    std::string ac = light ? "#B3671B" : "#E59F52";
    std::string acsoft = light ? "rgba(179,103,27,0.09)" : "rgba(229,159,82,0.10)";
    std::string acline = light ? "rgba(179,103,27,0.32)" : "rgba(229,159,82,0.34)";
    std::string ok = light ? "#267D58" : "#5CC492";
    std::string oksoft = light ? "rgba(38,125,88,0.10)" : "rgba(92,196,146,0.12)";
    std::string okline = light ? "rgba(38,125,88,0.34)" : "rgba(92,196,146,0.36)";
    std::string err = light ? "#BC4034" : "#E26356";
    std::string errsoft = light ? "rgba(188,64,52,0.09)" : "rgba(226,99,86,0.11)";
    std::string errline = light ? "rgba(188,64,52,0.35)" : "rgba(226,99,86,0.38)";
    std::string hover = light ? "rgba(23,18,12,0.045)" : "rgba(250,246,238,0.05)";
    std::string hover_ac = light ? "rgba(179,103,27,0.14)" : "rgba(229,159,82,0.16)";

    return R"CSS(
* {
  font-family: "Geist", "HarmonyOS Sans SC", "Alibaba PuHuiTi", "Noto Sans CJK SC", sans-serif;
  outline-style: none;
}
window.mimo-win {
  background-image: none;
  background-color: )CSS" + bg + R"CSS(;
  color: )CSS" + ink + R"CSS(;
  border: 1px solid )CSS" + line2 + R"CSS(;
}
window.mimo-win > .titlebar,
.tbar {
  background-image: none;
  background-color: )CSS" + bg + R"CSS(;
  box-shadow: none;
  border: none;
  border-bottom: 1px solid )CSS" + line + R"CSS(;
  padding: 8px 12px 8px 18px;
}
.brand-name { font-weight: 600; font-size: 13.5px; color: )CSS" + ink + R"CSS(; }
.brand-ver { font-size: 11px; color: )CSS" + ink3 + R"CSS(; }
.brand-ver.toast { color: )CSS" + ac + R"CSS(; }

.icon-btn {
  background-image: none;
  background-color: transparent;
  border: 1px solid transparent;
  box-shadow: none;
  border-radius: 999px;
  min-width: 28px;
  min-height: 28px;
  padding: 0;
  color: )CSS" + ink3 + R"CSS(;
}
.icon-btn:hover {
  background-color: )CSS" + hover + R"CSS(;
  border-color: )CSS" + line + R"CSS(;
  color: )CSS" + ink + R"CSS(;
}
.icon-btn.bordered {
  border-color: )CSS" + line + R"CSS(;
  color: )CSS" + ink2 + R"CSS(;
}
.icon-btn.bordered:hover {
  border-color: )CSS" + line2 + R"CSS(;
  color: )CSS" + ink + R"CSS(;
}
.icon-btn.accent {
  background-color: )CSS" + acsoft + R"CSS(;
  border-color: )CSS" + acline + R"CSS(;
  color: )CSS" + ac + R"CSS(;
}
.icon-btn.accent:hover {
  background-color: )CSS" + hover_ac + R"CSS(;
  border-color: )CSS" + ac + R"CSS(;
}
.icon-btn.ok {
  background-color: )CSS" + oksoft + R"CSS(;
  border-color: )CSS" + okline + R"CSS(;
  color: )CSS" + ok + R"CSS(;
}
.icon-btn.danger:hover,
.icon-btn.confirming {
  background-color: )CSS" + errsoft + R"CSS(;
  border-color: )CSS" + errline + R"CSS(;
  color: )CSS" + err + R"CSS(;
}
.icon-btn:disabled { opacity: 0.35; }

.lang-btn {
  background-image: none;
  background-color: transparent;
  border: 1px solid transparent;
  box-shadow: none;
  border-radius: 999px;
  padding: 3px 8px;
  min-height: 26px;
  color: )CSS" + ink3 + R"CSS(;
  font-size: 11px;
}
.lang-btn:hover {
  background-color: )CSS" + hover + R"CSS(;
  border-color: )CSS" + line + R"CSS(;
  color: )CSS" + ink + R"CSS(;
}

.wbtn {
  background-image: none;
  background-color: transparent;
  border: none;
  box-shadow: none;
  color: )CSS" + ink3 + R"CSS(;
  border-radius: 999px;
  min-width: 28px;
  min-height: 28px;
  padding: 0;
}
.wbtn:hover { background-color: )CSS" + hover + R"CSS(; color: )CSS" + ink + R"CSS(; }
.wbtn.close:hover { background-color: )CSS" + err + R"CSS(; color: #FFFFFF; }

.rail {
  background-color: )CSS" + bg + R"CSS(;
  border-right: 1px solid )CSS" + line + R"CSS(;
  padding: 14px 10px;
}
.nav-btn {
  background-image: none;
  background-color: transparent;
  border: 1px solid transparent;
  box-shadow: none;
  border-radius: 11px;
  min-width: 38px;
  min-height: 38px;
  padding: 0;
  color: )CSS" + ink3 + R"CSS(;
}
.nav-btn:hover { background-color: )CSS" + hover + R"CSS(; color: )CSS" + ink2 + R"CSS(; }
.nav-btn.on {
  background-color: )CSS" + acsoft + R"CSS(;
  border-color: )CSS" + acline + R"CSS(;
  color: )CSS" + ac + R"CSS(;
}

.page-wrap { padding: 20px 26px 22px 26px; }
.h1 { font-size: 18px; font-weight: 600; color: )CSS" + ink + R"CSS(; }
.sub { font-size: 12px; color: )CSS" + ink3 + R"CSS(; margin-top: 3px; }

.hero {
  background-image: none;
  background-color: )CSS" + acsoft + R"CSS(;
  border: 1px solid )CSS" + acline + R"CSS(;
  border-radius: 13px;
  padding: 14px 18px;
}
.hero.err {
  background-color: )CSS" + errsoft + R"CSS(;
  border-color: )CSS" + errline + R"CSS(;
}
.hero-title { font-size: 15px; font-weight: 600; color: )CSS" + ink + R"CSS(; }
.hero-sub { font-size: 12px; color: )CSS" + ink2 + R"CSS(; margin-top: 2px; }
.hero-hint { font-size: 11px; color: )CSS" + ink3 + R"CSS(; margin-top: 2px; }

.ghost-trigger {
  background-image: none;
  background-color: transparent;
  border: 1px solid transparent;
  box-shadow: none;
  border-radius: 9px;
  padding: 3px 6px;
}
.ghost-trigger:hover {
  background-color: )CSS" + hover + R"CSS(;
  border-color: )CSS" + line + R"CSS(;
}
.ghost-trigger.capturing {
  background-color: )CSS" + acsoft + R"CSS(;
  border-color: )CSS" + acline + R"CSS(;
}
.kbd {
  background-image: none;
  background-color: )CSS" + bg + R"CSS(;
  border: 1px solid )CSS" + line2 + R"CSS(;
  border-radius: 6.5px;
  padding: 3px 8px;
  font-size: 11px;
  font-weight: 500;
  color: )CSS" + ink + R"CSS(;
}
.kbd-plus { color: )CSS" + ink3 + R"CSS(; font-size: 11px; }

.metrics-strip {
  background-color: )CSS" + bg + R"CSS(;
  border: 1px solid )CSS" + line + R"CSS(;
  border-radius: 11px;
  padding: 10px 0;
}
.metric-cell {
  padding: 0 18px;
  border-right: 1px solid )CSS" + line + R"CSS(;
}
.metric-cell.last { border-right: none; }
.metric-val {
  font-family: "Geist Mono", "Fira Mono", monospace;
  font-size: 18px;
  font-weight: 600;
  color: )CSS" + ink + R"CSS(;
}
.metric-lbl { font-size: 11px; color: )CSS" + ink3 + R"CSS(; margin-top: 2px; }

.pane {
  background-color: )CSS" + bg + R"CSS(;
  border: 1px solid )CSS" + line + R"CSS(;
  border-radius: 13px;
}
.pane-head {
  padding: 9px 12px 9px 14px;
  border-bottom: 1px solid )CSS" + line + R"CSS(;
}
.pane-title { font-size: 11.5px; font-weight: 600; color: )CSS" + ink2 + R"CSS(; letter-spacing: 0.3px; }
.pane-quota {
  font-family: "Geist Mono", "Fira Mono", monospace;
  font-size: 10.5px;
  color: )CSS" + ink3 + R"CSS(;
}
.pane-body { padding: 4px 8px; }

.card {
  background-color: )CSS" + bg + R"CSS(;
  border: 1px solid )CSS" + line + R"CSS(;
  border-radius: 13px;
  padding: 12px 16px;
}
.sect-title { font-size: 11px; font-weight: 600; color: )CSS" + ink3 + R"CSS(; letter-spacing: 0.6px; }
.rec-row {
  padding: 8px 6px;
  border-bottom: 1px solid )CSS" + line + R"CSS(;
}
.rec-row.last { border-bottom: none; }
.rec-time {
  font-family: "Geist Mono", "Fira Mono", monospace;
  font-size: 10.5px;
  color: )CSS" + ink3 + R"CSS(;
}
.rec-dur {
  font-family: "Geist Mono", "Fira Mono", monospace;
  font-size: 9.5px;
  color: )CSS" + ink3 + R"CSS(;
}
.rec-text { font-size: 12px; color: )CSS" + ink2 + R"CSS(; }

.clip-badge {
  border: 1px solid )CSS" + line + R"CSS(;
  border-radius: 8px;
  min-width: 34px;
  min-height: 34px;
  color: )CSS" + ink3 + R"CSS(;
}
.clip-badge.img {
  background-color: )CSS" + acsoft + R"CSS(;
  border-color: )CSS" + acline + R"CSS(;
  color: )CSS" + ac + R"CSS(;
}
.clip-sub {
  font-family: "Geist Mono", "Fira Mono", monospace;
  font-size: 10px;
  color: )CSS" + ink3 + R"CSS(;
}

.notice {
  background-color: )CSS" + errsoft + R"CSS(;
  border: 1px solid )CSS" + errline + R"CSS(;
  border-radius: 10px;
  padding: 10px 14px;
  color: )CSS" + err + R"CSS(;
  font-size: 11.5px;
}

.out-box {
  background-color: )CSS" + bg + R"CSS(;
  border: 1px solid )CSS" + line + R"CSS(;
  border-radius: 13px;
  padding: 14px 18px 12px 18px;
}
.out-txt { font-size: 14px; color: )CSS" + ink + R"CSS(; }
.out-txt.ph { font-size: 13px; color: )CSS" + ink3 + R"CSS(; }
.out-foot {
  padding-top: 8px;
  border-top: 1px solid )CSS" + line + R"CSS(;
}
.out-meta { font-size: 11px; color: )CSS" + ink3 + R"CSS(; }

.choice-ic {
  background-image: none;
  background-color: transparent;
  border: 1px solid transparent;
  box-shadow: none;
  border-radius: 8px;
  min-width: 30px;
  min-height: 28px;
  padding: 0;
  color: )CSS" + ink3 + R"CSS(;
}
.choice-ic:hover {
  background-color: )CSS" + hover + R"CSS(;
  border-color: )CSS" + line + R"CSS(;
  color: )CSS" + ink + R"CSS(;
}
.choice-ic.on {
  background-color: )CSS" + acsoft + R"CSS(;
  border-color: )CSS" + acline + R"CSS(;
  color: )CSS" + ac + R"CSS(;
}
.choice-cap { font-size: 11.5px; color: )CSS" + ink2 + R"CSS(; }

.inp {
  background-image: none;
  background-color: )CSS" + bg + R"CSS(;
  color: )CSS" + ink + R"CSS(;
  border: 1px solid )CSS" + line2 + R"CSS(;
  border-radius: 9px;
  padding: 6px 11px;
  font-size: 12px;
  min-height: 30px;
  caret-color: )CSS" + ac + R"CSS(;
}
.inp.has-trail { padding-right: 34px; }
.inp:focus { border-color: )CSS" + ac + R"CSS(; }

.set-row {
  padding: 10px 0;
  border-bottom: 1px solid )CSS" + line + R"CSS(;
}
.set-row.last { border-bottom: none; padding-bottom: 2px; }
.set-k { font-size: 12.5px; font-weight: 500; color: )CSS" + ink + R"CSS(; }
.set-d { font-size: 11.5px; color: )CSS" + ink3 + R"CSS(; margin-top: 2px; }

.env-lbl {
  font-family: "Geist Mono", "Fira Mono", monospace;
  font-size: 11px;
  color: )CSS" + ink2 + R"CSS(;
}
.mono { font-family: "Geist Mono", "Fira Mono", monospace; }

.tx-ok { color: )CSS" + ok + R"CSS(; }
.tx-err { color: )CSS" + err + R"CSS(; }
.tx-ac { color: )CSS" + ac + R"CSS(; }
.tx-muted { color: )CSS" + ink3 + R"CSS(; }
.tx-warn { color: )CSS" + ac + R"CSS(; }

scrolledwindow overshoot, scrolledwindow undershoot { background: none; }
scrollbar slider {
  background-color: )CSS" + line2 + R"CSS(;
  border-radius: 99px;
  min-width: 5px;
}
)CSS";
}

std::string gdk_key_to_name(guint keyval, guint16 hardware_keycode) {
    switch (keyval) {
        case GDK_KEY_Control_L: case GDK_KEY_Control_R: return "Ctrl";
        case GDK_KEY_Super_L: case GDK_KEY_Super_R: case GDK_KEY_Meta_L: case GDK_KEY_Meta_R: return "Super";
        case GDK_KEY_Alt_L: case GDK_KEY_Alt_R: return "Alt";
        case GDK_KEY_Shift_L: case GDK_KEY_Shift_R: return "Shift";
        case GDK_KEY_space: return "Space";
        case GDK_KEY_Return: case GDK_KEY_KP_Enter: return "Enter";
        case GDK_KEY_Escape: return "Escape";
        case GDK_KEY_Tab: case GDK_KEY_ISO_Left_Tab: return "Tab";
        case GDK_KEY_BackSpace: return "Backspace";
        case GDK_KEY_Up: return "Up"; case GDK_KEY_Down: return "Down";
        case GDK_KEY_Left: return "Left"; case GDK_KEY_Right: return "Right";
        case GDK_KEY_Home: return "Home"; case GDK_KEY_End: return "End";
        case GDK_KEY_Page_Up: return "PageUp"; case GDK_KEY_Page_Down: return "PageDown";
        case GDK_KEY_Insert: return "Insert"; case GDK_KEY_Delete: return "Delete";
        case GDK_KEY_F1: return "F1"; case GDK_KEY_F2: return "F2"; case GDK_KEY_F3: return "F3";
        case GDK_KEY_F4: return "F4"; case GDK_KEY_F5: return "F5"; case GDK_KEY_F6: return "F6";
        case GDK_KEY_F7: return "F7"; case GDK_KEY_F8: return "F8"; case GDK_KEY_F9: return "F9";
        case GDK_KEY_F10: return "F10"; case GDK_KEY_F11: return "F11"; case GDK_KEY_F12: return "F12";
        default: break;
    }
    if (keyval >= 'a' && keyval <= 'z') return std::string(1, static_cast<char>(keyval - 'a' + 'A'));
    if (keyval >= 'A' && keyval <= 'Z') return std::string(1, static_cast<char>(keyval));
    if (keyval >= '0' && keyval <= '9') return std::string(1, static_cast<char>(keyval));
    if (hardware_keycode >= 8) {
        if (const char* evname = evdev_code_to_name(static_cast<uint16_t>(hardware_keycode - 8))) {
            return std::string(evname);
        }
    }
    return {};
}

struct SwitchWidget {
    GtkWidget* area;
    bool on = false;
    std::function<void(bool)> on_toggle;
};

GtkWidget* create_toggle_switch(bool initial, std::function<void(bool)> on_toggle, const bool* light_ptr) {
    GtkWidget* da = gtk_drawing_area_new();
    gtk_widget_set_size_request(da, 40, 24);
    gtk_widget_add_events(da, GDK_BUTTON_PRESS_MASK);
    auto* state = new SwitchWidget{da, initial, std::move(on_toggle)};
    g_object_set_data_full(G_OBJECT(da), "mimo-sw", state, +[](gpointer p) { delete static_cast<SwitchWidget*>(p); });
    g_object_set_data(G_OBJECT(da), "mimo-light-ptr", const_cast<bool*>(light_ptr));

    connect_sig(da, "draw", +[](GtkWidget* w, cairo_t* cr, gpointer) -> gboolean {
        auto* sw = static_cast<SwitchWidget*>(g_object_get_data(G_OBJECT(w), "mimo-sw"));
        bool light = *static_cast<const bool*>(g_object_get_data(G_OBJECT(w), "mimo-light-ptr"));
        double ac_r = light ? 0.702 : 0.898, ac_g = light ? 0.404 : 0.624, ac_b = light ? 0.106 : 0.322;
        double ink_r = light ? 0.090 : 0.980, ink_g = light ? 0.071 : 0.965, ink_b = light ? 0.047 : 0.933;

        rounded_rect(cr, 0.5, 0.5, 39, 23, 11.5);
        if (sw->on) {
            cairo_set_source_rgba(cr, ac_r, ac_g, ac_b, light ? 0.09 : 0.10);
            cairo_fill_preserve(cr);
            cairo_set_source_rgba(cr, ac_r, ac_g, ac_b, 0.34);
        } else {
            cairo_set_source_rgba(cr, ink_r, ink_g, ink_b, 0.17);
        }
        cairo_set_line_width(cr, 1.0);
        cairo_stroke(cr);

        double cx = sw->on ? 27.5 : 12.5;
        if (sw->on) {
            cairo_set_source_rgb(cr, ac_r, ac_g, ac_b);
        } else {
            cairo_set_source_rgba(cr, ink_r, ink_g, ink_b, light ? 0.54 : 0.50);
        }
        cairo_arc(cr, cx, 12.0, 7.5, 0, 2 * G_PI);
        cairo_fill(cr);
        return TRUE;
    }, nullptr);

    connect_sig(da, "button-press-event", +[](GtkWidget* w, GdkEventButton* ev, gpointer) -> gboolean {
        if (ev->button != 1) return FALSE;
        auto* sw = static_cast<SwitchWidget*>(g_object_get_data(G_OBJECT(w), "mimo-sw"));
        sw->on = !sw->on;
        gtk_widget_queue_draw(w);
        if (sw->on_toggle) sw->on_toggle(sw->on);
        return TRUE;
    }, nullptr);
    return da;
}

void set_toggle_switch(GtkWidget* da, bool on) {
    if (!da) return;
    auto* sw = static_cast<SwitchWidget*>(g_object_get_data(G_OBJECT(da), "mimo-sw"));
    if (sw) {
        sw->on = on;
        gtk_widget_queue_draw(da);
    }
}

GtkWidget* make_cairo_icon(int size, std::function<void(cairo_t*, double r, double g, double b)> draw_fn) {
    GtkWidget* da = gtk_drawing_area_new();
    gtk_widget_set_size_request(da, size, size);
    gtk_widget_set_halign(da, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(da, GTK_ALIGN_CENTER);
    auto* fn = new std::function<void(cairo_t*, double, double, double)>(std::move(draw_fn));
    g_object_set_data_full(G_OBJECT(da), "mimo-icon-fn", fn, +[](gpointer p) {
        delete static_cast<std::function<void(cairo_t*, double, double, double)>*>(p);
    });
    connect_sig(da, "draw", +[](GtkWidget* w, cairo_t* cr, gpointer) -> gboolean {
        auto* fn = static_cast<std::function<void(cairo_t*, double, double, double)>*>(
            g_object_get_data(G_OBJECT(w), "mimo-icon-fn"));
        GtkStyleContext* ctx = gtk_widget_get_style_context(w);
        GdkRGBA col{};
        gtk_style_context_get_color(ctx, gtk_style_context_get_state(ctx), &col);
        if (fn) (*fn)(cr, col.red, col.green, col.blue);
        return TRUE;
    }, nullptr);
    return da;
}

void draw_copy_glyph(cairo_t* cr, double s, double r, double g, double b) {
    cairo_set_source_rgb(cr, r, g, b);
    cairo_set_line_width(cr, 1.45);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    double k = s / 16.0;
    rounded_rect(cr, 5.5 * k, 5.5 * k, 8.2 * k, 8.2 * k, 1.6 * k);
    cairo_stroke(cr);
    cairo_move_to(cr, 4.0 * k, 10.5 * k);
    cairo_line_to(cr, 2.8 * k, 10.5 * k);
    cairo_line_to(cr, 2.8 * k, 2.8 * k);
    cairo_line_to(cr, 10.5 * k, 2.8 * k);
    cairo_line_to(cr, 10.5 * k, 4.0 * k);
    cairo_stroke(cr);
}

void draw_check_glyph(cairo_t* cr, double s, double r, double g, double b) {
    cairo_set_source_rgb(cr, r, g, b);
    cairo_set_line_width(cr, 1.8);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    double k = s / 16.0;
    cairo_move_to(cr, 3.0 * k, 8.5 * k);
    cairo_line_to(cr, 6.5 * k, 12.0 * k);
    cairo_line_to(cr, 13.0 * k, 4.5 * k);
    cairo_stroke(cr);
}

void draw_trash_glyph(cairo_t* cr, double s, double r, double g, double b) {
    cairo_set_source_rgb(cr, r, g, b);
    cairo_set_line_width(cr, 1.45);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    double k = s / 16.0;
    cairo_move_to(cr, 2.5 * k, 4.5 * k);
    cairo_line_to(cr, 13.5 * k, 4.5 * k);
    cairo_move_to(cr, 5.8 * k, 4.5 * k);
    cairo_line_to(cr, 5.8 * k, 2.5 * k);
    cairo_line_to(cr, 10.2 * k, 2.5 * k);
    cairo_line_to(cr, 10.2 * k, 4.5 * k);
    cairo_stroke(cr);
    rounded_rect(cr, 3.8 * k, 4.5 * k, 8.4 * k, 9.2 * k, 1.4 * k);
    cairo_stroke(cr);
}

void draw_image_glyph(cairo_t* cr, double s, double r, double g, double b) {
    cairo_set_source_rgb(cr, r, g, b);
    cairo_set_line_width(cr, 1.45);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    double k = s / 16.0;
    rounded_rect(cr, 2.2 * k, 2.2 * k, 11.6 * k, 11.6 * k, 2.0 * k);
    cairo_stroke(cr);
    cairo_arc(cr, 5.6 * k, 5.8 * k, 1.1 * k, 0, 2 * G_PI);
    cairo_fill(cr);
    cairo_move_to(cr, 3.2 * k, 12.6 * k);
    cairo_line_to(cr, 7.2 * k, 8.6 * k);
    cairo_line_to(cr, 9.6 * k, 10.8 * k);
    cairo_line_to(cr, 11.2 * k, 9.2 * k);
    cairo_line_to(cr, 13.6 * k, 12.6 * k);
    cairo_stroke(cr);
}

void draw_link_glyph(cairo_t* cr, double s, double r, double g, double b) {
    cairo_set_source_rgb(cr, r, g, b);
    cairo_set_line_width(cr, 1.45);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    double k = s / 16.0;
    cairo_move_to(cr, 6.8 * k, 9.2 * k);
    cairo_line_to(cr, 9.2 * k, 6.8 * k);
    cairo_stroke(cr);
    cairo_arc(cr, 5.0 * k, 11.0 * k, 2.6 * k, 0.25 * G_PI, 1.25 * G_PI);
    cairo_stroke(cr);
    cairo_arc(cr, 11.0 * k, 5.0 * k, 2.6 * k, 1.25 * G_PI, 2.25 * G_PI);
    cairo_stroke(cr);
}

void draw_power_glyph(cairo_t* cr, double s, double r, double g, double b) {
    cairo_set_source_rgb(cr, r, g, b);
    cairo_set_line_width(cr, 1.5);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    double k = s / 16.0;
    cairo_arc(cr, 8.0 * k, 8.5 * k, 5.0 * k, -0.32 * G_PI, 1.32 * G_PI);
    cairo_stroke(cr);
    cairo_move_to(cr, 8.0 * k, 2.2 * k);
    cairo_line_to(cr, 8.0 * k, 7.5 * k);
    cairo_stroke(cr);
}

struct CopyBtnState {
    bool ok = false;
    guint timer_id = 0;
    std::function<void()> on_click;
};

GtkWidget* make_copy_icon_button(int icon_size, const char* tip, std::function<void()> on_click) {
    GtkWidget* btn = gtk_button_new();
    set_class(btn, "icon-btn", true);
    gtk_widget_set_tooltip_text(btn, tip);
    auto* st = new CopyBtnState{false, 0, std::move(on_click)};
    g_object_set_data_full(G_OBJECT(btn), "mimo-cpst", st, +[](gpointer p) {
        auto* s = static_cast<CopyBtnState*>(p);
        if (s->timer_id) g_source_remove(s->timer_id);
        delete s;
    });

    GtkWidget* ic = make_cairo_icon(icon_size, [btn, icon_size](cairo_t* cr, double r, double g, double b) {
        auto* st = static_cast<CopyBtnState*>(g_object_get_data(G_OBJECT(btn), "mimo-cpst"));
        if (st && st->ok) draw_check_glyph(cr, icon_size, r, g, b);
        else draw_copy_glyph(cr, icon_size, r, g, b);
    });
    gtk_container_add(GTK_CONTAINER(btn), ic);

    connect_sig(btn, "clicked", +[](GtkWidget* b, gpointer) {
        auto* st = static_cast<CopyBtnState*>(g_object_get_data(G_OBJECT(b), "mimo-cpst"));
        if (!st) return;
        if (st->on_click) st->on_click();
        st->ok = true;
        set_class(b, "ok", true);
        gtk_widget_queue_draw(b);
        if (st->timer_id) g_source_remove(st->timer_id);
        st->timer_id = g_timeout_add(1300, +[](gpointer ud) -> gboolean {
            GtkWidget* bw = GTK_WIDGET(ud);
            auto* s = static_cast<CopyBtnState*>(g_object_get_data(G_OBJECT(bw), "mimo-cpst"));
            if (s) {
                s->timer_id = 0;
                s->ok = false;
                set_class(bw, "ok", false);
                gtk_widget_queue_draw(bw);
            }
            return G_SOURCE_REMOVE;
        }, b);
    }, nullptr);

    return btn;
}

struct ConfirmBtnState {
    bool armed = false;
    guint timer_id = 0;
    std::string orig_tip;
    std::string confirm_tip;
    std::function<void()> on_confirm;
};

GtkWidget* make_confirm_icon_button(int icon_size,
                                    const char* orig_tip,
                                    const char* confirm_tip,
                                    std::function<void(cairo_t*, double, double, double)> draw_fn,
                                    std::function<void()> on_confirm) {
    GtkWidget* btn = gtk_button_new();
    set_class(btn, "icon-btn", true);
    set_class(btn, "danger", true);
    gtk_widget_set_tooltip_text(btn, orig_tip);
    gtk_container_add(GTK_CONTAINER(btn), make_cairo_icon(icon_size, std::move(draw_fn)));

    auto* st = new ConfirmBtnState{false, 0, orig_tip, confirm_tip, std::move(on_confirm)};
    g_object_set_data_full(G_OBJECT(btn), "mimo-cfst", st, +[](gpointer p) {
        auto* s = static_cast<ConfirmBtnState*>(p);
        if (s->timer_id) g_source_remove(s->timer_id);
        delete s;
    });

    connect_sig(btn, "clicked", +[](GtkWidget* b, gpointer) {
        auto* st = static_cast<ConfirmBtnState*>(g_object_get_data(G_OBJECT(b), "mimo-cfst"));
        if (!st) return;
        if (st->armed) {
            if (st->timer_id) { g_source_remove(st->timer_id); st->timer_id = 0; }
            st->armed = false;
            set_class(b, "confirming", false);
            gtk_widget_set_tooltip_text(b, st->orig_tip.c_str());
            if (st->on_confirm) st->on_confirm();
            return;
        }
        st->armed = true;
        set_class(b, "confirming", true);
        gtk_widget_set_tooltip_text(b, st->confirm_tip.c_str());
        if (st->timer_id) g_source_remove(st->timer_id);
        st->timer_id = g_timeout_add(2400, +[](gpointer ud) -> gboolean {
            GtkWidget* bw = GTK_WIDGET(ud);
            auto* s = static_cast<ConfirmBtnState*>(g_object_get_data(G_OBJECT(bw), "mimo-cfst"));
            if (s) {
                s->timer_id = 0;
                s->armed = false;
                set_class(bw, "confirming", false);
                gtk_widget_set_tooltip_text(bw, s->orig_tip.c_str());
            }
            return G_SOURCE_REMOVE;
        }, b);
    }, nullptr);

    return btn;
}

} // namespace

MainPanel::MainPanel(Callbacks cb) : cb_(std::move(cb)) {}

MainPanel::~MainPanel() {
    hide_and_destroy();
}

bool MainPanel::resolve_light_theme(const std::string& theme) const {
    if (theme == "light") return true;
    if (theme == "dark") return false;
    GtkSettings* s = gtk_settings_get_default();
    gboolean prefer_dark = FALSE;
    if (s) g_object_get(s, "gtk-application-prefer-dark-theme", &prefer_dark, nullptr);
    return !prefer_dark;
}

void MainPanel::apply_css(const std::string& theme) {
    light_theme_ = resolve_light_theme(theme);
    if (!css_provider_) css_provider_ = gtk_css_provider_new();
    std::string css = build_panel_css(light_theme_);
    gtk_css_provider_load_from_data(css_provider_, css.c_str(), static_cast<gssize>(css.size()), nullptr);
    if (window_) {
        gtk_style_context_add_provider_for_screen(
            gtk_widget_get_screen(window_),
            GTK_STYLE_PROVIDER(css_provider_),
            GTK_STYLE_PROVIDER_PRIORITY_USER);
        if (theme_toggle_btn_) {
            gtk_widget_set_tooltip_text(theme_toggle_btn_,
                light_theme_ ? (zh_ ? "切换夜间模式" : "Switch to dark mode")
                             : (zh_ ? "切换日间模式" : "Switch to light mode"));
        }
        gtk_widget_queue_draw(window_);
    }
}

void MainPanel::show_toast(const std::string& msg) {
    if (!window_ || !brand_ver_lbl_) return;
    if (toast_timer_id_) {
        g_source_remove(toast_timer_id_);
        toast_timer_id_ = 0;
    }
    std::string s = "· " + msg;
    gtk_label_set_text(GTK_LABEL(brand_ver_lbl_), s.c_str());
    set_class(brand_ver_lbl_, "toast", true);
    toast_timer_id_ = g_timeout_add(1600, +[](gpointer ud) -> gboolean {
        auto* self = static_cast<MainPanel*>(ud);
        self->toast_timer_id_ = 0;
        if (self->brand_ver_lbl_) {
            gtk_label_set_text(GTK_LABEL(self->brand_ver_lbl_), "v2.0");
            set_class(self->brand_ver_lbl_, "toast", false);
        }
        return G_SOURCE_REMOVE;
    }, this);
}

void MainPanel::show(const std::string& page) {
    bool created = (window_ == nullptr);
    if (created) build_window();
    if (!page.empty()) active_page_ = (page == "clipboard") ? "home" : page;
    populate_from_config();
    state_ = cb_.get_state ? cb_.get_state() : AppState{};
    hk_status_ = cb_.get_hotkey_status ? cb_.get_hotkey_status() : HotkeyStatus{};
    sync_state_views(true);
    sync_hotkey_status_view();
    sync_env_view();
    navigate_to(active_page_);

    gtk_window_deiconify(GTK_WINDOW(window_));
    gtk_widget_show_all(window_);
    if (!hk_status_.permission_error.empty() && !hk_status_.ready) {
        gtk_widget_show(perm_notice_lbl_);
    } else {
        gtk_widget_hide(perm_notice_lbl_);
    }
    gtk_window_present(GTK_WINDOW(window_));
    update_anim_timer();
}

void MainPanel::hide_and_destroy() {
    stop_replay();
    if (toast_timer_id_) { g_source_remove(toast_timer_id_); toast_timer_id_ = 0; }
    if (anim_timer_id_) { g_source_remove(anim_timer_id_); anim_timer_id_ = 0; }
    if (key_save_timer_id_) {
        g_source_remove(key_save_timer_id_);
        key_save_timer_id_ = 0;
        if (window_ && in_key_ && cb_.save_config) {
            const char* val = gtk_entry_get_text(GTK_ENTRY(in_key_));
            cb_.save_config(nlohmann::json({{"apiKey", val ? val : ""}}).dump());
        }
    }
    if (window_ && cb_.save_config) {
        if (in_url_ && in_model_) {
            const char* u = gtk_entry_get_text(GTK_ENTRY(in_url_));
            const char* m = gtk_entry_get_text(GTK_ENTRY(in_model_));
            cb_.save_config(nlohmann::json({
                {"baseUrl", u ? u : ""},
                {"model", m ? m : ""}
            }).dump());
        }
    }
    if (window_) {
        clear_clipboard_widgets();
        if (css_provider_) {
            gtk_style_context_remove_provider_for_screen(
                gtk_widget_get_screen(window_), GTK_STYLE_PROVIDER(css_provider_));
            g_object_unref(css_provider_);
            css_provider_ = nullptr;
        }
        gtk_widget_destroy(window_);
        window_ = nullptr;
        stack_ = nullptr;
        btn_replay_ = nullptr;
        btn_replay_ic_ = nullptr;
        orb_area_ = nullptr;
        mic_area_ = nullptr;
        wave_area_ = nullptr;
        svc_dot_ = nullptr;
        svc_dot_btn_ = nullptr;
        theme_toggle_btn_ = nullptr;
        theme_icon_da_ = nullptr;
        lang_code_lbl_ = nullptr;
        brand_ver_lbl_ = nullptr;
        clip_list_box_ = nullptr;
        clip_quota_lbl_ = nullptr;
        rec_list_box_ = nullptr;
        perm_notice_lbl_ = nullptr;
        env_msg_lbl_ = nullptr;
        in_key_ = nullptr;
        in_url_ = nullptr;
        in_model_ = nullptr;
        sw_auto_theme_ = nullptr;
        asr_lang_cap_ = nullptr;
        inject_cap_ = nullptr;
        pos_cap_ = nullptr;
    }
    capturing_keys_ = false;
    lab_held_ = false;
    malloc_trim(0);
}

void MainPanel::navigate_to(const std::string& page) {
    std::string target = (page == "clipboard") ? "home" : page;
    if (target != "home" && target != "lab" && target != "settings") target = "home";
    active_page_ = target;
    if (!window_ || !stack_) return;
    gtk_stack_set_visible_child_name(GTK_STACK(stack_), target.c_str());
    set_class(nav_home_, "on", target == "home");
    set_class(nav_lab_, "on", target == "lab");
    set_class(nav_settings_, "on", target == "settings");

    if (target == "home") populate_clipboard_list();
    else clear_clipboard_widgets();
}

void MainPanel::update_state(const AppState& st) {
    state_ = st;
    if (!window_) return;
    if (!st.theme.empty() && resolve_light_theme(st.theme) != light_theme_) {
        apply_css(st.theme);
    }
    sync_state_views(false);
    update_anim_timer();
}

void MainPanel::update_history() {
    if (!window_) return;
    sync_history_view();
}

void MainPanel::update_hotkey_status(const HotkeyStatus& st) {
    hk_status_ = st;
    if (!window_) return;
    sync_hotkey_status_view();
}

void MainPanel::refresh_clipboard_if_visible() {
    if (window_ && active_page_ == "home") {
        populate_clipboard_list();
    }
}

void MainPanel::build_window() {
    auto cfg = cb_.get_config ? cb_.get_config() : AppConfig{};
    zh_ = (cfg.ui_lang != "en");

    window_ = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(window_), "MiMo ASR");
    gtk_window_set_default_size(GTK_WINDOW(window_), 900, 620);
    gtk_widget_set_size_request(window_, 680, 460);
    gtk_window_set_position(GTK_WINDOW(window_), GTK_WIN_POS_CENTER);
    set_class(window_, "mimo-win", true);

    gtk_window_set_titlebar(GTK_WINDOW(window_), build_titlebar());

    gtk_widget_add_events(window_, GDK_POINTER_MOTION_MASK | GDK_BUTTON_PRESS_MASK |
                                   GDK_KEY_PRESS_MASK | GDK_KEY_RELEASE_MASK);

    connect_sig(window_, "delete-event", +[](GtkWidget*, GdkEvent*, gpointer ud) -> gboolean {
        auto* self = static_cast<MainPanel*>(ud);
        if (self->cb_.hide_panel) self->cb_.hide_panel();
        else self->hide_and_destroy();
        return TRUE;
    }, this);
    connect_sig(window_, "key-press-event", on_window_key_press, this);
    connect_sig(window_, "key-release-event", on_window_key_release, this);
    connect_sig(window_, "button-press-event", on_window_button_press, this);
    connect_sig(window_, "motion-notify-event", on_window_motion, this);

    apply_css(cfg.theme);

    GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_container_add(GTK_CONTAINER(window_), root);

    GtkWidget* body = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_box_pack_start(GTK_BOX(root), body, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(body), build_rail(), FALSE, FALSE, 0);

    stack_ = gtk_stack_new();
    gtk_stack_set_transition_type(GTK_STACK(stack_), GTK_STACK_TRANSITION_TYPE_NONE);
    gtk_box_pack_start(GTK_BOX(body), stack_, TRUE, TRUE, 0);

    gtk_stack_add_named(GTK_STACK(stack_), build_overview_page(), "home");

    auto wrap_scroll = [](GtkWidget* inner) {
        GtkWidget* scroller = gtk_scrolled_window_new(nullptr, nullptr);
        gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
        gtk_container_add(GTK_CONTAINER(scroller), inner);
        return scroller;
    };
    gtk_stack_add_named(GTK_STACK(stack_), wrap_scroll(build_lab_page()), "lab");
    gtk_stack_add_named(GTK_STACK(stack_), wrap_scroll(build_settings_page()), "settings");
}

GtkWidget* MainPanel::build_titlebar() {
    GtkWidget* tbar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    set_class(tbar, "tbar", true);

    GtkWidget* drag_area = gtk_event_box_new();
    gtk_event_box_set_visible_window(GTK_EVENT_BOX(drag_area), FALSE);
    gtk_widget_add_events(drag_area, GDK_BUTTON_PRESS_MASK);
    connect_sig(drag_area, "button-press-event", +[](GtkWidget*, GdkEventButton* ev, gpointer ud) -> gboolean {
        if (ev->button != 1) return FALSE;
        auto* self = static_cast<MainPanel*>(ud);
        gtk_window_begin_move_drag(GTK_WINDOW(self->window_), static_cast<gint>(ev->button),
                                   static_cast<gint>(ev->x_root), static_cast<gint>(ev->y_root), ev->time);
        return TRUE;
    }, this);

    GtkWidget* brand = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 9);
    GtkWidget* mark = gtk_drawing_area_new();
    gtk_widget_set_size_request(mark, 22, 22);
    connect_sig(mark, "draw", +[](GtkWidget*, cairo_t* cr, gpointer ud) -> gboolean {
        auto* self = static_cast<MainPanel*>(ud);
        double ac_r = self->light_theme_ ? 0.702 : 0.898;
        double ac_g = self->light_theme_ ? 0.404 : 0.624;
        double ac_b = self->light_theme_ ? 0.106 : 0.322;
        rounded_rect(cr, 0.5, 0.5, 21, 21, 6.5);
        cairo_set_source_rgba(cr, ac_r, ac_g, ac_b, self->light_theme_ ? 0.09 : 0.10);
        cairo_fill_preserve(cr);
        cairo_set_source_rgba(cr, ac_r, ac_g, ac_b, 0.34);
        cairo_set_line_width(cr, 1.0);
        cairo_stroke(cr);

        const double h[3] = {6.0, 11.0, 8.0};
        const double a[3] = {0.55, 1.0, 0.80};
        for (int i = 0; i < 3; ++i) {
            double bx = 4.5 + i * 5.0;
            double by = 11.0 - h[i] * 0.5;
            rounded_rect(cr, bx, by, 3.0, h[i], 1.5);
            cairo_set_source_rgba(cr, ac_r, ac_g, ac_b, a[i]);
            cairo_fill(cr);
        }
        return TRUE;
    }, this);

    brand_ver_lbl_ = make_label("v2.0", "brand-ver");
    gtk_box_pack_start(GTK_BOX(brand), mark, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(brand), make_label("MiMo ASR", "brand-name"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(brand), brand_ver_lbl_, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(drag_area), brand);
    gtk_box_pack_start(GTK_BOX(tbar), drag_area, TRUE, TRUE, 0);

    // Single Day/Night Icon Toggle Button (no switcher box)
    theme_toggle_btn_ = gtk_button_new();
    gtk_widget_set_valign(theme_toggle_btn_, GTK_ALIGN_CENTER);
    set_class(theme_toggle_btn_, "icon-btn", true);
    theme_icon_da_ = make_cairo_icon(15, [this](cairo_t* cr, double r, double g, double bcol) {
        cairo_set_source_rgb(cr, r, g, bcol);
        cairo_set_line_width(cr, 1.5);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        if (light_theme_) {
            // Crescent moon icon when in light mode (click -> dark)
            cairo_new_sub_path(cr);
            cairo_arc(cr, 7.6, 7.6, 5.0, 0.35 * G_PI, 1.55 * G_PI);
            cairo_arc_negative(cr, 10.0, 5.5, 4.0, 1.25 * G_PI, 0.50 * G_PI);
            cairo_close_path(cr);
            cairo_stroke(cr);
        } else {
            // Sun icon when in dark mode (click -> light)
            cairo_arc(cr, 7.5, 7.5, 2.7, 0, 2 * G_PI);
            cairo_stroke(cr);
            for (int k = 0; k < 8; ++k) {
                double ang = k * G_PI / 4.0;
                cairo_move_to(cr, 7.5 + std::cos(ang) * 4.5, 7.5 + std::sin(ang) * 4.5);
                cairo_line_to(cr, 7.5 + std::cos(ang) * 6.0, 7.5 + std::sin(ang) * 6.0);
                cairo_stroke(cr);
            }
        }
    });
    gtk_container_add(GTK_CONTAINER(theme_toggle_btn_), theme_icon_da_);
    connect_sig(theme_toggle_btn_, "clicked", +[](GtkWidget*, gpointer ud) {
        auto* self = static_cast<MainPanel*>(ud);
        std::string next = self->light_theme_ ? "dark" : "light";
        self->apply_css(next);
        if (self->cb_.save_config) {
            self->cb_.save_config(nlohmann::json({{"theme", next}}).dump());
        }
        set_toggle_switch(self->sw_auto_theme_, false);
    }, this);
    gtk_box_pack_start(GTK_BOX(tbar), theme_toggle_btn_, FALSE, FALSE, 0);

    // Single Globe + micro code language toggle (no grey capsule)
    GtkWidget* lang_btn = gtk_button_new();
    gtk_widget_set_valign(lang_btn, GTK_ALIGN_CENTER);
    set_class(lang_btn, "lang-btn", true);
    gtk_widget_set_tooltip_text(lang_btn, zh_ ? "切换界面语言 (中 / EN)" : "Switch language (中 / EN)");
    GtkWidget* lbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_box_pack_start(GTK_BOX(lbox), make_cairo_icon(14, [](cairo_t* cr, double r, double g, double bcol) {
        cairo_set_source_rgb(cr, r, g, bcol);
        cairo_set_line_width(cr, 1.35);
        cairo_arc(cr, 7, 7, 5.4, 0, 2 * G_PI);
        cairo_stroke(cr);
        cairo_move_to(cr, 1.6, 7); cairo_line_to(cr, 12.4, 7); cairo_stroke(cr);
        cairo_save(cr);
        cairo_translate(cr, 7, 7);
        cairo_scale(cr, 0.48, 1.0);
        cairo_arc(cr, 0, 0, 5.4, 0, 2 * G_PI);
        cairo_restore(cr);
        cairo_stroke(cr);
    }), FALSE, FALSE, 0);
    lang_code_lbl_ = make_label(zh_ ? "中" : "EN", "mono");
    gtk_box_pack_start(GTK_BOX(lbox), lang_code_lbl_, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(lang_btn), lbox);
    connect_sig(lang_btn, "clicked", +[](GtkWidget*, gpointer ud) {
        auto* self = static_cast<MainPanel*>(ud);
        std::string next = self->zh_ ? "en" : "zh";
        if (self->cb_.save_config) {
            self->cb_.save_config(nlohmann::json({{"uiLang", next}}).dump());
        }
        g_idle_add(+[](gpointer p) -> gboolean {
            auto* sp = static_cast<MainPanel*>(p);
            if (sp->window_) {
                std::string pg = sp->active_page_;
                sp->hide_and_destroy();
                sp->show(pg);
            }
            return G_SOURCE_REMOVE;
        }, self);
    }, this);
    gtk_box_pack_start(GTK_BOX(tbar), lang_btn, FALSE, FALSE, 0);

    // Minimize & Close
    GtkWidget* bmin = gtk_button_new();
    gtk_widget_set_valign(bmin, GTK_ALIGN_CENTER);
    set_class(bmin, "wbtn", true);
    gtk_widget_set_tooltip_text(bmin, zh_ ? "最小化" : "Minimize");
    gtk_container_add(GTK_CONTAINER(bmin), make_cairo_icon(14, [](cairo_t* cr, double r, double g, double b) {
        cairo_set_source_rgb(cr, r, g, b);
        cairo_set_line_width(cr, 1.5);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_move_to(cr, 3.5, 7); cairo_line_to(cr, 10.5, 7);
        cairo_stroke(cr);
    }));
    connect_sig(bmin, "clicked", +[](GtkWidget*, gpointer ud) {
        gtk_window_iconify(GTK_WINDOW(static_cast<MainPanel*>(ud)->window_));
    }, this);
    gtk_box_pack_start(GTK_BOX(tbar), bmin, FALSE, FALSE, 0);

    GtkWidget* bcls = gtk_button_new();
    gtk_widget_set_valign(bcls, GTK_ALIGN_CENTER);
    set_class(bcls, "wbtn", true);
    set_class(bcls, "close", true);
    gtk_widget_set_tooltip_text(bcls, zh_ ? "隐藏到托盘" : "Hide to tray");
    gtk_container_add(GTK_CONTAINER(bcls), make_cairo_icon(14, [](cairo_t* cr, double r, double g, double b) {
        cairo_set_source_rgb(cr, r, g, b);
        cairo_set_line_width(cr, 1.5);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_move_to(cr, 3.8, 3.8); cairo_line_to(cr, 10.2, 10.2);
        cairo_move_to(cr, 10.2, 3.8); cairo_line_to(cr, 3.8, 10.2);
        cairo_stroke(cr);
    }));
    connect_sig(bcls, "clicked", +[](GtkWidget*, gpointer ud) {
        auto* self = static_cast<MainPanel*>(ud);
        if (self->cb_.hide_panel) self->cb_.hide_panel();
        else self->hide_and_destroy();
    }, this);
    gtk_box_pack_start(GTK_BOX(tbar), bcls, FALSE, FALSE, 0);

    return tbar;
}

GtkWidget* MainPanel::build_rail() {
    GtkWidget* rail = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    set_class(rail, "rail", true);

    auto make_nav = [&](const char* page, const char* tip, int icon_idx) -> GtkWidget* {
        GtkWidget* b = gtk_button_new();
        set_class(b, "nav-btn", true);
        gtk_widget_set_tooltip_text(b, tip);
        gtk_container_add(GTK_CONTAINER(b), make_cairo_icon(18, [icon_idx](cairo_t* cr, double r, double g, double bcol) {
            cairo_set_source_rgb(cr, r, g, bcol);
            cairo_set_line_width(cr, 1.5);
            cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
            cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
            if (icon_idx == 0) {
                rounded_rect(cr, 2.5, 2.5, 5.2, 5.2, 1.4); cairo_stroke(cr);
                rounded_rect(cr, 10.3, 2.5, 5.2, 5.2, 1.4); cairo_stroke(cr);
                rounded_rect(cr, 2.5, 10.3, 5.2, 5.2, 1.4); cairo_stroke(cr);
                rounded_rect(cr, 10.3, 10.3, 5.2, 5.2, 1.4); cairo_stroke(cr);
            } else if (icon_idx == 1) {
                rounded_rect(cr, 6.5, 1.8, 5.0, 9.2, 2.5); cairo_stroke(cr);
                cairo_arc(cr, 9.0, 8.2, 5.2, 0, G_PI); cairo_stroke(cr);
                cairo_move_to(cr, 9.0, 13.4); cairo_line_to(cr, 9.0, 16.5); cairo_stroke(cr);
            } else {
                cairo_move_to(cr, 3, 5.5); cairo_line_to(cr, 10, 5.5);
                cairo_move_to(cr, 14, 5.5); cairo_line_to(cr, 15.5, 5.5);
                cairo_move_to(cr, 3, 12.5); cairo_line_to(cr, 5.5, 12.5);
                cairo_move_to(cr, 9.5, 12.5); cairo_line_to(cr, 15.5, 12.5);
                cairo_stroke(cr);
                cairo_arc(cr, 12, 5.5, 1.8, 0, 2 * G_PI); cairo_stroke(cr);
                cairo_arc(cr, 7.5, 12.5, 1.8, 0, 2 * G_PI); cairo_stroke(cr);
            }
        }));
        auto* p = new std::pair<MainPanel*, std::string>(this, page);
        g_object_set_data_full(G_OBJECT(b), "mimo-pg", p, +[](gpointer ptr) {
            delete static_cast<std::pair<MainPanel*, std::string>*>(ptr);
        });
        connect_sig(b, "clicked", +[](GtkWidget* btn, gpointer) {
            auto* info = static_cast<std::pair<MainPanel*, std::string>*>(g_object_get_data(G_OBJECT(btn), "mimo-pg"));
            info->first->navigate_to(info->second);
        }, nullptr);
        return b;
    };

    nav_home_ = make_nav("home", zh_ ? "主页（概览与剪贴板）" : "Home (Overview & Clipboard)", 0);
    nav_lab_ = make_nav("lab", zh_ ? "尝试语音" : "Playground", 1);
    nav_settings_ = make_nav("settings", zh_ ? "偏好设置" : "Settings", 2);

    gtk_box_pack_start(GTK_BOX(rail), nav_home_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(rail), nav_lab_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(rail), nav_settings_, FALSE, FALSE, 0);

    GtkWidget* spacer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_pack_start(GTK_BOX(rail), spacer, TRUE, TRUE, 0);

    svc_dot_btn_ = gtk_button_new();
    set_class(svc_dot_btn_, "icon-btn", true);
    svc_dot_ = gtk_drawing_area_new();
    gtk_widget_set_size_request(svc_dot_, 14, 14);
    gtk_widget_set_halign(svc_dot_, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(svc_dot_, GTK_ALIGN_CENTER);
    connect_sig(svc_dot_, "draw", +[](GtkWidget*, cairo_t* cr, gpointer ud) -> gboolean {
        auto* self = static_cast<MainPanel*>(ud);
        bool ok = self->hk_status_.ready;
        double r = ok ? (self->light_theme_ ? 0.149 : 0.361) : (self->light_theme_ ? 0.737 : 0.886);
        double g = ok ? (self->light_theme_ ? 0.490 : 0.769) : (self->light_theme_ ? 0.251 : 0.388);
        double b = ok ? (self->light_theme_ ? 0.345 : 0.573) : (self->light_theme_ ? 0.204 : 0.337);
        cairo_set_source_rgba(cr, r, g, b, 0.18);
        cairo_arc(cr, 7, 7, 6.5, 0, 2 * G_PI);
        cairo_fill(cr);
        cairo_set_source_rgb(cr, r, g, b);
        cairo_arc(cr, 7, 7, 3.2, 0, 2 * G_PI);
        cairo_fill(cr);
        return TRUE;
    }, this);
    gtk_container_add(GTK_CONTAINER(svc_dot_btn_), svc_dot_);
    connect_sig(svc_dot_btn_, "clicked", +[](GtkWidget*, gpointer ud) {
        static_cast<MainPanel*>(ud)->navigate_to("settings");
    }, this);

    GtkWidget* quit_btn = make_confirm_icon_button(
        15,
        zh_ ? "退出后台服务" : "Quit background service",
        zh_ ? "再次点击确认退出" : "Click again to quit",
        [](cairo_t* cr, double r, double g, double b) { draw_power_glyph(cr, 15, r, g, b); },
        [this]() { if (cb_.quit_app) cb_.quit_app(); });

    gtk_box_pack_end(GTK_BOX(rail), quit_btn, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(rail), svc_dot_btn_, FALSE, FALSE, 0);
    return rail;
}

GtkWidget* MainPanel::build_overview_page() {
    GtkWidget* page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    set_class(page, "page-wrap", true);

    GtkWidget* hd = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_pack_start(GTK_BOX(hd), make_label(zh_ ? "概览" : "Overview", "h1"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hd), make_label(zh_ ? "常驻后台，按住说话，松开即输入。" : "Runs in background. Hold to talk, release to insert.", "sub"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(page), hd, FALSE, FALSE, 0);

    // Flat Hero Bar
    hero_box_ = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 16);
    set_class(hero_box_, "hero", true);

    GtkWidget* orb_btn = gtk_button_new();
    set_class(orb_btn, "ghost-trigger", true);
    gtk_widget_set_tooltip_text(orb_btn, zh_ ? "进入尝试页" : "Open Playground");
    orb_area_ = gtk_drawing_area_new();
    gtk_widget_set_size_request(orb_area_, 44, 44);
    connect_sig(orb_area_, "draw", +[](GtkWidget*, cairo_t* cr, gpointer ud) -> gboolean {
        auto* self = static_cast<MainPanel*>(ud);
        bool light = self->light_theme_;
        double ac_r = light ? 0.702 : 0.898, ac_g = light ? 0.404 : 0.624, ac_b = light ? 0.106 : 0.322;
        bool live = (self->state_.phase == Phase::Recording || self->state_.phase == Phase::Done);
        double pulse = live ? (0.5 + 0.5 * std::sin(self->anim_phase_ * 4.2)) : 0.0;

        cairo_set_source_rgba(cr, ac_r, ac_g, ac_b, 0.34);
        cairo_set_line_width(cr, 1.0);
        cairo_arc(cr, 22, 22, 21, 0, 2 * G_PI);
        cairo_stroke(cr);

        cairo_set_source_rgba(cr, ac_r, ac_g, ac_b, 0.18);
        cairo_arc(cr, 22, 22, 15, 0, 2 * G_PI);
        cairo_stroke(cr);

        double dot_r = 6.0 + pulse * 1.6;
        cairo_set_source_rgb(cr, ac_r, ac_g, ac_b);
        cairo_arc(cr, 22, 22, dot_r, 0, 2 * G_PI);
        cairo_fill(cr);
        return TRUE;
    }, this);
    gtk_container_add(GTK_CONTAINER(orb_btn), orb_area_);
    connect_sig(orb_btn, "clicked", +[](GtkWidget*, gpointer ud) {
        static_cast<MainPanel*>(ud)->navigate_to("lab");
    }, this);
    gtk_box_pack_start(GTK_BOX(hero_box_), orb_btn, FALSE, FALSE, 0);

    GtkWidget* htxt = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_set_valign(htxt, GTK_ALIGN_CENTER);
    hero_status_lbl_ = make_label("就绪", "hero-title");
    hero_sub_lbl_ = make_label("后台监听中", "hero-sub");
    gtk_label_set_ellipsize(GTK_LABEL(hero_sub_lbl_), PANGO_ELLIPSIZE_END);
    gtk_box_pack_start(GTK_BOX(htxt), hero_status_lbl_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(htxt), hero_sub_lbl_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hero_box_), htxt, TRUE, TRUE, 0);

    GtkWidget* aside = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_set_valign(aside, GTK_ALIGN_CENTER);
    GtkWidget* hk_trigger = gtk_button_new();
    set_class(hk_trigger, "ghost-trigger", true);
    gtk_widget_set_halign(hk_trigger, GTK_ALIGN_END);
    gtk_widget_set_tooltip_text(hk_trigger, zh_ ? "点击修改快捷键" : "Click to change shortcut");
    hero_keys_box_ = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
    gtk_container_add(GTK_CONTAINER(hk_trigger), hero_keys_box_);
    connect_sig(hk_trigger, "clicked", +[](GtkWidget*, gpointer ud) {
        auto* self = static_cast<MainPanel*>(ud);
        self->navigate_to("settings");
        self->start_key_capture();
    }, this);
    hero_hint_lbl_ = make_label(zh_ ? "长按说话 · 松手输入" : "Hold to talk · Release to insert", "hero-hint", 1.0);
    gtk_box_pack_start(GTK_BOX(aside), hk_trigger, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(aside), hero_hint_lbl_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hero_box_), aside, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(page), hero_box_, FALSE, FALSE, 0);

    perm_notice_lbl_ = make_label("", "notice");
    gtk_label_set_line_wrap(GTK_LABEL(perm_notice_lbl_), TRUE);
    gtk_widget_set_no_show_all(perm_notice_lbl_, TRUE);
    gtk_box_pack_start(GTK_BOX(page), perm_notice_lbl_, FALSE, FALSE, 0);

    // Inline Hairline Metrics Strip
    GtkWidget* metrics = gtk_grid_new();
    gtk_grid_set_column_homogeneous(GTK_GRID(metrics), TRUE);
    set_class(metrics, "metrics-strip", true);
    auto add_metric = [&](int col, const char* lbl, GtkWidget*& val_out, int ic_kind) {
        GtkWidget* cell = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        set_class(cell, "metric-cell", true);
        if (col == 2) set_class(cell, "last", true);
        GtkWidget* left = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
        val_out = make_label("0", "metric-val");
        gtk_box_pack_start(GTK_BOX(left), val_out, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(left), make_label(lbl, "metric-lbl"), FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(cell), left, TRUE, TRUE, 0);

        GtkWidget* ic = make_cairo_icon(14, [ic_kind](cairo_t* cr, double r, double g, double b) {
            cairo_set_source_rgba(cr, r, g, b, 0.65);
            cairo_set_line_width(cr, 1.4);
            cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
            cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
            if (ic_kind == 0) {
                cairo_move_to(cr, 1, 7); cairo_line_to(cr, 3.2, 7);
                cairo_line_to(cr, 4.8, 3.5); cairo_line_to(cr, 7.2, 11.0);
                cairo_line_to(cr, 9.2, 5.0); cairo_line_to(cr, 10.6, 7);
                cairo_line_to(cr, 13, 7); cairo_stroke(cr);
            } else if (ic_kind == 1) {
                cairo_move_to(cr, 2.5, 4.5); cairo_line_to(cr, 2.5, 2.5);
                cairo_line_to(cr, 11.5, 2.5); cairo_line_to(cr, 11.5, 4.5);
                cairo_move_to(cr, 7, 2.5); cairo_line_to(cr, 7, 11.8);
                cairo_move_to(cr, 5, 11.8); cairo_line_to(cr, 9, 11.8);
                cairo_stroke(cr);
            } else {
                cairo_arc(cr, 7, 7, 5.2, 0, 2 * G_PI); cairo_stroke(cr);
                cairo_move_to(cr, 7, 4.2); cairo_line_to(cr, 7, 7.2); cairo_line_to(cr, 9.2, 8.6);
                cairo_stroke(cr);
            }
        });
        set_class(ic, "tx-muted", true);
        gtk_box_pack_end(GTK_BOX(cell), ic, FALSE, FALSE, 0);
        gtk_grid_attach(GTK_GRID(metrics), cell, col, 0, 1, 1);
    };
    add_metric(0, zh_ ? "今日次数" : "Today", st_count_lbl_, 0);
    add_metric(1, zh_ ? "今日输入（字）" : "Typed today", st_chars_lbl_, 1);
    add_metric(2, zh_ ? "累计录音（分钟）" : "Recorded (min)", st_time_lbl_, 2);
    gtk_box_pack_start(GTK_BOX(page), metrics, FALSE, FALSE, 0);

    // Dual Workspace: Left = Recent Transcriptions, Right = Rolling Clipboard
    GtkWidget* split = gtk_grid_new();
    gtk_grid_set_column_homogeneous(GTK_GRID(split), TRUE);
    gtk_grid_set_column_spacing(GTK_GRID(split), 14);
    gtk_widget_set_vexpand(split, TRUE);

    // Left Pane: Transcriptions
    GtkWidget* left_pane = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    set_class(left_pane, "pane", true);
    gtk_widget_set_vexpand(left_pane, TRUE);

    GtkWidget* lhd = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 7);
    set_class(lhd, "pane-head", true);
    GtkWidget* lic = make_cairo_icon(14, [](cairo_t* cr, double r, double g, double b) {
        cairo_set_source_rgb(cr, r, g, b);
        cairo_set_line_width(cr, 1.45);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_move_to(cr, 2.5, 4.5); cairo_line_to(cr, 11.5, 4.5);
        cairo_move_to(cr, 2.5, 8.0); cairo_line_to(cr, 11.5, 8.0);
        cairo_move_to(cr, 2.5, 11.5); cairo_line_to(cr, 8.0, 11.5);
        cairo_stroke(cr);
    });
    set_class(lic, "tx-muted", true);
    gtk_box_pack_start(GTK_BOX(lhd), lic, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(lhd), make_label(zh_ ? "最近转写" : "Transcriptions", "pane-title"), TRUE, TRUE, 0);

    GtkWidget* rec_clr = make_confirm_icon_button(
        14,
        zh_ ? "清空转写记录" : "Clear transcriptions",
        zh_ ? "再次点击清空全部" : "Click again to clear",
        [](cairo_t* cr, double r, double g, double b) { draw_trash_glyph(cr, 14, r, g, b); },
        [this]() {
            if (cb_.reset_history) cb_.reset_history();
            sync_history_view();
            show_toast(zh_ ? "已清空转写" : "Cleared");
        });
    gtk_box_pack_end(GTK_BOX(lhd), rec_clr, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(left_pane), lhd, FALSE, FALSE, 0);

    GtkWidget* rec_scroll = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(rec_scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(rec_scroll, TRUE);
    rec_list_box_ = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    set_class(rec_list_box_, "pane-body", true);
    gtk_container_add(GTK_CONTAINER(rec_scroll), rec_list_box_);
    gtk_box_pack_start(GTK_BOX(left_pane), rec_scroll, TRUE, TRUE, 0);
    gtk_grid_attach(GTK_GRID(split), left_pane, 0, 0, 1, 1);

    // Right Pane: Integrated Clipboard (no count cap, rolling 20MB + 3d images)
    GtkWidget* right_pane = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    set_class(right_pane, "pane", true);
    gtk_widget_set_vexpand(right_pane, TRUE);

    GtkWidget* rhd = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    set_class(rhd, "pane-head", true);
    GtkWidget* cic = make_cairo_icon(14, [](cairo_t* cr, double r, double g, double b) {
        cairo_set_source_rgb(cr, r, g, b);
        cairo_set_line_width(cr, 1.45);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
        rounded_rect(cr, 3.8, 3.2, 8.2, 9.8, 1.4); cairo_stroke(cr);
        cairo_move_to(cr, 9.2, 3.2); cairo_line_to(cr, 9.2, 1.8);
        cairo_line_to(cr, 2.0, 1.8); cairo_line_to(cr, 2.0, 10.2);
        cairo_line_to(cr, 3.8, 10.2); cairo_stroke(cr);
    });
    set_class(cic, "tx-muted", true);
    gtk_box_pack_start(GTK_BOX(rhd), cic, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(rhd), make_label(zh_ ? "剪贴板" : "Clipboard", "pane-title"), FALSE, FALSE, 0);
    clip_quota_lbl_ = make_label(zh_ ? "0 B/20MB · 图3天" : "0 B/20MB · 3d img", "pane-quota");
    gtk_box_pack_start(GTK_BOX(rhd), clip_quota_lbl_, TRUE, TRUE, 2);

    GtkWidget* b_imp = gtk_button_new();
    set_class(b_imp, "icon-btn", true);
    gtk_widget_set_tooltip_text(b_imp, zh_ ? "导入图片" : "Import image");
    gtk_container_add(GTK_CONTAINER(b_imp), make_cairo_icon(14, [](cairo_t* cr, double r, double g, double b) {
        draw_image_glyph(cr, 14, r, g, b);
    }));
    connect_sig(b_imp, "clicked", +[](GtkWidget*, gpointer ud) {
        auto* self = static_cast<MainPanel*>(ud);
        GtkWidget* dlg = gtk_file_chooser_dialog_new(
            self->zh_ ? "选择图片" : "Choose Image",
            GTK_WINDOW(self->window_),
            GTK_FILE_CHOOSER_ACTION_OPEN,
            self->zh_ ? "取消" : "Cancel", GTK_RESPONSE_CANCEL,
            self->zh_ ? "打开" : "Open", GTK_RESPONSE_ACCEPT,
            nullptr);
        GtkFileFilter* flt = gtk_file_filter_new();
        gtk_file_filter_set_name(flt, "Images");
        for (const char* pat : {"*.png", "*.jpg", "*.jpeg", "*.webp", "*.bmp", "*.gif"}) {
            gtk_file_filter_add_pattern(flt, pat);
        }
        gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dlg), flt);
        if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
            gchar* path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dlg));
            if (path) {
                std::string err;
                if (self->cb_.clipboard_import && !self->cb_.clipboard_import(path, err)) {
                    self->show_toast(err);
                } else {
                    self->populate_clipboard_list();
                    self->show_toast(self->zh_ ? "已导入图片" : "Imported");
                }
                g_free(path);
            }
        }
        gtk_widget_destroy(dlg);
    }, this);

    GtkWidget* b_ref = gtk_button_new();
    set_class(b_ref, "icon-btn", true);
    gtk_widget_set_tooltip_text(b_ref, zh_ ? "刷新剪贴板" : "Refresh");
    gtk_container_add(GTK_CONTAINER(b_ref), make_cairo_icon(14, [](cairo_t* cr, double r, double g, double b) {
        cairo_set_source_rgb(cr, r, g, b);
        cairo_set_line_width(cr, 1.45);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_arc(cr, 7, 7, 4.6, 0.25 * G_PI, 1.85 * G_PI);
        cairo_stroke(cr);
        cairo_move_to(cr, 9.6, 2.8); cairo_line_to(cr, 11.8, 3.6); cairo_line_to(cr, 11.2, 5.8);
        cairo_stroke(cr);
    }));
    connect_sig(b_ref, "clicked", +[](GtkWidget*, gpointer ud) {
        auto* self = static_cast<MainPanel*>(ud);
        self->populate_clipboard_list();
        self->show_toast(self->zh_ ? "已刷新" : "Refreshed");
    }, this);

    GtkWidget* b_clr = make_confirm_icon_button(
        14,
        zh_ ? "清空剪贴板" : "Clear clipboard",
        zh_ ? "再次点击清空全部" : "Click again to clear",
        [](cairo_t* cr, double r, double g, double b) { draw_trash_glyph(cr, 14, r, g, b); },
        [this]() {
            if (cb_.clipboard_clear) cb_.clipboard_clear();
            populate_clipboard_list();
            show_toast(zh_ ? "已清空剪贴板" : "Cleared");
        });

    gtk_box_pack_end(GTK_BOX(rhd), b_clr, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(rhd), b_ref, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(rhd), b_imp, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(right_pane), rhd, FALSE, FALSE, 0);

    GtkWidget* clip_scroll = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(clip_scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(clip_scroll, TRUE);
    clip_list_box_ = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    set_class(clip_list_box_, "pane-body", true);
    gtk_container_add(GTK_CONTAINER(clip_scroll), clip_list_box_);
    gtk_box_pack_start(GTK_BOX(right_pane), clip_scroll, TRUE, TRUE, 0);
    gtk_grid_attach(GTK_GRID(split), right_pane, 1, 0, 1, 1);

    gtk_box_pack_start(GTK_BOX(page), split, TRUE, TRUE, 0);
    return page;
}

GtkWidget* MainPanel::build_lab_page() {
    GtkWidget* page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    set_class(page, "page-wrap", true);

    GtkWidget* hd = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_margin_bottom(hd, 14);
    gtk_box_pack_start(GTK_BOX(hd), make_label(zh_ ? "尝试" : "Playground", "h1"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hd), make_label(zh_ ? "在这里直接试，不用切窗口。" : "Try it here without switching windows.", "sub"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(page), hd, FALSE, FALSE, 0);

    // Flat Interactive Cairo Mic Orb (zero gradients)
    mic_area_ = gtk_drawing_area_new();
    gtk_widget_set_size_request(mic_area_, 154, 154);
    gtk_widget_set_halign(mic_area_, GTK_ALIGN_CENTER);
    gtk_widget_add_events(mic_area_, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK);

    connect_sig(mic_area_, "draw", +[](GtkWidget*, cairo_t* cr, gpointer ud) -> gboolean {
        auto* self = static_cast<MainPanel*>(ud);
        bool light = self->light_theme_;
        bool rec = (self->state_.phase == Phase::Recording);
        double ac_r = light ? 0.702 : 0.898, ac_g = light ? 0.404 : 0.624, ac_b = light ? 0.106 : 0.322;
        double ink_r = light ? 0.090 : 0.980, ink_g = light ? 0.071 : 0.965, ink_b = light ? 0.047 : 0.933;

        cairo_set_source_rgba(cr, ink_r, ink_g, ink_b, 0.09);
        cairo_set_line_width(cr, 1.0);
        cairo_arc(cr, 77, 77, 76, 0, 2 * G_PI); cairo_stroke(cr);
        cairo_arc(cr, 77, 77, 62, 0, 2 * G_PI); cairo_stroke(cr);

        if (rec) {
            double t = std::fmod(self->anim_phase_ * 0.8, 1.0);
            double pr = 46.0 + t * 30.0;
            cairo_set_source_rgba(cr, ac_r, ac_g, ac_b, (1.0 - t) * 0.60);
            cairo_set_line_width(cr, 1.5);
            cairo_arc(cr, 77, 77, pr, 0, 2 * G_PI);
            cairo_stroke(cr);
        }

        cairo_arc(cr, 77, 77, 46, 0, 2 * G_PI);
        if (rec) {
            cairo_set_source_rgb(cr, ac_r, ac_g, ac_b);
            cairo_fill(cr);
        } else {
            cairo_set_source_rgb(cr, light ? 1.0 : 0.035, light ? 1.0 : 0.031, light ? 1.0 : 0.027);
            cairo_fill_preserve(cr);
            cairo_set_source_rgba(cr, ink_r, ink_g, ink_b, 0.17);
            cairo_set_line_width(cr, 1.0);
            cairo_stroke(cr);
        }

        if (rec) {
            if (light) cairo_set_source_rgb(cr, 1.0, 1.0, 1.0);
            else cairo_set_source_rgb(cr, 0.035, 0.031, 0.027);
        } else {
            cairo_set_source_rgba(cr, ink_r, ink_g, ink_b, 0.74);
        }
        cairo_set_line_width(cr, 1.8);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        rounded_rect(cr, 73, 65, 8, 15, 4); cairo_stroke(cr);
        cairo_arc(cr, 77, 76, 8.5, 0, G_PI); cairo_stroke(cr);
        cairo_move_to(cr, 77, 84.5); cairo_line_to(cr, 77, 89); cairo_stroke(cr);
        return TRUE;
    }, this);

    connect_sig(mic_area_, "button-press-event", +[](GtkWidget*, GdkEventButton* ev, gpointer ud) -> gboolean {
        if (ev->button != 1) return FALSE;
        auto* self = static_cast<MainPanel*>(ud);
        if (self->lab_held_) return TRUE;
        self->lab_held_ = true;
        if (self->cb_.lab_start && !self->cb_.lab_start()) self->lab_held_ = false;
        return TRUE;
    }, this);

    connect_sig(mic_area_, "button-release-event", +[](GtkWidget*, GdkEventButton* ev, gpointer ud) -> gboolean {
        if (ev->button != 1) return FALSE;
        auto* self = static_cast<MainPanel*>(ud);
        if (!self->lab_held_) return TRUE;
        self->lab_held_ = false;
        if (self->cb_.lab_stop) self->cb_.lab_stop();
        return TRUE;
    }, this);

    gtk_box_pack_start(GTK_BOX(page), mic_area_, FALSE, FALSE, 0);

    wave_area_ = gtk_drawing_area_new();
    gtk_widget_set_size_request(wave_area_, 96, 28);
    gtk_widget_set_halign(wave_area_, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_top(wave_area_, 10);
    connect_sig(wave_area_, "draw", +[](GtkWidget*, cairo_t* cr, gpointer ud) -> gboolean {
        auto* self = static_cast<MainPanel*>(ud);
        bool light = self->light_theme_;
        bool rec = (self->state_.phase == Phase::Recording);
        double ac_r = light ? 0.702 : 0.898, ac_g = light ? 0.404 : 0.624, ac_b = light ? 0.106 : 0.322;
        double alpha = rec ? 1.0 : 0.45;
        for (int i = 0; i < 9; ++i) {
            double h = 5.0;
            if (rec) {
                double center = 1.0 - std::abs(i - 4) / 5.0;
                double mod = 0.7 + 0.3 * std::sin(self->anim_phase_ * 8.0 + i * 0.8);
                h = std::clamp(5.0 + std::max(0.08, self->state_.level) * 22.0 * center * mod, 5.0, 26.0);
            }
            double bx = 18.0 + i * 7.5;
            double by = 14.0 - h * 0.5;
            rounded_rect(cr, bx, by, 3.2, h, 1.6);
            cairo_set_source_rgba(cr, ac_r, ac_g, ac_b, alpha);
            cairo_fill(cr);
        }
        return TRUE;
    }, this);
    gtk_box_pack_start(GTK_BOX(page), wave_area_, FALSE, FALSE, 0);

    lab_hint_lbl_ = make_label(zh_ ? "按住麦克风说话，松开立刻出字" : "Hold the mic, release to insert", "sub", 0.5);
    gtk_widget_set_margin_top(lab_hint_lbl_, 4);
    gtk_box_pack_start(GTK_BOX(page), lab_hint_lbl_, FALSE, FALSE, 0);

    // Output Box with Pure Icon Action Dock
    GtkWidget* out = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    set_class(out, "out-box", true);
    gtk_widget_set_margin_top(out, 16);

    GtkWidget* olbl = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_box_pack_start(GTK_BOX(olbl), make_label(zh_ ? "识别结果" : "Result", "sect-title"), TRUE, TRUE, 0);
    out_stat_lbl_ = make_label(zh_ ? "等待输入" : "Waiting", "sect-title", 1.0);
    gtk_box_pack_end(GTK_BOX(olbl), out_stat_lbl_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(out), olbl, FALSE, FALSE, 0);

    out_text_lbl_ = make_label(zh_ ? "说话的内容会出现在这里。" : "Your speech will appear here.", "out-txt");
    set_class(out_text_lbl_, "ph", true);
    gtk_label_set_line_wrap(GTK_LABEL(out_text_lbl_), TRUE);
    gtk_label_set_selectable(GTK_LABEL(out_text_lbl_), TRUE);
    gtk_widget_set_size_request(out_text_lbl_, -1, 58);
    gtk_label_set_yalign(GTK_LABEL(out_text_lbl_), 0.0f);
    gtk_box_pack_start(GTK_BOX(out), out_text_lbl_, TRUE, TRUE, 0);

    GtkWidget* foot = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    set_class(foot, "out-foot", true);

    GtkWidget* bcopy = make_copy_icon_button(14, zh_ ? "复制结果" : "Copy result", [this]() {
        if (!state_.text.empty() && cb_.copy_text) {
            cb_.copy_text(state_.text);
            show_toast(zh_ ? "已复制结果" : "Copied");
        }
    });
    set_class(bcopy, "bordered", true);
    gtk_box_pack_start(GTK_BOX(foot), bcopy, FALSE, FALSE, 0);

    btn_replay_ = gtk_button_new();
    set_class(btn_replay_, "icon-btn", true);
    set_class(btn_replay_, "bordered", true);
    gtk_widget_set_tooltip_text(btn_replay_, zh_ ? "回听原始录音" : "Replay recording");
    gtk_widget_set_sensitive(btn_replay_, FALSE);
    btn_replay_ic_ = make_cairo_icon(14, [this](cairo_t* cr, double r, double g, double b) {
        cairo_set_source_rgb(cr, r, g, b);
        if (replay_pid_ > 0) {
            rounded_rect(cr, 3.8, 3.8, 6.4, 6.4, 1.2);
            cairo_fill(cr);
        } else {
            cairo_move_to(cr, 4.2, 2.8);
            cairo_line_to(cr, 11.4, 7.0);
            cairo_line_to(cr, 4.2, 11.2);
            cairo_close_path(cr);
            cairo_fill(cr);
        }
    });
    gtk_container_add(GTK_CONTAINER(btn_replay_), btn_replay_ic_);
    connect_sig(btn_replay_, "clicked", +[](GtkWidget*, gpointer ud) {
        static_cast<MainPanel*>(ud)->toggle_replay();
    }, this);
    gtk_box_pack_start(GTK_BOX(foot), btn_replay_, FALSE, FALSE, 0);

    GtkWidget* breset = gtk_button_new();
    set_class(breset, "icon-btn", true);
    gtk_widget_set_tooltip_text(breset, zh_ ? "清空当前结果" : "Reset");
    gtk_container_add(GTK_CONTAINER(breset), make_cairo_icon(14, [](cairo_t* cr, double r, double g, double b) {
        cairo_set_source_rgb(cr, r, g, b);
        cairo_set_line_width(cr, 1.45);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_arc(cr, 7, 7, 4.6, 0.75 * G_PI, 2.35 * G_PI);
        cairo_stroke(cr);
        cairo_move_to(cr, 2.2, 4.5); cairo_line_to(cr, 2.8, 7.0); cairo_line_to(cr, 5.2, 6.4);
        cairo_stroke(cr);
    }));
    connect_sig(breset, "clicked", +[](GtkWidget*, gpointer ud) {
        auto* self = static_cast<MainPanel*>(ud);
        self->stop_replay();
        gtk_widget_set_sensitive(self->btn_replay_, FALSE);
        gtk_label_set_text(GTK_LABEL(self->peak_tip_lbl_), "");
        gtk_label_set_text(GTK_LABEL(self->out_text_lbl_), self->zh_ ? "说话的内容会出现在这里。" : "Your speech will appear here.");
        set_class(self->out_text_lbl_, "ph", true);
        gtk_label_set_text(GTK_LABEL(self->out_stat_lbl_), self->zh_ ? "等待输入" : "Waiting");
        set_class(self->out_stat_lbl_, "tx-ac", false);
        set_class(self->out_stat_lbl_, "tx-ok", false);
        set_class(self->out_stat_lbl_, "tx-err", false);
        gtk_label_set_text(GTK_LABEL(self->meta_lat_lbl_), "—");
    }, this);
    gtk_box_pack_start(GTK_BOX(foot), breset, FALSE, FALSE, 0);

    GtkWidget* sp = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_box_pack_start(GTK_BOX(foot), sp, TRUE, TRUE, 0);

    GtkWidget* meta = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    peak_tip_lbl_ = make_label("", "mono");
    meta_model_lbl_ = make_label("mimo-v2.5-asr", "out-meta");
    meta_lang_lbl_ = make_label("自动", "out-meta");
    meta_lat_lbl_ = make_label("—", "out-meta");
    lab_endpoint_lbl_ = make_label("—", "out-meta");
    gtk_box_pack_start(GTK_BOX(meta), peak_tip_lbl_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(meta), meta_model_lbl_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(meta), meta_lang_lbl_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(meta), meta_lat_lbl_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(meta), lab_endpoint_lbl_, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(foot), meta, FALSE, FALSE, 0);

    gtk_box_pack_start(GTK_BOX(out), foot, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(page), out, FALSE, FALSE, 0);

    return page;
}

GtkWidget* MainPanel::build_settings_page() {
    GtkWidget* page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    set_class(page, "page-wrap", true);

    GtkWidget* hd = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_pack_start(GTK_BOX(hd), make_label(zh_ ? "设置" : "Settings", "h1"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hd), make_label(zh_ ? "改动即时生效，自动保存。" : "Changes apply immediately and save automatically.", "sub"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(page), hd, FALSE, FALSE, 0);

    auto add_section = [&](const char* title, std::vector<std::tuple<const char*, const char*, GtkWidget*>> rows) {
        GtkWidget* sec = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
        gtk_box_pack_start(GTK_BOX(sec), make_label(title, "sect-title"), FALSE, FALSE, 0);
        GtkWidget* card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        set_class(card, "card", true);
        for (size_t i = 0; i < rows.size(); ++i) {
            GtkWidget* r = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
            set_class(r, "set-row", true);
            if (i + 1 == rows.size()) set_class(r, "last", true);
            GtkWidget* kbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
            gtk_box_pack_start(GTK_BOX(kbox), make_label(std::get<0>(rows[i]), "set-k"), FALSE, FALSE, 0);
            GtkWidget* dlbl = make_label(std::get<1>(rows[i]), "set-d");
            gtk_label_set_line_wrap(GTK_LABEL(dlbl), TRUE);
            gtk_box_pack_start(GTK_BOX(kbox), dlbl, FALSE, FALSE, 0);
            gtk_box_pack_start(GTK_BOX(r), kbox, TRUE, TRUE, 0);
            GtkWidget* ctrl = std::get<2>(rows[i]);
            gtk_widget_set_valign(ctrl, GTK_ALIGN_CENTER);
            gtk_box_pack_end(GTK_BOX(r), ctrl, FALSE, FALSE, 0);
            gtk_box_pack_start(GTK_BOX(card), r, FALSE, FALSE, 0);
        }
        gtk_box_pack_start(GTK_BOX(sec), card, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(page), sec, FALSE, FALSE, 0);
    };

    // API Key with integrated trailing eye icon via GtkOverlay
    GtkWidget* key_overlay = gtk_overlay_new();
    in_key_ = gtk_entry_new();
    set_class(in_key_, "inp", true);
    set_class(in_key_, "has-trail", true);
    gtk_entry_set_visibility(GTK_ENTRY(in_key_), FALSE);
    gtk_entry_set_placeholder_text(GTK_ENTRY(in_key_), "sk-...");
    gtk_widget_set_size_request(in_key_, 260, -1);
    connect_sig(in_key_, "changed", +[](GtkWidget*, gpointer ud) {
        auto* self = static_cast<MainPanel*>(ud);
        if (self->key_save_timer_id_) g_source_remove(self->key_save_timer_id_);
        self->key_save_timer_id_ = g_timeout_add(500, +[](gpointer p) -> gboolean {
            auto* s = static_cast<MainPanel*>(p);
            s->key_save_timer_id_ = 0;
            if (s->window_ && s->in_key_ && s->cb_.save_config) {
                const char* val = gtk_entry_get_text(GTK_ENTRY(s->in_key_));
                s->cb_.save_config(nlohmann::json({{"apiKey", val ? val : ""}}).dump());
            }
            return G_SOURCE_REMOVE;
        }, self);
    }, this);
    gtk_container_add(GTK_CONTAINER(key_overlay), in_key_);

    GtkWidget* beye = gtk_button_new();
    set_class(beye, "icon-btn", true);
    gtk_widget_set_tooltip_text(beye, zh_ ? "显示 / 隐藏密钥" : "Show / hide key");
    gtk_widget_set_halign(beye, GTK_ALIGN_END);
    gtk_widget_set_valign(beye, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_end(beye, 4);
    gtk_container_add(GTK_CONTAINER(beye), make_cairo_icon(14, [](cairo_t* cr, double r, double g, double b) {
        cairo_set_source_rgb(cr, r, g, b);
        cairo_set_line_width(cr, 1.4);
        cairo_move_to(cr, 1.2, 7.0);
        cairo_curve_to(cr, 3.8, 2.8, 10.2, 2.8, 12.8, 7.0);
        cairo_curve_to(cr, 10.2, 11.2, 3.8, 11.2, 1.2, 7.0);
        cairo_stroke(cr);
        cairo_arc(cr, 7.0, 7.0, 2.0, 0, 2 * G_PI);
        cairo_stroke(cr);
    }));
    connect_sig(beye, "clicked", +[](GtkWidget*, gpointer ud) {
        auto* self = static_cast<MainPanel*>(ud);
        gboolean v = gtk_entry_get_visibility(GTK_ENTRY(self->in_key_));
        gtk_entry_set_visibility(GTK_ENTRY(self->in_key_), !v);
    }, this);
    gtk_overlay_add_overlay(GTK_OVERLAY(key_overlay), beye);

    in_url_ = gtk_entry_new();
    set_class(in_url_, "inp", true);
    gtk_widget_set_size_request(in_url_, 260, -1);
    connect_sig(in_url_, "focus-out-event", +[](GtkWidget* e, GdkEventFocus*, gpointer ud) -> gboolean {
        auto* self = static_cast<MainPanel*>(ud);
        if (self->cb_.save_config) self->cb_.save_config(nlohmann::json({{"baseUrl", gtk_entry_get_text(GTK_ENTRY(e))}}).dump());
        return FALSE;
    }, this);

    in_model_ = gtk_entry_new();
    set_class(in_model_, "inp", true);
    set_class(in_model_, "mono", true);
    gtk_widget_set_size_request(in_model_, 184, -1);
    connect_sig(in_model_, "focus-out-event", +[](GtkWidget* e, GdkEventFocus*, gpointer ud) -> gboolean {
        auto* self = static_cast<MainPanel*>(ud);
        if (self->cb_.save_config) self->cb_.save_config(nlohmann::json({{"model", gtk_entry_get_text(GTK_ENTRY(e))}}).dump());
        return FALSE;
    }, this);

    // Recognition language: plain caption + 3 borderless icons (sparkle / zh glyph / en glyph)
    GtkWidget* alang_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    asr_lang_cap_ = make_label(zh_ ? "自动识别" : "Auto", "choice-cap");
    gtk_box_pack_start(GTK_BOX(alang_row), asr_lang_cap_, FALSE, FALSE, 0);
    GtkWidget* alang_icons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    const char* al_vals[3] = {"auto", "zh", "en"};
    const char* al_tips[3] = {zh_ ? "自动识别" : "Auto-detect", zh_ ? "锁定中文" : "Chinese", zh_ ? "锁定英文" : "English"};
    for (int i = 0; i < 3; ++i) {
        GtkWidget* b = gtk_button_new();
        set_class(b, "choice-ic", true);
        gtk_widget_set_tooltip_text(b, al_tips[i]);
        gtk_container_add(GTK_CONTAINER(b), make_cairo_icon(14, [i](cairo_t* cr, double r, double g, double bcol) {
            cairo_set_source_rgb(cr, r, g, bcol);
            cairo_set_line_width(cr, 1.45);
            cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
            cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
            if (i == 0) {
                // 4-point sparkle for auto
                cairo_move_to(cr, 7, 1.8);
                cairo_line_to(cr, 8.3, 5.7); cairo_line_to(cr, 12.2, 7);
                cairo_line_to(cr, 8.3, 8.3); cairo_line_to(cr, 7, 12.2);
                cairo_line_to(cr, 5.7, 8.3); cairo_line_to(cr, 1.8, 7);
                cairo_line_to(cr, 5.7, 5.7); cairo_close_path(cr);
                cairo_stroke(cr);
            } else if (i == 1) {
                // Minimalist '中' geometric glyph
                rounded_rect(cr, 2.8, 4.2, 8.4, 4.4, 0.8); cairo_stroke(cr);
                cairo_move_to(cr, 7.0, 2.0); cairo_line_to(cr, 7.0, 12.2); cairo_stroke(cr);
            } else {
                // Minimalist 'A' geometric glyph
                cairo_move_to(cr, 3.2, 11.6); cairo_line_to(cr, 7.0, 2.4); cairo_line_to(cr, 10.8, 11.6);
                cairo_move_to(cr, 4.6, 8.6); cairo_line_to(cr, 9.4, 8.6);
                cairo_stroke(cr);
            }
        }));
        auto* p = new std::pair<MainPanel*, std::string>(this, al_vals[i]);
        g_object_set_data_full(G_OBJECT(b), "mimo-al", p, +[](gpointer ptr) { delete static_cast<std::pair<MainPanel*, std::string>*>(ptr); });
        connect_sig(b, "clicked", +[](GtkWidget* btn, gpointer) {
            auto* info = static_cast<std::pair<MainPanel*, std::string>*>(g_object_get_data(G_OBJECT(btn), "mimo-al"));
            if (info->first->cb_.save_config) info->first->cb_.save_config(nlohmann::json({{"asrLanguage", info->second}}).dump());
            info->first->populate_from_config();
        }, nullptr);
        asr_lang_chips_[i] = b;
        gtk_box_pack_start(GTK_BOX(alang_icons), b, FALSE, FALSE, 0);
    }
    gtk_box_pack_start(GTK_BOX(alang_row), alang_icons, FALSE, FALSE, 0);

    // Connection test: status text + circular pulse icon button
    GtkWidget* test_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    test_msg_lbl_ = make_label(zh_ ? "未测试" : "Not tested", "tx-muted");
    btn_test_ = gtk_button_new();
    set_class(btn_test_, "icon-btn", true);
    set_class(btn_test_, "accent", true);
    gtk_widget_set_tooltip_text(btn_test_, zh_ ? "测试 API 连接" : "Test connection");
    gtk_container_add(GTK_CONTAINER(btn_test_), make_cairo_icon(14, [](cairo_t* cr, double r, double g, double b) {
        cairo_set_source_rgb(cr, r, g, b);
        cairo_set_line_width(cr, 1.45);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
        cairo_move_to(cr, 1.5, 7); cairo_line_to(cr, 3.8, 7);
        cairo_line_to(cr, 5.4, 2.4); cairo_line_to(cr, 8.4, 11.6);
        cairo_line_to(cr, 10.2, 7); cairo_line_to(cr, 12.5, 7);
        cairo_stroke(cr);
    }));
    connect_sig(btn_test_, "clicked", +[](GtkWidget*, gpointer ud) {
        auto* self = static_cast<MainPanel*>(ud);
        if (self->cb_.save_config) {
            self->cb_.save_config(nlohmann::json({
                {"apiKey", gtk_entry_get_text(GTK_ENTRY(self->in_key_))},
                {"baseUrl", gtk_entry_get_text(GTK_ENTRY(self->in_url_))},
                {"model", gtk_entry_get_text(GTK_ENTRY(self->in_model_))}
            }).dump());
        }
        gtk_widget_set_sensitive(self->btn_test_, FALSE);
        gtk_label_set_text(GTK_LABEL(self->test_msg_lbl_), self->zh_ ? "连接中…" : "Connecting…");
        set_class(self->test_msg_lbl_, "tx-ac", true);
        set_class(self->test_msg_lbl_, "tx-ok", false);
        set_class(self->test_msg_lbl_, "tx-err", false);
        set_class(self->test_msg_lbl_, "tx-muted", false);
        if (self->cb_.test_connection) {
            self->cb_.test_connection([self](PingResult r) {
                if (!self->window_) return;
                gtk_widget_set_sensitive(self->btn_test_, TRUE);
                set_class(self->test_msg_lbl_, "tx-ac", false);
                if (r.ok) {
                    char buf[64];
                    std::snprintf(buf, sizeof(buf), "%s · %lld ms", self->zh_ ? "连接正常" : "Connected",
                                  static_cast<long long>(r.latency_ms));
                    gtk_label_set_text(GTK_LABEL(self->test_msg_lbl_), buf);
                    set_class(self->test_msg_lbl_, "tx-ok", true);
                    set_class(self->btn_test_, "ok", true);
                    set_class(self->btn_test_, "accent", false);
                } else {
                    std::string err = truncate_utf8_bytes(r.error, 64, "…");
                    gtk_label_set_text(GTK_LABEL(self->test_msg_lbl_), err.c_str());
                    set_class(self->test_msg_lbl_, "tx-err", true);
                }
            });
        }
    }, this);
    gtk_box_pack_start(GTK_BOX(test_box), test_msg_lbl_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(test_box), btn_test_, FALSE, FALSE, 0);

    add_section(zh_ ? "接口" : "API", {
        {"API Key", zh_ ? "在 MiMo 开放平台创建，只存在本机。" : "Create one on MiMo platform. Stored locally.", key_overlay},
        {zh_ ? "服务地址" : "Base URL", zh_ ? "OpenAI 兼容的 base URL。" : "OpenAI-compatible endpoint.", in_url_},
        {zh_ ? "模型" : "Model", zh_ ? "识别模型。" : "Recognition model.", in_model_},
        {zh_ ? "识别语言" : "Language", zh_ ? "自动判断，或锁定单一语言提升准确率。" : "Auto-detect or lock a language.", alang_row},
        {zh_ ? "连接测试" : "Connection", zh_ ? "验证密钥与网络通畅。" : "Verify API key and connectivity.", test_box}
    });

    // Trigger & Output section
    sw_toggle_ = create_toggle_switch(false, [this](bool on) {
        if (cb_.save_config) cb_.save_config(nlohmann::json({{"mode", on ? "toggle" : "hold"}}).dump());
        populate_from_config();
    }, &light_theme_);

    // Interactive Keycap Rebind (no separate rectangular Rebind button)
    btn_bind_ = gtk_button_new();
    set_class(btn_bind_, "ghost-trigger", true);
    gtk_widget_set_tooltip_text(btn_bind_, zh_ ? "点击录制新快捷键（Esc 取消）" : "Click to rebind (Esc to cancel)");
    hotkey_keys_box_ = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
    gtk_container_add(GTK_CONTAINER(btn_bind_), hotkey_keys_box_);
    connect_sig(btn_bind_, "clicked", +[](GtkWidget*, gpointer ud) {
        static_cast<MainPanel*>(ud)->start_key_capture();
    }, this);

    GtkWidget* inj_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    inject_cap_ = make_label(zh_ ? "输入法直注" : "Input method", "choice-cap");
    gtk_box_pack_start(GTK_BOX(inj_row), inject_cap_, FALSE, FALSE, 0);
    GtkWidget* inj_icons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    const char* inj_v[2] = {"fcitx", "preview"};
    const char* inj_t[2] = {zh_ ? "输入法直注" : "Direct input", zh_ ? "仅转写" : "Transcribe only"};
    for (int i = 0; i < 2; ++i) {
        GtkWidget* b = gtk_button_new();
        set_class(b, "choice-ic", true);
        gtk_widget_set_tooltip_text(b, inj_t[i]);
        gtk_container_add(GTK_CONTAINER(b), make_cairo_icon(14, [i](cairo_t* cr, double r, double g, double bcol) {
            cairo_set_source_rgb(cr, r, g, bcol);
            cairo_set_line_width(cr, 1.45);
            cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
            cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
            if (i == 0) {
                cairo_move_to(cr, 3.5, 2.5); cairo_line_to(cr, 10.5, 2.5);
                cairo_move_to(cr, 7.0, 2.5); cairo_line_to(cr, 7.0, 11.5);
                cairo_move_to(cr, 4.5, 11.5); cairo_line_to(cr, 9.5, 11.5);
                cairo_stroke(cr);
            } else {
                rounded_rect(cr, 2.8, 1.8, 8.4, 10.4, 1.2); cairo_stroke(cr);
                cairo_move_to(cr, 4.8, 5.2); cairo_line_to(cr, 9.2, 5.2);
                cairo_move_to(cr, 4.8, 8.2); cairo_line_to(cr, 8.0, 8.2);
                cairo_stroke(cr);
            }
        }));
        auto* p = new std::pair<MainPanel*, std::string>(this, inj_v[i]);
        g_object_set_data_full(G_OBJECT(b), "mimo-inj", p, +[](gpointer ptr) { delete static_cast<std::pair<MainPanel*, std::string>*>(ptr); });
        connect_sig(b, "clicked", +[](GtkWidget* btn, gpointer) {
            auto* info = static_cast<std::pair<MainPanel*, std::string>*>(g_object_get_data(G_OBJECT(btn), "mimo-inj"));
            if (info->first->cb_.save_config) info->first->cb_.save_config(nlohmann::json({{"injectMethod", info->second}}).dump());
            info->first->populate_from_config();
        }, nullptr);
        inject_chips_[i] = b;
        gtk_box_pack_start(GTK_BOX(inj_icons), b, FALSE, FALSE, 0);
    }
    gtk_box_pack_start(GTK_BOX(inj_row), inj_icons, FALSE, FALSE, 0);

    sw_mic_ = create_toggle_switch(true, [this](bool on) {
        if (cb_.save_config) cb_.save_config(nlohmann::json({{"keepMicWarm", on}}).dump());
    }, &light_theme_);
    sw_strip_ = create_toggle_switch(false, [this](bool on) {
        if (cb_.save_config) cb_.save_config(nlohmann::json({{"stripTrailingPunct", on}}).dump());
    }, &light_theme_);
    sw_autostart_ = create_toggle_switch(false, [this](bool on) {
        if (cb_.save_config) cb_.save_config(nlohmann::json({{"autostart", on}}).dump());
    }, &light_theme_);

    add_section(zh_ ? "触发与输出" : "TRIGGER & OUTPUT", {
        {zh_ ? "点按切换" : "Press to toggle", zh_ ? "按一下开始录音，再按一下结束。关掉则为长按录制。" : "Press once to start, again to stop.", sw_toggle_},
        {zh_ ? "快捷键" : "Shortcut", zh_ ? "点击键帽直接重新绑定组合键。" : "Click the keycaps to rebind.", btn_bind_},
        {zh_ ? "注入方式" : "Injection", zh_ ? "通过输入法整段提交；失败时自动复制结果。" : "Commit via input method; auto-copy on failure.", inj_row},
        {zh_ ? "麦克风常驻" : "Keep microphone warm", zh_ ? "保持采集，按下即录不掉字。关闭后录音结束即释放。" : "Zero start latency; off releases mic after use.", sw_mic_},
        {zh_ ? "去掉句尾标点" : "Strip trailing punctuation", zh_ ? "适合命令行或代码输入。" : "Handy for shell or code input.", sw_strip_},
        {zh_ ? "开机自启" : "Start on login", zh_ ? "登录后在后台常驻，不弹面板。" : "Start in background at login.", sw_autostart_}
    });

    // Appearance & Runtime section
    sw_auto_theme_ = create_toggle_switch(false, [this](bool on) {
        std::string next = on ? "auto" : (light_theme_ ? "light" : "dark");
        apply_css(next);
        if (cb_.save_config) cb_.save_config(nlohmann::json({{"theme", next}}).dump());
    }, &light_theme_);

    GtkWidget* pos_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    pos_cap_ = make_label(zh_ ? "底部居中" : "Bottom center", "choice-cap");
    gtk_box_pack_start(GTK_BOX(pos_row), pos_cap_, FALSE, FALSE, 0);
    GtkWidget* pos_icons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    const char* ps_v[2] = {"bottom", "top"};
    const char* ps_t[2] = {zh_ ? "底部居中" : "Bottom center", zh_ ? "顶部居中" : "Top center"};
    for (int i = 0; i < 2; ++i) {
        GtkWidget* b = gtk_button_new();
        set_class(b, "choice-ic", true);
        gtk_widget_set_tooltip_text(b, ps_t[i]);
        gtk_container_add(GTK_CONTAINER(b), make_cairo_icon(18, [i](cairo_t* cr, double r, double g, double bcol) {
            cairo_set_source_rgb(cr, r, g, bcol);
            cairo_set_line_width(cr, 1.35);
            rounded_rect(cr, 1.5, 2.5, 15, 11, 2.0);
            cairo_stroke(cr);
            double py = (i == 0) ? 10.2 : 4.2;
            rounded_rect(cr, 5.2, py, 7.6, 1.8, 0.9);
            cairo_fill(cr);
        }));
        auto* p = new std::pair<MainPanel*, std::string>(this, ps_v[i]);
        g_object_set_data_full(G_OBJECT(b), "mimo-ps", p, +[](gpointer ptr) { delete static_cast<std::pair<MainPanel*, std::string>*>(ptr); });
        connect_sig(b, "clicked", +[](GtkWidget* btn, gpointer) {
            auto* info = static_cast<std::pair<MainPanel*, std::string>*>(g_object_get_data(G_OBJECT(btn), "mimo-ps"));
            if (info->first->cb_.save_config) info->first->cb_.save_config(nlohmann::json({{"overlayPosition", info->second}}).dump());
            info->first->populate_from_config();
        }, nullptr);
        pos_chips_[i] = b;
        gtk_box_pack_start(GTK_BOX(pos_icons), b, FALSE, FALSE, 0);
    }
    gtk_box_pack_start(GTK_BOX(pos_row), pos_icons, FALSE, FALSE, 0);

    GtkWidget* env_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    env_msg_lbl_ = make_label("fcitx5 · layer-shell · parec", "env-lbl");
    GtkWidget* bcfg = gtk_button_new();
    set_class(bcfg, "icon-btn", true);
    set_class(bcfg, "bordered", true);
    gtk_widget_set_tooltip_text(bcfg, zh_ ? "打开配置目录" : "Open config folder");
    gtk_container_add(GTK_CONTAINER(bcfg), make_cairo_icon(14, [](cairo_t* cr, double r, double g, double b) {
        cairo_set_source_rgb(cr, r, g, b);
        cairo_set_line_width(cr, 1.45);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
        cairo_move_to(cr, 1.5, 4.0); cairo_line_to(cr, 1.5, 11.8); cairo_line_to(cr, 12.5, 11.8);
        cairo_line_to(cr, 12.5, 4.8); cairo_line_to(cr, 7.2, 4.8); cairo_line_to(cr, 5.8, 3.0);
        cairo_line_to(cr, 2.5, 3.0); cairo_close_path(cr);
        cairo_stroke(cr);
    }));
    connect_sig(bcfg, "clicked", +[](GtkWidget*, gpointer ud) {
        auto* self = static_cast<MainPanel*>(ud);
        if (self->cb_.open_config_dir) self->cb_.open_config_dir();
    }, this);

    GtkWidget* bquit = make_confirm_icon_button(
        14,
        zh_ ? "退出后台服务" : "Quit background service",
        zh_ ? "再次点击确认退出" : "Click again to quit",
        [](cairo_t* cr, double r, double g, double b) { draw_power_glyph(cr, 14, r, g, b); },
        [this]() { if (cb_.quit_app) cb_.quit_app(); });
    set_class(bquit, "bordered", true);

    gtk_box_pack_start(GTK_BOX(env_box), env_msg_lbl_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(env_box), bcfg, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(env_box), bquit, FALSE, FALSE, 0);

    add_section(zh_ ? "外观与环境" : "APPEARANCE & RUNTIME", {
        {zh_ ? "跟随系统主题" : "Follow system theme", zh_ ? "开启后随桌面浅深色自动切换，也可在标题栏一键切换。" : "Auto-sync with system appearance.", sw_auto_theme_},
        {zh_ ? "悬浮窗位置" : "Overlay position", zh_ ? "录音时在屏幕出现的位置。" : "Where the overlay appears while recording.", pos_row},
        {zh_ ? "运行环境" : "Runtime", zh_ ? "输入法桥接、悬浮层与后台服务。" : "Input bridge, overlay & background service.", env_box}
    });

    return page;
}

void MainPanel::render_keycaps(GtkWidget* box, const std::vector<std::string>& keys, bool show_edit_icon) {
    if (!box) return;
    clear_container(box);
    for (size_t i = 0; i < keys.size(); ++i) {
        if (i > 0) gtk_box_pack_start(GTK_BOX(box), make_label("+", "kbd-plus"), FALSE, FALSE, 0);
        std::string lbl = (keys[i] == "Super") ? "Win" : keys[i];
        gtk_box_pack_start(GTK_BOX(box), make_label(lbl.c_str(), "kbd"), FALSE, FALSE, 0);
    }
    if (show_edit_icon) {
        GtkWidget* ed = make_cairo_icon(12, [](cairo_t* cr, double r, double g, double b) {
            cairo_set_source_rgba(cr, r, g, b, 0.55);
            cairo_set_line_width(cr, 1.3);
            cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
            cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
            cairo_move_to(cr, 7.8, 2.2); cairo_line_to(cr, 9.8, 4.2);
            cairo_line_to(cr, 4.0, 10.0); cairo_line_to(cr, 1.8, 10.2);
            cairo_line_to(cr, 2.0, 8.0); cairo_close_path(cr);
            cairo_stroke(cr);
        });
        gtk_widget_set_margin_start(ed, 3);
        gtk_box_pack_start(GTK_BOX(box), ed, FALSE, FALSE, 0);
    }
    gtk_widget_show_all(box);
}

void MainPanel::start_key_capture() {
    if (!window_ || !hotkey_keys_box_) return;
    capturing_keys_ = true;
    held_keys_.clear();
    seen_mods_.clear();
    set_class(btn_bind_, "capturing", true);
    clear_container(hotkey_keys_box_);
    GtkWidget* prompt = make_label(zh_ ? "按下组合键… (Esc 取消)" : "Press combo… (Esc cancel)", "tx-ac");
    gtk_box_pack_start(GTK_BOX(hotkey_keys_box_), prompt, FALSE, FALSE, 0);
    gtk_widget_show_all(hotkey_keys_box_);
}

void MainPanel::populate_from_config() {
    if (!window_) return;
    auto cfg = cb_.get_config ? cb_.get_config() : AppConfig{};
    zh_ = (cfg.ui_lang != "en");

    if (lang_code_lbl_) gtk_label_set_text(GTK_LABEL(lang_code_lbl_), zh_ ? "中" : "EN");
    set_toggle_switch(sw_auto_theme_, cfg.theme == "auto" || cfg.theme.empty());

    if (std::string(gtk_entry_get_text(GTK_ENTRY(in_key_))) != cfg.api_key) {
        gtk_entry_set_text(GTK_ENTRY(in_key_), cfg.api_key.c_str());
    }
    if (std::string(gtk_entry_get_text(GTK_ENTRY(in_url_))) != cfg.base_url) {
        gtk_entry_set_text(GTK_ENTRY(in_url_), cfg.base_url.c_str());
    }
    if (std::string(gtk_entry_get_text(GTK_ENTRY(in_model_))) != cfg.model) {
        gtk_entry_set_text(GTK_ENTRY(in_model_), cfg.model.c_str());
    }

    const char* al_vals[3] = {"auto", "zh", "en"};
    for (int i = 0; i < 3; ++i) set_class(asr_lang_chips_[i], "on", cfg.asr_language == al_vals[i]);
    if (asr_lang_cap_) {
        const char* cap = cfg.asr_language == "zh" ? (zh_ ? "中文" : "Chinese")
                        : (cfg.asr_language == "en" ? "English" : (zh_ ? "自动识别" : "Auto"));
        gtk_label_set_text(GTK_LABEL(asr_lang_cap_), cap);
    }

    bool preview_inj = (cfg.inject_method == "preview");
    set_class(inject_chips_[0], "on", !preview_inj);
    set_class(inject_chips_[1], "on", preview_inj);
    if (inject_cap_) {
        gtk_label_set_text(GTK_LABEL(inject_cap_),
            preview_inj ? (zh_ ? "仅转写" : "Transcribe") : (zh_ ? "输入法直注" : "Direct input"));
    }

    bool top_pos = (cfg.overlay_position == "top");
    set_class(pos_chips_[0], "on", !top_pos);
    set_class(pos_chips_[1], "on", top_pos);
    if (pos_cap_) {
        gtk_label_set_text(GTK_LABEL(pos_cap_),
            top_pos ? (zh_ ? "顶部居中" : "Top center") : (zh_ ? "底部居中" : "Bottom center"));
    }

    set_toggle_switch(sw_toggle_, cfg.mode == "toggle");
    set_toggle_switch(sw_mic_, cfg.keep_mic_warm);
    set_toggle_switch(sw_strip_, cfg.strip_trailing_punct);
    set_toggle_switch(sw_autostart_, cfg.autostart);

    if (!capturing_keys_) render_keycaps(hotkey_keys_box_, cfg.hotkey, true);
    render_keycaps(hero_keys_box_, cfg.hotkey, true);
    gtk_label_set_text(GTK_LABEL(hero_hint_lbl_),
                       cfg.mode == "toggle" ? (zh_ ? "点按开始 · 再按结束" : "Press to start · Press to stop")
                                            : (zh_ ? "长按说话 · 松手输入" : "Hold to talk · Release to insert"));

    std::string ep = cfg.base_url;
    if (ep.rfind("https://", 0) == 0) ep = ep.substr(8);
    else if (ep.rfind("http://", 0) == 0) ep = ep.substr(7);
    gtk_label_set_text(GTK_LABEL(lab_endpoint_lbl_), ep.c_str());
    gtk_label_set_text(GTK_LABEL(meta_model_lbl_), cfg.model.c_str());
    gtk_label_set_text(GTK_LABEL(meta_lang_lbl_),
        cfg.asr_language == "auto" ? (zh_ ? "自动" : "Auto") : (cfg.asr_language == "zh" ? "中文" : "EN"));

    sync_history_view();
}

void MainPanel::sync_history_view() {
    if (!window_ || !rec_list_box_) return;
    auto cfg = cb_.get_config ? cb_.get_config() : AppConfig{};

    std::time_t now_tt = std::time(nullptr);
    std::tm tm_today{};
    localtime_r(&now_tt, &tm_today);
    tm_today.tm_hour = 0; tm_today.tm_min = 0; tm_today.tm_sec = 0;
    int64_t today_ms = static_cast<int64_t>(std::mktime(&tm_today)) * 1000;

    int today_count = 0;
    size_t today_chars = 0;
    int64_t total_ms = 0;
    for (const auto& h : cfg.history) {
        total_ms += h.duration_ms;
        if (h.at >= today_ms) {
            today_count++;
            today_chars += static_cast<size_t>(g_utf8_strlen(h.text.c_str(), -1));
        }
    }
    gtk_label_set_text(GTK_LABEL(st_count_lbl_), std::to_string(today_count).c_str());
    gtk_label_set_text(GTK_LABEL(st_chars_lbl_), std::to_string(today_chars).c_str());
    gtk_label_set_text(GTK_LABEL(st_time_lbl_), std::to_string(total_ms / 60000).c_str());

    clear_container(rec_list_box_);
    if (cfg.history.empty()) {
        GtkWidget* emp = make_label(zh_ ? "暂无转写记录" : "No transcriptions yet", "tx-muted", 0.5);
        gtk_widget_set_margin_top(emp, 28);
        gtk_widget_set_margin_bottom(emp, 28);
        gtk_box_pack_start(GTK_BOX(rec_list_box_), emp, FALSE, FALSE, 0);
        gtk_widget_show_all(rec_list_box_);
        return;
    }

    size_t limit = std::min<size_t>(30, cfg.history.size());
    for (size_t i = 0; i < limit; ++i) {
        const auto& h = cfg.history[i];
        GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
        set_class(row, "rec-row", true);
        if (i + 1 == limit) set_class(row, "last", true);

        std::time_t tt = h.at > 0 ? static_cast<std::time_t>(h.at / 1000) : std::time(nullptr);
        std::tm ltm{};
        localtime_r(&tt, &ltm);
        char hm[16], dur[16];
        std::snprintf(hm, sizeof(hm), "%02d:%02d", ltm.tm_hour, ltm.tm_min);
        int sec = static_cast<int>(std::min<int64_t>(59, h.duration_ms / 1000));
        std::snprintf(dur, sizeof(dur), "00:%02d", sec);

        GtkWidget* tbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
        gtk_widget_set_size_request(tbox, 42, -1);
        gtk_box_pack_start(GTK_BOX(tbox), make_label(hm, "rec-time"), FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(tbox), make_label(dur, "rec-dur"), FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(row), tbox, FALSE, FALSE, 0);

        GtkWidget* txt = make_label(h.text.c_str(), "rec-text");
        gtk_label_set_line_wrap(GTK_LABEL(txt), TRUE);
        gtk_label_set_lines(GTK_LABEL(txt), 2);
        gtk_label_set_ellipsize(GTK_LABEL(txt), PANGO_ELLIPSIZE_END);
        gtk_label_set_selectable(GTK_LABEL(txt), TRUE);
        gtk_box_pack_start(GTK_BOX(row), txt, TRUE, TRUE, 0);

        std::string text_copy = h.text;
        GtkWidget* bcp = make_copy_icon_button(13, zh_ ? "复制" : "Copy", [this, text_copy]() {
            if (cb_.copy_text) cb_.copy_text(text_copy);
            show_toast(zh_ ? "已复制" : "Copied");
        });
        gtk_widget_set_valign(bcp, GTK_ALIGN_CENTER);
        gtk_box_pack_end(GTK_BOX(row), bcp, FALSE, FALSE, 0);

        gtk_box_pack_start(GTK_BOX(rec_list_box_), row, FALSE, FALSE, 0);
    }
    gtk_widget_show_all(rec_list_box_);
}

void MainPanel::sync_state_views(bool /*force*/) {
    if (!window_) return;
    const auto& s = state_;
    set_class(hero_box_, "err", s.phase == Phase::Error);

    std::string label = zh_ ? "就绪" : "Ready";
    std::string sub = zh_ ? "后台监听中" : "Listening in background";

    if (s.phase == Phase::Recording) {
        label = zh_ ? "正在录音" : "Recording";
        sub = zh_ ? "松手结束" : "Release to finish";
        gtk_label_set_text(GTK_LABEL(out_stat_lbl_), zh_ ? "识别中…" : "Transcribing…");
        set_class(out_stat_lbl_, "tx-ac", true);
        set_class(out_stat_lbl_, "tx-ok", false);
        set_class(out_stat_lbl_, "tx-err", false);
        gtk_label_set_text(GTK_LABEL(lab_hint_lbl_), zh_ ? "松手结束" : "Release to finish");
    } else if (s.phase == Phase::Transcribing) {
        label = zh_ ? "识别中" : "Transcribing";
        sub = s.text.empty() ? "…" : s.text;
        gtk_label_set_text(GTK_LABEL(out_stat_lbl_), zh_ ? "识别中…" : "Transcribing…");
        set_class(out_stat_lbl_, "tx-ac", true);
    } else if (s.phase == Phase::Injecting) {
        label = zh_ ? "正在提交" : "Committing";
        sub = s.text;
        gtk_label_set_text(GTK_LABEL(out_stat_lbl_), label.c_str());
    } else if (s.phase == Phase::Done) {
        label = s.preview_only ? (zh_ ? "转写完成" : "Transcribed") : (zh_ ? "已提交给输入法" : "Submitted");
        sub = s.text;
        gtk_label_set_text(GTK_LABEL(out_stat_lbl_), label.c_str());
        set_class(out_stat_lbl_, "tx-ac", false);
        set_class(out_stat_lbl_, "tx-ok", true);
        set_class(out_stat_lbl_, "tx-err", false);
        gtk_label_set_text(GTK_LABEL(lab_hint_lbl_), zh_ ? "按住麦克风说话，松开立刻出字" : "Hold the mic, release to insert");
    } else if (s.phase == Phase::Error) {
        label = zh_ ? "出错了" : "Error";
        if (s.copied_fallback) {
            sub = zh_ ? "未能注入，已自动复制到剪贴板，请手动粘贴。" : "Insertion failed. Copied to clipboard.";
        } else if (s.error == "NO_API_KEY") {
            label = zh_ ? "还没填 API Key" : "No API key yet";
            sub = zh_ ? "到设置里填一个就能用了" : "Add one in Settings";
        } else if (s.error == "EMPTY_RESULT") {
            sub = zh_ ? "没听清，再来一次" : "Nothing heard, try again";
        } else {
            sub = s.error;
        }
        gtk_label_set_text(GTK_LABEL(out_stat_lbl_), zh_ ? "失败" : "Failed");
        set_class(out_stat_lbl_, "tx-ac", false);
        set_class(out_stat_lbl_, "tx-ok", false);
        set_class(out_stat_lbl_, "tx-err", true);
        gtk_label_set_text(GTK_LABEL(lab_hint_lbl_), zh_ ? "按住麦克风说话，松开立刻出字" : "Hold the mic, release to insert");
    } else {
        gtk_label_set_text(GTK_LABEL(out_stat_lbl_), zh_ ? "等待输入" : "Waiting");
        set_class(out_stat_lbl_, "tx-ac", false);
        set_class(out_stat_lbl_, "tx-ok", false);
        set_class(out_stat_lbl_, "tx-err", false);
        gtk_label_set_text(GTK_LABEL(lab_hint_lbl_), zh_ ? "按住麦克风说话，松开立刻出字" : "Hold the mic, release to insert");
    }

    gtk_label_set_text(GTK_LABEL(hero_status_lbl_), label.c_str());
    gtk_label_set_text(GTK_LABEL(hero_sub_lbl_), sub.c_str());

    if (!s.text.empty()) {
        set_class(out_text_lbl_, "ph", false);
        gtk_label_set_text(GTK_LABEL(out_text_lbl_), s.text.c_str());
    }
    if (s.latency_ms > 0) {
        std::string lat = std::to_string(s.latency_ms) + " ms";
        gtk_label_set_text(GTK_LABEL(meta_lat_lbl_), lat.c_str());
    }
    if (s.peak >= 0.0) {
        double db = 20.0 * std::log10(std::max(s.peak, 1e-6));
        char buf[48];
        std::snprintf(buf, sizeof(buf), "%.0f dB", db);
        gtk_label_set_text(GTK_LABEL(peak_tip_lbl_), buf);
        set_class(peak_tip_lbl_, "tx-err", db < -38.0);
        set_class(peak_tip_lbl_, "tx-warn", db > -4.0);
        set_class(peak_tip_lbl_, "tx-ok", db >= -38.0 && db <= -4.0);
        gtk_widget_set_sensitive(btn_replay_, TRUE);
    }

    gtk_widget_queue_draw(orb_area_);
    gtk_widget_queue_draw(mic_area_);
    gtk_widget_queue_draw(wave_area_);
}

void MainPanel::sync_hotkey_status_view() {
    if (!window_) return;
    if (svc_dot_) gtk_widget_queue_draw(svc_dot_);
    if (svc_dot_btn_) {
        if (hk_status_.ready) {
            char tip[128];
            std::snprintf(tip, sizeof(tip),
                          zh_ ? "后台监听中 · %zu 个输入设备（点击查看环境）" : "Listening · %zu input devices",
                          hk_status_.devices);
            gtk_widget_set_tooltip_text(svc_dot_btn_, tip);
        } else {
            gtk_widget_set_tooltip_text(svc_dot_btn_, zh_ ? "全局快捷键未生效（点击查看）" : "Global shortcut inactive");
        }
    }
    if (!hk_status_.ready) {
        std::string msg = (zh_ ? "全局快捷键未生效：" : "Global shortcut inactive: ") +
                          (hk_status_.permission_error.empty() ? (zh_ ? "没找到键盘设备" : "no keyboard device") : hk_status_.permission_error) +
                          (zh_ ? "\n执行 sudo ./install.sh --grant-input，授权立即生效。" : "\nRun sudo ./install.sh --grant-input; applies immediately.");
        gtk_label_set_text(GTK_LABEL(perm_notice_lbl_), msg.c_str());
        gtk_widget_show(perm_notice_lbl_);
    } else {
        gtk_widget_hide(perm_notice_lbl_);
    }
}

void MainPanel::sync_env_view() {
    if (!window_ || !env_msg_lbl_) return;
    auto env = cb_.get_env_status ? cb_.get_env_status() : EnvCheckStatus{};
    std::vector<std::string> missing;
    if (!env.input_bridge) missing.push_back(zh_ ? "输入法桥接" : "input bridge");
    if (!env.layer_shell) missing.push_back(zh_ ? "悬浮层" : "overlay");
    if (!env.parec) missing.push_back("pulseaudio-utils");
    if (!missing.empty()) {
        std::string s = zh_ ? "未就绪：" : "Unavailable: ";
        for (size_t i = 0; i < missing.size(); ++i) {
            if (i > 0) s += " / ";
            s += missing[i];
        }
        gtk_label_set_text(GTK_LABEL(env_msg_lbl_), s.c_str());
        set_class(env_msg_lbl_, "tx-err", true);
        set_class(env_msg_lbl_, "env-lbl", false);
    } else {
        gtk_label_set_text(GTK_LABEL(env_msg_lbl_), "● fcitx5  ● layer-shell  ● parec");
        set_class(env_msg_lbl_, "tx-err", false);
        set_class(env_msg_lbl_, "env-lbl", true);
    }
}

void MainPanel::clear_clipboard_widgets() {
    if (clip_list_box_) clear_container(clip_list_box_);
}

void MainPanel::populate_clipboard_list() {
    if (!window_ || !clip_list_box_) return;
    clear_container(clip_list_box_);
    auto items = cb_.clipboard_list ? cb_.clipboard_list() : std::vector<ClipboardItem>{};
    std::string clip_dir = cb_.clipboard_dir ? cb_.clipboard_dir() : "";

    size_t text_bytes = 0;
    for (const auto& it : items) {
        if (it.image.empty()) text_bytes += it.text.size() + it.source_path.size();
    }
    if (clip_quota_lbl_) {
        std::string q = format_bytes(text_bytes) + "/20MB · " + (zh_ ? "图3天" : "3d img");
        gtk_label_set_text(GTK_LABEL(clip_quota_lbl_), q.c_str());
    }

    if (items.empty()) {
        GtkWidget* emp = make_label(zh_ ? "暂无剪贴板记录" : "No clipboard items yet", "tx-muted", 0.5);
        gtk_widget_set_margin_top(emp, 28);
        gtk_widget_set_margin_bottom(emp, 28);
        gtk_box_pack_start(GTK_BOX(clip_list_box_), emp, FALSE, FALSE, 0);
        gtk_widget_show_all(clip_list_box_);
        return;
    }

    int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();

    for (size_t idx = 0; idx < items.size(); ++idx) {
        const auto& item = items[idx];
        GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
        set_class(row, "rec-row", true);
        if (idx + 1 == items.size()) set_class(row, "last", true);

        bool is_img = !item.image.empty();
        if (is_img) {
            GtkWidget* badge = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
            set_class(badge, "clip-badge", true);
            set_class(badge, "img", true);
            gtk_widget_set_valign(badge, GTK_ALIGN_CENTER);
            GdkPixbuf* pb = cb_.load_thumb ? cb_.load_thumb(item) : nullptr;
            if (pb) {
                GdkPixbuf* scaled = gdk_pixbuf_scale_simple(pb, 34, 34, GDK_INTERP_BILINEAR);
                g_object_unref(pb);
                if (scaled) {
                    GtkWidget* img = gtk_image_new_from_pixbuf(scaled);
                    g_object_unref(scaled);
                    gtk_container_add(GTK_CONTAINER(badge), img);
                }
            } else {
                gtk_box_pack_start(GTK_BOX(badge), make_cairo_icon(15, [](cairo_t* cr, double r, double g, double b) {
                    draw_image_glyph(cr, 15, r, g, b);
                }), TRUE, TRUE, 0);
            }
            gtk_box_pack_start(GTK_BOX(row), badge, FALSE, FALSE, 0);
        } else {
            GtkWidget* badge = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
            set_class(badge, "clip-badge", true);
            gtk_widget_set_valign(badge, GTK_ALIGN_CENTER);
            gtk_box_pack_start(GTK_BOX(badge), make_cairo_icon(14, [](cairo_t* cr, double r, double g, double b) {
                cairo_set_source_rgb(cr, r, g, b);
                cairo_set_line_width(cr, 1.45);
                cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
                cairo_move_to(cr, 2.5, 4.0); cairo_line_to(cr, 10.5, 4.0);
                cairo_move_to(cr, 2.5, 7.0); cairo_line_to(cr, 12.0, 7.0);
                cairo_move_to(cr, 2.5, 10.0); cairo_line_to(cr, 9.0, 10.0);
                cairo_stroke(cr);
            }), TRUE, TRUE, 0);
            gtk_box_pack_start(GTK_BOX(row), badge, FALSE, FALSE, 0);
        }

        GtkWidget* col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
        gtk_widget_set_valign(col, GTK_ALIGN_CENTER);
        std::string pstr = item.display_path(clip_dir);
        std::string title;
        if (is_img) {
            title = !item.source_path.empty()
                        ? fs::path(item.source_path).filename().string()
                        : item.image;
        } else {
            title = make_valid_utf8(item.text);
            for (char& ch : title) {
                if (ch == '\n' || ch == '\r' || ch == '\t') ch = ' ';
            }
            title = truncate_utf8_bytes(title, 180, "…");
        }
        GtkWidget* tlbl = make_label(make_valid_utf8(title).c_str(), "rec-text");
        gtk_label_set_ellipsize(GTK_LABEL(tlbl), PANGO_ELLIPSIZE_END);
        gtk_box_pack_start(GTK_BOX(col), tlbl, FALSE, FALSE, 0);

        std::string sub_str;
        std::time_t tt = item.at > 0 ? static_cast<std::time_t>(item.at / 1000) : std::time(nullptr);
        std::tm ltm{};
        localtime_r(&tt, &ltm);
        char hm[16];
        std::snprintf(hm, sizeof(hm), "%02d:%02d", ltm.tm_hour, ltm.tm_min);
        if (is_img) {
            int64_t rem_ms = std::max<int64_t>(0, ClipboardStore::DEFAULT_IMAGE_RETENTION_MS - std::max<int64_t>(0, now_ms - item.at));
            int rem_h = static_cast<int>(rem_ms / 3600000);
            char rbuf[48];
            if (rem_h >= 24) {
                std::snprintf(rbuf, sizeof(rbuf), zh_ ? "%s · 剩 %d 天 %d 小时" : "%s · %dd %dh left",
                              hm, rem_h / 24, rem_h % 24);
            } else {
                std::snprintf(rbuf, sizeof(rbuf), zh_ ? "%s · 剩 %d 小时" : "%s · %dh left", hm, rem_h);
            }
            sub_str = rbuf;
        } else {
            sub_str = std::string(hm) + " · " + format_bytes(item.text.size() + item.source_path.size());
        }
        GtkWidget* slbl = make_label(sub_str.c_str(), "clip-sub");
        gtk_label_set_ellipsize(GTK_LABEL(slbl), PANGO_ELLIPSIZE_END);
        gtk_box_pack_start(GTK_BOX(col), slbl, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(row), col, TRUE, TRUE, 0);

        GtkWidget* acts = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
        gtk_widget_set_valign(acts, GTK_ALIGN_CENTER);
        auto add_clip_act = [&](const char* mode, const char* tip, auto draw_ic) {
            std::string id = item.id;
            std::string m = mode;
            std::string t = tip;
            GtkWidget* b = gtk_button_new();
            set_class(b, "icon-btn", true);
            gtk_widget_set_tooltip_text(b, tip);
            auto* st = new CopyBtnState{false, 0, [this, id, m, t]() {
                std::string err;
                if (cb_.clipboard_copy) {
                    if (cb_.clipboard_copy(id, m, err)) show_toast(t);
                    else show_toast(err);
                }
            }};
            g_object_set_data_full(G_OBJECT(b), "mimo-cpst", st, +[](gpointer p) {
                auto* s = static_cast<CopyBtnState*>(p);
                if (s->timer_id) g_source_remove(s->timer_id);
                delete s;
            });
            gtk_container_add(GTK_CONTAINER(b), make_cairo_icon(13, [b, draw_ic](cairo_t* cr, double r, double g, double bc) {
                auto* s = static_cast<CopyBtnState*>(g_object_get_data(G_OBJECT(b), "mimo-cpst"));
                if (s && s->ok) draw_check_glyph(cr, 13, r, g, bc);
                else draw_ic(cr, 13, r, g, bc);
            }));
            connect_sig(b, "clicked", +[](GtkWidget* bw, gpointer) {
                auto* s = static_cast<CopyBtnState*>(g_object_get_data(G_OBJECT(bw), "mimo-cpst"));
                if (!s) return;
                if (s->on_click) s->on_click();
                s->ok = true;
                set_class(bw, "ok", true);
                gtk_widget_queue_draw(bw);
                if (s->timer_id) g_source_remove(s->timer_id);
                s->timer_id = g_timeout_add(1300, +[](gpointer ud) -> gboolean {
                    GtkWidget* btnw = GTK_WIDGET(ud);
                    auto* cs = static_cast<CopyBtnState*>(g_object_get_data(G_OBJECT(btnw), "mimo-cpst"));
                    if (cs) {
                        cs->timer_id = 0;
                        cs->ok = false;
                        set_class(btnw, "ok", false);
                        gtk_widget_queue_draw(btnw);
                    }
                    return G_SOURCE_REMOVE;
                }, bw);
            }, nullptr);
            gtk_box_pack_start(GTK_BOX(acts), b, FALSE, FALSE, 0);
        };

        if (!item.text.empty()) {
            add_clip_act("text", zh_ ? "复制文字" : "Copy text",
                         [](cairo_t* cr, double sz, double r, double g, double b) { draw_copy_glyph(cr, sz, r, g, b); });
        }
        if (is_img) {
            add_clip_act("image", zh_ ? "复制图像" : "Copy image",
                         [](cairo_t* cr, double sz, double r, double g, double b) { draw_image_glyph(cr, sz, r, g, b); });
        }
        if (!pstr.empty()) {
            add_clip_act("path", zh_ ? "复制路径" : "Copy path",
                         [](cairo_t* cr, double sz, double r, double g, double b) { draw_link_glyph(cr, sz, r, g, b); });
        }
        gtk_box_pack_end(GTK_BOX(row), acts, FALSE, FALSE, 0);

        gtk_box_pack_start(GTK_BOX(clip_list_box_), row, FALSE, FALSE, 0);
    }
    gtk_widget_show_all(clip_list_box_);
}

void MainPanel::update_anim_timer() {
    bool needs = window_ && (state_.phase == Phase::Recording || state_.phase == Phase::Done);
    if (needs && !anim_timer_id_) {
        anim_timer_id_ = g_timeout_add(33, on_anim_tick, this);
    } else if (!needs && anim_timer_id_) {
        g_source_remove(anim_timer_id_);
        anim_timer_id_ = 0;
    }
}

gboolean MainPanel::on_anim_tick(gpointer ud) {
    auto* self = static_cast<MainPanel*>(ud);
    if (!self->window_) {
        self->anim_timer_id_ = 0;
        return G_SOURCE_REMOVE;
    }
    self->anim_phase_ += 0.033;
    if (self->orb_area_) gtk_widget_queue_draw(self->orb_area_);
    if (self->mic_area_) gtk_widget_queue_draw(self->mic_area_);
    if (self->wave_area_) gtk_widget_queue_draw(self->wave_area_);
    return G_SOURCE_CONTINUE;
}

void MainPanel::finish_bind(const std::vector<std::string>& keys) {
    static const char* ORDER[4] = {"Ctrl", "Super", "Alt", "Shift"};
    std::vector<std::string> sorted;
    for (const char* m : ORDER) {
        if (std::find(keys.begin(), keys.end(), m) != keys.end()) sorted.emplace_back(m);
    }
    for (const auto& k : keys) {
        if (std::find(std::begin(ORDER), std::end(ORDER), k) == std::end(ORDER)) sorted.push_back(k);
    }
    if (sorted.empty()) return;
    capturing_keys_ = false;
    held_keys_.clear();
    seen_mods_.clear();
    set_class(btn_bind_, "capturing", false);
    render_keycaps(hotkey_keys_box_, sorted, true);
    render_keycaps(hero_keys_box_, sorted, true);
    if (cb_.save_config) cb_.save_config(nlohmann::json({{"hotkey", sorted}}).dump());
}

gboolean MainPanel::on_window_key_press(GtkWidget*, GdkEventKey* ev, gpointer ud) {
    auto* self = static_cast<MainPanel*>(ud);
    if (!self->capturing_keys_) return FALSE;
    if (ev->keyval == GDK_KEY_Escape) {
        self->capturing_keys_ = false;
        self->held_keys_.clear();
        self->seen_mods_.clear();
        set_class(self->btn_bind_, "capturing", false);
        auto cfg = self->cb_.get_config ? self->cb_.get_config() : AppConfig{};
        self->render_keycaps(self->hotkey_keys_box_, cfg.hotkey, true);
        return TRUE;
    }
    std::string name = gdk_key_to_name(ev->keyval, ev->hardware_keycode);
    if (name.empty()) return TRUE;
    if (name == "Ctrl" || name == "Super" || name == "Alt" || name == "Shift") {
        self->held_keys_.insert(name);
        self->seen_mods_.insert(name);
        return TRUE;
    }
    std::vector<std::string> combo(self->seen_mods_.begin(), self->seen_mods_.end());
    for (const auto& k : self->held_keys_) {
        if (std::find(combo.begin(), combo.end(), k) == combo.end()) combo.push_back(k);
    }
    if (std::find(combo.begin(), combo.end(), name) == combo.end()) combo.push_back(name);
    self->finish_bind(combo);
    return TRUE;
}

gboolean MainPanel::on_window_key_release(GtkWidget*, GdkEventKey* ev, gpointer ud) {
    auto* self = static_cast<MainPanel*>(ud);
    if (!self->capturing_keys_) return FALSE;
    std::string name = gdk_key_to_name(ev->keyval, ev->hardware_keycode);
    if (name == "Ctrl" || name == "Super" || name == "Alt" || name == "Shift") {
        self->held_keys_.erase(name);
    }
    if (self->held_keys_.empty() && !self->seen_mods_.empty()) {
        std::vector<std::string> combo(self->seen_mods_.begin(), self->seen_mods_.end());
        self->finish_bind(combo);
    }
    return TRUE;
}

namespace {
GdkWindowEdge detect_edge(GtkWidget* w, double x, double y, const char*& cursor_name) {
    int width = gtk_widget_get_allocated_width(w);
    int height = gtk_widget_get_allocated_height(w);
    constexpr double B = 7.0;
    bool left = x < B, right = x >= width - B, top = y < B, bottom = y >= height - B;
    if (top && left) { cursor_name = "nw-resize"; return GDK_WINDOW_EDGE_NORTH_WEST; }
    if (top && right) { cursor_name = "ne-resize"; return GDK_WINDOW_EDGE_NORTH_EAST; }
    if (bottom && left) { cursor_name = "sw-resize"; return GDK_WINDOW_EDGE_SOUTH_WEST; }
    if (bottom && right) { cursor_name = "se-resize"; return GDK_WINDOW_EDGE_SOUTH_EAST; }
    if (top) { cursor_name = "n-resize"; return GDK_WINDOW_EDGE_NORTH; }
    if (bottom) { cursor_name = "s-resize"; return GDK_WINDOW_EDGE_SOUTH; }
    if (left) { cursor_name = "w-resize"; return GDK_WINDOW_EDGE_WEST; }
    if (right) { cursor_name = "e-resize"; return GDK_WINDOW_EDGE_EAST; }
    cursor_name = nullptr;
    return GDK_WINDOW_EDGE_SOUTH_EAST;
}
} // namespace

gboolean MainPanel::on_window_motion(GtkWidget* w, GdkEventMotion* ev, gpointer) {
    const char* cname = nullptr;
    detect_edge(w, ev->x, ev->y, cname);
    GdkWindow* gw = gtk_widget_get_window(w);
    if (!gw) return FALSE;
    if (cname) {
        GdkCursor* cur = gdk_cursor_new_from_name(gtk_widget_get_display(w), cname);
        gdk_window_set_cursor(gw, cur);
        if (cur) g_object_unref(cur);
    } else {
        gdk_window_set_cursor(gw, nullptr);
    }
    return FALSE;
}

gboolean MainPanel::on_window_button_press(GtkWidget* w, GdkEventButton* ev, gpointer) {
    if (ev->button != 1) return FALSE;
    const char* cname = nullptr;
    GdkWindowEdge edge = detect_edge(w, ev->x, ev->y, cname);
    if (cname) {
        gtk_window_begin_resize_drag(GTK_WINDOW(w), edge, static_cast<gint>(ev->button),
                                     static_cast<gint>(ev->x_root), static_cast<gint>(ev->y_root), ev->time);
        return TRUE;
    }
    return FALSE;
}

void MainPanel::stop_replay() {
    if (replay_watch_id_) {
        g_source_remove(replay_watch_id_);
        replay_watch_id_ = 0;
    }
    if (replay_pid_ > 0) {
        ::kill(replay_pid_, SIGTERM);
        g_spawn_close_pid(replay_pid_);
        replay_pid_ = 0;
    }
    if (btn_replay_) {
        set_class(btn_replay_, "accent", false);
        set_class(btn_replay_, "bordered", true);
        gtk_widget_set_tooltip_text(btn_replay_, zh_ ? "回听原始录音" : "Replay recording");
        if (btn_replay_ic_) gtk_widget_queue_draw(btn_replay_ic_);
    }
}

void MainPanel::toggle_replay() {
    if (replay_pid_ > 0) {
        stop_replay();
        return;
    }
    const char* tmp = std::getenv("TMPDIR");
    std::string wav = std::string(tmp && *tmp ? tmp : "/tmp") + "/mimo-asr/last.wav";
    if (!fs::exists(wav)) return;

    gchar* player = g_find_program_in_path("paplay");
    if (!player) player = g_find_program_in_path("pw-play");
    if (!player) return;

    const char* argv[] = {player, wav.c_str(), nullptr};
    GPid child = 0;
    if (g_spawn_async(nullptr, const_cast<gchar**>(argv), nullptr,
                      static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD),
                      nullptr, nullptr, &child, nullptr)) {
        replay_pid_ = child;
        set_class(btn_replay_, "bordered", false);
        set_class(btn_replay_, "accent", true);
        gtk_widget_set_tooltip_text(btn_replay_, zh_ ? "停止播放" : "Stop");
        if (btn_replay_ic_) gtk_widget_queue_draw(btn_replay_ic_);
        replay_watch_id_ = g_child_watch_add(child, +[](GPid pid, gint, gpointer ud) {
            auto* self = static_cast<MainPanel*>(ud);
            if (self->replay_pid_ == pid) {
                self->replay_pid_ = 0;
                self->replay_watch_id_ = 0;
                if (self->btn_replay_) {
                    set_class(self->btn_replay_, "accent", false);
                    set_class(self->btn_replay_, "bordered", true);
                    gtk_widget_set_tooltip_text(self->btn_replay_, self->zh_ ? "回听原始录音" : "Replay recording");
                    if (self->btn_replay_ic_) gtk_widget_queue_draw(self->btn_replay_ic_);
                }
            }
            g_spawn_close_pid(pid);
        }, this);
    }
    g_free(player);
}

} // namespace mimo
