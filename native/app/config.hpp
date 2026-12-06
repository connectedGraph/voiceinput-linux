#pragma once
#include "state.hpp"
#include <nlohmann/json.hpp>
#include <string>

namespace mimo {

class ConfigStore {
public:
    explicit ConfigStore(std::string project_dir = "");

    const std::string& config_dir() const { return config_dir_; }
    const std::string& config_file() const { return config_file_; }
    const std::string& env_file() const { return env_file_; }

    const AppConfig& load();
    const AppConfig& get() { return load(); }
    void invalidate();

    const AppConfig& save(const nlohmann::json& patch);
    const AppConfig& push_history(const HistoryItem& item);

    static nlohmann::json to_json(const AppConfig& cfg);
    static AppConfig from_json(const nlohmann::json& j);

private:
    std::string project_dir_;
    std::string config_dir_;
    std::string config_file_;
    std::string env_file_;
    std::string project_env_;
    bool loaded_ = false;
    AppConfig cached_;

    void write_file_atomic(const std::string& path, const std::string& content, int mode);
};

} // namespace mimo
