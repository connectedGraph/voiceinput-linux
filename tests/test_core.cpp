#include "asr.hpp"
#include "clipboard.hpp"
#include "config.hpp"
#include "evdev.hpp"
#include "recorder.hpp"

#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <unistd.h>

namespace fs = std::filesystem;

namespace {

std::string make_temp_dir(const char* prefix) {
    fs::path base = fs::exists("/data/scratch") ? "/data/scratch" : "/tmp";
    std::string tmpl = (base / (std::string(prefix) + "-XXXXXX")).string();
    char* res = ::mkdtemp(tmpl.data());
    assert(res != nullptr);
    return std::string(res);
}

void test_config(const std::string& tmp) {
    std::string cfg_home = tmp + "/cfg";
    ::setenv("XDG_CONFIG_HOME", cfg_home.c_str(), 1);
    ::unsetenv("MIMO_API_KEY");
    ::unsetenv("MIMO_BASE_URL");

    mimo::ConfigStore store(tmp + "/proj");
    const auto& def = store.load();
    assert(def.base_url == "https://api.xiaomimimo.com/v1");
    assert(def.hotkey.size() == 2 && def.hotkey[0] == "Ctrl" && def.hotkey[1] == "Super");

    store.save({{"apiKey", "sk-test-123456"}, {"mode", "toggle"}, {"theme", "light"}});
    mimo::ConfigStore reloaded(tmp + "/proj");
    const auto& r = reloaded.load();
    assert(r.api_key == "sk-test-123456");
    assert(r.mode == "toggle");
    assert(r.theme == "light");

    for (int i = 0; i < 60; ++i) {
        reloaded.push_history({"item " + std::to_string(i), 1200, 300, 1000 + i});
    }
    assert(reloaded.load().history.size() == 50);
    assert(reloaded.load().history[0].text == "item 59");
    std::cout << "PASS: config load/save/env/history limit\n";
}

void test_recorder_wav_and_rms() {
    auto hdr = mimo::build_wav_header(32000);
    assert(hdr.size() == 44);
    assert(hdr[0] == 'R' && hdr[1] == 'I' && hdr[2] == 'F' && hdr[3] == 'F');
    assert(hdr[8] == 'W' && hdr[9] == 'A' && hdr[10] == 'V' && hdr[11] == 'E');

    // Synthesize 16kHz sine wave at ~0.5 amplitude
    std::vector<uint8_t> pcm(3200, 0);
    for (size_t i = 0; i < 1600; ++i) {
        int16_t s = static_cast<int16_t>(16384.0 * std::sin(2.0 * M_PI * 440.0 * i / 16000.0));
        pcm[i * 2] = s & 0xff;
        pcm[i * 2 + 1] = (s >> 8) & 0xff;
    }
    double rms = 0.0, peak = 0.0;
    mimo::compute_rms_and_peak(pcm.data(), pcm.size(), rms, peak);
    assert(rms > 0.30 && rms < 0.40);
    assert(peak > 0.48 && peak < 0.52);

    auto wav = mimo::build_wav_bytes(pcm.data(), pcm.size());
    assert(wav.size() == 44 + pcm.size());
    std::cout << "PASS: wav header, bytes, and integer RMS/peak\n";
}

void test_asr_helpers() {
    std::vector<uint8_t> raw = {'M', 'i', 'M', 'o', 0, 1, 2, 255};
    assert(mimo::base64_encode(raw.data(), raw.size()) == "TWlNbwABAv8=");

    auto body = mimo::build_asr_body({"k", "https://x/v1", "mimo-v2.5-asr", "zh"}, "AAAA", "audio/wav");
    assert(body["model"] == "mimo-v2.5-asr");
    assert(body["stream"] == true);
    assert(body["asr_options"]["language"] == "zh");
    assert(body["messages"][0]["content"][0]["input_audio"]["data"] == "data:audio/wav;base64,AAAA");

    assert(mimo::pick_asr_delta(nlohmann::json::parse(R"({"choices":[{"delta":{"content":"你好"}}]})")) == "你好");
    assert(mimo::pick_asr_delta(nlohmann::json::parse(R"({"choices":[{"delta":{"text":"世界"}}]})")) == "世界");
    assert(mimo::pick_asr_delta(nlohmann::json::parse(R"({"choices":[{"message":{"content":[{"text":"ab"},{"text":"cd"}]}}]})")) == "abcd");
    std::cout << "PASS: base64, ASR request payload, and SSE delta parsing\n";
}

void test_evdev_keymap() {
    assert(std::string(mimo::evdev_code_to_name(29)) == "Ctrl");
    assert(std::string(mimo::evdev_code_to_name(97)) == "Ctrl");
    assert(std::string(mimo::evdev_code_to_name(125)) == "Super");
    assert(std::string(mimo::evdev_code_to_name(126)) == "Super");
    assert(std::string(mimo::evdev_code_to_name(30)) == "A");
    assert(std::string(mimo::evdev_code_to_name(57)) == "Space");
    assert(mimo::evdev_code_to_name(9999) == nullptr);
    std::cout << "PASS: evdev key mapping\n";
}

void test_clipboard_x11(const std::string& tmp) {
    // Requires DISPLAY (e.g. xvfb-run)
    ::unsetenv("WAYLAND_DISPLAY");
    ::setenv("XDG_CONFIG_HOME", (tmp + "/clipcfg").c_str(), 1);
    ::setenv("XDG_CACHE_HOME", (tmp + "/clipcache").c_str(), 1);

    mimo::ClipboardStore store(tmp + "/clipcfg/mimo-asr");
    store.copy_text("失败回退中文");
    assert(!store.items().empty());
    assert(store.items()[0].text == "失败回退中文");

    std::string icon = std::string(MIMO_DEFAULT_PROJECT_DIR) + "/assets/icon.png";
    std::string err;
    assert(store.import_image_file(icon, err));
    assert(store.items().size() >= 2);
    const auto item = store.items()[0];
    assert(item.display_path(store.dir()) == icon);

    GdkPixbuf* thumb = store.load_thumbnail(item);
    assert(thumb != nullptr);
    g_object_unref(thumb);

    assert(store.copy_item(item.id, "path", err));
    assert(store.copy_item(item.id, "image", err));

    mimo::ClipboardStore reloaded(tmp + "/clipcfg/mimo-asr");
    bool found_path = false;
    for (const auto& x : reloaded.items()) {
        if (x.id == item.id && x.source_path == icon) found_path = true;
    }
    assert(found_path);

    std::string img_file = store.dir() + "/" + item.image;
    assert(fs::exists(img_file));

    store.clear();
    store.capture_now();
    assert(store.items().empty());
    assert(!fs::exists(img_file));

    // Verify no 50-item cap and rolling byte budget + 3-day image retention
    std::string roll_dir = tmp + "/rollcfg/mimo-asr";
    {
        mimo::ClipboardStore roll(roll_dir, 400, 3LL * 24 * 3600 * 1000);
        for (int i = 0; i < 65; ++i) {
            roll.copy_text("n" + std::to_string(i));
        }
        assert(roll.items().size() == 65);
        assert(roll.text_bytes() <= 400);

        for (int i = 0; i < 20; ++i) {
            roll.copy_text(std::string(40, static_cast<char>('A' + (i % 26))));
        }
        assert(roll.text_bytes() <= 400);
        assert(roll.items().size() == 10);
    }
    {
        std::string cdir = tmp + "/expcfg/mimo-asr";
        fs::create_directories(cdir + "/clipboard");
        std::string old_id(64, 'a');
        std::string new_id(64, 'b');
        {
            std::ofstream f1(cdir + "/clipboard/" + old_id + ".png", std::ios::binary);
            f1 << "old";
            std::ofstream f2(cdir + "/clipboard/" + new_id + ".png", std::ios::binary);
            f2 << "new";
        }
        int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        int64_t four_days_ago = now_ms - 4LL * 24 * 3600 * 1000;
        nlohmann::json arr = {
            {{"id", new_id}, {"text", ""}, {"image", new_id + ".png"}, {"sourcePath", ""}, {"at", now_ms}},
            {{"id", old_id}, {"text", ""}, {"image", old_id + ".png"}, {"sourcePath", ""}, {"at", four_days_ago}}
        };
        std::ofstream idx(cdir + "/clipboard/index.json");
        idx << arr.dump();
        idx.close();

        mimo::ClipboardStore exp_store(cdir);
        assert(exp_store.items().size() == 1);
        assert(exp_store.items()[0].id == new_id);
        assert(!fs::exists(cdir + "/clipboard/" + old_id + ".png"));
        assert(fs::exists(cdir + "/clipboard/" + new_id + ".png"));
    }

    std::cout << "PASS: clipboard Unicode, image, rolling 20MB quota, 3-day image expiry, and clear\n";
}

} // namespace

int main(int argc, char** argv) {
    gtk_init(&argc, &argv);
    std::string tmp = make_temp_dir("mimo-core-test");
    test_config(tmp);
    test_recorder_wav_and_rms();
    test_asr_helpers();
    test_evdev_keymap();
    test_clipboard_x11(tmp);
    std::error_code ec;
    fs::remove_all(tmp, ec);
    return 0;
}
