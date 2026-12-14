#include "addiction/launcher.hpp"

#include <iostream>
#include <string>
#include <string_view>

namespace {

void print_usage(std::string_view prog) {
    std::cout << "Usage: " << prog << " [OPTIONS]\n\n"
              << "Native Linux C++26 DX12/DXR launcher for Addiction Demo (UE 4.22.1 RTX Fix)\n\n"
              << "Options:\n"
              << "  --version          Print launcher version and exit\n"
              << "  --self-test        Run built-in deterministic self-tests and exit\n"
              << "  --check            Validate payload and probe Vulkan/NVIDIA/runners\n"
              << "  --verify-pak       Verify payload and check Addiction_Demo-WindowsNoEditor.pak SHA-256\n"
              << "  --dry-run          Prepare profile and print launch command + DXR env without running\n"
              << "  --hdr              Use HDR profile (SavedHDRProfile) instead of SDR (SavedProfile)\n"
              << "  --windowed         Launch in windowed mode (-windowed)\n"
              << "  --res WxH          Set output resolution (e.g. 1920x1080 or 3840x2160)\n"
              << "  --runner <path>    Override DX12/DXR runner (umu-run, proton, or wine64)\n"
              << "  --reset-profile    Reset and re-seed isolated UserDir profile from template\n"
              << "  -h, --help         Show this help message\n";
}

int run_check_report() {
    const auto payload = addiction::check_payload();
    const auto probe = addiction::probe_system();

    std::cout << "Payload Root: " << payload.root.string() << "\n";
    std::cout << "Payload Status: " << (payload.ok ? "OK" : "FAILED") << "\n";
    for (const auto& entry : payload.entries) {
        std::cout << "  - " << entry.relative_path << ": "
                  << (entry.regular_file ? "OK" : "MISSING")
                  << " (" << entry.size_bytes << " bytes)\n";
    }
    if (!payload.ok) {
        std::cout << "Payload Error: " << payload.error << "\n";
    }

    std::cout << "NVIDIA Driver (/proc/driver/nvidia/version): ";
    if (probe.nvidia_driver.detected) {
        std::cout << (probe.nvidia_driver.version.empty() ? "detected" : probe.nvidia_driver.version)
                  << " (" << probe.nvidia_driver.raw_header << ")\n";
    } else {
        std::cout << "not detected\n";
    }

    std::cout << "Vulkan ICDs (" << probe.vulkan_icds.size() << "):\n";
    for (const auto& icd : probe.vulkan_icds) {
        std::cout << "  - " << icd.filename;
        if (!icd.library_path.empty()) {
            std::cout << " -> " << icd.library_path;
        }
        if (icd.is_nvidia) {
            std::cout << " [NVIDIA]";
        }
        std::cout << "\n";
    }

    std::cout << "DX12/DXR Runners (" << probe.runners.size() << "):\n";
    for (const auto& runner : probe.runners) {
        std::cout << "  - " << runner.display_name << "\n";
    }
    if (probe.runners.empty()) {
        std::cout << "  (none detected; install umu-run, Steam Proton, or wine64 + vkd3d-proton)\n";
    }

    return payload.ok ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
    bool do_version = false;
    bool do_self_test = false;
    bool do_check = false;
    bool do_verify_pak = false;
    addiction::LaunchOptions opts;

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--version") {
            do_version = true;
        } else if (arg == "--self-test") {
            do_self_test = true;
        } else if (arg == "--check") {
            do_check = true;
        } else if (arg == "--verify-pak") {
            do_verify_pak = true;
        } else if (arg == "--dry-run") {
            opts.dry_run = true;
        } else if (arg == "--hdr") {
            opts.mode = addiction::ProfileMode::Hdr;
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
                std::cerr << "Error: invalid resolution '" << argv[i] << "', expected WxH (e.g. 1920x1080)\n";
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

    if (do_check) {
        return run_check_report();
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
