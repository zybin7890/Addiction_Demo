#include "addiction/launcher.hpp"

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/file.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <cstdio>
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

bool directory_has_any_entries(const std::filesystem::path& dir) {
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec)) {
        return false;
    }
    auto it = std::filesystem::directory_iterator(dir, ec);
    return !ec && it != std::filesystem::directory_iterator{};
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

std::string json_escape(std::string_view sv) {
    std::string out;
    out.reserve(sv.size() + 8);
    for (unsigned char ch : sv) {
        switch (ch) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (ch < 0x20) {
                    char buf[7];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(ch));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(ch));
                }
                break;
        }
    }
    return out;
}

std::string_view payload_source_to_string(PayloadSource src) {
    switch (src) {
        case PayloadSource::EnvOverride: return "env_override";
        case PayloadSource::UserPayload: return "user";
        case PayloadSource::SystemPayload: return "system";
    }
    return "system";
}

std::string_view exe_variant_to_string(ExeVariant v) {
    switch (v) {
        case ExeVariant::MissingOrError: return "missing_or_error";
        case ExeVariant::AuthenticRtxFix: return "authentic_rtx_fix";
        case ExeVariant::Unpatched2020: return "unpatched_2020";
        case ExeVariant::CustomOrStub: return "custom_or_stub";
    }
    return "missing_or_error";
}

std::string_view runner_kind_to_string(RunnerKind k) {
    switch (k) {
        case RunnerKind::UmuRun: return "umu-run";
        case RunnerKind::Proton: return "proton";
        case RunnerKind::Wine64: return "wine64";
        case RunnerKind::Custom: return "custom";
    }
    return "custom";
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
    for (const auto& entry : std::filesystem::recursive_directory_iterator(
             root, std::filesystem::directory_options::skip_permission_denied, ec)) {
        if (entry.is_symlink(ec)) {
            continue;
        }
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

struct PayloadLayoutMatch {
    bool recognized = false;
    bool bare_files = false;
    std::filesystem::path effective_src;
    std::string target_subdir;
};

bool matches_top_payload_root(const std::filesystem::path& dir) {
    std::error_code ec;
    return std::filesystem::is_regular_file(dir / kRelMainExe, ec) ||
           std::filesystem::is_regular_file(dir / kRelShippingExe, ec) ||
           std::filesystem::is_regular_file(dir / kRelPakFile, ec);
}

bool matches_inner_addiction_subdir(const std::filesystem::path& dir) {
    std::error_code ec;
    return std::filesystem::is_regular_file(dir / "Binaries/Win64/Addiction_Demo-Win64-Shipping.exe", ec) ||
           std::filesystem::is_regular_file(dir / "Content/Paks/Addiction_Demo-WindowsNoEditor.pak", ec);
}

bool matches_bare_payload_files(const std::filesystem::path& dir) {
    std::error_code ec;
    return std::filesystem::is_regular_file(dir / "Addiction_Demo-Win64-Shipping.exe", ec) ||
           std::filesystem::is_regular_file(dir / "Addiction_Demo-WindowsNoEditor.pak", ec);
}

PayloadLayoutMatch detect_payload_layout(const std::filesystem::path& src_root) {
    if (matches_top_payload_root(src_root)) {
        return {true, false, src_root, ""};
    }
    if (matches_inner_addiction_subdir(src_root)) {
        return {true, false, src_root, "Addiction_Demo"};
    }
    if (matches_bare_payload_files(src_root)) {
        return {true, true, src_root, ""};
    }

    std::error_code ec;
    std::vector<std::filesystem::path> child_dirs;
    for (const auto& entry : std::filesystem::directory_iterator(src_root, ec)) {
        if (!entry.is_symlink(ec) && entry.is_directory(ec)) {
            child_dirs.push_back(entry.path());
        }
    }
    std::sort(child_dirs.begin(), child_dirs.end());
    for (const auto& child : child_dirs) {
        if (matches_top_payload_root(child)) {
            return {true, false, child, ""};
        }
        if (matches_inner_addiction_subdir(child)) {
            return {true, false, child, "Addiction_Demo"};
        }
        if (matches_bare_payload_files(child)) {
            return {true, true, child, ""};
        }
    }
    return {};
}

bool transfer_single_file(const std::filesystem::path& src_file,
                          const std::filesystem::path& dst_file,
                          bool move_files,
                          std::string* out_error) {
    std::error_code ec;
    std::filesystem::create_directories(dst_file.parent_path(), ec);
    if (ec) {
        if (out_error) {
            *out_error = "Failed to create directory " + dst_file.parent_path().string() + ": " +
                         ec.message();
        }
        return false;
    }

    // Existing files in the staging tree may share an inode with the live installation.
    if (std::filesystem::is_regular_file(dst_file, ec) && !std::filesystem::remove(dst_file, ec)) {
        if (out_error) *out_error = "Cannot replace " + dst_file.string() + ": " + ec.message();
        return false;
    }

    if (move_files) {
        std::filesystem::rename(src_file, dst_file, ec);
        if (!ec) {
            return true;
        }
        ec.clear();
    }

    std::filesystem::copy_file(src_file, dst_file,
                               std::filesystem::copy_options::none, ec);
    if (ec) {
        if (out_error) {
            *out_error = "Failed to copy " + src_file.string() + " to " + dst_file.string() + ": " +
                         ec.message();
        }
        return false;
    }
    return true;
}

bool merge_tree_into_payload(const std::filesystem::path& src_root,
                             const std::filesystem::path& dest_root,
                             bool move_files,
                             std::size_t* out_files_imported,
                             std::string* out_error) {
    const auto layout = detect_payload_layout(src_root);
    if (!layout.recognized) {
        if (out_error) {
            *out_error =
                "Unrecognized Addiction Demo payload structure in " + src_root.string() +
                " (expected Addiction_Demo.exe, Addiction_Demo-Win64-Shipping.exe, or "
                "Addiction_Demo-WindowsNoEditor.pak)";
        }
        return false;
    }

    std::error_code ec;
    const std::filesystem::path target_base =
        layout.target_subdir.empty() ? dest_root : (dest_root / layout.target_subdir);

    const auto canon_src = std::filesystem::weakly_canonical(layout.effective_src, ec);
    const auto canon_dst = std::filesystem::weakly_canonical(target_base, ec);
    if (!canon_src.empty() && canon_src == canon_dst) {
        return true;
    }

    std::size_t count = 0;
    if (layout.bare_files) {
        const std::array<std::pair<std::string_view, std::string_view>, 3> known_map = {{
            {"Addiction_Demo.exe", kRelMainExe},
            {"Addiction_Demo-Win64-Shipping.exe", kRelShippingExe},
            {"Addiction_Demo-WindowsNoEditor.pak", kRelPakFile},
        }};
        for (const auto& [bare_name, rel_dst] : known_map) {
            const auto candidate = layout.effective_src / bare_name;
            if (!std::filesystem::is_symlink(candidate, ec) &&
                std::filesystem::is_regular_file(candidate, ec)) {
                if (!transfer_single_file(candidate, dest_root / rel_dst, move_files, out_error)) {
                    return false;
                }
                ++count;
            }
        }
    } else {
        std::vector<std::filesystem::path> files;
        for (const auto& entry : std::filesystem::recursive_directory_iterator(
                 layout.effective_src, std::filesystem::directory_options::none, ec)) {
            if (ec) {
                if (out_error) {
                    *out_error = "Error traversing " + layout.effective_src.string() + ": " +
                                 ec.message();
                }
                return false;
            }
            if (entry.is_symlink(ec)) {
                // Ignore symlinks inside archives/folders to prevent symlink traversal attacks.
                continue;
            }
            if (entry.is_regular_file(ec)) {
                files.push_back(entry.path());
            }
        }
        std::sort(files.begin(), files.end());
        for (const auto& file : files) {
            const auto rel = std::filesystem::relative(file, layout.effective_src, ec);
            if (ec || rel.empty()) {
                continue;
            }
            bool unsafe_rel = false;
            for (const auto& part : rel) {
                if (part == "..") {
                    unsafe_rel = true;
                    break;
                }
            }
            if (unsafe_rel) {
                continue;
            }
            if (!transfer_single_file(file, target_base / rel, move_files, out_error)) {
                return false;
            }
            ++count;
        }
    }

    if (out_files_imported) {
        *out_files_imported += count;
    }
    return true;
}

bool run_7z_extract_safe(const std::filesystem::path& seven_zip_bin,
                         const std::filesystem::path& archive_path,
                         const std::filesystem::path& out_dir,
                         std::string* out_error) {
    std::error_code ec;
    std::filesystem::create_directories(out_dir, ec);
    if (ec) {
        if (out_error) {
            *out_error = "Failed to create extraction staging directory " + out_dir.string() +
                         ": " + ec.message();
        }
        return false;
    }

    int pipefd[2] = {-1, -1};
    if (::pipe(pipefd) != 0) {
        if (out_error) {
            *out_error = std::string("pipe() failed: ") + std::strerror(errno);
        }
        return false;
    }

    const std::string prog = seven_zip_bin.string();
    const std::string cmd_x = "x";
    const std::string opt_yes = "-y";
    const std::string opt_bd = "-bd";
    const std::string opt_out = "-o" + out_dir.string();
    const std::string opt_sep = "--";
    const std::string arc = archive_path.string();

    std::array<char*, 8> argv_ptrs = {
        const_cast<char*>(prog.c_str()),
        const_cast<char*>(cmd_x.c_str()),
        const_cast<char*>(opt_yes.c_str()),
        const_cast<char*>(opt_bd.c_str()),
        const_cast<char*>(opt_out.c_str()),
        const_cast<char*>(opt_sep.c_str()),
        const_cast<char*>(arc.c_str()),
        nullptr,
    };

    const pid_t pid = ::fork();
    if (pid < 0) {
        ::close(pipefd[0]);
        ::close(pipefd[1]);
        if (out_error) {
            *out_error = std::string("fork() failed: ") + std::strerror(errno);
        }
        return false;
    }

    if (pid == 0) {
        ::close(pipefd[0]);
        const int devnull = ::open("/dev/null", O_RDONLY);
        if (devnull >= 0) {
            ::dup2(devnull, STDIN_FILENO);
            if (devnull > STDERR_FILENO) {
                ::close(devnull);
            }
        }
        ::dup2(pipefd[1], STDOUT_FILENO);
        ::dup2(pipefd[1], STDERR_FILENO);
        if (pipefd[1] > STDERR_FILENO) {
            ::close(pipefd[1]);
        }

        ::execve(prog.c_str(), argv_ptrs.data(), ::environ);
        _exit(127);
    }

    ::close(pipefd[1]);
    std::string captured;
    std::array<char, 4096> buf{};
    while (true) {
        const ssize_t n = ::read(pipefd[0], buf.data(), buf.size());
        if (n > 0) {
            if (captured.size() < 16384) {
                const std::size_t room = 16384 - captured.size();
                captured.append(buf.data(), std::min(room, static_cast<std::size_t>(n)));
            }
        } else if (n == 0) {
            break;
        } else if (errno != EINTR) {
            break;
        }
    }
    ::close(pipefd[0]);

    int status = 0;
    while (::waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) {
            if (out_error) {
                *out_error = std::string("waitpid() failed: ") + std::strerror(errno);
            }
            return false;
        }
    }

    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        const int code = WIFEXITED(status) ? WEXITSTATUS(status)
                                           : (WIFSIGNALED(status) ? (128 + WTERMSIG(status)) : -1);
        if (out_error) {
            std::string detail = trim(captured);
            if (detail.size() > 400) {
                detail = detail.substr(detail.size() - 400);
            }
            *out_error = "7z extraction failed for " + archive_path.string() +
                         " (exit code " + std::to_string(code) + ")" +
                         (detail.empty() ? "" : (": " + detail));
        }
        return false;
    }
    return true;
}

// Merge into an isolated sibling and publish only a complete, validated tree.
// Hard-link unchanged files so a runtime update need not copy the multi-GiB PAK.
template <typename Populate>
ImportResult stage_import(const std::filesystem::path& dest, const ImportProgressCallback& progress,
                          Populate populate) {
    namespace fs = std::filesystem;
    ImportResult res;
    res.destination_root = dest;
    try {
        if (fs::is_symlink(dest)) {
            res.message = "Refusing a symlink as the import destination";
            return res;
        }
        fs::create_directories(dest);
        struct ImportLock {
            int fd;
            ~ImportLock() { if (fd >= 0) ::close(fd); }
        } lock{::open(dest.parent_path().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)};
        if (lock.fd < 0 || ::flock(lock.fd, LOCK_EX | LOCK_NB)) {
            res.message = "Cannot lock the import directory: " + std::string(std::strerror(errno));
            return res;
        }
        auto tmp = (dest.parent_path() / ".addiction-import-XXXXXX").string();
        if (!::mkdtemp(tmp.data())) {
            res.message = std::strerror(errno);
            return res;
        }
        struct Cleanup {
            fs::path path;
            ~Cleanup() { std::error_code ec; fs::remove_all(path, ec); }
        } cleanup{tmp};
        const auto staged = cleanup.path / "payload";
        fs::create_directory(staged);
        for (const auto& entry : fs::recursive_directory_iterator(dest)) {
            auto target = staged / entry.path().lexically_relative(dest);
            if (entry.is_symlink() || !(entry.is_regular_file() || entry.is_directory())) {
                res.message = "Unsupported file in existing payload: " + entry.path().string();
                return res;
            }
            if (entry.is_directory()) fs::create_directory(target);
            else fs::create_hard_link(entry.path(), target);
        }
        std::size_t count = 0;
        if (!populate(staged, count, res.message)) return res;
        if (progress) progress(0.9, "Checking imported files...");
        res.payload_check = check_payload(staged);
        res.exe_verify = verify_exe_integrity(staged);
        if (!res.payload_check.ok || !res.exe_verify.ok || !count) {
            res.message = !res.payload_check.ok ? res.payload_check.error :
                          !res.exe_verify.ok ? res.exe_verify.message : "No files imported";
            return res;
        }
        const auto pak = verify_pak_integrity(staged);
        if (!pak.ok) {
            res.message = pak.message;
            return res;
        }
        if (::renameat2(AT_FDCWD, staged.c_str(), AT_FDCWD, dest.c_str(), RENAME_EXCHANGE)) {
            res.message = "Cannot activate imported files: " + std::string(std::strerror(errno));
            return res;
        }
        res.payload_check.root = dest;
        res.exe_verify.exe_path = dest / kRelShippingExe;
        res.files_imported = count;
        res.ok = true;
        res.message = "Imported " + std::to_string(count) + " file(s) into " + dest.string() +
                      ". " + res.exe_verify.message;
        if (progress) progress(1.0, res.message);
    } catch (const fs::filesystem_error& error) {
        res.message = error.what();
    }
    return res;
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

std::filesystem::path resolve_user_payload_dir() {
    return resolve_user_data_dir() / "payload";
}

std::filesystem::path resolve_system_payload_dir() {
    if (auto env = getenv_nonempty("ADDICTION_SYSTEM_PAYLOAD_ROOT")) {
        return std::filesystem::path(*env);
    }
    return std::filesystem::path(kDefaultPayloadRoot);
}

std::filesystem::path resolve_payload_root(PayloadSource* out_source) {
    if (auto env = getenv_nonempty("ADDICTION_DEMO_ROOT")) {
        if (out_source) {
            *out_source = PayloadSource::EnvOverride;
        }
        return std::filesystem::path(*env);
    }

    const std::filesystem::path user_dir = resolve_user_payload_dir();
    const std::filesystem::path sys_dir = resolve_system_payload_dir();

    if (check_payload(user_dir).ok) {
        if (out_source) {
            *out_source = PayloadSource::UserPayload;
        }
        return user_dir;
    }

    if (check_payload(sys_dir).ok) {
        if (out_source) {
            *out_source = PayloadSource::SystemPayload;
        }
        return sys_dir;
    }

    if (directory_has_any_entries(user_dir)) {
        if (out_source) {
            *out_source = PayloadSource::UserPayload;
        }
        return user_dir;
    }

    if (out_source) {
        *out_source = PayloadSource::SystemPayload;
    }
    return sys_dir;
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
                result.error =
                    "No complete Addiction Demo payload at " + root.string() + " (missing " +
                    std::string(rel) +
                    "). Run 'addiction-demo-4.22 --import-dir <dir>' or 'addiction-demo-4.22 "
                    "--import-archives <exe.7z> <pak.7z>' (or import via the GTK3 GUI) to "
                    "populate ~/.local/share/addiction-demo-4.22/payload.";
            }
        }
        result.entries.push_back(std::move(entry));
    }

    result.ok = all_ok;
    return result;
}

ExeVerifyResult classify_shipping_exe_sha256(std::string_view sha256_hex,
                                             std::uint64_t size_bytes,
                                             const std::filesystem::path& exe_path) {
    ExeVerifyResult res;
    res.exe_path = exe_path;
    res.size_bytes = size_bytes;
    res.sha256_hex = to_lower(sha256_hex);

    if (res.sha256_hex == kAuthenticShippingExeSha256) {
        res.ok = true;
        res.variant = ExeVariant::AuthenticRtxFix;
        res.authentic_rtx_fix_match = true;
        res.is_unpatched_2020_exe = false;
        res.message =
            "Authentic UE 4.22.1 RTX-fixed Shipping EXE verified (21 D3D12 UAV DXR barriers "
            "patched, SHA-256 matched)";
        return res;
    }

    if (res.sha256_hex == kUnpatched2020ShippingExeSha256) {
        res.ok = false;
        res.variant = ExeVariant::Unpatched2020;
        res.authentic_rtx_fix_match = false;
        res.is_unpatched_2020_exe = true;
        res.message =
            "WARNING: Unpatched 2020 Shipping EXE detected (SHA-256 " + res.sha256_hex +
            "). Missing 21 UAV DXR resource barriers across 12 DispatchRays passes "
            "(OcclusionMask/HitDistance AO, 2x GlobalIlluminationTexture GI, 6x "
            "RWOcclusionMaskUAV Shadows, 5x PXReflection, 6x PXTranslucency), causing severe "
            "black face NaNs, white stage blowouts, and floor flashing on NVIDIA RTX 40/50 GPUs. "
            "Import Addiction_Demo_UE4.22_RTX_Fix_EXE_Runtime.7z to apply the RTX barrier fix.";
        return res;
    }

    res.variant = ExeVariant::CustomOrStub;
    if (getenv_nonempty("ADDICTION_STRICT_EXE") == std::optional<std::string>("1")) {
        res.ok = false;
        res.message = "Strict mode: non-authentic Shipping EXE (SHA-256=" + res.sha256_hex + ")";
        return res;
    }

    if (auto expected_env = getenv_nonempty("ADDICTION_EXPECT_EXE_SHA256")) {
        if (to_lower(*expected_env) == res.sha256_hex) {
            res.ok = true;
            res.message = "Custom Shipping EXE verified via ADDICTION_EXPECT_EXE_SHA256 (" +
                          std::to_string(res.size_bytes) + " bytes, SHA-256=" + res.sha256_hex +
                          ")";
            return res;
        }
        res.ok = false;
        res.message = "Shipping EXE SHA-256 mismatch against ADDICTION_EXPECT_EXE_SHA256: got " +
                      res.sha256_hex;
        return res;
    }

    res.ok = false;
    res.message =
        "Unrecognized Shipping EXE SHA-256 (" + res.sha256_hex +
        "); expected authentic UE 4.22.1 RTX Fix (" + std::string(kAuthenticShippingExeSha256) +
        "). Import Addiction_Demo_UE4.22_RTX_Fix_EXE_Runtime.7z or set "
        "ADDICTION_EXPECT_EXE_SHA256=" +
        res.sha256_hex + " to opt in to a custom executable.";
    return res;
}

ExeVerifyResult verify_exe_integrity(const std::filesystem::path& root) {
    ExeVerifyResult res;
    res.exe_path = root / kRelShippingExe;

    std::error_code ec;
    if (!std::filesystem::exists(res.exe_path, ec) ||
        !std::filesystem::is_regular_file(res.exe_path, ec)) {
        res.ok = false;
        res.variant = ExeVariant::MissingOrError;
        res.message = "Shipping EXE not found: " + res.exe_path.string();
        return res;
    }

    res.size_bytes = std::filesystem::file_size(res.exe_path, ec);
    if (ec || res.size_bytes == 0) {
        res.ok = false;
        res.variant = ExeVariant::MissingOrError;
        res.message = "Shipping EXE is empty or unreadable: " + res.exe_path.string();
        return res;
    }

    std::string hash_err;
    std::uint64_t read_bytes = 0;
    auto digest = compute_file_sha256(res.exe_path, &read_bytes, &hash_err);
    if (!digest) {
        res.ok = false;
        res.variant = ExeVariant::MissingOrError;
        res.message = hash_err;
        return res;
    }

    return classify_shipping_exe_sha256(*digest, read_bytes, res.exe_path);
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
    res.hash_verified = true;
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

std::optional<std::filesystem::path> find_7z_executable() {
    if (auto env_bin = getenv_nonempty("ADDICTION_7Z_BIN")) {
        const std::filesystem::path p(*env_bin);
        if (p.has_parent_path()) {
            return is_executable_file(p) ? std::optional<std::filesystem::path>(p) : std::nullopt;
        }
        return find_executable_in_path(*env_bin);
    }
    for (std::string_view name : {"7z", "7za", "7zz"}) {
        if (auto found = find_executable_in_path(name)) {
            return found;
        }
    }
    return std::nullopt;
}

ImportResult import_payload_directory(const std::filesystem::path& source_dir,
                                      const std::filesystem::path& dest_dir,
                                      const ImportProgressCallback& progress_cb) {
    ImportResult res;
    res.destination_root = dest_dir;

    std::error_code ec;
    if (!std::filesystem::exists(source_dir, ec) || !std::filesystem::is_directory(source_dir, ec)) {
        res.ok = false;
        res.message = "Source directory does not exist or is not a directory: " + source_dir.string();
        return res;
    }

    const auto src = std::filesystem::canonical(source_dir, ec);
    const auto dst = std::filesystem::weakly_canonical(dest_dir, ec);
    const auto relative = dst.lexically_relative(src);
    if (src.empty() || dst.empty() || relative.empty() || *relative.begin() != "..") {
        res.message = "Select a source directory outside the import destination and its parents";
        return res;
    }
    return stage_import(dest_dir, progress_cb, [&](const auto& staged, auto& count, auto& error) {
        if (progress_cb) progress_cb(0.2, "Copying demo files...");
        return merge_tree_into_payload(source_dir, staged, false, &count, &error);
    });
}

ImportResult import_payload_archives(const std::vector<std::filesystem::path>& archive_paths,
                                     const std::filesystem::path& dest_dir,
                                     const ImportProgressCallback& progress_cb) {
    ImportResult res;
    res.destination_root = dest_dir;

    if (archive_paths.empty()) {
        res.ok = false;
        res.message = "No .7z archive paths specified for import";
        return res;
    }

    std::error_code ec;
    for (const auto& arc : archive_paths) {
        if (!std::filesystem::exists(arc, ec) || !std::filesystem::is_regular_file(arc, ec)) {
            res.ok = false;
            res.message = "Archive file not found: " + arc.string();
            return res;
        }
    }

    const auto seven_zip = find_7z_executable();
    if (!seven_zip.has_value()) {
        res.ok = false;
        res.message = "Neither '7z' nor '7za' was found in PATH (install 7zip / p7zip-full)";
        return res;
    }

    return stage_import(dest_dir, progress_cb, [&](const auto& staged, auto& count, auto& error) {
        for (std::size_t i = 0; i < archive_paths.size(); ++i) {
            const auto& arc = archive_paths[i];
            if (progress_cb) {
                progress_cb(0.85 * i / archive_paths.size(), "Extracting " + arc.filename().string());
            }
            const auto extracted = staged.parent_path() / ("archive-" + std::to_string(i));
            if (!run_7z_extract_safe(*seven_zip, arc, extracted, &error)) return false;
            if (!merge_tree_into_payload(extracted, staged, true, &count, &error)) {
                error = "In archive " + arc.filename().string() + ": " + error;
                return false;
            }
        }
        return true;
    });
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

std::optional<std::filesystem::path> find_gamescope_executable() {
    if (auto env_bin = getenv_nonempty("ADDICTION_GAMESCOPE_BIN")) {
        const std::filesystem::path p(*env_bin);
        if (p.has_parent_path()) {
            return is_executable_file(p) ? std::optional<std::filesystem::path>(p) : std::nullopt;
        }
        return find_executable_in_path(*env_bin);
    }
    return find_executable_in_path("gamescope");
}

SystemProbeResult probe_system() {
    SystemProbeResult res;
    res.vulkan_icds = probe_vulkan_icds();
    res.nvidia_driver = probe_nvidia_driver();
    res.runners = probe_runners();
    return res;
}

DiagnosticReport collect_diagnostics(bool verify_large_pak_hash) {
    DiagnosticReport rep;
    rep.active_payload_root = resolve_payload_root(&rep.payload_source);
    rep.user_payload_dir = resolve_user_payload_dir();
    rep.system_payload_dir = resolve_system_payload_dir();
    rep.payload = check_payload(rep.active_payload_root);
    rep.exe = verify_exe_integrity(rep.active_payload_root);

    const std::filesystem::path pak_path = rep.active_payload_root / kRelPakFile;
    std::error_code ec;
    const bool pak_exists =
        std::filesystem::exists(pak_path, ec) && std::filesystem::is_regular_file(pak_path, ec);
    const std::uint64_t pak_size = pak_exists ? std::filesystem::file_size(pak_path, ec) : 0;
    constexpr std::uint64_t kQuickHashThreshold = 64ULL * 1024ULL * 1024ULL;

    if (!pak_exists || ec || verify_large_pak_hash || pak_size <= kQuickHashThreshold ||
        getenv_nonempty("ADDICTION_EXPECT_PAK_SHA256") || getenv_nonempty("ADDICTION_STRICT_PAK") == "1") {
        rep.pak = verify_pak_integrity(rep.active_payload_root);
    } else {
        rep.pak.pak_path = pak_path;
        rep.pak.size_bytes = pak_size;
        rep.pak.is_authentic_size = (pak_size == kAuthenticPakSize);
        rep.pak.hash_verified = false;
        rep.pak.authentic_hash_match = false;
        rep.pak.ok = ::access(pak_path.c_str(), R_OK) == 0;
        rep.pak.message =
            rep.pak.is_authentic_size
                ? "Authentic 6.50 GiB pak size matched (pass --verify-pak for full SHA-256)"
                : ("Pak readable (" + std::to_string(pak_size) +
                   " bytes; pass --verify-pak for full SHA-256)");
    }

    rep.system = probe_system();
    rep.vkd3d_proton_ready =
        find_vkd3d_proton_dir().has_value() ||
        std::any_of(rep.system.runners.begin(), rep.system.runners.end(),
                    [](const RunnerCandidate& r) { return r.has_vkd3d_proton; });

    if (auto gs = find_gamescope_executable()) {
        rep.gamescope_available = true;
        rep.gamescope_executable = *gs;
    }
    return rep;
}

std::string format_diagnostics_json(const DiagnosticReport& rep) {
    std::ostringstream oss;
    oss << "{\n";
    oss << "  \"app_name\": \"" << json_escape(kAppName) << "\",\n";
    oss << "  \"app_version\": \"" << json_escape(kAppVersion) << "\",\n";
    oss << "  \"ok\": " << ((rep.payload.ok && rep.exe.ok && rep.pak.ok) ? "true" : "false") << ",\n";

    oss << "  \"payload\": {\n";
    oss << "    \"root\": \"" << json_escape(rep.active_payload_root.string()) << "\",\n";
    oss << "    \"source\": \"" << payload_source_to_string(rep.payload_source) << "\",\n";
    oss << "    \"user_payload_dir\": \"" << json_escape(rep.user_payload_dir.string()) << "\",\n";
    oss << "    \"system_payload_dir\": \"" << json_escape(rep.system_payload_dir.string()) << "\",\n";
    oss << "    \"ok\": " << (rep.payload.ok ? "true" : "false") << ",\n";
    oss << "    \"error\": \"" << json_escape(rep.payload.error) << "\",\n";
    oss << "    \"entries\": [\n";
    for (std::size_t i = 0; i < rep.payload.entries.size(); ++i) {
        const auto& e = rep.payload.entries[i];
        oss << "      {\n";
        oss << "        \"relative_path\": \"" << json_escape(e.relative_path) << "\",\n";
        oss << "        \"exists\": " << (e.exists ? "true" : "false") << ",\n";
        oss << "        \"regular_file\": " << (e.regular_file ? "true" : "false") << ",\n";
        oss << "        \"size_bytes\": " << e.size_bytes << "\n";
        oss << "      }" << (i + 1 < rep.payload.entries.size() ? "," : "") << "\n";
    }
    oss << "    ]\n";
    oss << "  },\n";

    oss << "  \"exe\": {\n";
    oss << "    \"ok\": " << (rep.exe.ok ? "true" : "false") << ",\n";
    oss << "    \"variant\": \"" << exe_variant_to_string(rep.exe.variant) << "\",\n";
    oss << "    \"authentic_rtx_fix_match\": " << (rep.exe.authentic_rtx_fix_match ? "true" : "false") << ",\n";
    oss << "    \"is_unpatched_2020_exe\": " << (rep.exe.is_unpatched_2020_exe ? "true" : "false") << ",\n";
    oss << "    \"path\": \"" << json_escape(rep.exe.exe_path.string()) << "\",\n";
    oss << "    \"size_bytes\": " << rep.exe.size_bytes << ",\n";
    oss << "    \"sha256\": \"" << json_escape(rep.exe.sha256_hex) << "\",\n";
    oss << "    \"message\": \"" << json_escape(rep.exe.message) << "\"\n";
    oss << "  },\n";

    oss << "  \"pak\": {\n";
    oss << "    \"ok\": " << (rep.pak.ok ? "true" : "false") << ",\n";
    oss << "    \"path\": \"" << json_escape(rep.pak.pak_path.string()) << "\",\n";
    oss << "    \"size_bytes\": " << rep.pak.size_bytes << ",\n";
    oss << "    \"is_authentic_size\": " << (rep.pak.is_authentic_size ? "true" : "false") << ",\n";
    oss << "    \"hash_verified\": " << (rep.pak.hash_verified ? "true" : "false") << ",\n";
    oss << "    \"authentic_hash_match\": " << (rep.pak.authentic_hash_match ? "true" : "false") << ",\n";
    oss << "    \"sha256\": \"" << json_escape(rep.pak.sha256_hex) << "\",\n";
    oss << "    \"message\": \"" << json_escape(rep.pak.message) << "\"\n";
    oss << "  },\n";

    oss << "  \"nvidia_driver\": {\n";
    oss << "    \"detected\": " << (rep.system.nvidia_driver.detected ? "true" : "false") << ",\n";
    oss << "    \"version\": \"" << json_escape(rep.system.nvidia_driver.version) << "\",\n";
    oss << "    \"raw_header\": \"" << json_escape(rep.system.nvidia_driver.raw_header) << "\"\n";
    oss << "  },\n";

    oss << "  \"vulkan_icds\": [\n";
    for (std::size_t i = 0; i < rep.system.vulkan_icds.size(); ++i) {
        const auto& icd = rep.system.vulkan_icds[i];
        oss << "    {\n";
        oss << "      \"filename\": \"" << json_escape(icd.filename) << "\",\n";
        oss << "      \"path\": \"" << json_escape(icd.path.string()) << "\",\n";
        oss << "      \"library_path\": \"" << json_escape(icd.library_path) << "\",\n";
        oss << "      \"is_nvidia\": " << (icd.is_nvidia ? "true" : "false") << "\n";
        oss << "    }" << (i + 1 < rep.system.vulkan_icds.size() ? "," : "") << "\n";
    }
    oss << "  ],\n";

    oss << "  \"runners\": [\n";
    for (std::size_t i = 0; i < rep.system.runners.size(); ++i) {
        const auto& r = rep.system.runners[i];
        oss << "    {\n";
        oss << "      \"kind\": \"" << runner_kind_to_string(r.kind) << "\",\n";
        oss << "      \"display_name\": \"" << json_escape(r.display_name) << "\",\n";
        oss << "      \"executable\": \"" << json_escape(r.executable.string()) << "\",\n";
        oss << "      \"proton_dir\": \"" << json_escape(r.proton_dir.string()) << "\",\n";
        oss << "      \"steam_root\": \"" << json_escape(r.steam_root.string()) << "\",\n";
        oss << "      \"vkd3d_proton_dir\": \"" << json_escape(r.vkd3d_proton_dir.string()) << "\",\n";
        oss << "      \"has_vkd3d_proton\": " << (r.has_vkd3d_proton ? "true" : "false") << "\n";
        oss << "    }" << (i + 1 < rep.system.runners.size() ? "," : "") << "\n";
    }
    oss << "  ],\n";

    oss << "  \"vkd3d_proton_ready\": " << (rep.vkd3d_proton_ready ? "true" : "false") << ",\n";
    oss << "  \"gamescope\": {\n";
    oss << "    \"available\": " << (rep.gamescope_available ? "true" : "false") << ",\n";
    oss << "    \"executable\": \"" << json_escape(rep.gamescope_executable.string()) << "\"\n";
    oss << "  }\n";
    oss << "}\n";
    return oss.str();
}

std::string format_import_result_json(const ImportResult& res) {
    std::ostringstream oss;
    oss << "{\n";
    oss << "  \"ok\": " << (res.ok ? "true" : "false") << ",\n";
    oss << "  \"destination_root\": \"" << json_escape(res.destination_root.string()) << "\",\n";
    oss << "  \"files_imported\": " << res.files_imported << ",\n";
    oss << "  \"payload_ok\": " << (res.payload_check.ok ? "true" : "false") << ",\n";
    oss << "  \"exe_ok\": " << (res.exe_verify.ok ? "true" : "false") << ",\n";
    oss << "  \"exe_variant\": \"" << exe_variant_to_string(res.exe_verify.variant) << "\",\n";
    oss << "  \"exe_sha256\": \"" << json_escape(res.exe_verify.sha256_hex) << "\",\n";
    oss << "  \"is_unpatched_2020_exe\": " << (res.exe_verify.is_unpatched_2020_exe ? "true" : "false") << ",\n";
    oss << "  \"message\": \"" << json_escape(res.message) << "\"\n";
    oss << "}\n";
    return oss.str();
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
        ensure_writable_tree(profile_dir);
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
    plan.payload_root = std::filesystem::absolute(resolve_payload_root());
    plan.share_root = resolve_share_root();
    plan.working_dir = plan.payload_root;

    const auto payload = check_payload(plan.payload_root);
    if (!payload.ok) {
        plan.error = payload.error;
        return plan;
    }

    const auto exe_check = verify_exe_integrity(plan.payload_root);
    if (!exe_check.ok) {
        plan.error = exe_check.message;
        return plan;
    }

    if (getenv_nonempty("ADDICTION_STRICT_PAK") == "1" || getenv_nonempty("ADDICTION_EXPECT_PAK_SHA256")) {
        const auto pak = verify_pak_integrity(plan.payload_root);
        if (!pak.ok) {
            plan.error = pak.message;
            return plan;
        }
    }

    if (opts.gamescope_hdr) {
        const auto gs = find_gamescope_executable();
        if (!gs.has_value()) {
            plan.error =
                "Gamescope HDR requested (--gamescope-hdr), but 'gamescope' was not found in PATH";
            return plan;
        }
        plan.gamescope_hdr = true;
        plan.gamescope_executable = std::filesystem::absolute(*gs);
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
        runner_path = std::filesystem::absolute(runner_path);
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

    const ProfileMode effective_mode = opts.gamescope_hdr ? ProfileMode::Hdr : opts.mode;
    if (prepare_files) {
        std::string prep_err;
        if (!prepare_profile(effective_mode, opts.reset_profile, opts.windowed, opts.resolution,
                             &plan.profile_dir, &prep_err)) {
            plan.error = prep_err;
            return plan;
        }
    } else {
        plan.profile_dir = resolve_profile_dir(effective_mode);
    }

    plan.wine_user_dir = linux_path_to_wine_z(plan.profile_dir);

    // Core DX12 / DXR / NVAPI environment variables
    plan.env_vars.emplace_back("VKD3D_CONFIG", "dxr11,dxr");
    plan.env_vars.emplace_back("PROTON_ENABLE_NVAPI", "1");
    plan.env_vars.emplace_back("DXVK_NVAPI_ALLOW_OTHER_DRIVERS", "1");

    if (plan.gamescope_hdr) {
        plan.env_vars.emplace_back("DXVK_HDR", "1");
        plan.env_vars.emplace_back("ENABLE_HDR_WSI", "1");
    }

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

    if (plan.gamescope_hdr) {
        const int gs_w = opts.resolution.has_value()
                             ? opts.resolution->width
                             : (opts.mode == ProfileMode::Hdr ? 3840 : 1920);
        const int gs_h = opts.resolution.has_value()
                             ? opts.resolution->height
                             : (opts.mode == ProfileMode::Hdr ? 2160 : 1080);
        plan.argv.push_back(plan.gamescope_executable.string());
        plan.argv.push_back("--hdr-enabled");
        plan.argv.push_back("-f");
        plan.argv.push_back("-W");
        plan.argv.push_back(std::to_string(gs_w));
        plan.argv.push_back("-H");
        plan.argv.push_back(std::to_string(gs_h));
        plan.argv.push_back("--");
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

    std::filesystem::path exec_target(plan.argv[0]);
    if (!exec_target.has_parent_path()) {
        if (auto found = find_executable_in_path(exec_target.string())) {
            exec_target = *found;
        } else {
            if (out_error) {
                *out_error = "Executable not found in PATH: " + plan.argv[0];
            }
            return -1;
        }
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
        const std::string resolved_prog = exec_target.string();
        c_argv.push_back(const_cast<char*>(resolved_prog.c_str()));
        for (std::size_t i = 1; i < plan.argv.size(); ++i) {
            c_argv.push_back(const_cast<char*>(plan.argv[i].c_str()));
        }
        c_argv.push_back(nullptr);
        ::execve(resolved_prog.c_str(), c_argv.data(), ::environ);
        std::fprintf(stderr, "execve(%s) failed: %s\n", resolved_prog.c_str(),
                     std::strerror(errno));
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
    if (plan.gamescope_hdr) {
        oss << "Gamescope:  " << plan.gamescope_executable.string() << " (HDR WSI enabled)\n";
    }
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

    // 3. Authentic RTX Fix vs Unpatched 2020 vs Unrecognized EXE SHA-256 classification
    {
        const auto patched = classify_shipping_exe_sha256(kAuthenticShippingExeSha256, 65000000);
        if (!patched.ok || !patched.authentic_rtx_fix_match || patched.is_unpatched_2020_exe) {
            return fail("Authentic RTX-fixed EXE SHA-256 classification failed");
        }
        const auto unpatched =
            classify_shipping_exe_sha256(kUnpatched2020ShippingExeSha256, 65000000);
        if (unpatched.ok || !unpatched.is_unpatched_2020_exe ||
            unpatched.message.find("21") == std::string::npos) {
            return fail("Unpatched 2020 EXE SHA-256 warning detection failed");
        }
        EnvRestoreGuard clean_expect;
        clean_expect.set("ADDICTION_EXPECT_EXE_SHA256", nullptr);
        const auto unknown = classify_shipping_exe_sha256(
            "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef", 1024);
        if (unknown.ok || unknown.message.find("Unrecognized Shipping EXE") == std::string::npos) {
            return fail("Unrecognized EXE SHA-256 should be rejected by default");
        }
    }

    // 4. Isolated temp mock tree for multi-root discovery, importer, JSON, and Gamescope HDR plan
    auto tmp = (std::filesystem::temp_directory_path() / "addiction-self-test-XXXXXX").string();
    if (!::mkdtemp(tmp.data())) return fail("Cannot create temporary test directory");
    const std::filesystem::path tmp_root(tmp);
    std::error_code ec;

    struct TempCleanup {
        std::filesystem::path p;
        ~TempCleanup() {
            std::error_code e;
            std::filesystem::remove_all(p, e);
        }
    } cleanup{tmp_root};

    const auto src_demo_dir = tmp_root / "src_demo";
    const auto sys_payload_dir = tmp_root / "sys_payload";
    const auto share_dir = tmp_root / "share";
    const auto home_dir = tmp_root / "home";
    const auto bin_dir = tmp_root / "bin";

    std::filesystem::create_directories(src_demo_dir / "Addiction_Demo/Binaries/Win64", ec);
    std::filesystem::create_directories(src_demo_dir / "Addiction_Demo/Content/Paks", ec);
    std::filesystem::create_directories(share_dir / "profiles/sdr/Saved/Config/WindowsNoEditor", ec);
    std::filesystem::create_directories(share_dir / "profiles/hdr/Saved/Config/WindowsNoEditor", ec);
    std::filesystem::create_directories(home_dir, ec);
    std::filesystem::create_directories(bin_dir, ec);

    {
        std::ofstream(src_demo_dir / kRelMainExe) << "MZ_STUB";
        std::ofstream(src_demo_dir / kRelShippingExe) << "MZ_SHIP_STUB_RTX_FIXED";
        std::ofstream(src_demo_dir / kRelPakFile) << "PAK_STUB_DATA";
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
        const auto mock_gs = bin_dir / "gamescope";
        std::ofstream(mock_gs) << "#!/bin/sh\nexit 0\n";
        ::chmod(mock_gs.c_str(), 0755);
    }

    EnvRestoreGuard env;
    for (const char* name : {"ADDICTION_STRICT_EXE", "ADDICTION_EXPECT_EXE_SHA256",
                             "ADDICTION_EXPECT_PAK_SHA256", "ADDICTION_STRICT_PAK",
                             "ADDICTION_GAMESCOPE_BIN", "ADDICTION_DEMO_ROOT"}) {
        env.set(name, nullptr);
    }
    env.set("ADDICTION_SYSTEM_PAYLOAD_ROOT", sys_payload_dir.c_str());
    env.set("ADDICTION_DEMO_SHARE", share_dir.c_str());
    env.set("HOME", home_dir.c_str());
    env.set("XDG_DATA_HOME", nullptr);
    env.set("PATH", bin_dir.c_str());

    // Without user payload or system payload, check_payload must report import guidance
    const auto empty_check = check_payload();
    if (empty_check.ok || empty_check.error.find("--import-dir") == std::string::npos) {
        return fail("Empty slim layout did not report import guidance");
    }

    // Without ADDICTION_EXPECT_EXE_SHA256, importing a synthetic non-authentic EXE must fail
    if (import_payload_directory(src_demo_dir).ok) {
        return fail("Synthetic non-authentic EXE should not pass import without opt-in");
    }

    const auto stub_exe_sha = compute_file_sha256(src_demo_dir / kRelShippingExe);
    if (!stub_exe_sha.has_value()) {
        return fail("Failed to hash synthetic test Shipping EXE");
    }
    env.set("ADDICTION_EXPECT_EXE_SHA256", stub_exe_sha->c_str());

    const auto imp = import_payload_directory(src_demo_dir);
    if (!imp.ok) {
        return fail("import_payload_directory failed: " + imp.message);
    }

    PayloadSource psrc = PayloadSource::SystemPayload;
    const auto resolved_root = resolve_payload_root(&psrc);
    if (psrc != PayloadSource::UserPayload || resolved_root != resolve_user_payload_dir()) {
        return fail("User payload fallback resolution mismatch");
    }

    const auto diag = collect_diagnostics(true);
    const std::string json = format_diagnostics_json(diag);
    if (json.find("\"source\": \"user\"") == std::string::npos ||
        json.find("\"vkd3d_proton_ready\": true") == std::string::npos) {
        return fail("JSON diagnostics missing expected fields");
    }

    LaunchOptions opts;
    opts.mode = ProfileMode::Hdr;
    opts.windowed = false;
    opts.gamescope_hdr = true;
    opts.resolution = Resolution{3840, 2160};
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
        !has_env("DXVK_NVAPI_ALLOW_OTHER_DRIVERS", "1") || !has_env("DXVK_HDR", "1") ||
        !has_env("ENABLE_HDR_WSI", "1")) {
        return fail("Missing required DXR/NVAPI/HDR env vars in launch plan");
    }
    if (plan.argv.size() < 9 || plan.argv[1] != "--hdr-enabled" || plan.argv[7] != "--") {
        return fail("Gamescope HDR argv wrapper mismatch");
    }

    log << "[SELF-TEST PASS] wine_z, resolution, multi-root user payload, EXE/PAK hashes, "
           "importer, JSON diagnostics, Gamescope HDR, DXR env OK\n";
    if (out_report) {
        *out_report = log.str();
    }
    return 0;
}

}  // namespace addiction
