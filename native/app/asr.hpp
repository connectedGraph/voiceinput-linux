#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace mimo {

constexpr size_t MAX_BASE64_BYTES = 10 * 1024 * 1024;

struct AsrRequestConfig {
    std::string api_key;
    std::string base_url;
    std::string model;
    std::string language = "auto";
};

struct AsrResult {
    bool ok = false;
    std::string text;
    std::string error;
    int frames = 0;
    int64_t latency_ms = 0;
};

struct PingResult {
    bool ok = false;
    int64_t latency_ms = 0;
    bool empty = true;
    std::string error;
};

std::string base64_encode(const uint8_t* data, size_t len);
nlohmann::json build_asr_body(const AsrRequestConfig& cfg, const std::string& b64, const std::string& mime);
std::string pick_asr_delta(const nlohmann::json& obj);

AsrResult transcribe_buffer_sync(
    const AsrRequestConfig& cfg,
    const uint8_t* audio_bytes,
    size_t audio_len,
    const std::string& mime,
    const std::function<void(const std::string& piece, const std::string& full)>& on_delta = nullptr,
    const std::shared_ptr<std::atomic<bool>>& cancel_flag = nullptr
);

AsrResult transcribe_file_sync(
    const AsrRequestConfig& cfg,
    const std::string& audio_path,
    const std::function<void(const std::string& piece, const std::string& full)>& on_delta = nullptr,
    const std::shared_ptr<std::atomic<bool>>& cancel_flag = nullptr
);

PingResult ping_sync(const AsrRequestConfig& cfg);

std::shared_ptr<std::atomic<bool>> transcribe_buffer_async(
    AsrRequestConfig cfg,
    std::vector<uint8_t> audio_bytes,
    std::string mime,
    std::function<void(const std::string& piece, const std::string& full)> on_delta,
    std::function<void(AsrResult)> on_done
);

void ping_async(AsrRequestConfig cfg, std::function<void(PingResult)> on_done);

} // namespace mimo
