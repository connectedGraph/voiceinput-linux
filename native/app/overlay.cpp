#include "overlay.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <gtk-layer-shell/gtk-layer-shell.h>
#include <pango/pangocairo.h>

namespace mimo {

namespace {

int64_t steady_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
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

std::string truncate_utf8_bytes(const std::string& s, size_t max_bytes, const char* suffix = "…") {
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

std::string format_hud_error(const AppState& st, bool en) {
    if (st.copied_fallback) {
        return en ? "Insertion failed. Copied; paste manually." : "未能注入，已复制，请手动粘贴";
    }
    const auto& e = st.error;
    if (e == "NO_API_KEY") return en ? "No API key" : "还没填 API Key";
    if (e == "EMPTY_RESULT") return en ? "Nothing heard, try again" : "没听清，再来一次";
    if (e == "FOCUS_CHANGED") return en ? "Focus changed. Result saved." : "焦点已改变，结果已保留";
    if (e == "NO_INPUT_FOCUS") return en ? "No input focus. Result saved." : "没有可用输入焦点，结果已保留";
    if (e == "INPUT_BRIDGE_UNAVAILABLE") return en ? "Input bridge unavailable. Result saved." : "输入法桥接未运行，结果已保留";
    return truncate_utf8_bytes(e, 70, "…");
}

} // namespace

OverlayHud::OverlayHud() {
    const char* wd = std::getenv("WAYLAND_DISPLAY");
    wayland_ = (wd && *wd);
}

OverlayHud::~OverlayHud() {
    destroy();
}

void OverlayHud::init() {
    if (wayland_) {
        ready_ = gtk_layer_is_supported();
    } else {
        ready_ = true;
    }
}

void OverlayHud::ensure_window() {
    if (window_) return;

    window_ = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_decorated(GTK_WINDOW(window_), FALSE);
    gtk_window_set_accept_focus(GTK_WINDOW(window_), FALSE);
    gtk_window_set_focus_on_map(GTK_WINDOW(window_), FALSE);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(window_), TRUE);
    gtk_window_set_skip_pager_hint(GTK_WINDOW(window_), TRUE);
    gtk_window_set_resizable(GTK_WINDOW(window_), FALSE);
    gtk_widget_set_app_paintable(window_, TRUE);

    GdkScreen* screen = gtk_widget_get_screen(window_);
    GdkVisual* visual = gdk_screen_get_rgba_visual(screen);
    if (visual) gtk_widget_set_visual(window_, visual);

    if (wayland_ && gtk_layer_is_supported()) {
        gtk_layer_init_for_window(GTK_WINDOW(window_));
        gtk_layer_set_namespace(GTK_WINDOW(window_), "mimo-asr");
        gtk_layer_set_layer(GTK_WINDOW(window_), GTK_LAYER_SHELL_LAYER_OVERLAY);
        gtk_layer_set_keyboard_mode(GTK_WINDOW(window_), GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
        gtk_layer_set_exclusive_zone(GTK_WINDOW(window_), 0);
        ready_ = true;
    } else {
        gtk_window_set_type_hint(GTK_WINDOW(window_), GDK_WINDOW_TYPE_HINT_NOTIFICATION);
        gtk_window_set_keep_above(GTK_WINDOW(window_), TRUE);
        gtk_window_stick(GTK_WINDOW(window_));
        ready_ = !wayland_;
    }

    draw_area_ = gtk_drawing_area_new();
    gtk_widget_set_size_request(draw_area_, 560, 96);
    g_signal_connect(draw_area_, "draw", G_CALLBACK(on_draw), this);
    gtk_container_add(GTK_CONTAINER(window_), draw_area_);
    gtk_widget_set_size_request(window_, 560, 96);
    gtk_window_resize(GTK_WINDOW(window_), 560, 96);

    g_signal_connect(window_, "realize", G_CALLBACK(+[](GtkWidget*, gpointer ud) {
        static_cast<OverlayHud*>(ud)->apply_input_passthrough();
    }), this);

    apply_position(position_);
}

void OverlayHud::apply_input_passthrough() {
    if (!window_) return;
    GdkWindow* gw = gtk_widget_get_window(window_);
    if (!gw) return;
    cairo_region_t* empty = cairo_region_create();
    gdk_window_input_shape_combine_region(gw, empty, 0, 0);
    cairo_region_destroy(empty);
}

void OverlayHud::apply_position(const std::string& pos) {
    position_ = (pos == "top") ? "top" : "bottom";
    if (!window_) return;
    bool top = (position_ == "top");
    if (wayland_ && gtk_layer_is_supported()) {
        gtk_layer_set_anchor(GTK_WINDOW(window_), GTK_LAYER_SHELL_EDGE_TOP, top);
        gtk_layer_set_anchor(GTK_WINDOW(window_), GTK_LAYER_SHELL_EDGE_BOTTOM, !top);
        gtk_layer_set_margin(GTK_WINDOW(window_),
                             top ? GTK_LAYER_SHELL_EDGE_TOP : GTK_LAYER_SHELL_EDGE_BOTTOM, 64);
    } else {
        GdkDisplay* dpy = gdk_display_get_default();
        GdkMonitor* mon = dpy ? gdk_display_get_primary_monitor(dpy) : nullptr;
        if (!mon && dpy) mon = gdk_display_get_monitor(dpy, 0);
        if (mon) {
            GdkRectangle wa{};
            gdk_monitor_get_workarea(mon, &wa);
            int x = wa.x + (wa.width - 560) / 2;
            int y = top ? (wa.y + 64) : (wa.y + wa.height - 160);
            gtk_window_move(GTK_WINDOW(window_), x, y);
        }
    }
}

bool OverlayHud::is_light_theme() const {
    if (state_.theme == "light") return true;
    if (state_.theme == "dark") return false;
    GtkSettings* s = gtk_settings_get_default();
    gboolean prefer_dark = FALSE;
    if (s) g_object_get(s, "gtk-application-prefer-dark-theme", &prefer_dark, nullptr);
    return !prefer_dark;
}

void OverlayHud::update(const AppState& st, const std::string& position) {
    bool phase_changed = (st.phase != state_.phase);
    state_ = st;
    if (phase_changed) {
        if (st.phase == Phase::Recording) {
            rec_start_ms_ = steady_ms();
            smooth_level_ = 0.0;
        }
        anim_t0_ms_ = steady_ms();
    }
    smooth_level_ = smooth_level_ * 0.4 + st.level * 0.6;
    if (position != position_) apply_position(position);
    update_anim_timer();
    if (visible_ && draw_area_) gtk_widget_queue_draw(draw_area_);
}

void OverlayHud::show() {
    ensure_window();
    if (hide_timer_id_) {
        g_source_remove(hide_timer_id_);
        hide_timer_id_ = 0;
    }
    visible_ = true;
    apply_position(position_);
    gtk_widget_show_all(window_);
    apply_input_passthrough();
    update_anim_timer();
    if (draw_area_) gtk_widget_queue_draw(draw_area_);
}

void OverlayHud::hide() {
    if (hide_timer_id_) {
        g_source_remove(hide_timer_id_);
        hide_timer_id_ = 0;
    }
    visible_ = false;
    update_anim_timer();
    if (window_) gtk_widget_hide(window_);
}

void OverlayHud::hide_soon(int ms) {
    if (hide_timer_id_) g_source_remove(hide_timer_id_);
    hide_timer_id_ = g_timeout_add(static_cast<guint>(std::max(1, ms)), on_hide_timer, this);
}

gboolean OverlayHud::on_hide_timer(gpointer user_data) {
    auto* self = static_cast<OverlayHud*>(user_data);
    self->hide_timer_id_ = 0;
    self->hide();
    return G_SOURCE_REMOVE;
}

void OverlayHud::update_anim_timer() {
    bool needs_anim = visible_ && (state_.phase == Phase::Recording || state_.phase == Phase::Transcribing);
    if (needs_anim && !anim_timer_id_) {
        anim_timer_id_ = g_timeout_add(33, on_anim_tick, this);
    } else if (!needs_anim && anim_timer_id_) {
        g_source_remove(anim_timer_id_);
        anim_timer_id_ = 0;
    }
}

gboolean OverlayHud::on_anim_tick(gpointer user_data) {
    auto* self = static_cast<OverlayHud*>(user_data);
    if (!self->visible_) {
        self->anim_timer_id_ = 0;
        return G_SOURCE_REMOVE;
    }
    if (self->draw_area_) gtk_widget_queue_draw(self->draw_area_);
    return G_SOURCE_CONTINUE;
}

void OverlayHud::destroy() {
    if (hide_timer_id_) { g_source_remove(hide_timer_id_); hide_timer_id_ = 0; }
    if (anim_timer_id_) { g_source_remove(anim_timer_id_); anim_timer_id_ = 0; }
    if (window_) {
        gtk_widget_destroy(window_);
        window_ = nullptr;
        draw_area_ = nullptr;
    }
    visible_ = false;
    ready_ = false;
}

gboolean OverlayHud::on_draw(GtkWidget*, cairo_t* cr, gpointer user_data) {
    auto* self = static_cast<OverlayHud*>(user_data);
    const auto& st = self->state_;
    bool light = self->is_light_theme();
    bool en = (st.ui_lang == "en");

    // Clear completely transparent background
    cairo_save(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_rgba(cr, 0, 0, 0, 0);
    cairo_paint(cr);
    cairo_restore(cr);

    // Pure ink-black / pure-white + warm-amber tokens (zero grey tokens, zero gradients)
    double ac_r = light ? 0.702 : 0.898, ac_g = light ? 0.404 : 0.624, ac_b = light ? 0.106 : 0.322;
    double ok_r = light ? 0.149 : 0.361, ok_g = light ? 0.490 : 0.769, ok_b = light ? 0.345 : 0.573;
    double err_r = light ? 0.737 : 0.886, err_g = light ? 0.251 : 0.388, err_b = light ? 0.204 : 0.337;
    double tx_r = light ? 0.090 : 0.980, tx_g = light ? 0.071 : 0.965, tx_b = light ? 0.047 : 0.933;

    constexpr double px = 8.0, py = 8.0, pw = 544.0, ph = 80.0, pr = 18.0;

    // Subtle elevation outline
    rounded_rect(cr, px, py + 2.0, pw, ph, pr);
    cairo_set_source_rgba(cr, 0, 0, 0, light ? 0.08 : 0.28);
    cairo_fill(cr);

    // Flat Pill background
    rounded_rect(cr, px, py, pw, ph, pr);
    if (light) cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.96);
    else cairo_set_source_rgba(cr, 0.035, 0.031, 0.027, 0.95);
    cairo_fill_preserve(cr);

    // Crisp hairline border
    if (st.phase == Phase::Done) cairo_set_source_rgba(cr, ok_r, ok_g, ok_b, 0.75);
    else if (st.phase == Phase::Error) cairo_set_source_rgba(cr, err_r, err_g, err_b, 0.75);
    else cairo_set_source_rgba(cr, tx_r, tx_g, tx_b, 0.17);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);

    double cy = py + ph * 0.5;
    double elapsed_s = static_cast<double>(steady_ms() - self->anim_t0_ms_) / 1000.0;

    // 1. Flat status dot with clean concentric ring
    double dot_x = px + 23.5;
    double dr = ac_r, dg = ac_g, db = ac_b, dot_alpha = 1.0;
    if (st.phase == Phase::Done) { dr = ok_r; dg = ok_g; db = ok_b; }
    else if (st.phase == Phase::Error) { dr = err_r; dg = err_g; db = err_b; }
    else if (st.phase == Phase::Recording) {
        dot_alpha = 0.65 + 0.35 * std::cos(elapsed_s * 2.0 * G_PI / 1.4);
    }

    cairo_set_source_rgba(cr, dr, dg, db, 0.22 * dot_alpha);
    cairo_arc(cr, dot_x, cy, 8.0, 0, 2 * G_PI);
    cairo_fill(cr);

    cairo_set_source_rgba(cr, dr, dg, db, dot_alpha);
    cairo_arc(cr, dot_x, cy, 3.5, 0, 2 * G_PI);
    cairo_fill(cr);

    // 2. Seven waveform bars
    double bars_x = dot_x + 18.5;
    double bar_w = 2.6, bar_gap = 2.6;
    bool settled = (st.phase != Phase::Recording);
    for (int i = 0; i < 7; ++i) {
        double h = 4.0;
        double alpha = settled ? 0.5 : 1.0;
        if (st.phase == Phase::Recording) {
            double center = 1.0 - std::abs(i - 3) / 4.0;
            double mod = 0.72 + 0.28 * std::sin(elapsed_s * 7.5 + i * 0.9);
            double lvl = std::max(0.08, self->smooth_level_);
            h = 4.5 + lvl * 20.0 * center * mod;
            h = std::clamp(h, 4.5, 23.0);
        }
        double bx = bars_x + i * (bar_w + bar_gap);
        double by = cy - h * 0.5;
        rounded_rect(cr, bx, by, bar_w, h, 1.3);
        cairo_set_source_rgba(cr, ac_r, ac_g, ac_b, alpha);
        cairo_fill(cr);
    }

    // 3. Right-side clock or Done checkmark
    double right_edge = px + pw - 20.0;
    double text_right_limit = right_edge - 52.0;

    if (st.phase == Phase::Done) {
        const char* done_lbl = st.preview_only ? (en ? "Transcribed" : "已转写") : (en ? "Submitted" : "已输入");
        PangoLayout* dl = pango_cairo_create_layout(cr);
        PangoFontDescription* dfd = pango_font_description_from_string("Geist, HarmonyOS Sans SC, Sans 9");
        pango_layout_set_font_description(dl, dfd);
        pango_layout_set_text(dl, done_lbl, -1);
        int dw = 0, dh = 0;
        pango_layout_get_pixel_size(dl, &dw, &dh);

        double lbl_x = right_edge - dw;
        double chk_x = lbl_x - 19.0;
        text_right_limit = chk_x - 14.0;

        cairo_set_source_rgba(cr, ok_r, ok_g, ok_b, 1.0);
        cairo_set_line_width(cr, 1.9);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
        cairo_move_to(cr, chk_x + 2.0, cy + 0.5);
        cairo_line_to(cr, chk_x + 5.5, cy + 4.0);
        cairo_line_to(cr, chk_x + 12.5, cy - 3.5);
        cairo_stroke(cr);

        cairo_move_to(cr, lbl_x, cy - dh * 0.5);
        pango_cairo_show_layout(cr, dl);
        pango_font_description_free(dfd);
        g_object_unref(dl);
    } else {
        int64_t ms = (st.phase == Phase::Recording) ? std::max<int64_t>(0, steady_ms() - self->rec_start_ms_) : st.duration_ms;
        int sec = static_cast<int>(ms / 1000);
        char clk[16];
        std::snprintf(clk, sizeof(clk), "%02d:%02d", sec / 60, sec % 60);

        PangoLayout* cl = pango_cairo_create_layout(cr);
        PangoFontDescription* cfd = pango_font_description_from_string("Geist Mono, Fira Mono, Monospace 9");
        pango_layout_set_font_description(cl, cfd);
        pango_layout_set_text(cl, clk, -1);
        int cw = 0, ch = 0;
        pango_layout_get_pixel_size(cl, &cw, &ch);
        text_right_limit = right_edge - cw - 14.0;

        cairo_set_source_rgba(cr, tx_r, tx_g, tx_b, light ? 0.54 : 0.50);
        cairo_move_to(cr, right_edge - cw, cy - ch * 0.5);
        pango_cairo_show_layout(cr, cl);
        pango_font_description_free(cfd);
        g_object_unref(cl);
    }

    // 4. Center text + optional blinking cursor
    double text_x = bars_x + 7 * (bar_w + bar_gap) + 12.0;
    double text_max_w = std::max(40.0, text_right_limit - text_x);

    std::string display_text;
    bool has_real_text = false;
    bool show_cursor = false;
    if (st.phase == Phase::Recording) {
        display_text = en ? "Listening…" : "正在听…";
    } else if (st.phase == Phase::Transcribing) {
        if (!st.text.empty()) {
            display_text = st.text;
            has_real_text = true;
        } else {
            display_text = en ? "Transcribing…" : "识别中…";
        }
        show_cursor = true;
    } else if (st.phase == Phase::Injecting || st.phase == Phase::Done) {
        display_text = st.text;
        has_real_text = true;
    } else if (st.phase == Phase::Error) {
        display_text = format_hud_error(st, en);
        has_real_text = true;
    }

    PangoLayout* tl = pango_cairo_create_layout(cr);
    PangoFontDescription* tfd = pango_font_description_from_string("Geist, HarmonyOS Sans SC, Alibaba PuHuiTi, Sans 10.5");
    pango_layout_set_font_description(tl, tfd);
    pango_layout_set_single_paragraph_mode(tl, TRUE);
    pango_layout_set_text(tl, display_text.c_str(), -1);
    int tw = 0, th = 0;
    pango_layout_get_pixel_size(tl, &tw, &th);

    cairo_save(cr);
    cairo_rectangle(cr, text_x, py + 8.0, text_max_w, ph - 16.0);
    cairo_clip(cr);

    double cur_reserve = show_cursor ? 6.0 : 0.0;
    double draw_x = text_x;
    if (tw > text_max_w - cur_reserve) {
        // Auto-scroll streaming text to keep the latest tail visible
        draw_x = text_x + (text_max_w - cur_reserve - tw);
    }

    if (has_real_text) cairo_set_source_rgba(cr, tx_r, tx_g, tx_b, 1.0);
    else cairo_set_source_rgba(cr, tx_r, tx_g, tx_b, light ? 0.54 : 0.50);
    cairo_move_to(cr, draw_x, cy - th * 0.5);
    pango_cairo_show_layout(cr, tl);

    if (show_cursor) {
        bool cur_on = (static_cast<int>(elapsed_s * 2.0) % 2) == 0;
        if (cur_on) {
            double cx_pos = std::min(text_x + text_max_w - 3.0, draw_x + tw + 3.0);
            cairo_set_source_rgba(cr, ac_r, ac_g, ac_b, 1.0);
            cairo_rectangle(cr, cx_pos, cy - 7.0, 2.0, 14.0);
            cairo_fill(cr);
        }
    }
    cairo_restore(cr);

    pango_font_description_free(tfd);
    g_object_unref(tl);
    return TRUE;
}

} // namespace mimo
