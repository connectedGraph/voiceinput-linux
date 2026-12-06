#include "evdev.hpp"
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <glib-unix.h>
#include <libudev.h>
#include <linux/input.h>
#include <set>
#include <sstream>
#include <unistd.h>

namespace mimo {

namespace {

std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

std::vector<uint64_t> parse_key_bitmap(const std::string& line) {
    std::istringstream iss(line);
    std::vector<uint64_t> words;
    std::string tok;
    while (iss >> tok) {
        try {
            words.push_back(std::stoull(tok, nullptr, 16));
        } catch (...) {
            words.push_back(0);
        }
    }
    std::reverse(words.begin(), words.end());
    return words;
}

bool has_key_bit(const std::vector<uint64_t>& words, uint16_t code) {
    constexpr size_t BITS_PER_WORD = sizeof(unsigned long) * 8;
    size_t idx = code / BITS_PER_WORD;
    if (idx >= words.size()) return false;
    return ((words[idx] >> (code % BITS_PER_WORD)) & 1ULL) != 0;
}

} // namespace

const char* evdev_code_to_name(uint16_t code) {
    switch (code) {
        case 29: case 97: return "Ctrl";
        case 125: case 126: return "Super";
        case 56: case 100: return "Alt";
        case 42: case 54: return "Shift";

        case 2: return "1"; case 3: return "2"; case 4: return "3"; case 5: return "4";
        case 6: return "5"; case 7: return "6"; case 8: return "7"; case 9: return "8";
        case 10: return "9"; case 11: return "0";
        case 16: return "Q"; case 17: return "W"; case 18: return "E"; case 19: return "R";
        case 20: return "T"; case 21: return "Y"; case 22: return "U"; case 23: return "I";
        case 24: return "O"; case 25: return "P";
        case 30: return "A"; case 31: return "S"; case 32: return "D"; case 33: return "F";
        case 34: return "G"; case 35: return "H"; case 36: return "J"; case 37: return "K";
        case 38: return "L";
        case 44: return "Z"; case 45: return "X"; case 46: return "C"; case 47: return "V";
        case 48: return "B"; case 49: return "N"; case 50: return "M";

        case 57: return "Space"; case 28: return "Enter"; case 1: return "Escape";
        case 15: return "Tab"; case 14: return "Backspace";

        case 59: return "F1"; case 60: return "F2"; case 61: return "F3"; case 62: return "F4";
        case 63: return "F5"; case 64: return "F6"; case 65: return "F7"; case 66: return "F8";
        case 67: return "F9"; case 68: return "F10"; case 87: return "F11"; case 88: return "F12";

        case 51: return ","; case 52: return "."; case 53: return "/"; case 39: return ";";
        case 40: return "'"; case 26: return "["; case 27: return "]"; case 12: return "-";
        case 13: return "="; case 41: return "`";

        case 103: return "Up"; case 108: return "Down"; case 105: return "Left"; case 106: return "Right";
        case 102: return "Home"; case 107: return "End"; case 104: return "PageUp";
        case 109: return "PageDown"; case 110: return "Insert"; case 111: return "Delete";
        default: return nullptr;
    }
}

std::vector<KeyboardDevice> list_keyboards() {
    std::ifstream f("/proc/bus/input/devices");
    if (!f) return {};
    std::vector<KeyboardDevice> out;

    auto flush_block = [&](const std::string& name, const std::string& handlers, const std::string& key_bits) {
        if (handlers.empty() || key_bits.empty()) return;
        std::istringstream hs(handlers);
        std::string tok;
        bool has_kbd = false;
        std::string ev;
        while (hs >> tok) {
            if (tok == "kbd") has_kbd = true;
            else if (tok.rfind("event", 0) == 0 && tok.size() > 5) {
                bool digits = std::all_of(tok.begin() + 5, tok.end(), ::isdigit);
                if (digits) ev = tok;
            }
        }
        if (!has_kbd || ev.empty()) return;
        auto bits = parse_key_bitmap(key_bits);
        if (has_key_bit(bits, KEY_A) && has_key_bit(bits, KEY_Z)) {
            out.push_back({name.empty() ? ev : name, "/dev/input/" + ev});
        }
    };

    std::string line, name, handlers, key_bits;
    while (std::getline(f, line)) {
        if (trim(line).empty()) {
            flush_block(name, handlers, key_bits);
            name.clear();
            handlers.clear();
            key_bits.clear();
            continue;
        }
        if (line.rfind("N: Name=", 0) == 0) {
            size_t q1 = line.find('"');
            size_t q2 = line.rfind('"');
            if (q1 != std::string::npos && q2 != std::string::npos && q2 > q1) {
                name = line.substr(q1 + 1, q2 - q1 - 1);
            }
        } else if (line.rfind("H: Handlers=", 0) == 0) {
            handlers = line.substr(12);
        } else if (line.rfind("B: KEY=", 0) == 0) {
            key_bits = line.substr(7);
        }
    }
    flush_block(name, handlers, key_bits);
    return out;
}

HotkeyWatcher::HotkeyWatcher(std::vector<std::string> hotkey) : hotkey_(std::move(hotkey)) {}

HotkeyWatcher::~HotkeyWatcher() {
    stop();
}

void HotkeyWatcher::set_hotkey(std::vector<std::string> hotkey) {
    hotkey_ = std::move(hotkey);
    reset();
}

void HotkeyWatcher::reset() {
    pressed_.clear();
    active_ = false;
}

HotkeyStatus HotkeyWatcher::status() const {
    return {!devices_.empty(), permission_error_, devices_.size()};
}

void HotkeyWatcher::start() {
    if (started_) return;
    started_ = true;
    rescan();

    // Event-driven hotplug via libudev netlink socket; zero polling timers.
    udev_ = udev_new();
    if (udev_) {
        udev_mon_ = udev_monitor_new_from_netlink(udev_, "udev");
        if (udev_mon_) {
            udev_monitor_filter_add_match_subsystem_devtype(udev_mon_, "input", nullptr);
            udev_monitor_enable_receiving(udev_mon_);
            int ufd = udev_monitor_get_fd(udev_mon_);
            if (ufd >= 0) {
                udev_source_id_ = g_unix_fd_add(ufd, G_IO_IN, on_udev_io, this);
            }
        }
    }
}

void HotkeyWatcher::stop() {
    started_ = false;
    if (rescan_timer_id_) {
        g_source_remove(rescan_timer_id_);
        rescan_timer_id_ = 0;
    }
    if (udev_source_id_) {
        g_source_remove(udev_source_id_);
        udev_source_id_ = 0;
    }
    if (udev_mon_) {
        udev_monitor_unref(udev_mon_);
        udev_mon_ = nullptr;
    }
    if (udev_) {
        udev_unref(udev_);
        udev_ = nullptr;
    }
    for (auto& [path, dev] : devices_) {
        if (dev.source_id) g_source_remove(dev.source_id);
        if (dev.fd >= 0) ::close(dev.fd);
    }
    devices_.clear();
    reset();
}

void HotkeyWatcher::schedule_rescan() {
    if (rescan_timer_id_) return;
    rescan_timer_id_ = g_timeout_add(60, on_rescan_timer, this);
}

gboolean HotkeyWatcher::on_rescan_timer(gpointer user_data) {
    auto* self = static_cast<HotkeyWatcher*>(user_data);
    self->rescan_timer_id_ = 0;
    self->rescan();
    return G_SOURCE_REMOVE;
}

gboolean HotkeyWatcher::on_udev_io(gint /*fd*/, GIOCondition /*cond*/, gpointer user_data) {
    auto* self = static_cast<HotkeyWatcher*>(user_data);
    if (!self->udev_mon_) return G_SOURCE_REMOVE;
    while (struct udev_device* dev = udev_monitor_receive_device(self->udev_mon_)) {
        const char* sysname = udev_device_get_sysname(dev);
        if (sysname && std::strncmp(sysname, "event", 5) == 0) {
            self->schedule_rescan();
        }
        udev_device_unref(dev);
    }
    return G_SOURCE_CONTINUE;
}

void HotkeyWatcher::rescan() {
    auto found = list_keyboards();
    std::set<std::string> found_paths;
    for (const auto& d : found) found_paths.insert(d.path);

    for (auto it = devices_.begin(); it != devices_.end();) {
        if (!found_paths.count(it->first)) {
            if (it->second.source_id) g_source_remove(it->second.source_id);
            if (it->second.fd >= 0) ::close(it->second.fd);
            it = devices_.erase(it);
        } else {
            ++it;
        }
    }

    std::string last_err;
    for (const auto& dev : found) {
        if (devices_.count(dev.path)) continue;
        int fd = ::open(dev.path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) {
            if (errno == EACCES || errno == EPERM) {
                last_err = "没有读取 " + dev.path + " 的权限";
            } else {
                last_err = std::strerror(errno);
            }
            continue;
        }
        DeviceHandle h;
        h.fd = fd;
        h.name = dev.name;
        h.path = dev.path;
        h.source_id = g_unix_fd_add(fd, static_cast<GIOCondition>(G_IO_IN | G_IO_HUP | G_IO_ERR), on_evdev_io, this);
        devices_.emplace(dev.path, std::move(h));
    }

    permission_error_ = devices_.empty() ? last_err : "";
    if (on_status) on_status(status());
}

gboolean HotkeyWatcher::on_evdev_io(gint fd, GIOCondition cond, gpointer user_data) {
    auto* self = static_cast<HotkeyWatcher*>(user_data);

    auto remove_fd = [&]() -> gboolean {
        for (auto it = self->devices_.begin(); it != self->devices_.end(); ++it) {
            if (it->second.fd == fd) {
                ::close(it->second.fd);
                self->devices_.erase(it);
                break;
            }
        }
        if (self->on_status) self->on_status(self->status());
        return G_SOURCE_REMOVE;
    };

    if (cond & (G_IO_ERR | G_IO_HUP)) {
        return remove_fd();
    }

    struct input_event evs[64];
    while (true) {
        ssize_t n = ::read(fd, evs, sizeof(evs));
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            return remove_fd();
        }
        if (n == 0) return remove_fd();
        size_t count = static_cast<size_t>(n) / sizeof(struct input_event);
        for (size_t i = 0; i < count; ++i) {
            if (evs[i].type == EV_KEY) {
                self->on_key(evs[i].code, evs[i].value);
            }
        }
    }
    return G_SOURCE_CONTINUE;
}

void HotkeyWatcher::on_key(uint16_t code, int32_t value) {
    const char* cname = evdev_code_to_name(code);
    if (!cname) return;
    if (value == 2) return; // ignore autorepeat

    std::string name(cname);
    if (value == 1) {
        pressed_[name] += 1;
    } else if (value == 0) {
        auto it = pressed_.find(name);
        if (it != pressed_.end()) {
            if (--(it->second) <= 0) pressed_.erase(it);
        }
    }
    evaluate(name, value);
}

void HotkeyWatcher::evaluate(const std::string& /*changed_name*/, int32_t value) {
    if (hotkey_.empty()) return;

    bool matched = true;
    for (const auto& k : hotkey_) {
        if (!pressed_.count(k)) {
            matched = false;
            break;
        }
    }
    bool has_extra = false;
    for (const auto& [k, _] : pressed_) {
        if (std::find(hotkey_.begin(), hotkey_.end(), k) == hotkey_.end()) {
            has_extra = true;
            break;
        }
    }

    if (!active_) {
        if (matched && !has_extra) {
            active_ = true;
            if (on_press) on_press();
        }
        return;
    }

    if (!matched) {
        active_ = false;
        if (on_release) on_release();
        return;
    }

    if (value == 1 && has_extra) {
        active_ = false;
        if (on_cancel) on_cancel();
    }
}

} // namespace mimo
