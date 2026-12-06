#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace mimo {

enum class Phase {
    Idle,
    Recording,
    Transcribing,
    Injecting,
    Done,
    Error
};

inline const char* phase_name(Phase p) {
    switch (p) {
        case Phase::Idle: return "idle";
        case Phase::Recording: return "recording";
        case Phase::Transcribing: return "transcribing";
        case Phase::Injecting: return "injecting";
        case Phase::Done: return "done";
        case Phase::Error: return "error";
    }
    return "idle";
}

struct HistoryItem {
    std::string text;
    int64_t duration_ms = 0;
    int64_t latency_ms = 0;
    int64_t at = 0;
};

struct AppConfig {
    std::string api_key;
    std::string base_url = "https://api.xiaomimimo.com/v1";
    std::string model = "mimo-v2.5-asr";
    std::string asr_language = "auto";      // auto | zh | en
    std::string ui_lang = "zh";             // zh | en
    std::string mode = "hold";              // hold | toggle
    std::vector<std::string> hotkey = {"Ctrl", "Super"};
    std::string inject_method = "fcitx";    // fcitx | preview
    bool strip_trailing_punct = false;
    bool preview_while_transcribing = true;
    std::string overlay_position = "bottom"; // bottom | top
    std::string theme = "auto";             // auto | light | dark
    bool keep_mic_warm = true;
    std::string audio_source;
    bool autostart = false;
    std::vector<HistoryItem> history;
};

struct AppState {
    Phase phase = Phase::Idle;
    std::string text;
    int64_t duration_ms = 0;
    int64_t latency_ms = 0;
    double level = 0.0;
    double peak = -1.0; // < 0 means unset
    std::string error;
    std::string hint;
    bool copied_fallback = false;
    bool preview_only = false;
    std::string theme = "auto";
    std::string ui_lang = "zh";
};

} // namespace mimo
