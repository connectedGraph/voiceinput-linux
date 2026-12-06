#include "config.hpp"
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace mimo {

namespace {

std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

std::string strip_quotes(const std::string& s) {
    std::string t = trim(s);
    if (t.size() >= 2 && ((t.front() == '"' && t.back() == '"') || (t.front() == '\'' && t.back() == '\''))) {
        return t.substr(1, t.size() - 2);
    }
    return t;
}

std::string home_dir() {
    const char* h = std::getenv("HOME");
    return h && *h ? std::string(h) : "/tmp";
}

std::string xdg_config_home() {
    const char* x = std::getenv("XDG_CONFIG_HOME");
    if (x && *x) return std::string(x);
    return home_dir() + "/.config";
}

void read_env_into(const std::string& path, std::string& out_key, std::string& out_url) {
    std::ifstream f(path);
    if (!f) return;
    std::string line;
    while (std::getline(f, line)) {
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = trim(line.substr(0, eq));
        if (k.empty() || k[0] == '#') continue;
        std::string v = strip_quotes(line.substr(eq + 1));
        if (k == "MIMO_API_KEY" && !v.empty()) out_key = v;
        else if (k == "MIMO_BASE_URL" && !v.empty()) out_url = v;
    }
}

void normalize(AppConfig& c) {
    if (c.hotkey.empty()) c.hotkey = {"Ctrl", "Super"};
    c.inject_method = (c.inject_method == "preview") ? "preview" : "fcitx";
    if (c.base_url.empty()) c.base_url = "https://api.xiaomimimo.com/v1";
    if (c.model.empty()) c.model = "mimo-v2.5-asr";
    if (c.asr_language != "zh" && c.asr_language != "en") c.asr_language = "auto";
    if (c.ui_lang != "en") c.ui_lang = "zh";
    if (c.mode != "toggle") c.mode = "hold";
    if (c.overlay_position != "top") c.overlay_position = "bottom";
    if (c.theme != "light" && c.theme != "dark") c.theme = "auto";
    if (c.history.size() > 50) c.history.resize(50);
}

} // namespace

ConfigStore::ConfigStore(std::string project_dir) : project_dir_(std::move(project_dir)) {
    config_dir_ = xdg_config_home() + "/mimo-asr";
    config_file_ = config_dir_ + "/config.json";
    env_file_ = config_dir_ + "/.env";
    if (!project_dir_.empty()) project_env_ = project_dir_ + "/.env";
}

nlohmann::json ConfigStore::to_json(const AppConfig& cfg) {
    nlohmann::json hist = nlohmann::json::array();
    for (const auto& h : cfg.history) {
        hist.push_back({
            {"text", h.text},
            {"durationMs", h.duration_ms},
            {"latencyMs", h.latency_ms},
            {"at", h.at}
        });
    }
    return {
        {"apiKey", cfg.api_key},
        {"baseUrl", cfg.base_url},
        {"model", cfg.model},
        {"asrLanguage", cfg.asr_language},
        {"uiLang", cfg.ui_lang},
        {"mode", cfg.mode},
        {"hotkey", cfg.hotkey},
        {"injectMethod", cfg.inject_method},
        {"stripTrailingPunct", cfg.strip_trailing_punct},
        {"previewWhileTranscribing", cfg.preview_while_transcribing},
        {"overlayPosition", cfg.overlay_position},
        {"theme", cfg.theme},
        {"keepMicWarm", cfg.keep_mic_warm},
        {"audioSource", cfg.audio_source},
        {"autostart", cfg.autostart},
        {"history", hist}
    };
}

AppConfig ConfigStore::from_json(const nlohmann::json& j) {
    AppConfig c;
    if (!j.is_object()) return c;
    if (j.contains("apiKey") && j["apiKey"].is_string()) c.api_key = j["apiKey"].get<std::string>();
    if (j.contains("baseUrl") && j["baseUrl"].is_string()) c.base_url = j["baseUrl"].get<std::string>();
    if (j.contains("model") && j["model"].is_string()) c.model = j["model"].get<std::string>();
    if (j.contains("asrLanguage") && j["asrLanguage"].is_string()) c.asr_language = j["asrLanguage"].get<std::string>();
    if (j.contains("uiLang") && j["uiLang"].is_string()) c.ui_lang = j["uiLang"].get<std::string>();
    if (j.contains("mode") && j["mode"].is_string()) c.mode = j["mode"].get<std::string>();
    if (j.contains("hotkey") && j["hotkey"].is_array()) {
        std::vector<std::string> hk;
        for (const auto& item : j["hotkey"]) {
            if (item.is_string()) hk.push_back(item.get<std::string>());
        }
        if (!hk.empty()) c.hotkey = std::move(hk);
    }
    if (j.contains("injectMethod") && j["injectMethod"].is_string()) c.inject_method = j["injectMethod"].get<std::string>();
    if (j.contains("stripTrailingPunct") && j["stripTrailingPunct"].is_boolean()) c.strip_trailing_punct = j["stripTrailingPunct"].get<bool>();
    if (j.contains("previewWhileTranscribing") && j["previewWhileTranscribing"].is_boolean()) c.preview_while_transcribing = j["previewWhileTranscribing"].get<bool>();
    if (j.contains("overlayPosition") && j["overlayPosition"].is_string()) c.overlay_position = j["overlayPosition"].get<std::string>();
    if (j.contains("theme") && j["theme"].is_string()) c.theme = j["theme"].get<std::string>();
    if (j.contains("keepMicWarm") && j["keepMicWarm"].is_boolean()) c.keep_mic_warm = j["keepMicWarm"].get<bool>();
    if (j.contains("audioSource") && j["audioSource"].is_string()) c.audio_source = j["audioSource"].get<std::string>();
    if (j.contains("autostart") && j["autostart"].is_boolean()) c.autostart = j["autostart"].get<bool>();
    if (j.contains("history") && j["history"].is_array()) {
        for (const auto& item : j["history"]) {
            if (!item.is_object()) continue;
            HistoryItem h;
            if (item.contains("text") && item["text"].is_string()) h.text = item["text"].get<std::string>();
            if (item.contains("durationMs") && item["durationMs"].is_number()) h.duration_ms = item["durationMs"].get<int64_t>();
            if (item.contains("latencyMs") && item["latencyMs"].is_number()) h.latency_ms = item["latencyMs"].get<int64_t>();
            if (item.contains("at") && item["at"].is_number()) h.at = item["at"].get<int64_t>();
            c.history.push_back(std::move(h));
            if (c.history.size() >= 50) break;
        }
    }
    normalize(c);
    return c;
}

const AppConfig& ConfigStore::load() {
    if (loaded_) return cached_;
    AppConfig c;
    std::ifstream f(config_file_);
    if (f) {
        try {
            nlohmann::json j = nlohmann::json::parse(f);
            c = from_json(j);
        } catch (...) {
            c = AppConfig{};
        }
    }
    std::string env_key, env_url;
    if (!project_env_.empty()) read_env_into(project_env_, env_key, env_url);
    read_env_into(env_file_, env_key, env_url);
    if (const char* k = std::getenv("MIMO_API_KEY"); k && *k) env_key = trim(k);
    if (const char* u = std::getenv("MIMO_BASE_URL"); u && *u) env_url = trim(u);
    if (!env_key.empty()) c.api_key = env_key;
    if (!env_url.empty()) c.base_url = env_url;
    normalize(c);
    cached_ = std::move(c);
    loaded_ = true;
    return cached_;
}

void ConfigStore::invalidate() {
    loaded_ = false;
}

void ConfigStore::write_file_atomic(const std::string& path, const std::string& content, int mode) {
    std::error_code ec;
    fs::create_directories(fs::path(path).parent_path(), ec);
    ::chmod(fs::path(path).parent_path().c_str(), 0700);
    std::string tmp = path + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        out.flush();
    }
    ::chmod(tmp.c_str(), mode);
    fs::rename(tmp, path, ec);
}

const AppConfig& ConfigStore::save(const nlohmann::json& patch) {
    nlohmann::json merged = to_json(load());
    if (patch.is_object()) {
        for (auto it = patch.begin(); it != patch.end(); ++it) {
            merged[it.key()] = it.value();
        }
    }
    AppConfig next = from_json(merged);
    normalize(next);
    write_file_atomic(config_file_, to_json(next).dump(2), 0600);
    cached_ = std::move(next);
    loaded_ = true;

    if (patch.contains("apiKey") && patch["apiKey"].is_string()) {
        std::string key = trim(patch["apiKey"].get<std::string>());
        if (!key.empty()) {
            write_file_atomic(env_file_, "MIMO_API_KEY=" + key + "\n", 0600);
        }
    }
    return cached_;
}

const AppConfig& ConfigStore::push_history(const HistoryItem& item) {
    AppConfig cur = load();
    HistoryItem entry = item;
    if (entry.at == 0) {
        entry.at = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
    }
    std::vector<HistoryItem> next_hist;
    next_hist.reserve(std::min<size_t>(50, cur.history.size() + 1));
    next_hist.push_back(std::move(entry));
    for (size_t i = 0; i < cur.history.size() && next_hist.size() < 50; ++i) {
        next_hist.push_back(cur.history[i]);
    }
    nlohmann::json jhist = nlohmann::json::array();
    for (const auto& h : next_hist) {
        jhist.push_back({
            {"text", h.text},
            {"durationMs", h.duration_ms},
            {"latencyMs", h.latency_ms},
            {"at", h.at}
        });
    }
    return save({{"history", jhist}});
}

} // namespace mimo
