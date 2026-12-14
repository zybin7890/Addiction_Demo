#include "addiction/launcher.hpp"

#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace {

void print_usage(std::string_view prog) {
    std::cout
        << "Usage: " << prog << " [OPTIONS]\n\n"
        << "Native Linux C++26 DX12/DXR launcher for Addiction Demo (UE 4.22.1 RTX Fix)\n\n"
        << "Options:\n"
        << "  --version                           Print launcher version and exit\n"
        << "  --self-test                         Run built-in deterministic self-tests and exit\n"
        << "  --check                             Validate payload, EXE/PAK status, Vulkan/NVIDIA/runners\n"
        << "  --json                              Output structured JSON diagnostics (use with --check or --import-*)\n"
        << "  --verify-exe                        Verify Addiction_Demo-Win64-Shipping.exe RTX-fix SHA-256\n"
        << "  --verify-pak                        Verify Addiction_Demo-WindowsNoEditor.pak SHA-256\n"
        << "  --import-dir <dir>                  Import local demo folder into ~/.local/share/addiction-demo-4.22/payload\n"
        << "  --import-archives <a.7z> [b.7z...]  Extract split .7z release archives into user payload dir via 7z\n"
        << "  --dry-run                           Prepare profile and print launch command + DXR env without running\n"
        << "  --hdr                               Use HDR profile (SavedHDRProfile) instead of SDR (SavedProfile)\n"
        << "  --gamescope-hdr                     Enable Gamescope Wayland HDR wrapper + DXVK_HDR=1 / ENABLE_HDR_WSI=1\n"
        << "  --windowed                          Launch in windowed mode (-windowed)\n"
        << "  --res WxH                           Set output resolution (e.g. 1920x1080 or 3840x2160)\n"
        << "  --runner <path>                     Override DX12/DXR runner (umu-run, proton, or wine64)\n"
        << "  --reset-profile                     Reset and re-seed isolated UserDir profile from template\n"
        << "  -h, --help                          Show this help message\n";
}

std::string_view source_label(addiction::PayloadSource src) {
    switch (src) {
        case addiction::PayloadSource::EnvOverride: return "ADDICTION_DEMO_ROOT";
        case addiction::PayloadSource::UserPayload: return "user payload";
        case addiction::PayloadSource::SystemPayload: return "system payload";
    }
    return "system payload";
}

int run_check_report(bool as_json, bool hash_large_pak) {
    const auto diag = addiction::collect_diagnostics(hash_large_pak);
    if (as_json) {
        std::cout << addiction::format_diagnostics_json(diag);
        return (diag.payload.ok && diag.exe.ok && diag.pak.ok) ? 0 : 1;
    }

    std::cout << "Payload Root: " << diag.active_payload_root.string()
              << " [" << source_label(diag.payload_source) << "]\n";
    std::cout << "User Payload Dir: " << diag.user_payload_dir.string() << "\n";
    std::cout << "Payload Status: " << (diag.payload.ok ? "OK" : "FAILED") << "\n";
    for (const auto& entry : diag.payload.entries) {
        std::cout << "  - " << entry.relative_path << ": "
                  << (entry.regular_file ? "OK" : "MISSING")
                  << " (" << entry.size_bytes << " bytes)\n";
    }
    if (!diag.payload.ok) {
        std::cout << "Payload Error: " << diag.payload.error << "\n";
    }

    std::cout << "Shipping EXE Integrity: " << (diag.exe.ok ? "OK" : "FAILED") << "\n";
    if (!diag.exe.sha256_hex.empty()) {
        std::cout << "  - SHA-256: " << diag.exe.sha256_hex << "\n";
    }
    std::cout << "  - Detail:  " << diag.exe.message << "\n";

    std::cout << "Pak Integrity: " << (diag.pak.ok ? "OK" : "FAILED")
              << " (" << diag.pak.size_bytes << " bytes)\n";
    if (!diag.pak.sha256_hex.empty()) {
        std::cout << "  - SHA-256: " << diag.pak.sha256_hex << "\n";
    }
    std::cout << "  - Detail:  " << diag.pak.message << "\n";

    std::cout << "NVIDIA Driver (/proc/driver/nvidia/version): ";
    if (diag.system.nvidia_driver.detected) {
        std::cout << (diag.system.nvidia_driver.version.empty()
                          ? "detected"
                          : diag.system.nvidia_driver.version)
                  << " (" << diag.system.nvidia_driver.raw_header << ")\n";
    } else {
        std::cout << "not detected\n";
    }

    std::cout << "Vulkan ICDs (" << diag.system.vulkan_icds.size() << "):\n";
    for (const auto& icd : diag.system.vulkan_icds) {
        std::cout << "  - " << icd.filename;
        if (!icd.library_path.empty()) {
            std::cout << " -> " << icd.library_path;
        }
        if (icd.is_nvidia) {
            std::cout << " [NVIDIA]";
        }
        std::cout << "\n";
    }

    std::cout << "DX12/DXR Runners (" << diag.system.runners.size() << "):\n";
    for (const auto& runner : diag.system.runners) {
        std::cout << "  - " << runner.display_name << "\n";
    }
    if (diag.system.runners.empty()) {
        std::cout << "  (none detected; install umu-run, Steam Proton, or wine64 + vkd3d-proton)\n";
    }
    std::cout << "VKD3D-Proton Ready: " << (diag.vkd3d_proton_ready ? "yes" : "no") << "\n";
    std::cout << "Gamescope HDR:      "
              << (diag.gamescope_available ? diag.gamescope_executable.string() : "not detected")
              << "\n";

    return (diag.payload.ok && diag.exe.ok && diag.pak.ok) ? 0 : 1;
}

int print_import_outcome(const addiction::ImportResult& res, bool as_json) {
    if (as_json) {
        std::cout << addiction::format_import_result_json(res);
    } else {
        std::ostream& out = res.ok ? std::cout : std::cerr;
        out << "Import Target:  " << res.destination_root.string() << "\n"
            << "Files Imported: " << res.files_imported << "\n"
            << "Layout Check:   " << (res.payload_check.ok ? "OK" : "INCOMPLETE") << "\n"
            << "Shipping EXE:   " << (res.exe_verify.ok ? "OK" : "FAILED")
            << (res.exe_verify.sha256_hex.empty() ? "" : (" (" + res.exe_verify.sha256_hex + ")"))
            << "\n"
            << "Status:         " << res.message << "\n";
    }
    return res.ok ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
    bool do_version = false;
    bool do_self_test = false;
    bool do_check = false;
    bool do_json = false;
    bool do_verify_exe = false;
    bool do_verify_pak = false;
    std::optional<std::filesystem::path> import_dir;
    std::vector<std::filesystem::path> import_archives;
    addiction::LaunchOptions opts;

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--version") {
            do_version = true;
        } else if (arg == "--self-test") {
            do_self_test = true;
        } else if (arg == "--check") {
            do_check = true;
        } else if (arg == "--json") {
            do_json = true;
        } else if (arg == "--verify-exe") {
            do_verify_exe = true;
        } else if (arg == "--verify-pak") {
            do_verify_pak = true;
        } else if (arg == "--import-dir") {
            if (i + 1 >= argc) {
                std::cerr << "Error: --import-dir requires a directory argument\n";
                return 2;
            }
            import_dir = std::filesystem::path(argv[++i]);
        } else if (arg == "--import-archives") {
            if (i + 1 >= argc || std::string_view(argv[i + 1]).starts_with("--")) {
                std::cerr << "Error: --import-archives requires at least one .7z archive path\n";
                return 2;
            }
            import_archives.emplace_back(argv[++i]);
            while (i + 1 < argc && !std::string_view(argv[i + 1]).starts_with("-")) {
                import_archives.emplace_back(argv[++i]);
            }
        } else if (arg == "--dry-run") {
            opts.dry_run = true;
        } else if (arg == "--hdr") {
            opts.mode = addiction::ProfileMode::Hdr;
        } else if (arg == "--gamescope-hdr") {
            opts.mode = addiction::ProfileMode::Hdr;
            opts.gamescope_hdr = true;
        } else if (arg == "--windowed") {
            opts.windowed = true;
        } else if (arg == "--reset-profile") {
            opts.reset_profile = true;
        } else if (arg == "--res") {
            if (i + 1 >= argc) {
                std::cerr << "Error: --res requires WxH argument\n";
                return 2;
            }
            const auto parsed = addiction::parse_resolution(argv[++i]);
            if (!parsed) {
                std::cerr << "Error: invalid resolution '" << argv[i]
                          << "', expected WxH (e.g. 1920x1080)\n";
                return 2;
            }
            opts.resolution = *parsed;
        } else if (arg == "--runner") {
            if (i + 1 >= argc) {
                std::cerr << "Error: --runner requires a path argument\n";
                return 2;
            }
            opts.custom_runner = std::filesystem::path(argv[++i]);
        } else if (arg == "-h" || arg == "--help") {
            print_usage(argv[0]);
            return 0;
        } else {
            std::cerr << "Error: unknown option '" << arg << "'\n";
            print_usage(argv[0]);
            return 2;
        }
    }

    if (do_version) {
        std::cout << addiction::kAppName << " " << addiction::kAppVersion << "\n";
        return 0;
    }

    if (do_self_test) {
        std::string report;
        const int rc = addiction::run_core_self_test(&report);
        std::cout << report;
        return rc;
    }

    if (import_dir.has_value()) {
        auto progress = [do_json](double frac, std::string_view status) {
            if (!do_json && frac < 1.0) {
                std::cout << "[" << static_cast<int>(frac * 100.0) << "%] " << status << "\n";
            }
        };
        const auto res = addiction::import_payload_directory(
            *import_dir, addiction::resolve_user_payload_dir(), progress);
        return print_import_outcome(res, do_json);
    }

    if (!import_archives.empty()) {
        auto progress = [do_json](double frac, std::string_view status) {
            if (!do_json && frac < 1.0) {
                std::cout << "[" << static_cast<int>(frac * 100.0) << "%] " << status << "\n";
            }
        };
        const auto res = addiction::import_payload_archives(
            import_archives, addiction::resolve_user_payload_dir(), progress);
        return print_import_outcome(res, do_json);
    }

    if (do_check || do_json) {
        return run_check_report(do_json, do_verify_pak);
    }

    if (do_verify_exe) {
        const auto exe = addiction::verify_exe_integrity();
        std::cout << "EXE Path:   " << exe.exe_path.string() << "\n"
                  << "EXE Size:   " << exe.size_bytes << " bytes\n"
                  << "EXE SHA256: " << exe.sha256_hex << "\n"
                  << "Status:     " << exe.message << "\n";
        return exe.ok ? 0 : 1;
    }

    if (do_verify_pak) {
        const auto payload = addiction::check_payload();
        if (!payload.ok) {
            std::cerr << "Payload check failed: " << payload.error << "\n";
            return 1;
        }
        const auto pak = addiction::verify_pak_integrity();
        std::cout << "Pak Path:   " << pak.pak_path.string() << "\n"
                  << "Pak Size:   " << pak.size_bytes << " bytes\n"
                  << "Pak SHA256: " << pak.sha256_hex << "\n"
                  << "Status:     " << pak.message << "\n";
        return pak.ok ? 0 : 1;
    }

    const auto plan = addiction::build_launch_plan(opts, true);
    if (!plan.ok) {
        std::cerr << "Launch preparation failed: " << plan.error << "\n";
        return 1;
    }

    if (opts.dry_run) {
        std::cout << addiction::format_launch_plan(plan);
        return 0;
    }

    std::string exec_err;
    const int rc = addiction::execute_launch_plan(plan, &exec_err);
    if (rc < 0) {
        std::cerr << "Execution failed: " << exec_err << "\n";
        return 1;
    }
    return rc;
}
