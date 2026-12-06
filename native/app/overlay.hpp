#pragma once
#include "state.hpp"
#include <gtk/gtk.h>
#include <string>

namespace mimo {

class OverlayHud {
public:
    OverlayHud();
    ~OverlayHud();

    OverlayHud(const OverlayHud&) = delete;
    OverlayHud& operator=(const OverlayHud&) = delete;

    void init();
    void destroy();

    bool ready() const { return ready_; }
    bool visible() const { return visible_; }

    void update(const AppState& st, const std::string& position);
    void show();
    void hide();
    void hide_soon(int ms);

    // Exposes window for diagnostic screenshots
    GtkWidget* widget() const { return window_; }

private:
    GtkWidget* window_ = nullptr;
    GtkWidget* draw_area_ = nullptr;
    bool wayland_ = false;
    bool ready_ = false;
    bool visible_ = false;
    std::string position_ = "bottom";

    AppState state_;
    double smooth_level_ = 0.0;
    int64_t rec_start_ms_ = 0;
    int64_t anim_t0_ms_ = 0;
    guint anim_timer_id_ = 0;
    guint hide_timer_id_ = 0;

    void ensure_window();
    void apply_position(const std::string& pos);
    void apply_input_passthrough();
    bool is_light_theme() const;
    void update_anim_timer();

    static gboolean on_draw(GtkWidget* widget, cairo_t* cr, gpointer user_data);
    static gboolean on_anim_tick(gpointer user_data);
    static gboolean on_hide_timer(gpointer user_data);
};

} // namespace mimo
