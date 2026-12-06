#include "recorder.hpp"
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <glib-unix.h>
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace mimo {

namespace {

int64_t steady_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

void write_u16_le(uint8_t* dst, uint16_t v) {
    dst[0] = v & 0xff;
    dst[1] = (v >> 8) & 0xff;
}

void write_u32_le(uint8_t* dst, uint32_t v) {
    dst[0] = v & 0xff;
    dst[1] = (v >> 8) & 0xff;
    dst[2] = (v >> 16) & 0xff;
    dst[3] = (v >> 24) & 0xff;
}

} // namespace

std::vector<uint8_t> build_wav_header(uint32_t pcm_len) {
    constexpr uint16_t block_align = 2;
    constexpr uint32_t byte_rate = AUDIO_RATE * block_align;
    std::vector<uint8_t> h(44, 0);
    std::memcpy(h.data() + 0, "RIFF", 4);
    write_u32_le(h.data() + 4, 36 + pcm_len);
    std::memcpy(h.data() + 8, "WAVE", 4);
    std::memcpy(h.data() + 12, "fmt ", 4);
    write_u32_le(h.data() + 16, 16);
    write_u16_le(h.data() + 20, 1);
    write_u16_le(h.data() + 22, 1);
    write_u32_le(h.data() + 24, AUDIO_RATE);
    write_u32_le(h.data() + 28, byte_rate);
    write_u16_le(h.data() + 32, block_align);
    write_u16_le(h.data() + 34, 16);
    std::memcpy(h.data() + 36, "data", 4);
    write_u32_le(h.data() + 40, pcm_len);
    return h;
}

std::vector<uint8_t> build_wav_bytes(const uint8_t* pcm, size_t len) {
    auto hdr = build_wav_header(static_cast<uint32_t>(len));
    std::vector<uint8_t> wav;
    wav.reserve(44 + len);
    wav.insert(wav.end(), hdr.begin(), hdr.end());
    wav.insert(wav.end(), pcm, pcm + len);
    return wav;
}

void compute_rms_and_peak(const uint8_t* pcm, size_t len, double& out_rms, double& out_peak) {
    size_t n = len / 2;
    if (n == 0) {
        out_rms = 0.0;
        out_peak = 0.0;
        return;
    }
    double sum = 0.0;
    int32_t max_abs = 0;
    for (size_t i = 0; i < n; ++i) {
        int16_t s = static_cast<int16_t>(pcm[i * 2] | (pcm[i * 2 + 1] << 8));
        int32_t a = s < 0 ? -static_cast<int32_t>(s) : static_cast<int32_t>(s);
        if (a > max_abs) max_abs = a;
        double v = static_cast<double>(s) / 32768.0;
        sum += v * v;
    }
    out_rms = std::sqrt(sum / static_cast<double>(n));
    out_peak = static_cast<double>(max_abs) / 32768.0;
}

bool Recorder::has_parec() {
    gchar* p = g_find_program_in_path("parec");
    bool ok = p != nullptr;
    g_free(p);
    return ok;
}

Recorder::Recorder() : ring_(RING_BYTES, 0) {}

Recorder::~Recorder() {
    shutdown();
}

void Recorder::warm_up(const std::string& source) {
    if (pid_ > 0) {
        if (!source.empty() && source != source_) {
            shutdown();
        } else {
            touch_idle_timer();
            return;
        }
    }
    source_ = source;
    ring_write_ = 0;
    ring_fill_ = 0;

    std::string dev_arg;
    std::vector<const char*> argv = {
        "parec", "--format=s16le", "--rate=16000", "--channels=1", "--no-remix", "--latency-msec=40"
    };
    if (!source_.empty()) {
        dev_arg = "--device=" + source_;
        argv.push_back(dev_arg.c_str());
    }
    argv.push_back(nullptr);

    GError* err = nullptr;
    gint out_fd = -1;
    GPid child = 0;
    gboolean spawned = g_spawn_async_with_pipes(
        nullptr,
        const_cast<gchar**>(argv.data()),
        nullptr,
        static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD),
        nullptr, nullptr,
        &child,
        nullptr, &out_fd, nullptr,
        &err
    );
    if (!spawned) {
        if (err) {
            g_warning("[recorder] parec spawn failed: %s", err->message);
            g_error_free(err);
        }
        return;
    }

    int flags = ::fcntl(out_fd, F_GETFL);
    if (flags >= 0) ::fcntl(out_fd, F_SETFL, flags | O_NONBLOCK | O_CLOEXEC);

    pid_ = child;
    stdout_fd_ = out_fd;
    io_source_id_ = g_unix_fd_add(out_fd, static_cast<GIOCondition>(G_IO_IN | G_IO_HUP | G_IO_ERR), on_stdout_io, this);
    child_watch_id_ = g_child_watch_add(child, on_child_exit, this);
    touch_idle_timer();
}

void Recorder::touch_idle_timer() {
    last_data_ms_ = steady_ms();
    if (idle_timer_id_) {
        g_source_remove(idle_timer_id_);
        idle_timer_id_ = 0;
    }
    if (idle_shutdown_ms > 0) {
        idle_timer_id_ = g_timeout_add(static_cast<guint>(idle_shutdown_ms), on_idle_timeout, this);
    }
}

gboolean Recorder::on_idle_timeout(gpointer user_data) {
    auto* self = static_cast<Recorder*>(user_data);
    self->idle_timer_id_ = 0;
    if (!self->recording_ && steady_ms() - self->last_data_ms_ > self->idle_shutdown_ms - 1000) {
        self->shutdown();
    } else if (self->pid_ > 0 && self->idle_shutdown_ms > 0) {
        self->idle_timer_id_ = g_timeout_add(static_cast<guint>(self->idle_shutdown_ms), on_idle_timeout, self);
    }
    return G_SOURCE_REMOVE;
}

void Recorder::on_child_exit(GPid pid, gint /*status*/, gpointer user_data) {
    auto* self = static_cast<Recorder*>(user_data);
    if (self->pid_ == pid) {
        self->pid_ = 0;
        self->child_watch_id_ = 0;
        if (self->io_source_id_) {
            g_source_remove(self->io_source_id_);
            self->io_source_id_ = 0;
        }
        if (self->stdout_fd_ >= 0) {
            ::close(self->stdout_fd_);
            self->stdout_fd_ = -1;
        }
    }
    g_spawn_close_pid(pid);
}

gboolean Recorder::on_stdout_io(gint fd, GIOCondition cond, gpointer user_data) {
    auto* self = static_cast<Recorder*>(user_data);
    uint8_t buf[32768];
    while (true) {
        ssize_t n = ::read(fd, buf, sizeof(buf));
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            return G_SOURCE_REMOVE;
        }
        if (n == 0) return G_SOURCE_REMOVE;
        self->on_pcm(buf, static_cast<size_t>(n));
    }
    if (cond & (G_IO_HUP | G_IO_ERR)) return G_SOURCE_REMOVE;
    return G_SOURCE_CONTINUE;
}

void Recorder::ring_append(const uint8_t* data, size_t len) {
    if (len >= RING_BYTES) {
        std::memcpy(ring_.data(), data + (len - RING_BYTES), RING_BYTES);
        ring_write_ = 0;
        ring_fill_ = RING_BYTES;
        return;
    }
    size_t first = std::min(len, RING_BYTES - ring_write_);
    std::memcpy(ring_.data() + ring_write_, data, first);
    if (len > first) {
        std::memcpy(ring_.data(), data + first, len - first);
    }
    ring_write_ = (ring_write_ + len) % RING_BYTES;
    ring_fill_ = std::min(RING_BYTES, ring_fill_ + len);
}

void Recorder::ring_copy_tail(size_t want_bytes, std::vector<uint8_t>& out) const {
    size_t n = std::min(want_bytes, ring_fill_);
    if (n == 0) return;
    size_t start = (ring_write_ + RING_BYTES - n) % RING_BYTES;
    size_t first = std::min(n, RING_BYTES - start);
    out.insert(out.end(), ring_.data() + start, ring_.data() + start + first);
    if (n > first) {
        out.insert(out.end(), ring_.data(), ring_.data() + (n - first));
    }
}

void Recorder::on_pcm(const uint8_t* data, size_t len) {
    last_data_ms_ = steady_ms();
    ring_append(data, len);
    if (!recording_) return;

    segment_.insert(segment_.end(), data, data + len);

    if (on_level) {
        double max_rms = 0.0;
        for (size_t off = 0; off < len; off += 3200) {
            size_t slen = std::min<size_t>(3200, len - off);
            double r = 0.0, p = 0.0;
            compute_rms_and_peak(data + off, slen, r, p);
            if (r > max_rms) max_rms = r;
            if (p > peak_) peak_ = p;
        }
        int64_t now = steady_ms();
        if (now - last_level_emit_ms_ >= 80) {
            last_level_emit_ms_ = now;
            on_level(max_rms, peak_);
        }
    }
}

void Recorder::begin() {
    if (recording_) return;
    segment_.clear();
    segment_.reserve(AUDIO_BYTES_PER_SEC * 16);
    ring_copy_tail(PRE_ROLL_BYTES, segment_);
    peak_ = 0.0;
    last_level_emit_ms_ = 0;
    recording_ = true;
}

RecordingResult Recorder::end() {
    RecordingResult res;
    if (!recording_) return res;
    recording_ = false;

    if (segment_.size() < static_cast<size_t>(AUDIO_BYTES_PER_SEC * 0.25)) {
        segment_.clear();
        return res;
    }

    // Also compute final peak in case on_level was skipped or throttled
    double rms_dummy = 0.0, full_peak = 0.0;
    compute_rms_and_peak(segment_.data(), segment_.size(), rms_dummy, full_peak);
    if (full_peak > peak_) peak_ = full_peak;

    res.wav_data = build_wav_bytes(segment_.data(), segment_.size());
    res.duration_ms = static_cast<int64_t>(std::llround(
        (static_cast<double>(segment_.size()) / AUDIO_BYTES_PER_SEC) * 1000.0));
    res.peak = peak_;
    res.ok = true;
    segment_.clear();

    const char* tmp = std::getenv("TMPDIR");
    std::string dir = std::string(tmp && *tmp ? tmp : "/tmp") + "/mimo-asr";
    std::error_code ec;
    fs::create_directories(dir, ec);
    res.last_wav_path = dir + "/last.wav";
    std::string tmp_path = res.last_wav_path + ".tmp";
    {
        std::ofstream f(tmp_path, std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char*>(res.wav_data.data()), static_cast<std::streamsize>(res.wav_data.size()));
    }
    fs::rename(tmp_path, res.last_wav_path, ec);
    return res;
}

void Recorder::cancel() {
    recording_ = false;
    segment_.clear();
}

void Recorder::shutdown() {
    if (idle_timer_id_) {
        g_source_remove(idle_timer_id_);
        idle_timer_id_ = 0;
    }
    if (io_source_id_) {
        g_source_remove(io_source_id_);
        io_source_id_ = 0;
    }
    if (stdout_fd_ >= 0) {
        ::close(stdout_fd_);
        stdout_fd_ = -1;
    }
    if (child_watch_id_) {
        g_source_remove(child_watch_id_);
        child_watch_id_ = 0;
    }
    if (pid_ > 0) {
        ::kill(pid_, SIGTERM);
        g_spawn_close_pid(pid_);
        pid_ = 0;
    }
    recording_ = false;
    segment_.clear();
    ring_write_ = 0;
    ring_fill_ = 0;
}

} // namespace mimo
