#include "asr.hpp"
#include "recorder.hpp"
#include <algorithm>
#include <chrono>
#include <curl/curl.h>
#include <fstream>
#include <glib.h>
#include <mutex>
#include <thread>

namespace mimo {

namespace {

int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string trim_copy(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

std::string to_lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// Persistent CURLSH* shares TLS sessions + DNS across requests to api.xiaomimimo.com.
CURLSH* shared_curl() {
    static CURLSH* sh = []() {
        curl_global_init(CURL_GLOBAL_DEFAULT);
        CURLSH* s = curl_share_init();
        static std::mutex dns_mtx, ssl_mtx;
        curl_share_setopt(s, CURLSHOPT_SHARE, CURL_LOCK_DATA_DNS);
        curl_share_setopt(s, CURLSHOPT_SHARE, CURL_LOCK_DATA_SSL_SESSION);
        curl_share_setopt(s, CURLSHOPT_LOCKFUNC, +[](CURL*, curl_lock_data data, curl_lock_access, void*) {
            if (data == CURL_LOCK_DATA_DNS) dns_mtx.lock();
            else if (data == CURL_LOCK_DATA_SSL_SESSION) ssl_mtx.lock();
        });
        curl_share_setopt(s, CURLSHOPT_UNLOCKFUNC, +[](CURL*, curl_lock_data data, void*) {
            if (data == CURL_LOCK_DATA_DNS) dns_mtx.unlock();
            else if (data == CURL_LOCK_DATA_SSL_SESSION) ssl_mtx.unlock();
        });
        return s;
    }();
    return sh;
}

struct StreamCtx {
    std::string content_type;
    std::string raw_body;
    std::string line_buf;
    std::string full;
    std::string sse_error;
    int frames = 0;
    bool is_json = false;
    bool headers_done = false;
    std::function<void(const std::string&, const std::string&)> on_delta;
    std::shared_ptr<std::atomic<bool>> cancel_flag;

    void consume_line(const std::string& line) {
        std::string t = trim_copy(line);
        if (t.empty() || t.rfind("data:", 0) != 0) return;
        std::string payload = trim_copy(t.substr(5));
        if (payload.empty() || payload == "[DONE]") return;
        frames++;
        nlohmann::json obj;
        try {
            obj = nlohmann::json::parse(payload);
        } catch (...) {
            return;
        }
        if (obj.contains("error") && !obj["error"].is_null()) {
            if (obj["error"].is_object() && obj["error"].contains("message") && obj["error"]["message"].is_string()) {
                sse_error = obj["error"]["message"].get<std::string>();
            } else {
                sse_error = obj["error"].dump();
            }
            return;
        }
        std::string piece = pick_asr_delta(obj);
        if (!piece.empty()) {
            full += piece;
            if (on_delta) on_delta(piece, full);
        }
    }
};

size_t header_cb(char* ptr, size_t size, size_t nmemb, void* userdata) {
    size_t total = size * nmemb;
    auto* ctx = static_cast<StreamCtx*>(userdata);
    std::string h(ptr, total);
    std::string low = to_lower(h);
    if (low.rfind("content-type:", 0) == 0) {
        ctx->content_type = trim_copy(low.substr(13));
        if (ctx->content_type.find("application/json") != std::string::npos) {
            ctx->is_json = true;
        }
    }
    return total;
}

size_t write_cb(char* ptr, size_t size, size_t nmemb, void* userdata) {
    size_t total = size * nmemb;
    auto* ctx = static_cast<StreamCtx*>(userdata);
    if (ctx->cancel_flag && ctx->cancel_flag->load()) return 0;

    if (ctx->is_json) {
        if (ctx->raw_body.size() < 4 * 1024 * 1024) {
            ctx->raw_body.append(ptr, total);
        }
        return total;
    }

    // Also store up to 4KB of raw_body in case HTTP status >= 400 returns JSON/plain error
    if (ctx->raw_body.size() < 4096) {
        ctx->raw_body.append(ptr, std::min(total, 4096 - ctx->raw_body.size()));
    }

    ctx->line_buf.append(ptr, total);
    size_t pos = 0;
    while (true) {
        size_t nl = ctx->line_buf.find('\n', pos);
        if (nl == std::string::npos) break;
        ctx->consume_line(ctx->line_buf.substr(pos, nl - pos));
        pos = nl + 1;
    }
    if (pos > 0) ctx->line_buf.erase(0, pos);
    return total;
}

int xfer_cb(void* clientp, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    auto* cancel = static_cast<std::atomic<bool>*>(clientp);
    return (cancel && cancel->load()) ? 1 : 0;
}

} // namespace

std::string base64_encode(const uint8_t* data, size_t len) {
    static constexpr char TBL[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.resize(((len + 2) / 3) * 4);
    size_t j = 0;
    size_t i = 0;
    while (i + 3 <= len) {
        uint32_t v = (static_cast<uint32_t>(data[i]) << 16) |
                     (static_cast<uint32_t>(data[i + 1]) << 8) |
                      static_cast<uint32_t>(data[i + 2]);
        out[j++] = TBL[(v >> 18) & 0x3f];
        out[j++] = TBL[(v >> 12) & 0x3f];
        out[j++] = TBL[(v >> 6) & 0x3f];
        out[j++] = TBL[v & 0x3f];
        i += 3;
    }
    size_t rem = len - i;
    if (rem == 1) {
        uint32_t v = static_cast<uint32_t>(data[i]) << 16;
        out[j++] = TBL[(v >> 18) & 0x3f];
        out[j++] = TBL[(v >> 12) & 0x3f];
        out[j++] = '=';
        out[j++] = '=';
    } else if (rem == 2) {
        uint32_t v = (static_cast<uint32_t>(data[i]) << 16) |
                     (static_cast<uint32_t>(data[i + 1]) << 8);
        out[j++] = TBL[(v >> 18) & 0x3f];
        out[j++] = TBL[(v >> 12) & 0x3f];
        out[j++] = TBL[(v >> 6) & 0x3f];
        out[j++] = '=';
    }
    return out;
}

nlohmann::json build_asr_body(const AsrRequestConfig& cfg, const std::string& b64, const std::string& mime) {
    return {
        {"model", cfg.model},
        {"messages", {{
            {"role", "user"},
            {"content", {{
                {"type", "input_audio"},
                {"input_audio", {{"data", "data:" + mime + ";base64," + b64}}}
            }}}
        }}},
        {"asr_options", {{"language", cfg.language.empty() ? "auto" : cfg.language}}},
        {"stream", true}
    };
}

std::string pick_asr_delta(const nlohmann::json& obj) {
    if (!obj.is_object() || !obj.contains("choices") || !obj["choices"].is_array() || obj["choices"].empty()) {
        return {};
    }
    const auto& c = obj["choices"][0];
    if (!c.is_object()) return {};
    nlohmann::json d = nlohmann::json::object();
    if (c.contains("delta") && c["delta"].is_object()) d = c["delta"];
    else if (c.contains("message") && c["message"].is_object()) d = c["message"];

    if (d.contains("content")) {
        if (d["content"].is_string()) return d["content"].get<std::string>();
        if (d["content"].is_array()) {
            std::string joined;
            for (const auto& item : d["content"]) {
                if (item.is_string()) joined += item.get<std::string>();
                else if (item.is_object() && item.contains("text") && item["text"].is_string()) {
                    joined += item["text"].get<std::string>();
                }
            }
            return joined;
        }
    }
    if (d.contains("text") && d["text"].is_string()) return d["text"].get<std::string>();
    return {};
}

AsrResult transcribe_buffer_sync(
    const AsrRequestConfig& cfg,
    const uint8_t* audio_bytes,
    size_t audio_len,
    const std::string& mime,
    const std::function<void(const std::string&, const std::string&)>& on_delta,
    const std::shared_ptr<std::atomic<bool>>& cancel_flag
) {
    AsrResult res;
    std::string b64 = base64_encode(audio_bytes, audio_len);
    if (b64.size() > MAX_BASE64_BYTES) {
        char msg[128];
        std::snprintf(msg, sizeof(msg), "音频过大（%.1f MB），单次上限 10 MB，请缩短时长",
                      static_cast<double>(b64.size()) / 1048576.0);
        res.error = msg;
        return res;
    }

    std::string base = cfg.base_url;
    while (!base.empty() && base.back() == '/') base.pop_back();
    std::string url = base + "/chat/completions";
    std::string body_str = build_asr_body(cfg, b64, mime).dump();

    CURL* curl = curl_easy_init();
    if (!curl) {
        res.error = "无法初始化网络请求";
        return res;
    }

    StreamCtx ctx;
    ctx.on_delta = on_delta;
    ctx.cancel_flag = cancel_flag;

    struct curl_slist* hdrs = nullptr;
    hdrs = curl_slist_append(hdrs, "Content-Type: application/json");
    std::string auth = "Authorization: Bearer " + cfg.api_key;
    hdrs = curl_slist_append(hdrs, auth.c_str());

    curl_easy_setopt(curl, CURLOPT_SHARE, shared_curl());
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdrs);
    curl_easy_setopt(curl, CURLOPT_POST, 1L);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body_str.data());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(body_str.size()));
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, header_cb);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, &ctx);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &ctx);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 90L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 15L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);

    if (cancel_flag) {
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, xfer_cb);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, cancel_flag.get());
    }

    int64_t t0 = now_ms();
    CURLcode rc = curl_easy_perform(curl);
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    res.latency_ms = now_ms() - t0;

    curl_slist_free_all(hdrs);
    curl_easy_cleanup(curl);

    if (cancel_flag && cancel_flag->load()) {
        res.error = "请求超时或被取消";
        return res;
    }
    if (rc == CURLE_OPERATION_TIMEDOUT) {
        res.error = "请求超时或被取消";
        return res;
    }
    if (rc != CURLE_OK) {
        res.error = std::string("网络错误：") + curl_easy_strerror(rc);
        return res;
    }
    if (status < 200 || status >= 300) {
        std::string detail = trim_copy(ctx.raw_body).substr(0, 400);
        res.error = "HTTP " + std::to_string(status) + (detail.empty() ? "" : (" · " + detail));
        return res;
    }

    if (ctx.is_json) {
        try {
            auto obj = nlohmann::json::parse(ctx.raw_body);
            if (obj.contains("error") && !obj["error"].is_null()) {
                res.error = (obj["error"].is_object() && obj["error"].contains("message") && obj["error"]["message"].is_string())
                    ? obj["error"]["message"].get<std::string>()
                    : obj["error"].dump();
                return res;
            }
            std::string piece = pick_asr_delta(obj);
            if (piece.empty() && obj.contains("text") && obj["text"].is_string()) {
                piece = obj["text"].get<std::string>();
            }
            if (!piece.empty() && on_delta) on_delta(piece, piece);
            res.text = trim_copy(piece);
            res.frames = piece.empty() ? 0 : 1;
            res.ok = true;
            return res;
        } catch (...) {
            res.error = "接口返回不是有效 SSE 或 JSON";
            return res;
        }
    }

    if (!trim_copy(ctx.line_buf).empty()) {
        ctx.consume_line(ctx.line_buf);
    }
    if (!ctx.sse_error.empty()) {
        res.error = ctx.sse_error;
        return res;
    }
    res.text = trim_copy(ctx.full);
    res.frames = ctx.frames;
    res.ok = true;
    return res;
}

AsrResult transcribe_file_sync(
    const AsrRequestConfig& cfg,
    const std::string& audio_path,
    const std::function<void(const std::string&, const std::string&)>& on_delta,
    const std::shared_ptr<std::atomic<bool>>& cancel_flag
) {
    std::ifstream f(audio_path, std::ios::binary | std::ios::ate);
    if (!f) {
        AsrResult r;
        r.error = "无法读取音频文件: " + audio_path;
        return r;
    }
    std::streamsize sz = f.tellg();
    f.seekg(0, std::ios::beg);
    std::vector<uint8_t> buf(static_cast<size_t>(sz));
    if (sz > 0 && !f.read(reinterpret_cast<char*>(buf.data()), sz)) {
        AsrResult r;
        r.error = "读取音频文件失败: " + audio_path;
        return r;
    }
    std::string mime = (audio_path.size() >= 4 && audio_path.rfind(".mp3") == audio_path.size() - 4)
        ? "audio/mpeg" : "audio/wav";
    return transcribe_buffer_sync(cfg, buf.data(), buf.size(), mime, on_delta, cancel_flag);
}

PingResult ping_sync(const AsrRequestConfig& cfg) {
    std::vector<uint8_t> pcm(static_cast<size_t>(AUDIO_RATE * 2 * 0.4), 0);
    auto wav = build_wav_bytes(pcm.data(), pcm.size());
    AsrRequestConfig c = cfg;
    c.language = "auto";
    int64_t t0 = now_ms();
    auto r = transcribe_buffer_sync(c, wav.data(), wav.size(), "audio/wav");
    PingResult pr;
    pr.latency_ms = now_ms() - t0;
    pr.ok = r.ok;
    pr.empty = r.text.empty();
    pr.error = r.error;
    return pr;
}

std::shared_ptr<std::atomic<bool>> transcribe_buffer_async(
    AsrRequestConfig cfg,
    std::vector<uint8_t> audio_bytes,
    std::string mime,
    std::function<void(const std::string& piece, const std::string& full)> on_delta,
    std::function<void(AsrResult)> on_done
) {
    auto cancel = std::make_shared<std::atomic<bool>>(false);

    struct SharedCallbacks {
        std::function<void(const std::string&, const std::string&)> on_delta;
        std::function<void(AsrResult)> on_done;
        std::shared_ptr<std::atomic<bool>> cancel;
    };
    auto shared = std::make_shared<SharedCallbacks>(SharedCallbacks{
        std::move(on_delta), std::move(on_done), cancel
    });

    std::thread([cfg = std::move(cfg),
                 audio = std::move(audio_bytes),
                 mime = std::move(mime),
                 shared]() {
        auto result = transcribe_buffer_sync(
            cfg, audio.data(), audio.size(), mime,
            [shared](const std::string& piece, const std::string& full) {
                if (shared->cancel->load() || !shared->on_delta) return;
                struct DeltaMsg {
                    std::shared_ptr<SharedCallbacks> shared;
                    std::string piece;
                    std::string full;
                };
                auto* msg = new DeltaMsg{shared, piece, full};
                g_idle_add(+[](gpointer data) -> gboolean {
                    auto* m = static_cast<DeltaMsg*>(data);
                    if (!m->shared->cancel->load() && m->shared->on_delta) {
                        m->shared->on_delta(m->piece, m->full);
                    }
                    delete m;
                    return G_SOURCE_REMOVE;
                }, msg);
            },
            shared->cancel
        );

        struct DoneMsg {
            std::shared_ptr<SharedCallbacks> shared;
            AsrResult result;
        };
        auto* dmsg = new DoneMsg{shared, std::move(result)};
        g_idle_add(+[](gpointer data) -> gboolean {
            auto* m = static_cast<DoneMsg*>(data);
            if (!m->shared->cancel->load() && m->shared->on_done) {
                m->shared->on_done(std::move(m->result));
            }
            delete m;
            return G_SOURCE_REMOVE;
        }, dmsg);
    }).detach();

    return cancel;
}

void ping_async(AsrRequestConfig cfg, std::function<void(PingResult)> on_done) {
    auto cb = std::make_shared<std::function<void(PingResult)>>(std::move(on_done));
    std::thread([cfg = std::move(cfg), cb]() {
        auto r = ping_sync(cfg);
        struct DoneMsg {
            std::shared_ptr<std::function<void(PingResult)>> cb;
            PingResult res;
        };
        auto* m = new DoneMsg{cb, std::move(r)};
        g_idle_add(+[](gpointer data) -> gboolean {
            auto* msg = static_cast<DoneMsg*>(data);
            if (msg->cb && *msg->cb) (*msg->cb)(std::move(msg->res));
            delete msg;
            return G_SOURCE_REMOVE;
        }, m);
    }).detach();
}

} // namespace mimo
