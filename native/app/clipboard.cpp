#include "clipboard.hpp"
#include "ext-data-control-v1-client-protocol.h"
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <glib-unix.h>
#include <nlohmann/json.hpp>
#include <sys/stat.h>
#include <unistd.h>
#include <wayland-client.h>

namespace fs = std::filesystem;

namespace mimo {

namespace {

std::string trim_copy(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

std::string xdg_config_home() {
    const char* x = std::getenv("XDG_CONFIG_HOME");
    if (x && *x) return std::string(x);
    const char* h = std::getenv("HOME");
    return std::string(h && *h ? h : "/tmp") + "/.config";
}

std::string xdg_cache_home() {
    const char* x = std::getenv("XDG_CACHE_HOME");
    if (x && *x) return std::string(x);
    const char* h = std::getenv("HOME");
    return std::string(h && *h ? h : "/tmp") + "/.cache";
}

bool is_hex64(const std::string& s) {
    if (s.size() != 64) return false;
    return std::all_of(s.begin(), s.end(), [](unsigned char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    });
}

bool has_image_ext(const std::string& path) {
    auto dot = path.rfind('.');
    if (dot == std::string::npos) return false;
    std::string ext = path.substr(dot);
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".webp" || ext == ".bmp" || ext == ".gif";
}

bool load_image_as_png(const std::string& path, std::vector<uint8_t>& out_png) {
    GError* err = nullptr;
    GdkPixbuf* pb = gdk_pixbuf_new_from_file(path.c_str(), &err);
    if (!pb) {
        if (err) g_error_free(err);
        return false;
    }
    gchar* buf = nullptr;
    gsize sz = 0;
    gboolean ok = gdk_pixbuf_save_to_buffer(pb, &buf, &sz, "png", &err, nullptr);
    g_object_unref(pb);
    if (!ok) {
        if (err) g_error_free(err);
        return false;
    }
    out_png.assign(reinterpret_cast<const uint8_t*>(buf), reinterpret_cast<const uint8_t*>(buf) + sz);
    g_free(buf);
    return true;
}

bool bytes_to_png(const std::vector<uint8_t>& raw, std::vector<uint8_t>& out_png) {
    if (raw.empty()) return false;
    GInputStream* is = g_memory_input_stream_new_from_data(raw.data(), static_cast<gssize>(raw.size()), nullptr);
    GError* err = nullptr;
    GdkPixbuf* pb = gdk_pixbuf_new_from_stream(is, nullptr, &err);
    g_object_unref(is);
    if (!pb) {
        if (err) g_error_free(err);
        return false;
    }
    gchar* buf = nullptr;
    gsize sz = 0;
    gboolean ok = gdk_pixbuf_save_to_buffer(pb, &buf, &sz, "png", &err, nullptr);
    g_object_unref(pb);
    if (!ok) {
        if (err) g_error_free(err);
        return false;
    }
    out_png.assign(reinterpret_cast<const uint8_t*>(buf), reinterpret_cast<const uint8_t*>(buf) + sz);
    g_free(buf);
    return true;
}

std::string parse_source_path(const std::string& uri_list, const std::string& text) {
    if (!uri_list.empty()) {
        size_t pos = 0;
        while (pos < uri_list.size()) {
            size_t nl = uri_list.find_first_of("\r\n", pos);
            std::string line = (nl == std::string::npos) ? uri_list.substr(pos) : uri_list.substr(pos, nl - pos);
            if (line.rfind("file:", 0) == 0) {
                gchar* local = g_filename_from_uri(line.c_str(), nullptr, nullptr);
                if (local) {
                    std::string res(local);
                    g_free(local);
                    return res;
                }
            }
            if (nl == std::string::npos) break;
            pos = uri_list.find_first_not_of("\r\n", nl);
        }
    }
    std::string t = trim_copy(text);
    if (!t.empty() && t[0] == '/' && fs::exists(t)) {
        return t;
    }
    return {};
}

} // namespace

struct ClipboardStore::CaptureJob {
    ClipboardStore* store = nullptr;
    struct ext_data_control_offer_v1* offer = nullptr;
    std::vector<std::pair<std::string, int>> steps; // (mime, kind: 0=uri, 1=text, 2=img)
    size_t step_idx = 0;

    int fd = -1;
    guint io_id = 0;
    guint timeout_id = 0;
    std::vector<uint8_t> cur_buf;

    std::string uri_list;
    std::string text;
    std::vector<uint8_t> img_bytes;
    std::string img_mime;
    bool cancelled = false;

    void cancel() {
        cancelled = true;
        if (io_id) { g_source_remove(io_id); io_id = 0; }
        if (timeout_id) { g_source_remove(timeout_id); timeout_id = 0; }
        if (fd >= 0) { ::close(fd); fd = -1; }
    }
    ~CaptureJob() { cancel(); }
};

struct ClipboardStore::SendJob {
    ClipboardStore* store = nullptr;
    std::vector<uint8_t> data;
    size_t off = 0;
    int fd = -1;
    guint io_id = 0;
    guint timeout_id = 0;

    void cancel() {
        if (io_id) { g_source_remove(io_id); io_id = 0; }
        if (timeout_id) { g_source_remove(timeout_id); timeout_id = 0; }
        if (fd >= 0) { ::close(fd); fd = -1; }
    }
    ~SendJob() { cancel(); }
};

struct WlBridge {
    static void reg_global(void* data, struct wl_registry* reg, uint32_t name, const char* iface, uint32_t ver) {
        auto* s = static_cast<ClipboardStore*>(data);
        if (std::strcmp(iface, ext_data_control_manager_v1_interface.name) == 0) {
            s->mgr_ = static_cast<ext_data_control_manager_v1*>(
                wl_registry_bind(reg, name, &ext_data_control_manager_v1_interface, std::min<uint32_t>(ver, 1)));
        } else if (std::strcmp(iface, wl_seat_interface.name) == 0 && !s->wl_seat_) {
            s->wl_seat_ = static_cast<wl_seat*>(
                wl_registry_bind(reg, name, &wl_seat_interface, 1));
        }
    }
    static void reg_remove(void*, struct wl_registry*, uint32_t) {}

    static void offer_mime(void* data, struct ext_data_control_offer_v1* offer, const char* mime) {
        auto* s = static_cast<ClipboardStore*>(data);
        if (mime && offer == s->pending_offer_) s->pending_mimes_.emplace_back(mime);
    }

    static void dev_data_offer(void* data, struct ext_data_control_device_v1*, struct ext_data_control_offer_v1* id) {
        auto* s = static_cast<ClipboardStore*>(data);
        if (s->pending_offer_ && s->pending_offer_ != s->active_offer_ && s->pending_offer_ != id) {
            ext_data_control_offer_v1_destroy(s->pending_offer_);
        }
        s->pending_offer_ = id;
        s->pending_mimes_.clear();
        static const struct ext_data_control_offer_v1_listener offer_listener = { offer_mime };
        if (id) ext_data_control_offer_v1_add_listener(id, &offer_listener, s);
    }

    static void dev_selection(void* data, struct ext_data_control_device_v1*, struct ext_data_control_offer_v1* id) {
        auto* s = static_cast<ClipboardStore*>(data);
        std::vector<std::string> mimes;
        if (id && id == s->pending_offer_) {
            mimes = std::move(s->pending_mimes_);
            s->pending_offer_ = nullptr;
        } else if (s->pending_offer_ && s->pending_offer_ != s->active_offer_ && s->pending_offer_ != id) {
            ext_data_control_offer_v1_destroy(s->pending_offer_);
            s->pending_offer_ = nullptr;
            s->pending_mimes_.clear();
        }
        if (s->active_offer_ && s->active_offer_ != id) {
            ext_data_control_offer_v1_destroy(s->active_offer_);
        }
        s->active_offer_ = id;
        if (!id) {
            if (s->current_job_) {
                s->current_job_->cancel();
                s->current_job_.reset();
            }
            return;
        }
        s->handle_wayland_selection(id, std::move(mimes));
    }

    static void dev_finished(void* data, struct ext_data_control_device_v1*) {
        auto* s = static_cast<ClipboardStore*>(data);
        s->teardown_wayland();
    }

    static void dev_primary_selection(void* data, struct ext_data_control_device_v1*, struct ext_data_control_offer_v1* id) {
        // Ignore primary selection; clear pending_offer_ before destroying id so data_offer never hits a freed proxy.
        auto* s = static_cast<ClipboardStore*>(data);
        if (id && id == s->pending_offer_) {
            s->pending_offer_ = nullptr;
            s->pending_mimes_.clear();
        } else if (s->pending_offer_ && s->pending_offer_ != s->active_offer_ && s->pending_offer_ != id) {
            ext_data_control_offer_v1_destroy(s->pending_offer_);
            s->pending_offer_ = nullptr;
            s->pending_mimes_.clear();
        }
        if (id && id != s->active_offer_) {
            ext_data_control_offer_v1_destroy(id);
        }
    }

    static gboolean on_send_io(gint fd, GIOCondition cond, gpointer user_data) {
        auto* raw = static_cast<ClipboardStore::SendJob*>(user_data);
        ClipboardStore* s = raw->store;
        auto finish = [&]() -> gboolean {
            raw->io_id = 0;
            raw->cancel();
            if (s) {
                auto& v = s->send_jobs_;
                v.erase(std::remove_if(v.begin(), v.end(), [raw](const auto& sp) { return sp.get() == raw; }), v.end());
            }
            return G_SOURCE_REMOVE;
        };
        if (cond & (G_IO_ERR | G_IO_HUP)) return finish();
        while (raw->off < raw->data.size()) {
            ssize_t w = ::write(fd, raw->data.data() + raw->off, raw->data.size() - raw->off);
            if (w > 0) raw->off += static_cast<size_t>(w);
            else if (w < 0 && errno == EINTR) continue;
            else if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return G_SOURCE_CONTINUE;
            else break;
        }
        return finish();
    }

    static gboolean on_send_timeout(gpointer user_data) {
        auto* raw = static_cast<ClipboardStore::SendJob*>(user_data);
        raw->timeout_id = 0;
        ClipboardStore* s = raw->store;
        raw->cancel();
        if (s) {
            auto& v = s->send_jobs_;
            v.erase(std::remove_if(v.begin(), v.end(), [raw](const auto& sp) { return sp.get() == raw; }), v.end());
        }
        return G_SOURCE_REMOVE;
    }

    static void src_send(void* data, struct ext_data_control_source_v1* src, const char* mime, int32_t fd) {
        auto* s = static_cast<ClipboardStore*>(data);
        if (mime && std::strcmp(mime, "application/x-mimo-self") == 0) {
            ::close(fd);
            return;
        }
        if (s->own_source_ != src || s->own_data_.empty()) {
            ::close(fd);
            return;
        }
        int flags = ::fcntl(fd, F_GETFL);
        if (flags >= 0) ::fcntl(fd, F_SETFL, flags | O_NONBLOCK | O_CLOEXEC);

        size_t off = 0;
        const uint8_t* ptr = s->own_data_.data();
        size_t total = s->own_data_.size();
        while (off < total) {
            ssize_t w = ::write(fd, ptr + off, total - off);
            if (w > 0) off += static_cast<size_t>(w);
            else if (w < 0 && errno == EINTR) continue;
            else if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                auto job = std::make_shared<ClipboardStore::SendJob>();
                job->store = s;
                job->data.assign(ptr + off, ptr + total);
                job->fd = fd;
                job->io_id = g_unix_fd_add(fd, static_cast<GIOCondition>(G_IO_OUT | G_IO_ERR | G_IO_HUP), on_send_io, job.get());
                job->timeout_id = g_timeout_add(4000, on_send_timeout, job.get());
                s->send_jobs_.push_back(std::move(job));
                return;
            } else {
                break;
            }
        }
        ::close(fd);
    }

    static void src_cancelled(void* data, struct ext_data_control_source_v1* src) {
        auto* s = static_cast<ClipboardStore*>(data);
        if (s->own_source_ == src) {
            s->own_source_ = nullptr;
            s->own_data_.clear();
        }
        ext_data_control_source_v1_destroy(src);
    }
};

ClipboardStore::ClipboardStore(std::string config_dir, size_t max_text_bytes, int64_t image_retention_ms)
    : max_text_bytes_(max_text_bytes), image_retention_ms_(image_retention_ms) {
    std::string cfg = config_dir.empty() ? (xdg_config_home() + "/mimo-asr") : std::move(config_dir);
    dir_ = cfg + "/clipboard";
    index_path_ = dir_ + "/index.json";
    thumb_dir_ = xdg_cache_home() + "/mimo-asr/thumbs";
    std::error_code ec;
    fs::create_directories(dir_, ec);
    ::chmod(dir_.c_str(), 0700);
    load_index();
}

ClipboardStore::~ClipboardStore() {
    stop();
}

size_t ClipboardStore::text_bytes() const {
    size_t total = 0;
    for (const auto& item : items_) {
        if (item.image.empty()) {
            total += item.text.size() + item.source_path.size();
        }
    }
    return total;
}

void ClipboardStore::remove_item_files(const ClipboardItem& item) const {
    if (!item.image.empty()) {
        std::error_code ec;
        fs::remove(dir_ + "/" + item.image, ec);
        fs::remove(thumb_dir_ + "/" + item.id + ".png", ec);
    }
}

bool ClipboardStore::prune_expired_and_over_quota(int64_t now_ms) {
    bool changed = false;

    // 1. Images roll over by age (default 3 days), independent of text quota.
    auto it = items_.begin();
    while (it != items_.end()) {
        if (!it->image.empty() && it->at > 0 && (now_ms - it->at) > image_retention_ms_) {
            remove_item_files(*it);
            it = items_.erase(it);
            changed = true;
        } else {
            ++it;
        }
    }

    // 2. Non-image items have no count cap; roll by total text byte budget (default 20 MB).
    size_t total_text = text_bytes();
    while (total_text > max_text_bytes_) {
        auto rev = std::find_if(items_.rbegin(), items_.rend(), [](const ClipboardItem& x) {
            return x.image.empty();
        });
        if (rev == items_.rend()) break;
        size_t sz = rev->text.size() + rev->source_path.size();
        total_text = (total_text >= sz) ? (total_text - sz) : 0;
        items_.erase(std::next(rev).base());
        changed = true;
    }

    return changed;
}

void ClipboardStore::load_index() {
    items_.clear();
    std::ifstream f(index_path_);
    if (!f) return;
    try {
        auto j = nlohmann::json::parse(f);
        if (!j.is_array()) return;
        for (const auto& x : j) {
            if (!x.is_object()) continue;
            if (!x.contains("id") || !x["id"].is_string()) continue;
            std::string id = x["id"].get<std::string>();
            if (!is_hex64(id)) continue;
            if (!x.contains("text") || !x["text"].is_string()) continue;
            std::string img;
            if (x.contains("image") && x["image"].is_string()) {
                img = x["image"].get<std::string>();
                if (!img.empty() && img != id + ".png") continue;
            }
            ClipboardItem item;
            item.id = std::move(id);
            item.text = x["text"].get<std::string>();
            item.image = std::move(img);
            if (x.contains("sourcePath") && x["sourcePath"].is_string()) {
                item.source_path = x["sourcePath"].get<std::string>();
            }
            if (x.contains("at") && x["at"].is_number()) {
                item.at = x["at"].get<int64_t>();
            }
            items_.push_back(std::move(item));
        }
        int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        if (prune_expired_and_over_quota(now_ms)) {
            save_index();
        }
    } catch (...) {
        items_.clear();
    }
}

void ClipboardStore::save_index() {
    int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    prune_expired_and_over_quota(now_ms);

    nlohmann::json arr = nlohmann::json::array();
    for (const auto& item : items_) {
        nlohmann::json o = {
            {"id", item.id},
            {"text", item.text},
            {"sourcePath", item.source_path},
            {"at", item.at}
        };
        if (!item.image.empty()) o["image"] = item.image;
        arr.push_back(std::move(o));
    }

    std::error_code ec;
    fs::create_directories(dir_, ec);
    ::chmod(dir_.c_str(), 0700);
    std::string tmp = index_path_ + ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        std::string s = arr.dump();
        f.write(s.data(), static_cast<std::streamsize>(s.size()));
    }
    ::chmod(tmp.c_str(), 0600);
    fs::rename(tmp, index_path_, ec);
}

std::string ClipboardStore::compute_id(const std::vector<uint8_t>* png, const std::string& text,
                                       const std::string& source_path) {
    GChecksum* cs = g_checksum_new(G_CHECKSUM_SHA256);
    if (png && !png->empty()) g_checksum_update(cs, png->data(), static_cast<gssize>(png->size()));
    if (!text.empty()) g_checksum_update(cs, reinterpret_cast<const guchar*>(text.data()), static_cast<gssize>(text.size()));
    if (!source_path.empty()) g_checksum_update(cs, reinterpret_cast<const guchar*>(source_path.data()), static_cast<gssize>(source_path.size()));
    std::string hex = g_checksum_get_string(cs);
    g_checksum_free(cs);
    return hex;
}

void ClipboardStore::remember(const std::vector<uint8_t>* png, const std::string& text,
                              const std::string& source_path, const std::string& id) {
    std::string prev_src;
    for (const auto& x : items_) {
        if (x.id == id) {
            prev_src = x.source_path;
            break;
        }
    }
    items_.erase(std::remove_if(items_.begin(), items_.end(), [&](const ClipboardItem& x) { return x.id == id; }),
                 items_.end());

    ClipboardItem item;
    item.id = id;
    item.text = text;
    item.source_path = !source_path.empty() ? source_path : prev_src;
    item.at = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    if (png && !png->empty()) {
        item.image = id + ".png";
        std::string img_path = dir_ + "/" + item.image;
        std::ofstream f(img_path, std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char*>(png->data()), static_cast<std::streamsize>(png->size()));
        f.close();
        ::chmod(img_path.c_str(), 0600);
    }
    items_.insert(items_.begin(), std::move(item));
    save_index();
    if (on_changed) on_changed();
}

GdkPixbuf* ClipboardStore::load_thumbnail(const ClipboardItem& item) const {
    if (item.image.empty()) return nullptr;
    std::string thumb_path = thumb_dir_ + "/" + item.id + ".png";
    GError* err = nullptr;
    if (fs::exists(thumb_path)) {
        GdkPixbuf* cached = gdk_pixbuf_new_from_file(thumb_path.c_str(), &err);
        if (cached) return cached;
        if (err) { g_error_free(err); err = nullptr; }
    }
    std::string full_path = dir_ + "/" + item.image;
    GdkPixbuf* pb = gdk_pixbuf_new_from_file_at_scale(full_path.c_str(), 150, 110, TRUE, &err);
    if (!pb) {
        if (err) g_error_free(err);
        return nullptr;
    }
    std::error_code ec;
    fs::create_directories(thumb_dir_, ec);
    ::chmod(thumb_dir_.c_str(), 0700);
    gdk_pixbuf_save(pb, thumb_path.c_str(), "png", nullptr, nullptr);
    ::chmod(thumb_path.c_str(), 0600);
    return pb;
}

void ClipboardStore::start() {
    if (started_) return;
    started_ = true;
    const char* wd = std::getenv("WAYLAND_DISPLAY");
    if (wd && *wd && init_wayland()) {
        using_wayland_ = true;
        return;
    }
    using_wayland_ = false;
    init_x11();
}

void ClipboardStore::stop() {
    started_ = false;
    if (current_job_) {
        current_job_->cancel();
        current_job_.reset();
    }
    for (auto& sj : send_jobs_) sj->cancel();
    send_jobs_.clear();
    teardown_wayland();
    if (x11_signal_id_) {
        GtkClipboard* cb = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
        if (cb) g_signal_handler_disconnect(cb, x11_signal_id_);
        x11_signal_id_ = 0;
    }
}

bool ClipboardStore::init_wayland() {
    wl_dpy_ = wl_display_connect(nullptr);
    if (!wl_dpy_) return false;
    wl_reg_ = wl_display_get_registry(wl_dpy_);
    static const struct wl_registry_listener reg_listener = { WlBridge::reg_global, WlBridge::reg_remove };
    wl_registry_add_listener(wl_reg_, &reg_listener, this);
    wl_display_roundtrip(wl_dpy_);

    if (!mgr_ || !wl_seat_) {
        teardown_wayland();
        return false;
    }
    dev_ = ext_data_control_manager_v1_get_data_device(mgr_, wl_seat_);
    static const struct ext_data_control_device_v1_listener dev_listener = {
        WlBridge::dev_data_offer,
        WlBridge::dev_selection,
        WlBridge::dev_finished,
        WlBridge::dev_primary_selection
    };
    ext_data_control_device_v1_add_listener(dev_, &dev_listener, this);
    wl_display_roundtrip(wl_dpy_);

    int fd = wl_display_get_fd(wl_dpy_);
    wl_source_id_ = g_unix_fd_add(fd, static_cast<GIOCondition>(G_IO_IN | G_IO_ERR | G_IO_HUP), on_wl_fd, this);
    return true;
}

void ClipboardStore::teardown_wayland() {
    if (wl_source_id_) { g_source_remove(wl_source_id_); wl_source_id_ = 0; }
    if (pending_offer_) {
        if (pending_offer_ != active_offer_) ext_data_control_offer_v1_destroy(pending_offer_);
        pending_offer_ = nullptr;
    }
    pending_mimes_.clear();
    if (active_offer_) { ext_data_control_offer_v1_destroy(active_offer_); active_offer_ = nullptr; }
    if (own_source_) { ext_data_control_source_v1_destroy(own_source_); own_source_ = nullptr; }
    if (dev_) { ext_data_control_device_v1_destroy(dev_); dev_ = nullptr; }
    if (mgr_) { ext_data_control_manager_v1_destroy(mgr_); mgr_ = nullptr; }
    if (wl_seat_) { wl_seat_destroy(wl_seat_); wl_seat_ = nullptr; }
    if (wl_reg_) { wl_registry_destroy(wl_reg_); wl_reg_ = nullptr; }
    if (wl_dpy_) { wl_display_disconnect(wl_dpy_); wl_dpy_ = nullptr; }
    using_wayland_ = false;
}

gboolean ClipboardStore::on_wl_fd(gint /*fd*/, GIOCondition cond, gpointer user_data) {
    auto* self = static_cast<ClipboardStore*>(user_data);
    if (!self->wl_dpy_) {
        self->wl_source_id_ = 0;
        return G_SOURCE_REMOVE;
    }
    if (cond & (G_IO_ERR | G_IO_HUP)) {
        self->wl_source_id_ = 0;
        self->teardown_wayland();
        return G_SOURCE_REMOVE;
    }
    if (wl_display_dispatch(self->wl_dpy_) < 0) {
        self->wl_source_id_ = 0;
        self->teardown_wayland();
        return G_SOURCE_REMOVE;
    }
    if (self->wl_dpy_) wl_display_flush(self->wl_dpy_);
    return G_SOURCE_CONTINUE;
}

void ClipboardStore::handle_wayland_selection(struct ext_data_control_offer_v1* offer, std::vector<std::string> mimes) {
    if (current_job_) {
        current_job_->cancel();
        current_job_.reset();
    }
    auto has_mime = [&](const char* m) {
        return std::find(mimes.begin(), mimes.end(), m) != mimes.end();
    };
    if (has_mime("application/x-mimo-self")) {
        return;
    }

    auto job = std::make_shared<CaptureJob>();
    job->store = this;
    job->offer = offer;

    if (has_mime("text/uri-list")) job->steps.push_back({"text/uri-list", 0});

    for (const char* tm : {"text/plain;charset=utf-8", "UTF8_STRING", "text/plain"}) {
        if (has_mime(tm)) {
            job->steps.push_back({tm, 1});
            break;
        }
    }

    for (const char* im : {"image/png", "image/jpeg", "image/webp", "image/bmp", "image/gif"}) {
        if (has_mime(im)) {
            job->steps.push_back({im, 2});
            job->img_mime = im;
            break;
        }
    }

    if (job->steps.empty()) return;
    current_job_ = job;
    start_next_job_read();
}

void ClipboardStore::start_next_job_read() {
    auto job = current_job_;
    if (!job || job->cancelled || !wl_dpy_ || job->offer != active_offer_) return;
    if (job->step_idx >= job->steps.size()) {
        finalize_job(job);
        return;
    }

    int pfd[2];
    if (::pipe2(pfd, O_NONBLOCK | O_CLOEXEC) != 0) {
        current_job_.reset();
        return;
    }
    const std::string& mime = job->steps[job->step_idx].first;
    ext_data_control_offer_v1_receive(job->offer, mime.c_str(), pfd[1]);
    ::close(pfd[1]);
    wl_display_flush(wl_dpy_);

    job->fd = pfd[0];
    job->cur_buf.clear();
    job->io_id = g_unix_fd_add(pfd[0], static_cast<GIOCondition>(G_IO_IN | G_IO_HUP | G_IO_ERR), on_pipe_fd, this);
    job->timeout_id = g_timeout_add(1500, on_pipe_timeout, this);
}

gboolean ClipboardStore::on_pipe_timeout(gpointer user_data) {
    auto* self = static_cast<ClipboardStore*>(user_data);
    if (self->current_job_) {
        self->current_job_->timeout_id = 0;
        self->current_job_->cancel();
        self->current_job_.reset();
    }
    return G_SOURCE_REMOVE;
}

gboolean ClipboardStore::on_pipe_fd(gint fd, GIOCondition cond, gpointer user_data) {
    auto* self = static_cast<ClipboardStore*>(user_data);
    auto job = self->current_job_;
    if (!job || job->cancelled || job->fd != fd) return G_SOURCE_REMOVE;

    uint8_t buf[65536];
    bool eof = false;
    while (true) {
        ssize_t n = ::read(fd, buf, sizeof(buf));
        if (n > 0) {
            if (job->cur_buf.size() + static_cast<size_t>(n) <= 32 * 1024 * 1024) {
                job->cur_buf.insert(job->cur_buf.end(), buf, buf + n);
            }
        } else if (n == 0) {
            eof = true;
            break;
        } else {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            eof = true;
            break;
        }
    }

    if (!eof && !(cond & (G_IO_HUP | G_IO_ERR))) {
        return G_SOURCE_CONTINUE;
    }

    if (job->timeout_id) { g_source_remove(job->timeout_id); job->timeout_id = 0; }
    job->io_id = 0;
    ::close(job->fd);
    job->fd = -1;

    int kind = job->steps[job->step_idx].second;
    if (kind == 0) job->uri_list.assign(reinterpret_cast<const char*>(job->cur_buf.data()), job->cur_buf.size());
    else if (kind == 1) job->text.assign(reinterpret_cast<const char*>(job->cur_buf.data()), job->cur_buf.size());
    else if (kind == 2) job->img_bytes = std::move(job->cur_buf);

    job->step_idx++;
    self->start_next_job_read();
    return G_SOURCE_REMOVE;
}

void ClipboardStore::finalize_job(const std::shared_ptr<CaptureJob>& job) {
    if (!job || job->cancelled) return;
    std::string source_path = parse_source_path(job->uri_list, job->text);
    std::vector<uint8_t> png;
    const std::vector<uint8_t>* png_ptr = nullptr;
    if (!job->img_bytes.empty()) {
        if (job->img_mime == "image/png") {
            png = std::move(job->img_bytes);
            png_ptr = &png;
        } else if (bytes_to_png(job->img_bytes, png)) {
            png_ptr = &png;
        }
    } else if (!source_path.empty() && has_image_ext(source_path)) {
        if (load_image_as_png(source_path, png)) {
            png_ptr = &png;
        }
    }

    if (!png_ptr && job->text.empty()) {
        current_job_.reset();
        return;
    }
    std::string id = compute_id(png_ptr, job->text, source_path);
    current_job_.reset();
    if (id == last_id_) return;
    last_id_ = id;
    remember(png_ptr, job->text, source_path, id);
}

void ClipboardStore::set_wayland_selection(const std::vector<std::string>& mimes, std::vector<uint8_t> data) {
    if (!wl_dpy_ || !mgr_ || !dev_) return;
    if (own_source_) {
        ext_data_control_source_v1_destroy(own_source_);
        own_source_ = nullptr;
    }
    own_data_ = std::move(data);
    own_source_ = ext_data_control_manager_v1_create_data_source(mgr_);
    static const struct ext_data_control_source_v1_listener src_listener = {
        WlBridge::src_send,
        WlBridge::src_cancelled
    };
    ext_data_control_source_v1_add_listener(own_source_, &src_listener, this);
    for (const auto& m : mimes) {
        ext_data_control_source_v1_offer(own_source_, m.c_str());
    }
    ext_data_control_source_v1_offer(own_source_, "application/x-mimo-self");
    ext_data_control_device_v1_set_selection(dev_, own_source_);
    wl_display_flush(wl_dpy_);
}

void ClipboardStore::init_x11() {
    GtkClipboard* cb = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    if (!cb) return;
    x11_signal_id_ = g_signal_connect(cb, "owner-change", G_CALLBACK(on_x11_owner_change), this);
    capture_x11();
}

void ClipboardStore::on_x11_owner_change(GtkClipboard*, GdkEvent*, gpointer user_data) {
    auto* self = static_cast<ClipboardStore*>(user_data);
    if (self->started_) self->capture_x11();
}

void ClipboardStore::capture_now() {
    if (using_wayland_) {
        if (wl_dpy_) {
            wl_display_roundtrip(wl_dpy_);
        }
        return;
    }
    capture_x11();
}

void ClipboardStore::capture_x11() {
    GtkClipboard* cb = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    if (!cb) return;

    std::string text;
    if (gchar* t = gtk_clipboard_wait_for_text(cb)) {
        text = t;
        g_free(t);
    }

    std::string uri_list;
    GdkAtom uri_atom = gdk_atom_intern_static_string("text/uri-list");
    if (GtkSelectionData* sel = gtk_clipboard_wait_for_contents(cb, uri_atom)) {
        gint len = gtk_selection_data_get_length(sel);
        const guchar* dat = gtk_selection_data_get_data(sel);
        if (len > 0 && dat) uri_list.assign(reinterpret_cast<const char*>(dat), static_cast<size_t>(len));
        gtk_selection_data_free(sel);
    }

    std::string source_path = parse_source_path(uri_list, text);

    std::vector<uint8_t> png;
    const std::vector<uint8_t>* png_ptr = nullptr;
    if (GdkPixbuf* pb = gtk_clipboard_wait_for_image(cb)) {
        gchar* buf = nullptr;
        gsize sz = 0;
        if (gdk_pixbuf_save_to_buffer(pb, &buf, &sz, "png", nullptr, nullptr)) {
            png.assign(reinterpret_cast<const uint8_t*>(buf), reinterpret_cast<const uint8_t*>(buf) + sz);
            g_free(buf);
            png_ptr = &png;
        }
        g_object_unref(pb);
    } else if (!source_path.empty() && has_image_ext(source_path)) {
        if (load_image_as_png(source_path, png)) {
            png_ptr = &png;
        }
    }

    if (!png_ptr && text.empty()) return;
    std::string id = compute_id(png_ptr, text, source_path);
    if (id == last_id_) return;
    last_id_ = id;
    remember(png_ptr, text, source_path, id);
}

bool ClipboardStore::copy_text(const std::string& text) {
    if (using_wayland_) {
        std::vector<uint8_t> bytes(text.begin(), text.end());
        set_wayland_selection({"text/plain;charset=utf-8", "UTF8_STRING", "text/plain"}, std::move(bytes));
        std::string id = compute_id(nullptr, text, "");
        if (id != last_id_) {
            last_id_ = id;
            remember(nullptr, text, "", id);
        }
        return true;
    }
    GtkClipboard* cb = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    if (!cb) return false;
    gtk_clipboard_set_text(cb, text.c_str(), static_cast<gint>(text.size()));
    gtk_clipboard_store(cb);
    capture_x11();
    return true;
}

bool ClipboardStore::copy_item(const std::string& id, const std::string& mode, std::string& out_error) {
    auto it = std::find_if(items_.begin(), items_.end(), [&](const ClipboardItem& x) { return x.id == id; });
    if (it == items_.end()) {
        out_error = "记录已不存在";
        return false;
    }
    ClipboardItem copy_of = *it;

    if (mode == "image" && !copy_of.image.empty()) {
        std::string img_path = dir_ + "/" + copy_of.image;
        if (using_wayland_) {
            std::ifstream f(img_path, std::ios::binary | std::ios::ate);
            if (!f) { out_error = "读取图片失败"; return false; }
            std::streamsize sz = f.tellg();
            f.seekg(0, std::ios::beg);
            std::vector<uint8_t> png(static_cast<size_t>(sz));
            if (sz > 0) f.read(reinterpret_cast<char*>(png.data()), sz);
            set_wayland_selection({"image/png"}, png);
            std::string nid = compute_id(&png, "", "");
            if (nid != last_id_) {
                last_id_ = nid;
                remember(&png, "", "", nid);
            }
            return true;
        }
        GError* err = nullptr;
        GdkPixbuf* pb = gdk_pixbuf_new_from_file(img_path.c_str(), &err);
        if (!pb) {
            out_error = err ? err->message : "读取图片失败";
            if (err) g_error_free(err);
            return false;
        }
        GtkClipboard* cb = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
        gtk_clipboard_set_image(cb, pb);
        g_object_unref(pb);
        capture_x11();
        return true;
    }

    if (mode == "path" && (!copy_of.image.empty() || !copy_of.source_path.empty())) {
        return copy_text(copy_of.display_path(dir_));
    }

    if (mode == "text") {
        return copy_text(copy_of.text);
    }

    out_error = "此记录没有所选格式";
    return false;
}

bool ClipboardStore::import_image_file(const std::string& file_path, std::string& out_error) {
    std::vector<uint8_t> png;
    if (!load_image_as_png(file_path, png)) {
        out_error = "无法读取这张图片";
        return false;
    }
    std::string id = compute_id(&png, "", "");
    remember(&png, "", file_path, id);
    return true;
}

void ClipboardStore::clear() {
    items_.clear();
    std::error_code ec;
    if (fs::exists(dir_, ec)) {
        for (const auto& entry : fs::directory_iterator(dir_, ec)) {
            std::string fn = entry.path().filename().string();
            if (fn.size() == 68 && fn.rfind(".png") == 64 && is_hex64(fn.substr(0, 64))) {
                fs::remove(entry.path(), ec);
            }
        }
    }
    if (fs::exists(thumb_dir_, ec)) {
        fs::remove_all(thumb_dir_, ec);
    }
    save_index();
    if (on_changed) on_changed();
}

} // namespace mimo
