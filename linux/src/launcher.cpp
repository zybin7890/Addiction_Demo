#include "addiction/launcher.hpp"

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace addiction {
namespace {

std::optional<std::string> getenv_nonempty(const char* name) {
    const char* val = std::getenv(name);
    if (val == nullptr || *val == '\0') {
        return std::nullopt;
    }
    return std::string(val);
}

std::string to_lower(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (unsigned char ch : sv) {
        out.push_back(static_cast<char>(std::tolower(ch)));
    }
    return out;
}

std::string trim(std::string_view sv) {
    std::size_t first = 0;
    while (first < sv.size() && std::isspace(static_cast<unsigned char>(sv[first]))) {
        ++first;
    }
    std::size_t last = sv.size();
    while (last > first && std::isspace(static_cast<unsigned char>(sv[last - 1]))) {
        --last;
    }
    return std::string(sv.substr(first, last - first));
}

std::vector<std::string> split_colon_paths(std::string_view sv) {
    std::vector<std::string> out;
    std::size_t start = 0;
    while (start <= sv.size()) {
        const std::size_t pos = sv.find(':', start);
        const std::string_view item =
            (pos == std::string_view::npos) ? sv.substr(start) : sv.substr(start, pos - start);
        if (!item.empty()) {
            out.emplace_back(item);
        }
        if (pos == std::string_view::npos) {
            break;
        }
        start = pos + 1;
    }
    return out;
}

bool is_executable_file(const std::filesystem::path& p) {
    std::error_code ec;
    if (!std::filesystem::exists(p, ec) || !std::filesystem::is_regular_file(p, ec)) {
        return false;
    }
    return ::access(p.c_str(), X_OK) == 0;
}

std::string quote_arg_if_needed(std::string_view arg) {
    if (arg.find_first_of(" \t\n\"'\\") == std::string_view::npos) {
        return std::string(arg);
    }
    std::string out = "\"";
    for (char ch : arg) {
        if (ch == '"' || ch == '\\') {
            out.push_back('\\');
        }
        out.push_back(ch);
    }
    out.push_back('"');
    return out;
}

// Lightweight JSON string extractor for `"key": "value"` in Vulkan ICD files.
std::optional<std::string> extract_json_string_field(std::string_view json,
                                                     std::string_view key) {
    const std::string pattern = "\"" + std::string(key) + "\"";
    std::size_t pos = 0;
    while ((pos = json.find(pattern, pos)) != std::string_view::npos) {
        std::size_t cur = pos + pattern.size();
        while (cur < json.size() && std::isspace(static_cast<unsigned char>(json[cur]))) {
            ++cur;
        }
        if (cur >= json.size() || json[cur] != ':') {
            pos += pattern.size();
            continue;
        }
        ++cur;
        while (cur < json.size() && std::isspace(static_cast<unsigned char>(json[cur]))) {
            ++cur;
        }
        if (cur >= json.size() || json[cur] != '"') {
            pos += pattern.size();
            continue;
        }
        ++cur;
        std::string val;
        while (cur < json.size()) {
            char ch = json[cur++];
            if (ch == '\\' && cur < json.size()) {
                char esc = json[cur++];
                switch (esc) {
                    case '"': val.push_back('"'); break;
                    case '\\': val.push_back('\\'); break;
                    case '/': val.push_back('/'); break;
                    case 'n': val.push_back('\n'); break;
                    case 'r': val.push_back('\r'); break;
                    case 't': val.push_back('\t'); break;
                    default: val.push_back(esc); break;
                }
            } else if (ch == '"') {
                return val;
            } else {
                val.push_back(ch);
            }
        }
        return std::nullopt;
    }
    return std::nullopt;
}

class Sha256 {
public:
    Sha256() { reset(); }

    void reset() {
        state_ = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                  0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
        total_bits_ = 0;
        buf_len_ = 0;
    }

    void update(const std::uint8_t* data, std::size_t len) {
        total_bits_ += static_cast<std::uint64_t>(len) * 8ULL;
        std::size_t offset = 0;
        if (buf_len_ > 0) {
            const std::size_t need = 64 - buf_len_;
            const std::size_t take = std::min(need, len);
            std::memcpy(buf_.data() + buf_len_, data, take);
            buf_len_ += take;
            offset += take;
            if (buf_len_ == 64) {
                compress(buf_.data());
                buf_len_ = 0;
            }
        }
        while (offset + 64 <= len) {
            compress(data + offset);
            offset += 64;
        }
        if (offset < len) {
            buf_len_ = len - offset;
            std::memcpy(buf_.data(), data + offset, buf_len_);
        }
    }

    std::string finalize_hex() {
        buf_[buf_len_++] = 0x80;
        if (buf_len_ > 56) {
            while (buf_len_ < 64) {
                buf_[buf_len_++] = 0x00;
            }
            compress(buf_.data());
            buf_len_ = 0;
        }
        while (buf_len_ < 56) {
            buf_[buf_len_++] = 0x00;
        }
        for (int i = 7; i >= 0; --i) {
            buf_[buf_len_++] = static_cast<std::uint8_t>((total_bits_ >> (i * 8)) & 0xffu);
        }
        compress(buf_.data());

        std::ostringstream oss;
        oss << std::hex << std::setfill('0');
        for (std::uint32_t word : state_) {
            oss << std::setw(8) << word;
        }
        return oss.str();
    }

private:
    static constexpr std::array<std::uint32_t, 64> kRoundConstants = {
        0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
        0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
        0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
        0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
        0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
        0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
        0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
        0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};

    static constexpr std::uint32_t rotr(std::uint32_t x, std::uint32_t n) {
        return (x >> n) | (x << (32u - n));
    }

    void compress(const std::uint8_t* block) {
        std::array<std::uint32_t, 64> w{};
        for (std::size_t i = 0; i < 16; ++i) {
            const std::size_t j = i * 4;
            w[i] = (static_cast<std::uint32_t>(block[j]) << 24) |
                   (static_cast<std::uint32_t>(block[j + 1]) << 16) |
                   (static_cast<std::uint32_t>(block[j + 2]) << 8) |
                   static_cast<std::uint32_t>(block[j + 3]);
        }
        for (std::size_t i = 16; i < 64; ++i) {
            const std::uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const std::uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }

        std::uint32_t a = state_[0];
        std::uint32_t b = state_[1];
        std::uint32_t c = state_[2];
        std::uint32_t d = state_[3];
        std::uint32_t e = state_[4];
        std::uint32_t f = state_[5];
        std::uint32_t g = state_[6];
        std::uint32_t h = state_[7];

        for (std::size_t i = 0; i < 64; ++i) {
            const std::uint32_t s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            const std::uint32_t ch = (e & f) ^ ((~e) & g);
            const std::uint32_t temp1 = h + s1 + ch + kRoundConstants[i] + w[i];
            const std::uint32_t s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const std::uint32_t temp2 = s0 + maj;

            h = g;
            g = f;
            f = e;
            e = d + temp1;
            d = c;
            c = b;
            b = a;
            a = temp1 + temp2;
        }

        state_[0] += a;
        state_[1] += b;
        state_[2] += c;
        state_[3] += d;
        state_[4] += e;
        state_[5] += f;
        state_[6] += g;
        state_[7] += h;
    }

    std::array<std::uint32_t, 8> state_{};
    std::uint64_t total_bits_ = 0;
    std::array<std::uint8_t, 64> buf_{};
    std::size_t buf_len_ = 0;
};

void ensure_writable_tree(const std::filesystem::path& root) {
    std::error_code ec;
    if (!std::filesystem::exists(root, ec)) {
        return;
    }
    std::filesystem::permissions(
        root,
        std::filesystem::perms::owner_all | std::filesystem::perms::group_read |
            std::filesystem::perms::group_exec | std::filesystem::perms::others_read |
            std::filesystem::perms::others_exec,
        std::filesystem::perm_options::replace, ec);
    for (const auto& entry : std::filesystem::recursive_directory_iterator(root, ec)) {
        if (entry.is_directory(ec)) {
            std::filesystem::permissions(
                entry.path(),
                std::filesystem::perms::owner_all | std::filesystem::perms::group_read |
                    std::filesystem::perms::group_exec | std::filesystem::perms::others_read |
                    std::filesystem::perms::others_exec,
                std::filesystem::perm_options::replace, ec);
        } else if (entry.is_regular_file(ec)) {
            std::filesystem::permissions(
                entry.path(),
                std::filesystem::perms::owner_read | std::filesystem::perms::owner_write |
                    std::filesystem::perms::group_read | std::filesystem::perms::others_read,
                std::filesystem::perm_options::replace, ec);
        }
    }
}

bool patch_game_user_settings_ini(const std::filesystem::path& ini_path,
                                  bool windowed,
                                  const std::optional<Resolution>& resolution,
                                  std::string* out_error) {
    if (!windowed && !resolution.has_value()) {
        return true;
    }

    std::vector<std::pair<std::string, std::string>> updates;
    if (resolution.has_value()) {
        const std::string w = std::to_string(resolution->width);
        const std::string h = std::to_string(resolution->height);
        updates.emplace_back("ResolutionSizeX", w);
        updates.emplace_back("ResolutionSizeY", h);
        updates.emplace_back("LastUserConfirmedResolutionSizeX", w);
        updates.emplace_back("LastUserConfirmedResolutionSizeY", h);
    }
    if (windowed) {
        updates.emplace_back("FullscreenMode", "2");
        updates.emplace_back("LastConfirmedFullscreenMode", "2");
        updates.emplace_back("PreferredFullscreenMode", "2");
    }

    std::vector<std::string> lines;
    std::string line_ending = "\n";
    if (std::filesystem::exists(ini_path)) {
        std::ifstream in(ini_path, std::ios::binary);
        if (!in) {
            if (out_error) {
                *out_error = "Failed to open " + ini_path.string() + " for reading";
            }
            return false;
        }
        std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (content.find("\r\n") != std::string::npos) {
            line_ending = "\r\n";
        }
        std::size_t pos = 0;
        while (pos < content.size()) {
            std::size_t nl = content.find('\n', pos);
            std::string line = (nl == std::string::npos) ? content.substr(pos)
                                                         : content.substr(pos, nl - pos);
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            lines.push_back(std::move(line));
            if (nl == std::string::npos) {
                break;
            }
            pos = nl + 1;
        }
    }

    const std::string target_section = "[/Script/Engine.GameUserSettings]";
    std::size_t section_start = lines.size();
    std::size_t section_end = lines.size();
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const std::string t = trim(lines[i]);
        if (t == target_section) {
            section_start = i;
            section_end = lines.size();
            for (std::size_t j = i + 1; j < lines.size(); ++j) {
                const std::string tj = trim(lines[j]);
                if (!tj.empty() && tj.front() == '[' && tj.back() == ']') {
                    section_end = j;
                    break;
                }
            }
            break;
        }
    }

    if (section_start == lines.size()) {
        if (!lines.empty() && !lines.back().empty()) {
            lines.emplace_back("");
        }
        lines.push_back(target_section);
        for (const auto& [k, v] : updates) {
            lines.push_back(k + "=" + v);
        }
    } else {
        std::vector<bool> applied(updates.size(), false);
        for (std::size_t i = section_start + 1; i < section_end; ++i) {
            const std::size_t eq = lines[i].find('=');
            if (eq == std::string::npos) {
                continue;
            }
            const std::string key = trim(std::string_view(lines[i]).substr(0, eq));
            for (std::size_t u = 0; u < updates.size(); ++u) {
                if (key == updates[u].first) {
                    lines[i] = updates[u].first + "=" + updates[u].second;
                    applied[u] = true;
                }
            }
        }
        std::vector<std::string> missing_lines;
        for (std::size_t u = 0; u < updates.size(); ++u) {
            if (!applied[u]) {
                missing_lines.push_back(updates[u].first + "=" + updates[u].second);
            }
        }
        if (!missing_lines.empty()) {
            std::size_t insert_at = section_end;
            while (insert_at > section_start + 1 && trim(lines[insert_at - 1]).empty()) {
                --insert_at;
            }
            lines.insert(lines.begin() + static_cast<std::ptrdiff_t>(insert_at),
                         missing_lines.begin(), missing_lines.end());
        }
    }

    std::error_code ec;
    std::filesystem::create_directories(ini_path.parent_path(), ec);
    std::ofstream out(ini_path, std::ios::binary | std::ios::trunc);
    if (!out) {
        if (out_error) {
            *out_error = "Failed to open " + ini_path.string() + " for writing";
        }
        return false;
    }
    for (const auto& line : lines) {
        out << line << line_ending;
    }
    if (!out.good()) {
        if (out_error) {
            *out_error = "Write failure updating " + ini_path.string();
        }
        return false;
    }
    return true;
}

std::optional<std::filesystem::path> find_vkd3d_proton_dir() {
    std::vector<std::filesystem::path> candidates;
    if (auto env_dir = getenv_nonempty("ADDICTION_VKD3D_PROTON_DIR")) {
        candidates.emplace_back(*env_dir);
    }
    if (auto env_dir = getenv_nonempty("VKD3D_PROTON_DIR")) {
        candidates.emplace_back(*env_dir);
    }
    candidates.emplace_back("/usr/share/vkd3d-proton");
    candidates.emplace_back("/usr/lib/vkd3d-proton");
    if (auto home = getenv_nonempty("HOME")) {
        candidates.push_back(std::filesystem::path(*home) / ".local/share/vkd3d-proton");
    }

    std::error_code ec;
    for (const auto& dir : candidates) {
        if (std::filesystem::is_regular_file(dir / "x64/d3d12.dll", ec) ||
            std::filesystem::is_regular_file(dir / "d3d12.dll", ec)) {
            return dir;
        }
    }
    return std::nullopt;
}

std::optional<std::filesystem::path> find_executable_in_path(std::string_view exe_name) {
    auto path_env = getenv_nonempty("PATH");
    if (!path_env) {
        return std::nullopt;
    }
    for (const auto& dir : split_colon_paths(*path_env)) {
        const auto candidate = std::filesystem::path(dir) / exe_name;
        if (is_executable_file(candidate)) {
            return candidate;
        }
    }
    return std::nullopt;
}

struct EnvRestoreGuard {
    struct Entry {
        std::string name;
        std::optional<std::string> old_value;
    };
    std::vector<Entry> saved;

    void set(const char* name, const char* value) {
        if (std::none_of(saved.begin(), saved.end(),
                         [name](const Entry& e) { return e.name == name; })) {
            saved.push_back({name, getenv_nonempty(name)});
        }
        if (value == nullptr) {
            ::unsetenv(name);
        } else {
            ::setenv(name, value, 1);
        }
    }

    ~EnvRestoreGuard() {
        for (auto it = saved.rbegin(); it != saved.rend(); ++it) {
            if (it->old_value.has_value()) {
                ::setenv(it->name.c_str(), it->old_value->c_str(), 1);
            } else {
                ::unsetenv(it->name.c_str());
            }
        }
    }
};

}  // namespace

std::filesystem::path resolve_payload_root() {
    if (auto env = getenv_nonempty("ADDICTION_DEMO_ROOT")) {
        return std::filesystem::path(*env);
    }
    return std::filesystem::path(kDefaultPayloadRoot);
}

std::filesystem::path resolve_share_root() {
    if (auto env = getenv_nonempty("ADDICTION_DEMO_SHARE")) {
        return std::filesystem::path(*env);
    }
    return std::filesystem::path(kDefaultShareRoot);
}

std::filesystem::path resolve_user_data_dir() {
    if (auto xdg = getenv_nonempty("XDG_DATA_HOME")) {
        return std::filesystem::path(*xdg) / kAppName;
    }
    if (auto home = getenv_nonempty("HOME")) {
        return std::filesystem::path(*home) / ".local/share" / kAppName;
    }
    return std::filesystem::temp_directory_path() / kAppName;
}

std::filesystem::path resolve_profile_dir(ProfileMode mode) {
    return resolve_user_data_dir() /
           (mode == ProfileMode::Hdr ? "SavedHDRProfile" : "SavedProfile");
}

std::filesystem::path resolve_profile_template_dir(ProfileMode mode) {
    return resolve_share_root() / "profiles" / (mode == ProfileMode::Hdr ? "hdr" : "sdr");
}

std::string linux_path_to_wine_z(const std::filesystem::path& linux_path) {
    std::filesystem::path p = linux_path;
    if (p.empty()) {
        p = "/";
    }
    if (p.is_relative()) {
        std::error_code ec;
        const auto cwd = std::filesystem::current_path(ec);
        if (!cwd.empty()) {
            p = cwd / p;
        } else {
            p = std::filesystem::path("/") / p;
        }
    }
    p = p.lexically_normal();

    std::string raw = p.generic_string();
    while (raw.size() > 1 && raw.back() == '/') {
        raw.pop_back();
    }
    if (raw.empty() || raw.front() != '/') {
        raw.insert(raw.begin(), '/');
    }
    for (char& ch : raw) {
        if (ch == '/') {
            ch = '\\';
        }
    }
    return "Z:" + raw;
}

std::optional<Resolution> parse_resolution(std::string_view text) {
    const std::size_t sep = text.find_first_of("xX");
    if (sep == std::string_view::npos || sep == 0 || sep + 1 >= text.size()) {
        return std::nullopt;
    }
    const std::string_view ws = text.substr(0, sep);
    const std::string_view hs = text.substr(sep + 1);
    auto parse_pos_int = [](std::string_view sv) -> std::optional<int> {
        if (sv.empty()) {
            return std::nullopt;
        }
        long long val = 0;
        for (unsigned char ch : sv) {
            if (!std::isdigit(ch)) {
                return std::nullopt;
            }
            val = val * 10 + (ch - '0');
            if (val > 16384) {
                return std::nullopt;
            }
        }
        if (val < 320) {
            return std::nullopt;
        }
        return static_cast<int>(val);
    };

    const auto w = parse_pos_int(ws);
    const auto h = parse_pos_int(hs);
    if (!w || !h) {
        return std::nullopt;
    }
    return Resolution{*w, *h};
}

std::optional<std::string> compute_file_sha256(const std::filesystem::path& path,
                                               std::uint64_t* out_size,
                                               std::string* out_error) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        if (out_error) {
            *out_error = "Cannot open file for hashing: " + path.string();
        }
        return std::nullopt;
    }

    Sha256 hasher;
    std::vector<std::uint8_t> buffer(1024ULL * 1024ULL);
    std::uint64_t total = 0;
    while (in) {
        in.read(reinterpret_cast<char*>(buffer.data()), static_cast<std::streamsize>(buffer.size()));
        const std::streamsize got = in.gcount();
        if (got > 0) {
            hasher.update(buffer.data(), static_cast<std::size_t>(got));
            total += static_cast<std::uint64_t>(got);
        }
    }
    if (!in.eof() && in.fail()) {
        if (out_error) {
            *out_error = "I/O error while reading " + path.string();
        }
        return std::nullopt;
    }
    if (out_size) {
        *out_size = total;
    }
    return hasher.finalize_hex();
}

PayloadCheckResult check_payload(const std::filesystem::path& root) {
    PayloadCheckResult result;
    result.root = root;

    const std::array<std::string_view, 3> required = {
        kRelMainExe,
        kRelShippingExe,
        kRelPakFile,
    };

    std::error_code ec;
    bool all_ok = true;
    for (std::string_view rel : required) {
        PayloadEntryStatus entry;
        entry.relative_path = std::string(rel);
        const auto full = root / rel;
        entry.exists = std::filesystem::exists(full, ec);
        entry.regular_file = entry.exists && std::filesystem::is_regular_file(full, ec);
        if (entry.regular_file) {
            entry.size_bytes = std::filesystem::file_size(full, ec);
            if (ec || entry.size_bytes == 0 || ::access(full.c_str(), R_OK) != 0) {
                all_ok = false;
                if (result.error.empty()) {
                    result.error = "Payload file is empty or unreadable: " + full.string();
                }
            }
        } else {
            all_ok = false;
            if (result.error.empty()) {
                result.error = "Missing required payload file: " + full.string();
            }
        }
        result.entries.push_back(std::move(entry));
    }

    result.ok = all_ok;
    return result;
}

PakVerifyResult verify_pak_integrity(const std::filesystem::path& root) {
    PakVerifyResult res;
    res.pak_path = root / kRelPakFile;

    std::error_code ec;
    if (!std::filesystem::exists(res.pak_path, ec) ||
        !std::filesystem::is_regular_file(res.pak_path, ec)) {
        res.ok = false;
        res.message = "Pak file not found: " + res.pak_path.string();
        return res;
    }

    res.size_bytes = std::filesystem::file_size(res.pak_path, ec);
    if (ec || res.size_bytes == 0) {
        res.ok = false;
        res.message = "Pak file is empty or unreadable: " + res.pak_path.string();
        return res;
    }

    std::string hash_err;
    std::uint64_t read_bytes = 0;
    auto digest = compute_file_sha256(res.pak_path, &read_bytes, &hash_err);
    if (!digest) {
        res.ok = false;
        res.message = hash_err;
        return res;
    }
    res.size_bytes = read_bytes;
    res.sha256_hex = *digest;
    res.is_authentic_size = (res.size_bytes == kAuthenticPakSize);
    res.authentic_hash_match = (res.sha256_hex == kAuthenticPakSha256);

    if (res.is_authentic_size) {
        if (res.authentic_hash_match) {
            res.ok = true;
            res.message = "Authentic UE 4.22.1 pak verified (6,977,824,465 bytes, SHA-256 matched)";
        } else {
            res.ok = false;
            res.message = "Authentic pak size matched, but SHA-256 mismatch: got " + res.sha256_hex;
        }
        return res;
    }

    if (auto expected_env = getenv_nonempty("ADDICTION_EXPECT_PAK_SHA256")) {
        if (to_lower(*expected_env) != res.sha256_hex) {
            res.ok = false;
            res.message = "Pak SHA-256 mismatch against ADDICTION_EXPECT_PAK_SHA256: got " +
                          res.sha256_hex;
            return res;
        }
    }

    if (getenv_nonempty("ADDICTION_STRICT_PAK") == std::optional<std::string>("1")) {
        res.ok = false;
        res.message = "Strict mode: non-authentic pak size (" + std::to_string(res.size_bytes) +
                      " bytes)";
        return res;
    }

    res.ok = true;
    res.message = "Custom/stub pak readable (" + std::to_string(res.size_bytes) +
                  " bytes, SHA-256=" + res.sha256_hex + ")";
    return res;
}

std::vector<VulkanIcdInfo> probe_vulkan_icds() {
    std::vector<VulkanIcdInfo> out;
    std::vector<std::filesystem::path> dirs;
    if (auto override_dir = getenv_nonempty("ADDICTION_VULKAN_ICD_DIR")) {
        dirs.emplace_back(*override_dir);
    } else {
        dirs.emplace_back("/usr/share/vulkan/icd.d");
        dirs.emplace_back("/etc/vulkan/icd.d");
    }

    std::set<std::filesystem::path> seen;
    std::error_code ec;
    for (const auto& dir : dirs) {
        if (!std::filesystem::is_directory(dir, ec)) {
            continue;
        }
        std::vector<std::filesystem::path> json_files;
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
            if (entry.is_regular_file(ec) && entry.path().extension() == ".json") {
                json_files.push_back(entry.path());
            }
        }
        std::sort(json_files.begin(), json_files.end());
        for (const auto& p : json_files) {
            if (!seen.insert(p).second) {
                continue;
            }
            VulkanIcdInfo info;
            info.filename = p.filename().string();
            info.path = p;
            std::ifstream in(p);
            if (in) {
                std::string text((std::istreambuf_iterator<char>(in)),
                                 std::istreambuf_iterator<char>());
                if (auto lib = extract_json_string_field(text, "library_path")) {
                    info.library_path = *lib;
                }
            }
            const std::string lower_name = to_lower(info.filename);
            const std::string lower_lib = to_lower(info.library_path);
            info.is_nvidia = (lower_name.find("nvidia") != std::string::npos ||
                              lower_lib.find("nvidia") != std::string::npos);
            out.push_back(std::move(info));
        }
    }
    return out;
}

NvidiaDriverInfo probe_nvidia_driver() {
    NvidiaDriverInfo info;
    const std::filesystem::path version_file =
        getenv_nonempty("ADDICTION_NVIDIA_VERSION_FILE")
            .transform([](const std::string& s) { return std::filesystem::path(s); })
            .value_or(std::filesystem::path("/proc/driver/nvidia/version"));

    std::ifstream in(version_file);
    if (!in) {
        return info;
    }

    std::string line;
    while (std::getline(in, line)) {
        const std::string t = trim(line);
        if (t.empty()) {
            continue;
        }
        info.detected = true;
        info.raw_header = t;
        // Parse e.g. "NVRM version: NVIDIA UNIX x86_64 Kernel Module  570.124.04  ..."
        std::istringstream iss(t);
        std::string tok;
        while (iss >> tok) {
            bool has_dot = false;
            bool all_ver = !tok.empty();
            for (unsigned char ch : tok) {
                if (ch == '.') {
                    has_dot = true;
                } else if (!std::isdigit(ch)) {
                    all_ver = false;
                    break;
                }
            }
            if (all_ver && has_dot) {
                info.version = tok;
                break;
            }
        }
        break;
    }
    return info;
}

std::vector<RunnerCandidate> probe_runners() {
    std::vector<RunnerCandidate> runners;
    std::set<std::filesystem::path> seen_exes;

    auto add_candidate = [&](RunnerCandidate c) {
        std::error_code ec;
        std::filesystem::path key = std::filesystem::weakly_canonical(c.executable, ec);
        if (key.empty()) {
            key = c.executable.lexically_normal();
        }
        if (seen_exes.insert(key).second) {
            runners.push_back(std::move(c));
        }
    };

    // 1. umu-run in PATH
    if (auto umu = find_executable_in_path("umu-run")) {
        RunnerCandidate c;
        c.kind = RunnerKind::UmuRun;
        c.display_name = "umu-run (" + umu->string() + ")";
        c.executable = *umu;
        c.has_vkd3d_proton = true;
        add_candidate(std::move(c));
    }

    // 2. Steam Proton directories
    std::vector<std::filesystem::path> steam_roots;
    if (auto custom_steam = getenv_nonempty("ADDICTION_STEAM_ROOT")) {
        steam_roots.emplace_back(*custom_steam);
    }
    if (auto home = getenv_nonempty("HOME")) {
        steam_roots.push_back(std::filesystem::path(*home) / ".steam/steam");
        steam_roots.push_back(std::filesystem::path(*home) / ".local/share/Steam");
    }

    std::error_code ec;
    auto scan_proton_parent = [&](const std::filesystem::path& parent,
                                  const std::filesystem::path& steam_root,
                                  bool require_proton_prefix) {
        if (!std::filesystem::is_directory(parent, ec)) {
            return;
        }
        std::vector<std::filesystem::path> entries;
        for (const auto& entry : std::filesystem::directory_iterator(parent, ec)) {
            if (!entry.is_directory(ec)) {
                continue;
            }
            const std::string name = entry.path().filename().string();
            if (require_proton_prefix && name.rfind("Proton", 0) != 0) {
                continue;
            }
            entries.push_back(entry.path());
        }
        std::sort(entries.begin(), entries.end());
        for (const auto& dir : entries) {
            const auto proton_bin = dir / "proton";
            if (is_executable_file(proton_bin)) {
                RunnerCandidate c;
                c.kind = RunnerKind::Proton;
                c.display_name = "Proton: " + dir.filename().string();
                c.executable = proton_bin;
                c.proton_dir = dir;
                c.steam_root = steam_root;
                c.has_vkd3d_proton = true;
                add_candidate(std::move(c));
            }
        }
    };

    for (const auto& sroot : steam_roots) {
        scan_proton_parent(sroot / "steamapps/common", sroot, true);
        scan_proton_parent(sroot / "compatibilitytools.d", sroot, false);
    }
    const std::filesystem::path fallback_steam_root =
        !steam_roots.empty() ? steam_roots.front() : std::filesystem::path("/usr/share/steam");
    scan_proton_parent("/usr/share/steam/compatibilitytools.d", fallback_steam_root, false);

    // 3. wine64 + vkd3d-proton
    const auto vkd3d_dir = find_vkd3d_proton_dir();
    if (auto wine = find_executable_in_path("wine64")) {
        RunnerCandidate c;
        c.kind = RunnerKind::Wine64;
        c.executable = *wine;
        if (vkd3d_dir.has_value()) {
            c.vkd3d_proton_dir = *vkd3d_dir;
            c.has_vkd3d_proton = true;
            c.display_name = "wine64 + vkd3d-proton (" + wine->string() + ")";
        } else {
            c.has_vkd3d_proton = false;
            c.display_name = "wine64 (vkd3d-proton not detected: " + wine->string() + ")";
        }
        add_candidate(std::move(c));
    }

    return runners;
}

SystemProbeResult probe_system() {
    SystemProbeResult res;
    res.vulkan_icds = probe_vulkan_icds();
    res.nvidia_driver = probe_nvidia_driver();
    res.runners = probe_runners();
    return res;
}

bool prepare_profile(ProfileMode mode,
                     bool reset_profile,
                     bool windowed,
                     const std::optional<Resolution>& resolution,
                     std::filesystem::path* out_profile_dir,
                     std::string* out_error) {
    const std::filesystem::path profile_dir = resolve_profile_dir(mode);
    const std::filesystem::path template_dir = resolve_profile_template_dir(mode);
    const std::filesystem::path target_config_dir = profile_dir / "Saved/Config/WindowsNoEditor";

    std::error_code ec;
    if (reset_profile && std::filesystem::exists(profile_dir, ec)) {
        std::filesystem::remove_all(profile_dir, ec);
        if (ec) {
            if (out_error) {
                *out_error = "Failed to reset profile directory " + profile_dir.string() + ": " +
                             ec.message();
            }
            return false;
        }
    }

    const bool needs_seed = !std::filesystem::exists(target_config_dir / "Engine.ini", ec);
    if (needs_seed) {
        std::filesystem::create_directories(target_config_dir, ec);
        if (ec) {
            if (out_error) {
                *out_error = "Failed to create profile directory " + target_config_dir.string() +
                             ": " + ec.message();
            }
            return false;
        }

        if (std::filesystem::is_directory(template_dir, ec)) {
            std::filesystem::path src = template_dir;
            std::filesystem::path dst = target_config_dir;
            if (std::filesystem::is_directory(template_dir / "Saved/Config", ec)) {
                src = template_dir / "Saved/Config";
                dst = profile_dir / "Saved/Config";
            } else if (std::filesystem::is_directory(template_dir / "WindowsNoEditor", ec)) {
                src = template_dir / "WindowsNoEditor";
                dst = target_config_dir;
            }
            std::filesystem::create_directories(dst, ec);
            std::filesystem::copy(src, dst,
                                  std::filesystem::copy_options::recursive |
                                      std::filesystem::copy_options::overwrite_existing,
                                  ec);
            if (ec) {
                if (out_error) {
                    *out_error = "Failed to seed profile configs from " + src.string() + " to " +
                                 dst.string() + ": " + ec.message();
                }
                return false;
            }
        }
        ensure_writable_tree(profile_dir);
    }

    if (!patch_game_user_settings_ini(target_config_dir / "GameUserSettings.ini", windowed,
                                      resolution, out_error)) {
        return false;
    }

    if (out_profile_dir) {
        *out_profile_dir = profile_dir;
    }
    return true;
}

LaunchPlan build_launch_plan(const LaunchOptions& opts, bool prepare_files) {
    LaunchPlan plan;
    plan.payload_root = resolve_payload_root();
    plan.share_root = resolve_share_root();
    plan.working_dir = plan.payload_root;

    const auto payload = check_payload(plan.payload_root);
    if (!payload.ok) {
        plan.error = payload.error;
        return plan;
    }

    if (opts.custom_runner.has_value()) {
        std::filesystem::path runner_path = *opts.custom_runner;
        if (!runner_path.has_parent_path()) {
            if (auto found = find_executable_in_path(runner_path.string())) {
                runner_path = *found;
            }
        }
        if (!is_executable_file(runner_path)) {
            plan.error = "Specified runner is not executable: " + opts.custom_runner->string();
            return plan;
        }
        const std::string fname = to_lower(runner_path.filename().string());
        if (fname == "umu-run") {
            plan.runner.kind = RunnerKind::UmuRun;
        } else if (fname == "proton") {
            plan.runner.kind = RunnerKind::Proton;
            plan.runner.proton_dir = runner_path.parent_path();
        } else if (fname.find("wine") != std::string::npos) {
            plan.runner.kind = RunnerKind::Wine64;
        } else {
            plan.runner.kind = RunnerKind::Custom;
        }
        plan.runner.executable = runner_path;
        plan.runner.display_name = "Custom (" + runner_path.string() + ")";
        plan.runner.vkd3d_proton_dir = find_vkd3d_proton_dir().value_or(std::filesystem::path{});
        plan.runner.has_vkd3d_proton = !plan.runner.vkd3d_proton_dir.empty();
    } else {
        auto runners = probe_runners();
        if (runners.empty()) {
            if (opts.dry_run) {
                plan.runner.kind = RunnerKind::UmuRun;
                plan.runner.executable = "umu-run";
                plan.runner.display_name = "umu-run (placeholder for dry-run; none detected)";
            } else {
                plan.error =
                    "No DX12/DXR runner found (install umu-run, Steam Proton, or wine64 + "
                    "vkd3d-proton, or pass --runner <path>)";
                return plan;
            }
        } else {
            plan.runner = std::move(runners.front());
        }
    }

    if (prepare_files) {
        std::string prep_err;
        if (!prepare_profile(opts.mode, opts.reset_profile, opts.windowed, opts.resolution,
                             &plan.profile_dir, &prep_err)) {
            plan.error = prep_err;
            return plan;
        }
    } else {
        plan.profile_dir = resolve_profile_dir(opts.mode);
    }

    plan.wine_user_dir = linux_path_to_wine_z(plan.profile_dir);

    // Core DX12 / DXR / NVAPI environment variables
    plan.env_vars.emplace_back("VKD3D_CONFIG", "dxr11,dxr");
    plan.env_vars.emplace_back("PROTON_ENABLE_NVAPI", "1");
    plan.env_vars.emplace_back("DXVK_NVAPI_ALLOW_OTHER_DRIVERS", "1");

    const std::filesystem::path user_data = resolve_user_data_dir();
    if (plan.runner.kind == RunnerKind::UmuRun) {
        plan.env_vars.emplace_back("WINEPREFIX", (user_data / "wineprefix").string());
        plan.env_vars.emplace_back("GAMEID", "umu-addiction-demo-4.22");
    } else if (plan.runner.kind == RunnerKind::Proton) {
        const auto compat_dir = user_data / "compatdata";
        if (prepare_files) {
            std::error_code ec;
            std::filesystem::create_directories(compat_dir, ec);
        }
        plan.env_vars.emplace_back("STEAM_COMPAT_DATA_PATH", compat_dir.string());
        if (!plan.runner.steam_root.empty()) {
            plan.env_vars.emplace_back("STEAM_COMPAT_CLIENT_INSTALL_PATH",
                                       plan.runner.steam_root.string());
        } else if (auto home = getenv_nonempty("HOME")) {
            plan.env_vars.emplace_back("STEAM_COMPAT_CLIENT_INSTALL_PATH",
                                       (std::filesystem::path(*home) / ".steam/steam").string());
        }
    } else if (plan.runner.kind == RunnerKind::Wine64) {
        plan.env_vars.emplace_back("WINEPREFIX", (user_data / "wineprefix").string());
        if (plan.runner.has_vkd3d_proton) {
            plan.env_vars.emplace_back("WINEDLLOVERRIDES", "d3d12,d3d12core=n");
        }
    }

    const std::filesystem::path exe_path = plan.payload_root / kRelMainExe;
    plan.argv.push_back(plan.runner.executable.string());
    if (plan.runner.kind == RunnerKind::Proton) {
        plan.argv.push_back("run");
    }
    plan.argv.push_back(exe_path.string());
    plan.argv.push_back("-dx12");
    plan.argv.push_back("-UserDir=" + plan.wine_user_dir);
    if (opts.windowed) {
        plan.argv.push_back("-windowed");
    }
    if (opts.resolution.has_value()) {
        plan.argv.push_back("-ResX=" + std::to_string(opts.resolution->width));
        plan.argv.push_back("-ResY=" + std::to_string(opts.resolution->height));
    }

    plan.ok = true;
    return plan;
}

int execute_launch_plan(const LaunchPlan& plan, std::string* out_error) {
    if (!plan.ok || plan.argv.empty()) {
        if (out_error) {
            *out_error = plan.error.empty() ? "Invalid launch plan" : plan.error;
        }
        return -1;
    }

    const pid_t pid = ::fork();
    if (pid < 0) {
        if (out_error) {
            *out_error = std::string("fork() failed: ") + std::strerror(errno);
        }
        return -1;
    }

    if (pid == 0) {
        if (!plan.working_dir.empty()) {
            if (::chdir(plan.working_dir.c_str()) != 0) {
                std::fprintf(stderr, "chdir(%s) failed: %s\n", plan.working_dir.c_str(),
                             std::strerror(errno));
                _exit(127);
            }
        }
        for (const auto& [k, v] : plan.env_vars) {
            ::setenv(k.c_str(), v.c_str(), 1);
        }
        std::vector<char*> c_argv;
        c_argv.reserve(plan.argv.size() + 1);
        for (const auto& arg : plan.argv) {
            c_argv.push_back(const_cast<char*>(arg.c_str()));
        }
        c_argv.push_back(nullptr);
        ::execvp(c_argv[0], c_argv.data());
        std::fprintf(stderr, "execvp(%s) failed: %s\n", c_argv[0], std::strerror(errno));
        _exit(127);
    }

    int status = 0;
    while (::waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) {
            if (out_error) {
                *out_error = std::string("waitpid() failed: ") + std::strerror(errno);
            }
            return -1;
        }
    }

    if (WIFEXITED(status)) {
        return WEXITSTATUS(status);
    }
    if (WIFSIGNALED(status)) {
        return 128 + WTERMSIG(status);
    }
    return -1;
}

std::string format_launch_plan(const LaunchPlan& plan) {
    std::ostringstream oss;
    oss << "WorkingDir: " << plan.working_dir.string() << "\n";
    oss << "Runner:     " << plan.runner.display_name << "\n";
    oss << "ProfileDir: " << plan.profile_dir.string() << "\n";
    oss << "WineUserDir:" << plan.wine_user_dir << "\n";
    oss << "Environment:\n";
    for (const auto& [k, v] : plan.env_vars) {
        oss << "  " << k << "=" << v << "\n";
    }
    oss << "Command:\n  ";
    for (std::size_t i = 0; i < plan.argv.size(); ++i) {
        if (i > 0) {
            oss << ' ';
        }
        oss << quote_arg_if_needed(plan.argv[i]);
    }
    oss << "\n";
    return oss.str();
}

int run_core_self_test(std::string* out_report) {
    std::ostringstream log;
    auto fail = [&](std::string_view msg) {
        log << "[SELF-TEST FAIL] " << msg << "\n";
        if (out_report) {
            *out_report = log.str();
        }
        return 1;
    };

    // 1. Wine Z:\ mapping
    if (linux_path_to_wine_z("/home/user/.local/share/addiction-demo-4.22/SavedProfile") !=
        R"(Z:\home\user\.local\share\addiction-demo-4.22\SavedProfile)") {
        return fail("Wine Z:\\ path mapping mismatch");
    }
    if (linux_path_to_wine_z("/tmp/foo/") != R"(Z:\tmp\foo)") {
        return fail("Wine Z:\\ trailing slash normalization mismatch");
    }

    // 2. Resolution parsing
    auto r4k = parse_resolution("3840x2160");
    if (!r4k || r4k->width != 3840 || r4k->height != 2160) {
        return fail("parse_resolution failed on 3840x2160");
    }
    if (parse_resolution("invalid").has_value()) {
        return fail("parse_resolution accepted invalid string");
    }

    // 3. Isolated temp mock tree for profile, payload, runners, and dry-run plan
    const std::filesystem::path tmp_root =
        std::filesystem::temp_directory_path() /
        ("addiction-self-test-" + std::to_string(::getpid()));
    std::error_code ec;
    std::filesystem::remove_all(tmp_root, ec);

    struct TempCleanup {
        std::filesystem::path p;
        ~TempCleanup() {
            std::error_code e;
            std::filesystem::remove_all(p, e);
        }
    } cleanup{tmp_root};

    const auto payload_dir = tmp_root / "payload";
    const auto share_dir = tmp_root / "share";
    const auto home_dir = tmp_root / "home";
    const auto bin_dir = tmp_root / "bin";

    std::filesystem::create_directories(payload_dir / "Addiction_Demo/Binaries/Win64", ec);
    std::filesystem::create_directories(payload_dir / "Addiction_Demo/Content/Paks", ec);
    std::filesystem::create_directories(share_dir / "profiles/sdr/Saved/Config/WindowsNoEditor", ec);
    std::filesystem::create_directories(share_dir / "profiles/hdr/Saved/Config/WindowsNoEditor", ec);
    std::filesystem::create_directories(home_dir, ec);
    std::filesystem::create_directories(bin_dir, ec);

    {
        std::ofstream(payload_dir / kRelMainExe) << "MZ_STUB";
        std::ofstream(payload_dir / kRelShippingExe) << "MZ_SHIP_STUB";
        std::ofstream(payload_dir / kRelPakFile) << "PAK_STUB_DATA";
        std::ofstream(share_dir / "profiles/sdr/Saved/Config/WindowsNoEditor/Engine.ini")
            << "[Core.System]\n";
        std::ofstream(share_dir / "profiles/sdr/Saved/Config/WindowsNoEditor/GameUserSettings.ini")
            << "[/Script/Engine.GameUserSettings]\nResolutionSizeX=1707\nResolutionSizeY=1067\nFullscreenMode=1\n";
        std::ofstream(share_dir / "profiles/hdr/Saved/Config/WindowsNoEditor/Engine.ini")
            << "[Core.System]\n";
        std::ofstream(share_dir / "profiles/hdr/Saved/Config/WindowsNoEditor/GameUserSettings.ini")
            << "[/Script/Engine.GameUserSettings]\nResolutionSizeX=3840\nResolutionSizeY=2160\nFullscreenMode=2\n";
        const auto mock_umu = bin_dir / "umu-run";
        std::ofstream(mock_umu) << "#!/bin/sh\nexit 0\n";
        ::chmod(mock_umu.c_str(), 0755);
    }

    EnvRestoreGuard env;
    env.set("ADDICTION_DEMO_ROOT", payload_dir.c_str());
    env.set("ADDICTION_DEMO_SHARE", share_dir.c_str());
    env.set("HOME", home_dir.c_str());
    env.set("XDG_DATA_HOME", nullptr);
    env.set("PATH", bin_dir.c_str());

    const auto payload_res = check_payload();
    if (!payload_res.ok) {
        return fail("Mock payload check failed: " + payload_res.error);
    }
    const auto pak_res = verify_pak_integrity();
    if (!pak_res.ok) {
        return fail("Mock pak verify failed: " + pak_res.message);
    }

    LaunchOptions opts;
    opts.mode = ProfileMode::Hdr;
    opts.windowed = true;
    opts.resolution = Resolution{1920, 1080};
    opts.reset_profile = true;
    opts.dry_run = true;

    const auto plan = build_launch_plan(opts, true);
    if (!plan.ok) {
        return fail("build_launch_plan failed: " + plan.error);
    }
    if (!std::filesystem::exists(plan.profile_dir / "Saved/Config/WindowsNoEditor/Engine.ini")) {
        return fail("Profile seeding did not copy Engine.ini");
    }
    auto has_env = [&](std::string_view k, std::string_view v) {
        return std::any_of(plan.env_vars.begin(), plan.env_vars.end(), [&](const auto& kv) {
            return kv.first == k && kv.second == v;
        });
    };
    if (!has_env("VKD3D_CONFIG", "dxr11,dxr") || !has_env("PROTON_ENABLE_NVAPI", "1") ||
        !has_env("DXVK_NVAPI_ALLOW_OTHER_DRIVERS", "1")) {
        return fail("Missing required DXR/NVAPI env vars in launch plan");
    }

    log << "[SELF-TEST PASS] wine_z, resolution, payload, pak, profile seeding, runner probe, DXR env OK\n";
    if (out_report) {
        *out_report = log.str();
    }
    return 0;
}

}  // namespace addiction
