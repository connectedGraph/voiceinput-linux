#pragma once
#include <cstdint>
#include <functional>
#include <gio/gio.h>
#include <gtk/gtk.h>
#include <memory>
#include <string>
#include <vector>

struct wl_display;
struct wl_registry;
struct wl_seat;
struct ext_data_control_manager_v1;
struct ext_data_control_device_v1;
struct ext_data_control_source_v1;
struct ext_data_control_offer_v1;

namespace mimo {

struct ClipboardItem {
    std::string id;
    std::string text;
    std::string image;       // "<id>.png" or ""
    std::string source_path; // original file path if known
    int64_t at = 0;

    std::string display_path(const std::string& clip_dir) const {
        if (!source_path.empty()) return source_path;
        if (!image.empty()) return clip_dir + "/" + image;
        return {};
    }
};

class ClipboardStore {
public:
    static constexpr size_t DEFAULT_MAX_TEXT_BYTES = 20ULL * 1024 * 1024;
    static constexpr int64_t DEFAULT_IMAGE_RETENTION_MS = 3LL * 24 * 3600 * 1000;

    explicit ClipboardStore(std::string config_dir = "",
                            size_t max_text_bytes = DEFAULT_MAX_TEXT_BYTES,
                            int64_t image_retention_ms = DEFAULT_IMAGE_RETENTION_MS);
    ~ClipboardStore();

    ClipboardStore(const ClipboardStore&) = delete;
    ClipboardStore& operator=(const ClipboardStore&) = delete;

    std::function<void()> on_changed;

    void start();
    void stop();

    const std::string& dir() const { return dir_; }
    const std::vector<ClipboardItem>& items() const { return items_; }
    size_t text_bytes() const;
    size_t max_text_bytes() const { return max_text_bytes_; }
    int64_t image_retention_ms() const { return image_retention_ms_; }

    // Synchronous capture (primarily for X11/tests; Wayland captures via ext-data-control events)
    void capture_now();

    bool copy_text(const std::string& text);
    bool copy_item(const std::string& id, const std::string& mode, std::string& out_error);
    bool import_image_file(const std::string& file_path, std::string& out_error);
    void clear();

    // Loads/generates a 240px-wide thumbnail pixbuf on demand (caller unrefs GdkPixbuf*).
    GdkPixbuf* load_thumbnail(const ClipboardItem& item) const;

private:
    std::string dir_;
    std::string index_path_;
    std::string thumb_dir_;
    size_t max_text_bytes_ = DEFAULT_MAX_TEXT_BYTES;
    int64_t image_retention_ms_ = DEFAULT_IMAGE_RETENTION_MS;
    std::vector<ClipboardItem> items_;
    std::string last_id_;

    // Wayland ext-data-control state
    struct wl_display* wl_dpy_ = nullptr;
    struct wl_registry* wl_reg_ = nullptr;
    struct wl_seat* wl_seat_ = nullptr;
    struct ext_data_control_manager_v1* mgr_ = nullptr;
    struct ext_data_control_device_v1* dev_ = nullptr;
    struct ext_data_control_offer_v1* pending_offer_ = nullptr;
    struct ext_data_control_offer_v1* active_offer_ = nullptr;
    std::vector<std::string> pending_mimes_;
    guint wl_source_id_ = 0;
    bool using_wayland_ = false;

    // Active outgoing selection owned by us (Wayland)
    struct ext_data_control_source_v1* own_source_ = nullptr;
    std::vector<uint8_t> own_data_;
    std::string own_mime_;

    // X11 fallback owner-change handler id
    gulong x11_signal_id_ = 0;
    bool started_ = false;

    // Async pipe transfer state for current Wayland selection and outgoing writes
    struct CaptureJob;
    struct SendJob;
    std::shared_ptr<CaptureJob> current_job_;
    std::vector<std::shared_ptr<SendJob>> send_jobs_;

    void load_index();
    void save_index();
    bool prune_expired_and_over_quota(int64_t now_ms);
    void remove_item_files(const ClipboardItem& item) const;
    void remember(const std::vector<uint8_t>* png, const std::string& text,
                  const std::string& source_path, const std::string& id);
    static std::string compute_id(const std::vector<uint8_t>* png, const std::string& text,
                                  const std::string& source_path);

    bool init_wayland();
    void teardown_wayland();
    void handle_wayland_selection(struct ext_data_control_offer_v1* offer, std::vector<std::string> mimes);
    void start_next_job_read();
    void finalize_job(const std::shared_ptr<CaptureJob>& job);
    void set_wayland_selection(const std::vector<std::string>& mimes, std::vector<uint8_t> data);

    void init_x11();
    void capture_x11();

    static gboolean on_wl_fd(gint fd, GIOCondition cond, gpointer user_data);
    static gboolean on_pipe_fd(gint fd, GIOCondition cond, gpointer user_data);
    static gboolean on_pipe_timeout(gpointer user_data);
    static void on_x11_owner_change(GtkClipboard* cb, GdkEvent* ev, gpointer user_data);

    friend struct WlBridge;
};

} // namespace mimo
