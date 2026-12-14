#include "addiction/launcher.hpp"

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        if (!(cond)) {                                                                   \
            std::cerr << "CHECK FAILED at " << __FILE__ << ":" << __LINE__ << ": " #cond \
                      << "\n";                                                           \
            std::exit(1);                                                                \
        }                                                                                \
    } while (false)

namespace {

struct EnvGuard {
    std::string name;
    std::string old_val;
    bool had_val = false;

    EnvGuard(std::string n, const std::string& new_val) : name(std::move(n)) {
        if (const char* cur = std::getenv(name.c_str())) {
            had_val = true;
            old_val = cur;
        }
        ::setenv(name.c_str(), new_val.c_str(), 1);
    }

    explicit EnvGuard(std::string n) : name(std::move(n)) {
        if (const char* cur = std::getenv(name.c_str())) {
            had_val = true;
            old_val = cur;
        }
        ::unsetenv(name.c_str());
    }

    ~EnvGuard() {
        if (had_val) {
            ::setenv(name.c_str(), old_val.c_str(), 1);
        } else {
            ::unsetenv(name.c_str());
        }
    }
};

struct ProcOutput {
    int exit_code = -1;
    std::string stdout_text;
    std::string stderr_text;
};

ProcOutput run_process_capture(const std::filesystem::path& exe,
                               const std::vector<std::string>& args,
                               const std::filesystem::path& cwd = {}) {
    int out_pipe[2] = {-1, -1};
    int err_pipe[2] = {-1, -1};
    CHECK(::pipe(out_pipe) == 0);
    CHECK(::pipe(err_pipe) == 0);

    const pid_t pid = ::fork();
    CHECK(pid >= 0);

    if (pid == 0) {
        ::close(out_pipe[0]);
        ::close(err_pipe[0]);
        const int devnull = ::open("/dev/null", O_RDONLY);
        if (devnull >= 0) {
            ::dup2(devnull, STDIN_FILENO);
            if (devnull > STDERR_FILENO) ::close(devnull);
        }
        ::dup2(out_pipe[1], STDOUT_FILENO);
        ::dup2(err_pipe[1], STDERR_FILENO);
        if (out_pipe[1] > STDERR_FILENO) ::close(out_pipe[1]);
        if (err_pipe[1] > STDERR_FILENO) ::close(err_pipe[1]);

        if (!cwd.empty()) {
            if (::chdir(cwd.c_str()) != 0) {
                _exit(127);
            }
        }

        const std::string prog = exe.string();
        std::vector<char*> argv_ptrs;
        argv_ptrs.reserve(args.size() + 2);
        argv_ptrs.push_back(const_cast<char*>(prog.c_str()));
        for (const auto& a : args) {
            argv_ptrs.push_back(const_cast<char*>(a.c_str()));
        }
        argv_ptrs.push_back(nullptr);
        ::execve(prog.c_str(), argv_ptrs.data(), ::environ);
        _exit(127);
    }

    ::close(out_pipe[1]);
    ::close(err_pipe[1]);

    auto drain_fd = [](int fd) {
        std::string res;
        std::array<char, 4096> buf{};
        while (true) {
            const ssize_t n = ::read(fd, buf.data(), buf.size());
            if (n > 0) {
                res.append(buf.data(), static_cast<std::size_t>(n));
            } else if (n == 0 || errno != EINTR) {
                break;
            }
        }
        return res;
    };

    ProcOutput out;
    out.stdout_text = drain_fd(out_pipe[0]);
    out.stderr_text = drain_fd(err_pipe[0]);
    ::close(out_pipe[0]);
    ::close(err_pipe[0]);

    int status = 0;
    while (::waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) break;
    }
    if (WIFEXITED(status)) {
        out.exit_code = WEXITSTATUS(status);
    }
    return out;
}

std::string read_text(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

void write_file(const std::filesystem::path& p, std::string_view content, bool exec = false) {
    std::filesystem::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out << content;
    out.close();
    if (exec) {
        ::chmod(p.c_str(), 0755);
    }
}

void test_wine_path_mapping() {
    CHECK(addiction::linux_path_to_wine_z("/home/zyb/.local/share/addiction-demo-4.22/SavedProfile") ==
          R"(Z:\home\zyb\.local\share\addiction-demo-4.22\SavedProfile)");
    CHECK(addiction::linux_path_to_wine_z("/home/zyb/SavedHDRProfile/") ==
          R"(Z:\home\zyb\SavedHDRProfile)");
    CHECK(addiction::linux_path_to_wine_z("/") == R"(Z:\)");
    CHECK(addiction::linux_path_to_wine_z("/var//lib/../usr/lib/addiction-demo-4.22") ==
          R"(Z:\var\usr\lib\addiction-demo-4.22)");
}

void test_resolution_parsing() {
    auto r1 = addiction::parse_resolution("1920x1080");
    CHECK(r1 && r1->width == 1920 && r1->height == 1080);
    auto r2 = addiction::parse_resolution("3840X2160");
    CHECK(r2 && r2->width == 3840 && r2->height == 2160);
    CHECK(!addiction::parse_resolution("1920").has_value());
    CHECK(!addiction::parse_resolution("0x0").has_value());
    CHECK(!addiction::parse_resolution("abcxdef").has_value());
}

void test_full_mock_flow() {
    const std::filesystem::path root =
        std::filesystem::temp_directory_path() /
        ("addiction-ctest-" + std::to_string(::getpid()));
    std::filesystem::remove_all(root);
    struct Cleanup {
        std::filesystem::path p;
        ~Cleanup() {
            std::error_code ec;
            std::filesystem::remove_all(p, ec);
        }
    } cleanup{root};

    const auto payload = root / "payload";
    const auto share = root / "share";
    const auto home = root / "home";
    const auto bin = root / "bin";
    const auto icd_dir = root / "vulkan_icd";
    const auto nv_ver = root / "nvidia_version";
    const auto steam = home / ".steam/steam";
    const auto vkd3d = root / "vkd3d-proton";

    write_file(payload / addiction::kRelMainExe, "MZ_MAIN");
    write_file(payload / addiction::kRelShippingExe, "MZ_SHIP");
    write_file(payload / addiction::kRelPakFile, "MOCK_PAK_CONTENTS_422");
    const auto mock_ship_sha = addiction::compute_file_sha256(payload / addiction::kRelShippingExe);
    CHECK(mock_ship_sha.has_value());

    write_file(share / "profiles/sdr/Saved/Config/WindowsNoEditor/Engine.ini",
               "[Core.System]\nPaths=../../../Engine/Content\n");
    write_file(share / "profiles/sdr/Saved/Config/WindowsNoEditor/GameUserSettings.ini",
               "[/Script/Engine.GameUserSettings]\r\nResolutionSizeX=1707\r\n"
               "ResolutionSizeY=1067\r\nFullscreenMode=1\r\n");
    write_file(share / "profiles/hdr/Saved/Config/WindowsNoEditor/Engine.ini",
               "[Core.System]\n[WindowsApplication.Accessibility]\nStickyKeysHotkey=False\n");
    write_file(share / "profiles/hdr/Saved/Config/WindowsNoEditor/GameUserSettings.ini",
               "[/Script/Engine.GameUserSettings]\nResolutionSizeX=3840\n"
               "ResolutionSizeY=2160\nFullscreenMode=2\n");

    write_file(icd_dir / "nvidia_icd.json",
               "{\"file_format_version\":\"1.0.0\",\"ICD\":{\"library_path\":\"libGLX_nvidia.so.0\"}}\n");
    write_file(nv_ver,
               "NVRM version: NVIDIA UNIX x86_64 Kernel Module  570.124.04  Tue Feb 25 00:00:00 UTC 2025\n");

    write_file(bin / "umu-run", "#!/bin/sh\necho UMU:$*\n", true);
    write_file(bin / "wine64", "#!/bin/sh\necho WINE:$*\n", true);
    write_file(steam / "steamapps/common/Proton - Experimental/proton", "#!/bin/sh\nexit 0\n", true);
    write_file(steam / "compatibilitytools.d/GE-Proton9-20/proton", "#!/bin/sh\nexit 0\n", true);
    write_file(vkd3d / "x64/d3d12.dll", "DLL");

    EnvGuard g_root("ADDICTION_DEMO_ROOT", payload.string());
    EnvGuard g_share("ADDICTION_DEMO_SHARE", share.string());
    EnvGuard g_home("HOME", home.string());
    EnvGuard g_xdg("XDG_DATA_HOME");
    EnvGuard g_path("PATH", bin.string());
    EnvGuard g_icd("ADDICTION_VULKAN_ICD_DIR", icd_dir.string());
    EnvGuard g_nv("ADDICTION_NVIDIA_VERSION_FILE", nv_ver.string());
    EnvGuard g_steam("ADDICTION_STEAM_ROOT", steam.string());
    EnvGuard g_vkd3d("ADDICTION_VKD3D_PROTON_DIR", vkd3d.string());
    EnvGuard g_expect_exe("ADDICTION_EXPECT_EXE_SHA256", *mock_ship_sha);

    // 1. Payload integrity & pak hash
    const auto pcheck = addiction::check_payload();
    CHECK(pcheck.ok);
    const auto pak = addiction::verify_pak_integrity();
    CHECK(pak.ok);
    CHECK(pak.hash_verified);
    CHECK(pak.size_bytes == 21);
    CHECK(pak.sha256_hex.size() == 64);

    // 2. Vulkan ICD & NVIDIA probe
    const auto icds = addiction::probe_vulkan_icds();
    CHECK(icds.size() == 1);
    CHECK(icds[0].is_nvidia);
    CHECK(icds[0].library_path == "libGLX_nvidia.so.0");

    const auto nv = addiction::probe_nvidia_driver();
    CHECK(nv.detected);
    CHECK(nv.version == "570.124.04");

    // 3. Runner discovery (umu-run + 2 Proton + wine64 + vkd3d-proton)
    const auto runners = addiction::probe_runners();
    CHECK(runners.size() == 4);
    CHECK(runners[0].kind == addiction::RunnerKind::UmuRun);
    CHECK(runners[1].kind == addiction::RunnerKind::Proton);
    CHECK(runners[2].kind == addiction::RunnerKind::Proton);
    CHECK(runners[3].kind == addiction::RunnerKind::Wine64);
    CHECK(runners[3].has_vkd3d_proton);

    // 4. Profile seeding & reset (SDR -> modify -> reset -> HDR)
    std::filesystem::path sdr_dir;
    std::string err;
    CHECK(addiction::prepare_profile(addiction::ProfileMode::Sdr, false, true,
                                     addiction::Resolution{1920, 1080}, &sdr_dir, &err));
    const auto sdr_gus = sdr_dir / "Saved/Config/WindowsNoEditor/GameUserSettings.ini";
    const std::string gus_txt = read_text(sdr_gus);
    CHECK(gus_txt.find("ResolutionSizeX=1920") != std::string::npos);
    CHECK(gus_txt.find("FullscreenMode=2") != std::string::npos);

    write_file(sdr_dir / "Saved/Config/WindowsNoEditor/CustomMarker.txt", "dirty");
    CHECK(addiction::prepare_profile(addiction::ProfileMode::Sdr, true, false, std::nullopt,
                                     &sdr_dir, &err));
    CHECK(!std::filesystem::exists(sdr_dir / "Saved/Config/WindowsNoEditor/CustomMarker.txt"));
    CHECK(read_text(sdr_gus).find("ResolutionSizeX=1707") != std::string::npos);

    // 5. Dry-run launch plan + DXR env generation
    addiction::LaunchOptions opts;
    opts.mode = addiction::ProfileMode::Hdr;
    opts.windowed = true;
    opts.resolution = addiction::Resolution{2560, 1440};
    opts.dry_run = true;

    const auto plan = addiction::build_launch_plan(opts, true);
    CHECK(plan.ok);
    CHECK(plan.wine_user_dir ==
          addiction::linux_path_to_wine_z(home / ".local/share/addiction-demo-4.22/SavedHDRProfile"));
    auto has_env = [&](std::string_view k, std::string_view v) {
        return std::any_of(plan.env_vars.begin(), plan.env_vars.end(), [&](const auto& kv) {
            return kv.first == k && kv.second == v;
        });
    };
    CHECK(has_env("VKD3D_CONFIG", "dxr11,dxr"));
    CHECK(has_env("PROTON_ENABLE_NVAPI", "1"));
    CHECK(has_env("DXVK_NVAPI_ALLOW_OTHER_DRIVERS", "1"));

    CHECK(std::find(plan.argv.begin(), plan.argv.end(), "-dx12") != plan.argv.end());
    CHECK(std::find(plan.argv.begin(), plan.argv.end(), "-windowed") != plan.argv.end());
    CHECK(std::find(plan.argv.begin(), plan.argv.end(), "-ResX=2560") != plan.argv.end());
    CHECK(std::find(plan.argv.begin(), plan.argv.end(), "-ResY=1440") != plan.argv.end());
    CHECK(std::find(plan.argv.begin(), plan.argv.end(), "-UserDir=" + plan.wine_user_dir) !=
          plan.argv.end());

    // 6. Test Proton runner argument ordering (`proton run Addiction_Demo.exe ...`)
    addiction::LaunchOptions proton_opts;
    proton_opts.custom_runner = steam / "steamapps/common/Proton - Experimental/proton";
    const auto pplan = addiction::build_launch_plan(proton_opts, true);
    CHECK(pplan.ok);
    CHECK(pplan.argv.size() >= 4);
    CHECK(pplan.argv[1] == "run");

    // 7. Missing payload failure check
    std::filesystem::remove(payload / addiction::kRelMainExe);
    const auto broken = addiction::check_payload();
    CHECK(!broken.ok);
}

void test_user_payload_fallback() {
    const std::filesystem::path root =
        std::filesystem::temp_directory_path() /
        ("addiction-ctest-multiroot-" + std::to_string(::getpid()));
    std::filesystem::remove_all(root);
    struct Cleanup {
        std::filesystem::path p;
        ~Cleanup() {
            std::error_code ec;
            std::filesystem::remove_all(p, ec);
        }
    } cleanup{root};

    const auto home = root / "home";
    const auto sys_payload = root / "usr_lib_addiction";
    const auto override_payload = root / "env_override_payload";

    EnvGuard g_unset_root("ADDICTION_DEMO_ROOT");
    EnvGuard g_sys("ADDICTION_SYSTEM_PAYLOAD_ROOT", sys_payload.string());
    EnvGuard g_home("HOME", home.string());
    EnvGuard g_xdg("XDG_DATA_HOME");

    const auto expected_user_payload = home / ".local/share/addiction-demo-4.22/payload";
    CHECK(addiction::resolve_user_payload_dir() == expected_user_payload);

    // 1. Neither system nor user payload exists -> defaults to system payload path
    addiction::PayloadSource src = addiction::PayloadSource::EnvOverride;
    CHECK(addiction::resolve_payload_root(&src) == sys_payload);
    CHECK(src == addiction::PayloadSource::SystemPayload);

    // 2. System payload populated (slim .deb stub), user payload absent -> system payload
    write_file(sys_payload / addiction::kRelMainExe, "MZ_SYS_STUB");
    write_file(sys_payload / addiction::kRelShippingExe, "MZ_SYS_SHIP_STUB");
    write_file(sys_payload / addiction::kRelPakFile, "SYS_PAK_STUB");
    CHECK(addiction::resolve_payload_root(&src) == sys_payload);
    CHECK(src == addiction::PayloadSource::SystemPayload);

    // 3. User payload populated -> takes precedence over slim system payload
    write_file(expected_user_payload / addiction::kRelMainExe, "MZ_USER_MAIN");
    write_file(expected_user_payload / addiction::kRelShippingExe, "MZ_USER_SHIP_RTX");
    write_file(expected_user_payload / addiction::kRelPakFile, "USER_FULL_PAK_DATA");
    CHECK(addiction::resolve_payload_root(&src) == expected_user_payload);
    CHECK(src == addiction::PayloadSource::UserPayload);

    // 4. Explicit ADDICTION_DEMO_ROOT overrides both
    {
        EnvGuard g_override("ADDICTION_DEMO_ROOT", override_payload.string());
        CHECK(addiction::resolve_payload_root(&src) == override_payload);
        CHECK(src == addiction::PayloadSource::EnvOverride);
    }

    // 5. XDG_DATA_HOME relocates resolve_user_payload_dir()
    {
        const auto custom_xdg = root / "custom_xdg_data";
        EnvGuard g_custom_xdg("XDG_DATA_HOME", custom_xdg.string());
        CHECK(addiction::resolve_user_payload_dir() ==
              custom_xdg / "addiction-demo-4.22/payload");
    }
}

void test_exe_sha256_detection() {
    // 1. Test exact production SHA-256 constants (RTX-fixed vs unpatched 2020 vs unrecognized EXE)
    {
        EnvGuard g_no_expect("ADDICTION_EXPECT_EXE_SHA256");
        EnvGuard g_no_strict("ADDICTION_STRICT_EXE");

        const auto fixed = addiction::classify_shipping_exe_sha256(
            "c58224118d821ff64de92ef975fb3a52e1a27ecd9291cd2145a1684454a9c550", 65432100,
            "/payload/Addiction_Demo-Win64-Shipping.exe");
        CHECK(fixed.ok);
        CHECK(fixed.variant == addiction::ExeVariant::AuthenticRtxFix);
        CHECK(fixed.authentic_rtx_fix_match);
        CHECK(!fixed.is_unpatched_2020_exe);
        CHECK(fixed.message.find("21") != std::string::npos);

        // Uppercase hex also normalized cleanly
        const auto unpatched = addiction::classify_shipping_exe_sha256(
            "BCBA774BC62E885F18407660D39B98029565F3C50CC4EF7144A0B728585DFF1C", 65400000,
            "/payload/Addiction_Demo-Win64-Shipping.exe");
        CHECK(!unpatched.ok);
        CHECK(unpatched.variant == addiction::ExeVariant::Unpatched2020);
        CHECK(!unpatched.authentic_rtx_fix_match);
        CHECK(unpatched.is_unpatched_2020_exe);
        CHECK(unpatched.message.find("21") != std::string::npos);
        CHECK(unpatched.message.find("UAV") != std::string::npos);
        CHECK(unpatched.message.find("RTX 40/50") != std::string::npos);

        const auto unrecognized = addiction::classify_shipping_exe_sha256(
            "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff", 16,
            "/payload/Addiction_Demo-Win64-Shipping.exe");
        CHECK(!unrecognized.ok);
        CHECK(unrecognized.variant == addiction::ExeVariant::CustomOrStub);
        CHECK(unrecognized.message.find("Unrecognized Shipping EXE") != std::string::npos);
    }

    // 2. End-to-end file hashing via verify_exe_integrity() and launch blocker without opt-in
    const std::filesystem::path root =
        std::filesystem::temp_directory_path() /
        ("addiction-ctest-exehash-" + std::to_string(::getpid()));
    std::filesystem::remove_all(root);
    struct Cleanup {
        std::filesystem::path p;
        ~Cleanup() {
            std::error_code ec;
            std::filesystem::remove_all(p, ec);
        }
    } cleanup{root};

    const auto payload = root / "payload";
    const auto bin = root / "bin";
    const auto home = root / "home";
    const auto share = root / "share";

    const std::string unknown_bytes = "MZ_UNRECOGNIZED_OR_STUB_EXE";
    const std::string custom_optin_bytes = "MZ_CUSTOM_DEV_BUILD_WITH_EXPLICIT_OPT_IN";

    write_file(root / "sample_custom.bin", custom_optin_bytes);
    const auto custom_sha = addiction::compute_file_sha256(root / "sample_custom.bin");
    CHECK(custom_sha.has_value());

    EnvGuard g_no_expect("ADDICTION_EXPECT_EXE_SHA256");
    EnvGuard g_no_strict("ADDICTION_STRICT_EXE");
    EnvGuard g_root("ADDICTION_DEMO_ROOT", payload.string());
    EnvGuard g_home("HOME", home.string());
    EnvGuard g_share("ADDICTION_DEMO_SHARE", share.string());
    EnvGuard g_path("PATH", bin.string());

    write_file(bin / "umu-run", "#!/bin/sh\nexit 0\n", true);
    write_file(payload / addiction::kRelMainExe, "MZ_LAUNCHER");
    write_file(payload / addiction::kRelShippingExe, unknown_bytes);
    write_file(payload / addiction::kRelPakFile, "PAK_DATA");

    const auto res_unknown = addiction::verify_exe_integrity();
    CHECK(!res_unknown.ok);
    CHECK(res_unknown.message.find("Unrecognized Shipping EXE") != std::string::npos);

    // Launch plan must refuse unrecognized EXE by default
    addiction::LaunchOptions opts;
    opts.dry_run = true;
    const auto blocked_plan = addiction::build_launch_plan(opts, true);
    CHECK(!blocked_plan.ok);
    CHECK(blocked_plan.error.find("Unrecognized Shipping EXE") != std::string::npos);

    // Explicit opt-in via ADDICTION_EXPECT_EXE_SHA256 succeeds (unless ADDICTION_STRICT_EXE=1)
    write_file(payload / addiction::kRelShippingExe, custom_optin_bytes);
    EnvGuard g_expect("ADDICTION_EXPECT_EXE_SHA256", *custom_sha);
    const auto res_optin = addiction::verify_exe_integrity();
    CHECK(res_optin.ok);
    CHECK(res_optin.variant == addiction::ExeVariant::CustomOrStub);
    CHECK(!res_optin.authentic_rtx_fix_match);

    const auto ok_plan = addiction::build_launch_plan(opts, true);
    CHECK(ok_plan.ok);

    EnvGuard g_strict("ADDICTION_STRICT_EXE", "1");
    CHECK(!addiction::verify_exe_integrity().ok);
}

void test_installed_slim_layout(const std::filesystem::path& cli_bin) {
    CHECK(std::filesystem::exists(cli_bin));

    const std::filesystem::path root =
        std::filesystem::temp_directory_path() /
        ("addiction-ctest-slim-" + std::to_string(::getpid()));
    std::filesystem::remove_all(root);
    struct Cleanup {
        std::filesystem::path p;
        ~Cleanup() {
            std::error_code ec;
            std::filesystem::remove_all(p, ec);
        }
    } cleanup{root};

    const auto home = root / "empty_home";
    const auto slim_sys_payload = root / "usr/lib/addiction-demo-4.22";
    const auto bin = root / "bin";
    std::filesystem::create_directories(home);
    write_file(slim_sys_payload / "README.payload.txt",
               "Slim package marker without bundled game binaries.\n");
    write_file(bin / "umu-run", "#!/bin/sh\nexit 0\n", true);

    EnvGuard g_unset_root("ADDICTION_DEMO_ROOT");
    EnvGuard g_unset_expect("ADDICTION_EXPECT_EXE_SHA256");
    EnvGuard g_unset_strict("ADDICTION_STRICT_EXE");
    EnvGuard g_sys("ADDICTION_SYSTEM_PAYLOAD_ROOT", slim_sys_payload.string());
    EnvGuard g_home("HOME", home.string());
    EnvGuard g_xdg("XDG_DATA_HOME");
    EnvGuard g_path("PATH", bin.string());

    // 1. Fresh slim install (no user payload, no stubs in /usr/lib) -> non-zero exit + import guidance
    const auto chk_txt = run_process_capture(cli_bin, {"--check"});
    CHECK(chk_txt.exit_code != 0);
    CHECK(chk_txt.stdout_text.find("Payload Status: FAILED") != std::string::npos);
    CHECK(chk_txt.stdout_text.find("--import-dir") != std::string::npos);
    CHECK(chk_txt.stdout_text.find("--import-archives") != std::string::npos);

    const auto chk_json = run_process_capture(cli_bin, {"--check", "--json"});
    CHECK(chk_json.exit_code != 0);
    CHECK(chk_json.stdout_text.find("\"ok\": false") != std::string::npos);
    CHECK(chk_json.stdout_text.find("--import-archives") != std::string::npos);

    const auto dry = run_process_capture(cli_bin, {"--dry-run"});
    CHECK(dry.exit_code != 0);
    CHECK(dry.stderr_text.find("--import-dir") != std::string::npos);

    // 2. Even if 16-byte stubs exist on disk without opt-in, --check and --dry-run must reject them
    write_file(slim_sys_payload / addiction::kRelMainExe, "MZ_STUB_MAIN_422");
    write_file(slim_sys_payload / addiction::kRelShippingExe, "MZ_STUB_SHIP_422");
    write_file(slim_sys_payload / addiction::kRelPakFile, "UE4_STUB_PAK_422_SLIM_VERIFICATION");

    const auto stub_chk = run_process_capture(cli_bin, {"--check"});
    CHECK(stub_chk.exit_code != 0);
    CHECK(stub_chk.stdout_text.find("Unrecognized Shipping EXE") != std::string::npos);

    const auto stub_dry = run_process_capture(cli_bin, {"--dry-run"});
    CHECK(stub_dry.exit_code != 0);
    CHECK(stub_dry.stderr_text.find("Unrecognized Shipping EXE") != std::string::npos);
}

void test_import_dir_and_7z_archives_and_json_and_gamescope(const std::filesystem::path& cli_bin) {
    CHECK(std::filesystem::exists(cli_bin));

    const std::filesystem::path root =
        std::filesystem::temp_directory_path() /
        ("addiction-ctest-e2e-" + std::to_string(::getpid()));
    std::filesystem::remove_all(root);
    struct Cleanup {
        std::filesystem::path p;
        ~Cleanup() {
            std::error_code ec;
            std::filesystem::remove_all(p, ec);
        }
    } cleanup{root};

    const auto home = root / "home";
    const auto sys_payload = root / "empty_sys_payload";
    const auto share = root / "share";
    const auto bin = root / "bin";
    const auto icd_dir = root / "vulkan_icd";
    const auto nv_ver = root / "nvidia_version";
    const auto steam = home / ".steam/steam";
    const auto vkd3d = root / "vkd3d-proton";

    const std::string unpatched_exe_bytes = "UNPATCHED_2020_SHIPPING_EXE_BYTES";
    const std::string patched_exe_bytes = "RTX_FIXED_422_SHIPPING_EXE_BYTES_21_BARRIERS";
    const std::string main_exe_bytes = "MAIN_WRAPPER_EXE_BYTES";
    const std::string pak_bytes = "AUTHENTIC_MOCK_UE422_WINDOWS_NO_EDITOR_PAK_PAYLOAD";

    write_file(root / "u.bin", unpatched_exe_bytes);
    write_file(root / "p.bin", patched_exe_bytes);
    const std::string unpatched_sha = *addiction::compute_file_sha256(root / "u.bin");
    const std::string patched_sha = *addiction::compute_file_sha256(root / "p.bin");

    write_file(share / "profiles/sdr/Saved/Config/WindowsNoEditor/Engine.ini", "[Core.System]\n");
    write_file(share / "profiles/hdr/Saved/Config/WindowsNoEditor/Engine.ini", "[Core.System]\n");
    write_file(icd_dir / "nvidia_icd.json",
               "{\"file_format_version\":\"1.0.0\",\"ICD\":{\"library_path\":\"libGLX_nvidia.so.0\"}}\n");
    write_file(nv_ver,
               "NVRM version: NVIDIA UNIX x86_64 Kernel Module  575.51.02  Mon Jun 01 00:00:00 UTC 2026\n");
    write_file(bin / "umu-run", "#!/bin/sh\nexit 0\n", true);
    write_file(bin / "wine64", "#!/bin/sh\nexit 0\n", true);
    write_file(steam / "steamapps/common/Proton 9.0/proton", "#!/bin/sh\nexit 0\n", true);
    write_file(vkd3d / "x64/d3d12.dll", "VKD3D_DLL");

    // Locate real 7z before narrowing PATH for runner tests
    const auto real_7z = addiction::find_7z_executable();
    CHECK(real_7z.has_value());

    EnvGuard g_unset_root("ADDICTION_DEMO_ROOT");
    EnvGuard g_sys("ADDICTION_SYSTEM_PAYLOAD_ROOT", sys_payload.string());
    EnvGuard g_share("ADDICTION_DEMO_SHARE", share.string());
    EnvGuard g_home("HOME", home.string());
    EnvGuard g_xdg("XDG_DATA_HOME");
    EnvGuard g_path("PATH", bin.string());
    EnvGuard g_7z("ADDICTION_7Z_BIN", real_7z->string());
    EnvGuard g_icd("ADDICTION_VULKAN_ICD_DIR", icd_dir.string());
    EnvGuard g_nv("ADDICTION_NVIDIA_VERSION_FILE", nv_ver.string());
    EnvGuard g_steam("ADDICTION_STEAM_ROOT", steam.string());
    EnvGuard g_vkd3d("ADDICTION_VKD3D_PROTON_DIR", vkd3d.string());
    EnvGuard g_no_expect("ADDICTION_EXPECT_EXE_SHA256");

    // 1. Test CLI --import-dir with unrecognized EXE (no opt-in) -> rejected cleanly
    const auto unpatched_src_dir = root / "unrecognized_folder/Addiction_Demo_2020";
    write_file(unpatched_src_dir / addiction::kRelMainExe, main_exe_bytes);
    write_file(unpatched_src_dir / addiction::kRelShippingExe, unpatched_exe_bytes);
    write_file(unpatched_src_dir / addiction::kRelPakFile, pak_bytes);

    const auto imp_unpatched =
        run_process_capture(cli_bin, {"--import-dir", (root / "unrecognized_folder").string()});
    CHECK(imp_unpatched.exit_code != 0);
    CHECK(imp_unpatched.stderr_text.find("Unrecognized Shipping EXE") != std::string::npos);

    // 2. Opt in to synthetic test EXE hash via ADDICTION_EXPECT_EXE_SHA256 -> --import-dir succeeds
    EnvGuard g_expect("ADDICTION_EXPECT_EXE_SHA256", patched_sha);
    const auto patched_src_dir = root / "rtx_fixed_folder";
    write_file(patched_src_dir / addiction::kRelMainExe, main_exe_bytes);
    write_file(patched_src_dir / addiction::kRelShippingExe, patched_exe_bytes);
    write_file(patched_src_dir / addiction::kRelPakFile, pak_bytes);

    const auto imp_patched =
        run_process_capture(cli_bin, {"--import-dir", patched_src_dir.string()});
    CHECK(imp_patched.exit_code == 0);
    CHECK(imp_patched.stdout_text.find("Custom Shipping EXE verified via ADDICTION_EXPECT_EXE_SHA256") !=
          std::string::npos);
    CHECK(read_text(addiction::resolve_user_payload_dir() / addiction::kRelShippingExe) ==
          patched_exe_bytes);

    // 3. Test real 7z split archive creation & CLI --import-archives extraction
    std::filesystem::remove_all(addiction::resolve_user_payload_dir());
    CHECK(!addiction::check_payload().ok);

    const auto arc1_src = root / "build_arc1/Addiction_Demo_UE4.22_RTX_Fix";
    const auto arc2_src = root / "build_arc2";
    write_file(arc1_src / addiction::kRelMainExe, main_exe_bytes);
    write_file(arc1_src / addiction::kRelShippingExe, patched_exe_bytes);
    write_file(arc1_src / "Engine/Binaries/ThirdParty/ stub.txt", "ENGINE_RUNTIME");
    write_file(arc2_src / addiction::kRelPakFile, pak_bytes);

    // Include spaces & shell metacharacters in archive path directory to verify safe fork/execve (no shell injection)
    const auto arc_dir = root / "archives with spaces & $(safe)";
    std::filesystem::create_directories(arc_dir);
    const auto exe_7z = arc_dir / "Addiction_Demo_UE4.22_RTX_Fix_EXE_Runtime.7z";
    const auto pak_7z = arc_dir / "Addiction_Demo_UE4.22_Assets_PAK.7z";

    const auto mk_arc1 =
        run_process_capture(*real_7z, {"a", "-bd", "-y", exe_7z.string(), "Addiction_Demo_UE4.22_RTX_Fix"},
                            root / "build_arc1");
    CHECK(mk_arc1.exit_code == 0);
    const auto mk_arc2 =
        run_process_capture(*real_7z, {"a", "-bd", "-y", pak_7z.string(), "Addiction_Demo"}, arc2_src);
    CHECK(mk_arc2.exit_code == 0);
    CHECK(std::filesystem::is_regular_file(exe_7z));
    CHECK(std::filesystem::is_regular_file(pak_7z));

    const auto imp_arcs = run_process_capture(
        cli_bin, {"--import-archives", exe_7z.string(), pak_7z.string(), "--json"});
    CHECK(imp_arcs.exit_code == 0);
    CHECK(imp_arcs.stdout_text.find("\"ok\": true") != std::string::npos);
    CHECK(imp_arcs.stdout_text.find("\"exe_sha256\": \"" + patched_sha + "\"") != std::string::npos);

    const auto user_payload = addiction::resolve_user_payload_dir();
    CHECK(read_text(user_payload / addiction::kRelMainExe) == main_exe_bytes);
    CHECK(read_text(user_payload / addiction::kRelShippingExe) == patched_exe_bytes);
    CHECK(read_text(user_payload / addiction::kRelPakFile) == pak_bytes);

    // 4. Test Gamescope HDR error when gamescope is NOT in PATH
    {
        addiction::LaunchOptions gs_opts;
        gs_opts.mode = addiction::ProfileMode::Hdr;
        gs_opts.gamescope_hdr = true;
        gs_opts.resolution = addiction::Resolution{3840, 2160};
        gs_opts.dry_run = true;
        const auto fail_plan = addiction::build_launch_plan(gs_opts, true);
        CHECK(!fail_plan.ok);
        CHECK(fail_plan.error.find("gamescope") != std::string::npos);

        const auto cli_gs_fail =
            run_process_capture(cli_bin, {"--dry-run", "--hdr", "--gamescope-hdr"});
        CHECK(cli_gs_fail.exit_code != 0);
        CHECK(cli_gs_fail.stderr_text.find("gamescope") != std::string::npos);
    }

    // 5. Install mock gamescope in PATH and test Gamescope HDR launch plan + CLI --dry-run
    write_file(bin / "gamescope", "#!/bin/sh\nexit 0\n", true);
    {
        addiction::LaunchOptions gs_opts;
        gs_opts.mode = addiction::ProfileMode::Hdr;
        gs_opts.gamescope_hdr = true;
        gs_opts.resolution = addiction::Resolution{3840, 2160};
        gs_opts.dry_run = true;

        const auto gs_plan = addiction::build_launch_plan(gs_opts, true);
        CHECK(gs_plan.ok);
        CHECK(gs_plan.gamescope_hdr);
        auto has_env = [&](std::string_view k, std::string_view v) {
            return std::any_of(gs_plan.env_vars.begin(), gs_plan.env_vars.end(),
                               [&](const auto& kv) { return kv.first == k && kv.second == v; });
        };
        CHECK(has_env("DXVK_HDR", "1"));
        CHECK(has_env("ENABLE_HDR_WSI", "1"));
        CHECK(has_env("VKD3D_CONFIG", "dxr11,dxr"));

        CHECK(gs_plan.argv.size() >= 10);
        CHECK(std::filesystem::path(gs_plan.argv[0]).filename() == "gamescope");
        CHECK(gs_plan.argv[1] == "--hdr-enabled");
        CHECK(gs_plan.argv[2] == "-f");
        CHECK(gs_plan.argv[3] == "-W");
        CHECK(gs_plan.argv[4] == "3840");
        CHECK(gs_plan.argv[5] == "-H");
        CHECK(gs_plan.argv[6] == "2160");
        CHECK(gs_plan.argv[7] == "--");
        CHECK(std::filesystem::path(gs_plan.argv[8]).filename() == "umu-run");

        const auto cli_gs_ok = run_process_capture(
            cli_bin, {"--dry-run", "--hdr", "--gamescope-hdr", "--res", "2560x1440"});
        CHECK(cli_gs_ok.exit_code == 0);
        CHECK(cli_gs_ok.stdout_text.find("DXVK_HDR=1") != std::string::npos);
        CHECK(cli_gs_ok.stdout_text.find("ENABLE_HDR_WSI=1") != std::string::npos);
        CHECK(cli_gs_ok.stdout_text.find("--hdr-enabled -f -W 2560 -H 1440 --") !=
              std::string::npos);
    }

    // 6. Test CLI --check --json structured output
    const auto check_json = run_process_capture(cli_bin, {"--check", "--json"});
    CHECK(check_json.exit_code == 0);
    const std::string& j = check_json.stdout_text;
    CHECK(!j.empty() && j.front() == '{');
    CHECK(j.find("\"app_name\": \"addiction-demo-4.22\"") != std::string::npos);
    CHECK(j.find("\"source\": \"user\"") != std::string::npos);
    CHECK(j.find("\"sha256\": \"" + patched_sha + "\"") != std::string::npos);
    CHECK(j.find("\"is_unpatched_2020_exe\": false") != std::string::npos);
    CHECK(j.find("\"hash_verified\": true") != std::string::npos);
    CHECK(j.find("\"version\": \"575.51.02\"") != std::string::npos);
    CHECK(j.find("\"library_path\": \"libGLX_nvidia.so.0\"") != std::string::npos);
    CHECK(j.find("\"kind\": \"umu-run\"") != std::string::npos);
    CHECK(j.find("\"kind\": \"proton\"") != std::string::npos);
    CHECK(j.find("\"kind\": \"wine64\"") != std::string::npos);
    CHECK(j.find("\"vkd3d_proton_ready\": true") != std::string::npos);
    CHECK(j.find("\"available\": true") != std::string::npos);
}

}  // namespace

int main(int argc, char** argv) {
    const std::filesystem::path self_path =
        (argc > 0 && argv[0] != nullptr) ? std::filesystem::path(argv[0]) : std::filesystem::current_path();
    const std::filesystem::path build_dir =
        self_path.has_parent_path() ? self_path.parent_path() : std::filesystem::current_path();
    const std::filesystem::path cli_bin = build_dir / "addiction-demo-4.22";

    test_wine_path_mapping();
    test_resolution_parsing();
    test_full_mock_flow();
    test_user_payload_fallback();
    test_exe_sha256_detection();
    test_installed_slim_layout(cli_bin);
    test_import_dir_and_7z_archives_and_json_and_gamescope(cli_bin);
    CHECK(addiction::run_core_self_test() == 0);
    std::cout << "[CTEST PASS] All expanded addiction-demo-4.22 C++26 tests passed\n";
    return 0;
}
