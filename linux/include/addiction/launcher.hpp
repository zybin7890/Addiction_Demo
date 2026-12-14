#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace addiction {

inline constexpr std::string_view kAppName = "addiction-demo-4.22";
inline constexpr std::string_view kAppVersion = "4.22.1";
inline constexpr std::string_view kDefaultPayloadRoot = "/usr/lib/addiction-demo-4.22";
inline constexpr std::string_view kDefaultShareRoot = "/usr/share/addiction-demo-4.22";

inline constexpr std::string_view kRelMainExe = "Addiction_Demo.exe";
inline constexpr std::string_view kRelShippingExe =
    "Addiction_Demo/Binaries/Win64/Addiction_Demo-Win64-Shipping.exe";
inline constexpr std::string_view kRelPakFile =
    "Addiction_Demo/Content/Paks/Addiction_Demo-WindowsNoEditor.pak";

inline constexpr std::uint64_t kAuthenticPakSize = 6977824465ULL;
inline constexpr std::string_view kAuthenticPakSha256 =
    "dc77a266301f9593a5c8263c6203ab5f721829a907be3b58ab2a9f07ad71c4d9";
inline constexpr std::string_view kAuthenticShippingExeSha256 =
    "c58224118d821ff64de92ef975fb3a52e1a27ecd9291cd2145a1684454a9c550";
inline constexpr std::string_view kUnpatched2020ShippingExeSha256 =
    "bcba774bc62e885f18407660d39b98029565f3c50cc4ef7144a0b728585dff1c";

enum class ProfileMode {
    Sdr,
    Hdr,
};

enum class RunnerKind {
    UmuRun,
    Proton,
    Wine64,
    Custom,
};

enum class PayloadSource {
    EnvOverride,
    UserPayload,
    SystemPayload,
};

enum class ExeVariant {
    MissingOrError,
    AuthenticRtxFix,
    Unpatched2020,
    CustomOrStub,
};

struct Resolution {
    int width = 0;
    int height = 0;
};

struct PayloadEntryStatus {
    std::string relative_path;
    bool exists = false;
    bool regular_file = false;
    std::uint64_t size_bytes = 0;
};

struct PayloadCheckResult {
    std::filesystem::path root;
    bool ok = false;
    std::vector<PayloadEntryStatus> entries;
    std::string error;
};

struct ExeVerifyResult {
    bool ok = false;
    ExeVariant variant = ExeVariant::MissingOrError;
    bool authentic_rtx_fix_match = false;
    bool is_unpatched_2020_exe = false;
    std::filesystem::path exe_path;
    std::uint64_t size_bytes = 0;
    std::string sha256_hex;
    std::string message;
};

struct PakVerifyResult {
    bool ok = false;
    bool is_authentic_size = false;
    bool hash_verified = false;
    bool authentic_hash_match = false;
    std::filesystem::path pak_path;
    std::uint64_t size_bytes = 0;
    std::string sha256_hex;
    std::string message;
};

using ImportProgressCallback = std::function<void(double fraction, std::string_view status)>;

struct ImportResult {
    bool ok = false;
    std::filesystem::path destination_root;
    std::size_t files_imported = 0;
    PayloadCheckResult payload_check;
    ExeVerifyResult exe_verify;
    std::string message;
};

struct VulkanIcdInfo {
    std::string filename;
    std::filesystem::path path;
    std::string library_path;
    bool is_nvidia = false;
};

struct NvidiaDriverInfo {
    bool detected = false;
    std::string version;
    std::string raw_header;
};

struct RunnerCandidate {
    RunnerKind kind = RunnerKind::Custom;
    std::string display_name;
    std::filesystem::path executable;
    std::filesystem::path proton_dir;
    std::filesystem::path steam_root;
    std::filesystem::path vkd3d_proton_dir;
    bool has_vkd3d_proton = false;
};

struct SystemProbeResult {
    std::vector<VulkanIcdInfo> vulkan_icds;
    NvidiaDriverInfo nvidia_driver;
    std::vector<RunnerCandidate> runners;
};

struct DiagnosticReport {
    PayloadSource payload_source = PayloadSource::SystemPayload;
    std::filesystem::path active_payload_root;
    std::filesystem::path user_payload_dir;
    std::filesystem::path system_payload_dir;
    PayloadCheckResult payload;
    ExeVerifyResult exe;
    PakVerifyResult pak;
    SystemProbeResult system;
    bool vkd3d_proton_ready = false;
    bool gamescope_available = false;
    std::filesystem::path gamescope_executable;
};

struct LaunchOptions {
    ProfileMode mode = ProfileMode::Sdr;
    bool windowed = false;
    bool gamescope_hdr = false;
    std::optional<Resolution> resolution;
    std::optional<std::filesystem::path> custom_runner;
    bool reset_profile = false;
    bool dry_run = false;
};

struct LaunchPlan {
    bool ok = false;
    std::string error;
    std::filesystem::path payload_root;
    std::filesystem::path share_root;
    std::filesystem::path profile_dir;
    std::string wine_user_dir;
    RunnerCandidate runner;
    bool gamescope_hdr = false;
    std::filesystem::path gamescope_executable;
    std::vector<std::pair<std::string, std::string>> env_vars;
    std::vector<std::string> argv;
    std::filesystem::path working_dir;
};

// Path helpers
std::filesystem::path resolve_payload_root(PayloadSource* out_source = nullptr);
std::filesystem::path resolve_user_payload_dir();
std::filesystem::path resolve_system_payload_dir();
std::filesystem::path resolve_share_root();
std::filesystem::path resolve_user_data_dir();
std::filesystem::path resolve_profile_dir(ProfileMode mode);
std::filesystem::path resolve_profile_template_dir(ProfileMode mode);

// Converts an absolute or relative POSIX path to Wine Z:\... path without trailing slash (except Z:\).
std::string linux_path_to_wine_z(const std::filesystem::path& linux_path);

// Resolution parser ("WxH", e.g., "1920x1080" or "3840X2160")
std::optional<Resolution> parse_resolution(std::string_view text);

// SHA-256 helper
std::optional<std::string> compute_file_sha256(const std::filesystem::path& path,
                                               std::uint64_t* out_size = nullptr,
                                               std::string* out_error = nullptr);

// Payload validation & integrity checks
PayloadCheckResult check_payload(const std::filesystem::path& root = resolve_payload_root());
ExeVerifyResult classify_shipping_exe_sha256(std::string_view sha256_hex,
                                             std::uint64_t size_bytes,
                                             const std::filesystem::path& exe_path = {});
ExeVerifyResult verify_exe_integrity(const std::filesystem::path& root = resolve_payload_root());
PakVerifyResult verify_pak_integrity(const std::filesystem::path& root = resolve_payload_root());

// Payload importers (local directory or split .7z archives via safe fork/execve)
std::optional<std::filesystem::path> find_7z_executable();
ImportResult import_payload_directory(
    const std::filesystem::path& source_dir,
    const std::filesystem::path& dest_dir = resolve_user_payload_dir(),
    const ImportProgressCallback& progress_cb = {});
ImportResult import_payload_archives(
    const std::vector<std::filesystem::path>& archive_paths,
    const std::filesystem::path& dest_dir = resolve_user_payload_dir(),
    const ImportProgressCallback& progress_cb = {});

// System probing & structured diagnostics
std::vector<VulkanIcdInfo> probe_vulkan_icds();
NvidiaDriverInfo probe_nvidia_driver();
std::vector<RunnerCandidate> probe_runners();
std::optional<std::filesystem::path> find_gamescope_executable();
SystemProbeResult probe_system();
DiagnosticReport collect_diagnostics(bool verify_large_pak_hash = false);
std::string format_diagnostics_json(const DiagnosticReport& report);
std::string format_import_result_json(const ImportResult& result);

// Profile preparation & INI patching
bool prepare_profile(ProfileMode mode,
                     bool reset_profile,
                     bool windowed,
                     const std::optional<Resolution>& resolution,
                     std::filesystem::path* out_profile_dir = nullptr,
                     std::string* out_error = nullptr);

// Build launch plan (selects runner, prepares profile, builds DXR/HDR env + argv)
LaunchPlan build_launch_plan(const LaunchOptions& opts,
                             bool prepare_files = true);

// Execute launch plan using fork/execve (returns child exit code, or -1 on spawn error)
int execute_launch_plan(const LaunchPlan& plan, std::string* out_error = nullptr);

// Format dry-run summary
std::string format_launch_plan(const LaunchPlan& plan);

// Built-in deterministic self-test (returns 0 on success)
int run_core_self_test(std::string* out_report = nullptr);

}  // namespace addiction
