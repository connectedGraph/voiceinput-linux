#include "inject.hpp"
#include <memory>

namespace mimo {

namespace {
constexpr const char* BRIDGE_NAME = "org.voiceinput.MimoASR1";
constexpr const char* BRIDGE_PATH = "/org/voiceinput/MimoASR1";
constexpr const char* BRIDGE_IFACE = "org.voiceinput.MimoASR1";
} // namespace

InputBridge::InputBridge(GDBusConnection* bus) : bus_(bus) {}

GDBusConnection* InputBridge::ensure_bus() {
    if (!bus_) {
        GError* err = nullptr;
        bus_ = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, &err);
        if (err) {
            g_error_free(err);
            bus_ = nullptr;
        }
    }
    return bus_;
}

bool InputBridge::bridge_ready() {
    GDBusConnection* bus = ensure_bus();
    if (!bus) return false;
    GError* err = nullptr;
    GVariant* reply = g_dbus_connection_call_sync(
        bus, BRIDGE_NAME, BRIDGE_PATH, BRIDGE_IFACE, "Version",
        nullptr, G_VARIANT_TYPE("(s)"),
        G_DBUS_CALL_FLAGS_NO_AUTO_START, 1200, nullptr, &err);
    if (!reply) {
        if (err) g_error_free(err);
        return false;
    }
    const char* val = nullptr;
    g_variant_get(reply, "(&s)", &val);
    bool ok = val && std::string(val) == "1";
    g_variant_unref(reply);
    return ok;
}

void InputBridge::capture_target_async(std::function<void(CaptureResult)> cb) {
    GDBusConnection* bus = ensure_bus();
    if (!bus) {
        cb({false, "", "INPUT_BRIDGE_UNAVAILABLE"});
        return;
    }
    auto* holder = new std::function<void(CaptureResult)>(std::move(cb));
    g_dbus_connection_call(
        bus, BRIDGE_NAME, BRIDGE_PATH, BRIDGE_IFACE, "Capture",
        nullptr, G_VARIANT_TYPE("(s)"),
        G_DBUS_CALL_FLAGS_NO_AUTO_START, 2500, nullptr,
        +[](GObject* src, GAsyncResult* res, gpointer user_data) {
            auto* fn = static_cast<std::function<void(CaptureResult)>*>(user_data);
            GError* err = nullptr;
            GVariant* reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &err);
            CaptureResult out;
            if (!reply) {
                out.ok = false;
                out.error = "INPUT_BRIDGE_UNAVAILABLE";
                if (err) {
                    g_warning("[inject] bridge capture: %s", err->message);
                    g_error_free(err);
                }
            } else {
                const char* val = nullptr;
                g_variant_get(reply, "(&s)", &val);
                std::string tok = val ? val : "";
                g_variant_unref(reply);
                if (tok.empty()) {
                    out.ok = false;
                    out.error = "NO_INPUT_FOCUS";
                } else {
                    out.ok = true;
                    out.token = std::move(tok);
                }
            }
            if (*fn) (*fn)(std::move(out));
            delete fn;
        },
        holder);
}

void InputBridge::commit_async(const std::string& text, const std::string& target, std::function<void(InjectResult)> cb) {
    if (text.empty()) {
        cb({false, "", "EMPTY_RESULT"});
        return;
    }
    if (target.empty()) {
        cb({false, "", "NO_INPUT_FOCUS"});
        return;
    }
    GDBusConnection* bus = ensure_bus();
    if (!bus) {
        cb({false, "", "INPUT_BRIDGE_UNAVAILABLE"});
        return;
    }
    auto* holder = new std::function<void(InjectResult)>(std::move(cb));
    g_dbus_connection_call(
        bus, BRIDGE_NAME, BRIDGE_PATH, BRIDGE_IFACE, "Commit",
        g_variant_new("(ss)", text.c_str(), target.c_str()),
        G_VARIANT_TYPE("(s)"),
        G_DBUS_CALL_FLAGS_NO_AUTO_START, 3500, nullptr,
        +[](GObject* src, GAsyncResult* res, gpointer user_data) {
            auto* fn = static_cast<std::function<void(InjectResult)>*>(user_data);
            GError* err = nullptr;
            GVariant* reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &err);
            InjectResult out;
            if (!reply) {
                out.ok = false;
                out.reason = "INPUT_BRIDGE_UNAVAILABLE";
                if (err) {
                    g_warning("[inject] bridge commit: %s", err->message);
                    g_error_free(err);
                }
            } else {
                const char* val = nullptr;
                g_variant_get(reply, "(&s)", &val);
                std::string r = val ? val : "";
                g_variant_unref(reply);
                if (r == "OK") {
                    out.ok = true;
                    out.method = "fcitx";
                } else {
                    out.ok = false;
                    out.reason = r.empty() ? "INJECT_FAILED" : r;
                }
            }
            if (*fn) (*fn)(std::move(out));
            delete fn;
        },
        holder);
}

} // namespace mimo
