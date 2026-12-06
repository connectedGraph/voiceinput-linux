#include "diagnostics.hpp"
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <fcntl.h>
#include <filesystem>
#include <sys/stat.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace mimo {

namespace {

std::string iso_now() {
    auto now = std::chrono::system_clock::now();
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000;
    std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};
    gmtime_r(&tt, &tm);
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02d.%03lldZ",
                  tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
                  tm.tm_hour, tm.tm_min, tm.tm_sec, static_cast<long long>(ms));
    return std::string(buf);
}

} // namespace

Diagnostics::Diagnostics() {
    const char* x = std::getenv("XDG_STATE_HOME");
    const char* h = std::getenv("HOME");
    std::string base = (x && *x) ? std::string(x) : ((h && *h ? std::string(h) : "/tmp") + "/.local/state");
    dir_ = base + "/mimo-asr";
    log_path_ = dir_ + "/events.jsonl";
}

void Diagnostics::rotate_if_needed() {
    struct stat st{};
    if (::stat(log_path_.c_str(), &st) == 0 && st.st_size > 1024 * 1024) {
        std::error_code ec;
        fs::rename(log_path_, log_path_ + ".1", ec);
    }
}

void Diagnostics::trace(const std::string& event, const nlohmann::json& fields) {
    std::error_code ec;
    fs::create_directories(dir_, ec);
    ::chmod(dir_.c_str(), 0700);
    rotate_if_needed();

    nlohmann::json row = fields.is_object() ? fields : nlohmann::json::object();
    row["at"] = iso_now();
    row["event"] = event;
    std::string line = row.dump() + "\n";

    int fd = ::open(log_path_.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_NONBLOCK, 0600);
    if (fd >= 0) {
        ssize_t written = ::write(fd, line.data(), line.size());
        (void)written;
        ::close(fd);
    }
}

} // namespace mimo
