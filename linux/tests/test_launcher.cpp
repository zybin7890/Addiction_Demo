#include "addiction/launcher.hpp"

#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>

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

    // 1. Payload integrity & pak hash
    const auto pcheck = addiction::check_payload();
    CHECK(pcheck.ok);
    const auto pak = addiction::verify_pak_integrity();
    CHECK(pak.ok);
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

    // Write a user marker file, then reset_profile=true should wipe and re-seed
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

}  // namespace

int main() {
    test_wine_path_mapping();
    test_resolution_parsing();
    test_full_mock_flow();
    CHECK(addiction::run_core_self_test() == 0);
    std::cout << "[CTEST PASS] All addiction-demo-4.22 C++26 tests passed\n";
    return 0;
}
