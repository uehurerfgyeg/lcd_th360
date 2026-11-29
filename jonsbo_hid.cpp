// JONSBO 公版 (5131:2007) HID 螢幕 Linux 資料送出程式（C++17，無外部相依）
// 協定來源：官方 JONSBO PC Monitor 的 device_hid.js，每 200ms 寫 64 bytes。
// 實測結果：Windows 驅動會把開頭的 01 當 Report ID 丟掉，所以預設 --layout strip。
//
// 編譯：g++ -O2 -std=c++17 -Wall -Wextra -o jonsbo_hid jonsbo_hid.cpp
// 用法：
//   ./jonsbo_hid --info         顯示 hidraw 路徑與 report descriptor
//   ./jonsbo_hid --dry-run      只印出封包，不寫入裝置
//   ./jonsbo_hid                正式執行（預設 strip）
//   ./jonsbo_hid --layout raw   改用原樣送出
//   選項：--fahrenheit  --mode N  --once  --seconds N

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <utility>

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

constexpr const char* kHidId = "HID_ID=0003:00005131:00002007";
constexpr auto kSendInterval = std::chrono::milliseconds(200);
constexpr auto kSensorInterval = std::chrono::seconds(1);

static std::atomic<bool> g_stop{false};
static void on_signal(int) { g_stop = true; }

// ---------- 小工具 ----------
static std::optional<std::string> read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return std::nullopt;
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

static double read_num(const fs::path& p, double scale = 1.0, double def = 0.0) {
    auto s = read_file(p);
    if (!s) return def;
    char* end = nullptr;
    double v = std::strtod(s->c_str(), &end);
    return end == s->c_str() ? def : v / scale;
}

static std::string upper(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

// ---------- 裝置尋找 ----------
static std::optional<std::string> find_hidraw() {
    std::error_code ec;
    std::string best;
    for (const auto& e : fs::directory_iterator("/sys/class/hidraw", ec)) {
        const std::string name = e.path().filename().string();
        if (name.rfind("hidraw", 0) != 0) continue;
        auto uevent = read_file(e.path() / "device" / "uevent");
        if (!uevent) continue;
        if (upper(*uevent).find(kHidId) != std::string::npos) {
            if (best.empty() || name < best) best = name;
        }
    }
    if (best.empty()) return std::nullopt;
    return "/dev/" + best;
}

static int show_info() {
    auto path = find_hidraw();
    if (!path) {
        std::puts("找不到 5131:2007 的 hidraw 節點");
        return 1;
    }
    std::printf("hidraw: %s\n", path->c_str());
    const std::string node = fs::path(*path).filename().string();
    auto desc = read_file("/sys/class/hidraw/" + node + "/device/report_descriptor");
    if (!desc) {
        std::puts("讀不到 report descriptor");
        return 0;
    }
    std::printf("report descriptor (%zu bytes):\n", desc->size());
    for (unsigned char c : *desc) std::printf("%02x ", c);
    std::putchar('\n');
    return 0;
}

// ---------- 感測器 ----------
struct Data {
    double cpu_t = 0, cpu_u = 0, cpu_p = 0, cpu_clk = 0;
    double gpu_t = 0, gpu_u = 0, gpu_p = 0, gpu_clk = 0;
    double mem_u = 0, fan = 0, pump = 0;
};

static std::string hwmon_by_name(std::initializer_list<const char*> names) {
    std::error_code ec;
    for (const auto& e : fs::directory_iterator("/sys/class/hwmon", ec)) {
        auto n = read_file(e.path() / "name");
        if (!n) continue;
        while (!n->empty() && std::isspace(static_cast<unsigned char>(n->back()))) n->pop_back();
        for (const char* want : names)
            if (*n == want) return e.path().string();
    }
    return {};
}

class Sensors {
public:
    Sensors()
        : cpu_hw_(hwmon_by_name({"k10temp", "coretemp"})),
          amd_gpu_(hwmon_by_name({"amdgpu"})) {
        prev_ = read_stat();
    }

    const Data& refresh() {
        if (!cpu_hw_.empty()) d_.cpu_t = read_num(cpu_hw_ + "/temp1_input", 1000.0);
        d_.cpu_u = cpu_util();
        d_.cpu_clk = cpu_clock();
        d_.mem_u = mem_util();
        if (!gpu_nvidia() && !gpu_amd()) { /* 沒有 GPU 資料就維持舊值 */ }
        return d_;
    }

private:
    using Stat = std::pair<unsigned long long, unsigned long long>;  // idle, total

    static Stat read_stat() {
        std::ifstream f("/proc/stat");
        std::string line;
        std::getline(f, line);
        std::istringstream ss(line);
        std::string tag;
        ss >> tag;
        unsigned long long v[10] = {0};
        unsigned long long total = 0;
        for (int i = 0; i < 10 && (ss >> v[i]); ++i) total += v[i];
        return {v[3] + v[4], total};
    }

    double cpu_util() {
        Stat now = read_stat();
        auto di = static_cast<double>(now.first - prev_.first);
        auto dt = static_cast<double>(now.second - prev_.second);
        prev_ = now;
        return dt <= 0 ? 0.0 : 100.0 * (1.0 - di / dt);
    }

    static double cpu_clock() {
        double sum = 0;
        int n = 0;
        for (int i = 0;; ++i) {
            std::string p = "/sys/devices/system/cpu/cpu" + std::to_string(i) +
                            "/cpufreq/scaling_cur_freq";
            if (!fs::exists(p)) break;
            sum += read_num(p, 1000.0);
            ++n;
        }
        return n ? sum / n : 0.0;
    }

    static double mem_util() {
        std::ifstream f("/proc/meminfo");
        std::string key;
        unsigned long long val = 0, total = 0, avail = 0;
        std::string unit, line;
        while (std::getline(f, line)) {
            std::istringstream ss(line);
            ss >> key >> val >> unit;
            if (key == "MemTotal:") total = val;
            if (key == "MemAvailable:") avail = val;
        }
        return total ? 100.0 * static_cast<double>(total - avail) / static_cast<double>(total) : 0.0;
    }

    bool gpu_nvidia() {
        FILE* p = popen(
            "nvidia-smi --query-gpu=temperature.gpu,utilization.gpu,power.draw,clocks.sm "
            "--format=csv,noheader,nounits 2>/dev/null",
            "r");
        if (!p) return false;
        char buf[256] = {0};
        bool ok = std::fgets(buf, sizeof buf, p) != nullptr;
        pclose(p);
        if (!ok) return false;
        double t, u, w, c;
        if (std::sscanf(buf, "%lf, %lf, %lf, %lf", &t, &u, &w, &c) != 4) return false;
        d_.gpu_t = t; d_.gpu_u = u; d_.gpu_p = w; d_.gpu_clk = c;
        return true;
    }

    bool gpu_amd() {
        if (amd_gpu_.empty()) return false;
        d_.gpu_t = read_num(amd_gpu_ + "/temp1_input", 1000.0);
        d_.gpu_u = read_num(amd_gpu_ + "/device/gpu_busy_percent");
        d_.gpu_p = read_num(amd_gpu_ + "/power1_average", 1e6);
        d_.gpu_clk = read_num(amd_gpu_ + "/freq1_input", 1e6);
        return true;
    }

    std::string cpu_hw_, amd_gpu_;
    Stat prev_{};
    Data d_;
};

// ---------- 封包 ----------
using Packet = std::array<uint8_t, 64>;

static uint8_t clamp8(double x) {
    if (x < 0) return 0;
    if (x > 255) return 255;
    return static_cast<uint8_t>(x);
}

// 整數部分、小數*100 部分（官方的編碼方式）
static std::pair<int, int> split_dec(double v, double vmax = 9999.0) {
    v = std::max(0.0, std::min(v, vmax));
    int i = static_cast<int>(v);
    return {i, static_cast<int>((v - i) * 100.0)};
}

static Packet build_packet(const Data& d, bool fahrenheit, int mode) {
    Packet b{};
    b[0] = 1; b[1] = 0; b[2] = 1; b[3] = 2;  // Report ID=1 + 固定標頭

    auto c2f = [](double c) { return c * 9.0 / 5.0 + 32.0; };
    const double ct = fahrenheit ? c2f(d.cpu_t) : d.cpu_t;
    const double gt = fahrenheit ? c2f(d.gpu_t) : d.gpu_t;
    const uint8_t unit = fahrenheit ? 1 : 0;

    auto [ct_i, ct_f] = split_dec(ct, 999);
    b[4] = clamp8(ct_i); b[5] = clamp8(ct_f); b[6] = unit;
    b[7] = clamp8(d.cpu_u);

    auto [cp_i, cp_f] = split_dec(d.cpu_p);
    b[8] = clamp8(cp_i % 100); b[9] = clamp8(cp_f);
    b[35] = clamp8(cp_i / 100);

    const int clk = static_cast<int>(std::min(d.cpu_clk, 9999.0));
    b[10] = clamp8(clk / 100); b[11] = clamp8(clk % 100);
    b[12] = 0; b[13] = 0;  // VID（電壓）Linux 沒有通用來源

    auto [gt_i, gt_f] = split_dec(gt, 999);
    b[14] = clamp8(gt_i); b[15] = clamp8(gt_f); b[16] = unit;
    b[17] = clamp8(d.gpu_u);

    auto [gp_i, gp_f] = split_dec(d.gpu_p);
    b[18] = clamp8(gp_i % 100); b[19] = clamp8(gp_f);
    b[36] = clamp8(gp_i / 100);

    const int gclk = static_cast<int>(std::min(d.gpu_clk, 9999.0));
    b[20] = clamp8(gclk / 100); b[21] = clamp8(gclk % 100);

    const int fan = static_cast<int>(std::min(d.fan, 9999.0));
    b[22] = clamp8(fan / 100); b[23] = clamp8(fan % 100);
    const int pump = static_cast<int>(std::min(d.pump, 9999.0));
    b[24] = clamp8(pump / 100); b[25] = clamp8(pump % 100);

    std::time_t t = std::time(nullptr);
    std::tm tm{};
    localtime_r(&t, &tm);
    const int year = tm.tm_year + 1900;
    b[26] = clamp8(year / 1000);   // 官方 yearStar：年份第一位
    b[27] = clamp8(year % 100);    // 官方 yearEnd：年份後兩位
    b[28] = clamp8(tm.tm_mon + 1);
    b[29] = clamp8(tm.tm_mday);
    b[30] = clamp8(tm.tm_hour);
    b[31] = clamp8(tm.tm_min);
    b[32] = clamp8(tm.tm_sec);
    b[33] = clamp8(tm.tm_wday);    // 週日=0，與 JS getDay() 相同

    b[34] = clamp8(d.mem_u);
    b[41] = clamp8(mode);
    b[42] = clamp8(mode);
    return b;
}

// ---------- 主程式 ----------
struct Options {
    bool info = false, dry = false, fahrenheit = false, once = false, strip = true;
    int mode = 0;
    double seconds = 0;
};

static void usage(const char* argv0) {
    std::fprintf(stderr,
                 "用法: %s [--info] [--dry-run] [--once] [--fahrenheit] [--mode N]\n"
                 "          [--layout raw|strip] [--seconds N]\n",
                 argv0);
}

static bool parse_args(int argc, char** argv, Options& o) {
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto need = [&](const char* what) -> const char* {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "%s 需要參數\n", what);
                return nullptr;
            }
            return argv[++i];
        };
        if (a == "--info") o.info = true;
        else if (a == "--dry-run") o.dry = true;
        else if (a == "--fahrenheit") o.fahrenheit = true;
        else if (a == "--once") o.once = true;
        else if (a == "--mode") { auto v = need("--mode"); if (!v) return false; o.mode = std::atoi(v); }
        else if (a == "--seconds") { auto v = need("--seconds"); if (!v) return false; o.seconds = std::atof(v); }
        else if (a == "--layout") {
            auto v = need("--layout");
            if (!v) return false;
            std::string s = v;
            if (s == "raw") o.strip = false;
            else if (s == "strip") o.strip = true;
            else { std::fprintf(stderr, "--layout 只能是 raw 或 strip\n"); return false; }
        } else if (a == "-h" || a == "--help") { usage(argv[0]); return false; }
        else { std::fprintf(stderr, "未知選項: %s\n", a.c_str()); usage(argv[0]); return false; }
    }
    return true;
}

int main(int argc, char** argv) {
    Options opt;
    if (!parse_args(argc, argv, opt)) return 2;
    if (opt.info) return show_info();

    struct sigaction sa{};
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);

    Sensors sensors;
    int fd = -1;
    if (!opt.dry) {
        auto path = find_hidraw();
        if (!path) {
            std::fprintf(stderr, "找不到 5131:2007 裝置\n");
            return 1;
        }
        fd = open(path->c_str(), O_WRONLY | O_CLOEXEC);
        if (fd < 0) {
            std::fprintf(stderr, "無法開啟 %s: %s（請確認 udev 規則與群組權限）\n",
                         path->c_str(), std::strerror(errno));
            return 1;
        }
        std::fprintf(stderr, "使用 %s（layout=%s）\n", path->c_str(), opt.strip ? "strip" : "raw");
    }

    const auto start = Clock::now();
    auto next_send = start;
    auto last_sensor = start - kSensorInterval;  // 第一圈就取樣
    Data data;
    int rc = 0;

    while (!g_stop) {
        const auto now = Clock::now();
        if (now - last_sensor >= kSensorInterval) {
            data = sensors.refresh();
            last_sensor = now;
        }

        const Packet pkt = build_packet(data, opt.fahrenheit, opt.mode);

        if (opt.dry) {
            std::printf("CPU %.1fC %.0f%% | GPU %.0fC\n", data.cpu_t, data.cpu_u, data.gpu_t);
            for (uint8_t c : pkt) std::printf("%02x ", c);
            std::putchar('\n');
        } else {
            ssize_t n;
            if (opt.strip) {
                // 開頭 00 會被核心當成「無 Report ID」吃掉，
                // 實際送出 pkt[1..63] 加一個 0，共 64 bytes
                uint8_t out[65];
                out[0] = 0;
                std::memcpy(out + 1, pkt.data() + 1, 63);
                out[64] = 0;
                n = write(fd, out, sizeof out);
            } else {
                n = write(fd, pkt.data(), pkt.size());
            }
            if (n < 0 && errno != EINTR) {
                std::fprintf(stderr, "寫入失敗: %s\n", std::strerror(errno));
                rc = 1;
                break;
            }
        }

        if (opt.once) break;
        if (opt.seconds > 0 &&
            std::chrono::duration<double>(Clock::now() - start).count() >= opt.seconds)
            break;

        next_send += kSendInterval;
        std::this_thread::sleep_until(next_send);
    }

    if (fd >= 0) close(fd);
    return rc;
}
