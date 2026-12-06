#pragma once
#include <cstdint>
#include <functional>
#include <glib.h>
#include <map>
#include <string>
#include <vector>

struct udev;
struct udev_monitor;

namespace mimo {

struct KeyboardDevice {
    std::string name;
    std::string path;
};

struct HotkeyStatus {
    bool ready = false;
    std::string permission_error;
    size_t devices = 0;
};

std::vector<KeyboardDevice> list_keyboards();
const char* evdev_code_to_name(uint16_t code);

class HotkeyWatcher {
public:
    using Callback = std::function<void()>;

    explicit HotkeyWatcher(std::vector<std::string> hotkey);
    ~HotkeyWatcher();

    HotkeyWatcher(const HotkeyWatcher&) = delete;
    HotkeyWatcher& operator=(const HotkeyWatcher&) = delete;

    void set_hotkey(std::vector<std::string> hotkey);
    void reset();
    void start();
    void stop();

    HotkeyStatus status() const;

    Callback on_press;
    Callback on_release;
    Callback on_cancel;
    std::function<void(const HotkeyStatus&)> on_status;

private:
    struct DeviceHandle {
        int fd = -1;
        guint source_id = 0;
        std::string name;
        std::string path;
    };

    std::vector<std::string> hotkey_;
    std::map<std::string, DeviceHandle> devices_;
    std::map<std::string, int> pressed_;
    bool active_ = false;
    bool started_ = false;
    std::string permission_error_;

    struct udev* udev_ = nullptr;
    struct udev_monitor* udev_mon_ = nullptr;
    guint udev_source_id_ = 0;
    guint rescan_timer_id_ = 0;

    void rescan();
    void schedule_rescan();
    void on_key(uint16_t code, int32_t value);
    void evaluate(const std::string& changed_name, int32_t value);

    static gboolean on_evdev_io(gint fd, GIOCondition cond, gpointer user_data);
    static gboolean on_udev_io(gint fd, GIOCondition cond, gpointer user_data);
    static gboolean on_rescan_timer(gpointer user_data);
};

} // namespace mimo
