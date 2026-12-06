#pragma once
#include <functional>
#include <gio/gio.h>
#include <string>

namespace mimo {

struct CaptureResult {
    bool ok = false;
    std::string token;
    std::string error;
};

struct InjectResult {
    bool ok = false;
    std::string method;
    std::string reason;
};

class InputBridge {
public:
    explicit InputBridge(GDBusConnection* bus = nullptr);

    void set_bus(GDBusConnection* bus) { bus_ = bus; }
    bool bridge_ready();

    void capture_target_async(std::function<void(CaptureResult)> cb);
    void commit_async(const std::string& text, const std::string& target, std::function<void(InjectResult)> cb);

private:
    GDBusConnection* bus_ = nullptr;
    GDBusConnection* ensure_bus();
};

} // namespace mimo
