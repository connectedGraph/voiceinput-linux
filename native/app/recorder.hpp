#pragma once
#include <cstdint>
#include <functional>
#include <glib.h>
#include <string>
#include <vector>

namespace mimo {

constexpr int AUDIO_RATE = 16000;
constexpr int AUDIO_BYTES_PER_SEC = AUDIO_RATE * 2; // s16le mono
constexpr size_t RING_BYTES = AUDIO_BYTES_PER_SEC * 5; // 160,000 bytes fixed ring buffer
constexpr size_t PRE_ROLL_BYTES = static_cast<size_t>(AUDIO_BYTES_PER_SEC * 0.35); // 11,200 bytes

struct RecordingResult {
    bool ok = false;
    std::vector<uint8_t> wav_data;
    std::string last_wav_path;
    int64_t duration_ms = 0;
    double peak = 0.0;
};

std::vector<uint8_t> build_wav_header(uint32_t pcm_len);
std::vector<uint8_t> build_wav_bytes(const uint8_t* pcm, size_t len);
void compute_rms_and_peak(const uint8_t* pcm, size_t len, double& out_rms, double& out_peak);

class Recorder {
public:
    Recorder();
    ~Recorder();

    Recorder(const Recorder&) = delete;
    Recorder& operator=(const Recorder&) = delete;

    std::function<void(double rms, double peak)> on_level;
    int64_t idle_shutdown_ms = 120000;

    bool alive() const { return pid_ > 0; }
    bool is_recording() const { return recording_; }

    void warm_up(const std::string& source = "");
    void begin();
    RecordingResult end();
    void cancel();
    void shutdown();

    static bool has_parec();

private:
    GPid pid_ = 0;
    int stdout_fd_ = -1;
    guint io_source_id_ = 0;
    guint child_watch_id_ = 0;
    guint idle_timer_id_ = 0;
    std::string source_;

    // Pre-allocated fixed circular buffer: zero heap churn during idle capture
    std::vector<uint8_t> ring_;
    size_t ring_write_ = 0;
    size_t ring_fill_ = 0;

    std::vector<uint8_t> segment_;
    bool recording_ = false;
    double peak_ = 0.0;
    int64_t last_data_ms_ = 0;
    int64_t last_level_emit_ms_ = 0;

    void touch_idle_timer();
    void on_pcm(const uint8_t* data, size_t len);
    void ring_append(const uint8_t* data, size_t len);
    void ring_copy_tail(size_t want_bytes, std::vector<uint8_t>& out) const;

    static gboolean on_stdout_io(gint fd, GIOCondition cond, gpointer user_data);
    static void on_child_exit(GPid pid, gint status, gpointer user_data);
    static gboolean on_idle_timeout(gpointer user_data);
};

} // namespace mimo
