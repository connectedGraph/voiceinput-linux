#pragma once
#include "clipboard.hpp"
#include "evdev.hpp"
#include "state.hpp"
#include "ui_panel.hpp"
#include <nlohmann/json.hpp>

namespace mimo {

constexpr const char* DAEMON_BUS_NAME = "org.voiceinput.MimoASR.App";
constexpr const char* DAEMON_OBJ_PATH = "/org/voiceinput/MimoASR/Daemon";
constexpr const char* DAEMON_IFACE = "org.voiceinput.MimoASR.Daemon";

inline const char* DAEMON_DBUS_XML = R"XML(
<node>
  <interface name="org.voiceinput.MimoASR.Daemon">
    <method name="GetSnapshot">
      <arg name="json" type="s" direction="out"/>
    </method>
    <method name="SaveConfig">
      <arg name="patchJson" type="s" direction="in"/>
      <arg name="configJson" type="s" direction="out"/>
    </method>
    <method name="ResetHistory"/>
    <method name="TestConnection">
      <arg name="resultJson" type="s" direction="out"/>
    </method>
    <method name="LabStart">
      <arg name="ok" type="b" direction="out"/>
    </method>
    <method name="LabStop"/>
    <method name="CopyText">
      <arg name="text" type="s" direction="in"/>
    </method>
    <method name="ClipboardCopy">
      <arg name="id" type="s" direction="in"/>
      <arg name="mode" type="s" direction="in"/>
      <arg name="ok" type="b" direction="out"/>
      <arg name="err" type="s" direction="out"/>
    </method>
    <method name="ClipboardImport">
      <arg name="path" type="s" direction="in"/>
      <arg name="ok" type="b" direction="out"/>
      <arg name="err" type="s" direction="out"/>
    </method>
    <method name="ClipboardClear"/>
    <method name="OpenConfigDir"/>
    <method name="Quit"/>
    <signal name="StateChanged">
      <arg name="stateJson" type="s"/>
    </signal>
    <signal name="HistoryChanged"/>
    <signal name="HotkeyStatusChanged">
      <arg name="statusJson" type="s"/>
    </signal>
    <signal name="ClipboardChanged"/>
    <signal name="PanelCommand">
      <arg name="cmd" type="s"/>
      <arg name="arg" type="s"/>
    </signal>
  </interface>
</node>
)XML";

inline nlohmann::json state_to_json(const AppState& s) {
    return {
        {"phase", static_cast<int>(s.phase)},
        {"text", s.text},
        {"durationMs", s.duration_ms},
        {"latencyMs", s.latency_ms},
        {"level", s.level},
        {"peak", s.peak},
        {"error", s.error},
        {"hint", s.hint},
        {"copiedFallback", s.copied_fallback},
        {"previewOnly", s.preview_only},
        {"theme", s.theme},
        {"uiLang", s.ui_lang}
    };
}

inline AppState state_from_json(const nlohmann::json& j) {
    AppState s;
    if (!j.is_object()) return s;
    if (j.contains("phase") && j["phase"].is_number_integer()) {
        int p = j["phase"].get<int>();
        if (p >= 0 && p <= 5) s.phase = static_cast<Phase>(p);
    }
    if (j.contains("text") && j["text"].is_string()) s.text = j["text"].get<std::string>();
    if (j.contains("durationMs") && j["durationMs"].is_number()) s.duration_ms = j["durationMs"].get<int64_t>();
    if (j.contains("latencyMs") && j["latencyMs"].is_number()) s.latency_ms = j["latencyMs"].get<int64_t>();
    if (j.contains("level") && j["level"].is_number()) s.level = j["level"].get<double>();
    if (j.contains("peak") && j["peak"].is_number()) s.peak = j["peak"].get<double>();
    if (j.contains("error") && j["error"].is_string()) s.error = j["error"].get<std::string>();
    if (j.contains("hint") && j["hint"].is_string()) s.hint = j["hint"].get<std::string>();
    if (j.contains("copiedFallback") && j["copiedFallback"].is_boolean()) s.copied_fallback = j["copiedFallback"].get<bool>();
    if (j.contains("previewOnly") && j["previewOnly"].is_boolean()) s.preview_only = j["previewOnly"].get<bool>();
    if (j.contains("theme") && j["theme"].is_string()) s.theme = j["theme"].get<std::string>();
    if (j.contains("uiLang") && j["uiLang"].is_string()) s.ui_lang = j["uiLang"].get<std::string>();
    return s;
}

inline nlohmann::json hotkey_to_json(const HotkeyStatus& h) {
    return {{"ready", h.ready}, {"permissionError", h.permission_error}, {"devices", h.devices}};
}

inline HotkeyStatus hotkey_from_json(const nlohmann::json& j) {
    HotkeyStatus h;
    if (j.contains("ready") && j["ready"].is_boolean()) h.ready = j["ready"].get<bool>();
    if (j.contains("permissionError") && j["permissionError"].is_string()) h.permission_error = j["permissionError"].get<std::string>();
    if (j.contains("devices") && j["devices"].is_number()) h.devices = j["devices"].get<size_t>();
    return h;
}

inline nlohmann::json env_to_json(const EnvCheckStatus& e) {
    return {{"inputBridge", e.input_bridge}, {"layerShell", e.layer_shell}, {"parec", e.parec}};
}

inline EnvCheckStatus env_from_json(const nlohmann::json& j) {
    EnvCheckStatus e;
    if (j.contains("inputBridge") && j["inputBridge"].is_boolean()) e.input_bridge = j["inputBridge"].get<bool>();
    if (j.contains("layerShell") && j["layerShell"].is_boolean()) e.layer_shell = j["layerShell"].get<bool>();
    if (j.contains("parec") && j["parec"].is_boolean()) e.parec = j["parec"].get<bool>();
    return e;
}

inline nlohmann::json clip_items_to_json(const std::vector<ClipboardItem>& items) {
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& x : items) {
        arr.push_back({
            {"id", x.id},
            {"text", x.text},
            {"image", x.image},
            {"sourcePath", x.source_path},
            {"at", x.at}
        });
    }
    return arr;
}

inline std::vector<ClipboardItem> clip_items_from_json(const nlohmann::json& arr) {
    std::vector<ClipboardItem> out;
    if (!arr.is_array()) return out;
    for (const auto& j : arr) {
        if (!j.is_object()) continue;
        ClipboardItem x;
        if (j.contains("id") && j["id"].is_string()) x.id = j["id"].get<std::string>();
        if (j.contains("text") && j["text"].is_string()) x.text = j["text"].get<std::string>();
        if (j.contains("image") && j["image"].is_string()) x.image = j["image"].get<std::string>();
        if (j.contains("sourcePath") && j["sourcePath"].is_string()) x.source_path = j["sourcePath"].get<std::string>();
        if (j.contains("at") && j["at"].is_number()) x.at = j["at"].get<int64_t>();
        out.push_back(std::move(x));
    }
    return out;
}

} // namespace mimo
