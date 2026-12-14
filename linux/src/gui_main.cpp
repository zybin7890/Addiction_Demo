#include "addiction/launcher.hpp"

#include <gtk/gtk.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

constexpr const char* kDarkRtxCss = R"CSS(
window, dialog {
    background-color: #0b0f14;
    color: #e6edf3;
    font-family: "Inter", "Noto Sans", "DejaVu Sans", sans-serif;
}

.header-banner {
    background: linear-gradient(135deg, #101822 0%, #162218 100%);
    border: 1px solid #263545;
    border-radius: 10px;
    padding: 14px 18px;
}

.title-label {
    font-size: 18px;
    font-weight: 700;
    color: #f0f6fc;
}

.subtitle-label {
    font-size: 12px;
    color: #76b900;
    font-weight: 600;
}

.rtx-card {
    background-color: #111821;
    border: 1px solid #222e3d;
    border-radius: 8px;
    padding: 12px 14px;
}

.card-title {
    font-size: 13px;
    font-weight: 700;
    color: #58a6ff;
    margin-bottom: 6px;
}

.mono-label {
    font-family: "JetBrains Mono", "DejaVu Sans Mono", monospace;
    font-size: 11px;
    color: #b7c5d3;
}

.status-ok {
    color: #76b900;
    font-weight: 700;
}

.status-warn {
    color: #f0b429;
    font-weight: 700;
}

.status-err {
    color: #f85149;
    font-weight: 700;
}

.hotkey-badge {
    background-color: #182330;
    border: 1px solid #2f455c;
    border-radius: 5px;
    padding: 4px 8px;
    color: #d2e3f3;
    font-size: 12px;
}

progressbar trough {
    background-color: #0e141c;
    border: 1px solid #263545;
    border-radius: 5px;
    min-height: 10px;
}

progressbar progress {
    background-color: #76b900;
    border-radius: 5px;
    min-height: 10px;
}

button {
    background-image: none;
    background-color: #1a2430;
    color: #e6edf3;
    border: 1px solid #304154;
    border-radius: 6px;
    padding: 6px 12px;
    font-weight: 600;
}

button:hover {
    background-color: #243344;
    border-color: #4f6b88;
}

button.launch-btn {
    background-color: #76b900;
    color: #081004;
    border-color: #8fd414;
    font-weight: 800;
    padding: 8px 18px;
}

button.launch-btn:hover {
    background-color: #88d108;
}

entry, combobox button {
    background-color: #0e141c;
    color: #e6edf3;
    border: 1px solid #2d3c4e;
    border-radius: 5px;
}
)CSS";

struct StatusBadge {
    std::string text;
    std::string css_class;
};

std::optional<addiction::Resolution> resolution_for_combo_index(int idx) {
    switch (idx) {
        case 1: return addiction::Resolution{1920, 1080};
        case 2: return addiction::Resolution{2560, 1440};
        case 3: return addiction::Resolution{3840, 2160};
        default: return std::nullopt;
    }
}

std::string format_dxr_env_preview(bool gamescope_hdr) {
    std::string text =
        "DXR Env: VKD3D_CONFIG=dxr11,dxr  PROTON_ENABLE_NVAPI=1  DXVK_NVAPI_ALLOW_OTHER_DRIVERS=1";
    if (gamescope_hdr) {
        text += "  DXVK_HDR=1  ENABLE_HDR_WSI=1  [gamescope --hdr-enabled]";
    }
    return text;
}

StatusBadge format_exe_badge(const addiction::ExeVerifyResult& exe) {
    switch (exe.variant) {
        case addiction::ExeVariant::AuthenticRtxFix:
            return {"VERIFIED — Authentic RTX Fix (21 UAV DXR barriers, SHA-256 " +
                        exe.sha256_hex.substr(0, 12) + "...)",
                    "status-ok"};
        case addiction::ExeVariant::Unpatched2020:
            return {"UNPATCHED 2020 EXE — Missing 21 UAV DXR barriers (RTX 40/50 NaN/blowout bug!)",
                    "status-err"};
        case addiction::ExeVariant::CustomOrStub:
            if (exe.ok) {
                const std::string short_sha =
                    exe.sha256_hex.size() >= 12 ? exe.sha256_hex.substr(0, 12) : exe.sha256_hex;
                return {"Custom / Slim Stub EXE (" + std::to_string(exe.size_bytes) +
                            " bytes, SHA-256 " + short_sha + "...)",
                        "status-warn"};
            }
            return {"EXE Verification Failed: " + exe.message, "status-err"};
        case addiction::ExeVariant::MissingOrError:
            return {"MISSING — Import demo folder or .7z archives", "status-err"};
    }
    return {"Unknown EXE status", "status-err"};
}

StatusBadge format_pak_badge(const addiction::PakVerifyResult& pak) {
    if (!pak.ok) {
        return {pak.message.empty() ? "Missing or unreadable" : pak.message, "status-err"};
    }
    const double gib = static_cast<double>(pak.size_bytes) / (1024.0 * 1024.0 * 1024.0);
    std::ostringstream oss;
    oss.precision(2);
    oss << std::fixed;
    if (pak.authentic_hash_match) {
        oss << "VERIFIED — Authentic 4.22.1 PAK (" << gib << " GiB, SHA-256 "
            << pak.sha256_hex.substr(0, 12) << "...)";
        return {oss.str(), "status-ok"};
    }
    if (pak.is_authentic_size) {
        oss << "Authentic 4.22.1 size (" << gib << " GiB) — Click Verify for full SHA-256";
        return {oss.str(), "status-ok"};
    }
    const std::string short_sha =
        pak.sha256_hex.size() >= 12 ? ("SHA-256 " + pak.sha256_hex.substr(0, 12) + "...") : "unhashed";
    oss << "Custom / Slim Stub PAK (" << pak.size_bytes << " bytes, " << short_sha << ")";
    return {oss.str(), "status-warn"};
}

int run_headless_ui_logic_checks(std::string* out_err) {
    const auto authentic_exe =
        addiction::classify_shipping_exe_sha256(addiction::kAuthenticShippingExeSha256, 65000000);
    const auto b_auth = format_exe_badge(authentic_exe);
    if (b_auth.css_class != "status-ok" || b_auth.text.find("VERIFIED") == std::string::npos) {
        if (out_err) *out_err = "Authentic EXE badge formatting mismatch";
        return 1;
    }

    const auto unpatched_exe = addiction::classify_shipping_exe_sha256(
        addiction::kUnpatched2020ShippingExeSha256, 65000000);
    const auto b_unpatched = format_exe_badge(unpatched_exe);
    if (b_unpatched.css_class != "status-err" ||
        b_unpatched.text.find("UNPATCHED 2020") == std::string::npos) {
        if (out_err) *out_err = "Unpatched 2020 EXE badge formatting mismatch";
        return 1;
    }

    addiction::PakVerifyResult authentic_pak;
    authentic_pak.ok = true;
    authentic_pak.size_bytes = addiction::kAuthenticPakSize;
    authentic_pak.is_authentic_size = true;
    authentic_pak.hash_verified = true;
    authentic_pak.authentic_hash_match = true;
    authentic_pak.sha256_hex = std::string(addiction::kAuthenticPakSha256);
    const auto b_pak = format_pak_badge(authentic_pak);
    if (b_pak.css_class != "status-ok" || b_pak.text.find("VERIFIED") == std::string::npos) {
        if (out_err) *out_err = "Authentic PAK badge formatting mismatch";
        return 1;
    }

    const std::string hdr_env = format_dxr_env_preview(true);
    if (hdr_env.find("DXVK_HDR=1") == std::string::npos ||
        hdr_env.find("ENABLE_HDR_WSI=1") == std::string::npos) {
        if (out_err) *out_err = "Gamescope HDR env preview mismatch";
        return 1;
    }

    const auto r4k = resolution_for_combo_index(3);
    if (!r4k || r4k->width != 3840 || r4k->height != 2160) {
        if (out_err) *out_err = "Resolution combo index mapping mismatch";
        return 1;
    }
    return 0;
}

struct LauncherGui {
    GtkWidget* window = nullptr;
    GtkWidget* sdr_radio = nullptr;
    GtkWidget* hdr_radio = nullptr;
    GtkWidget* res_combo = nullptr;
    GtkWidget* windowed_check = nullptr;
    GtkWidget* gamescope_hdr_check = nullptr;
    GtkWidget* runner_combo = nullptr;
    GtkWidget* custom_runner_entry = nullptr;
    GtkWidget* browse_runner_btn = nullptr;
    GtkWidget* refresh_btn = nullptr;

    GtkWidget* payload_status_lbl = nullptr;
    GtkWidget* exe_status_lbl = nullptr;
    GtkWidget* pak_status_lbl = nullptr;
    GtkWidget* vulkan_status_lbl = nullptr;
    GtkWidget* nvidia_status_lbl = nullptr;
    GtkWidget* userdir_lbl = nullptr;
    GtkWidget* env_preview_lbl = nullptr;
    GtkWidget* progress_bar = nullptr;
    GtkWidget* action_status_lbl = nullptr;

    GtkWidget* import_dir_btn = nullptr;
    GtkWidget* import_archives_btn = nullptr;
    GtkWidget* verify_btn = nullptr;
    GtkWidget* reset_btn = nullptr;
    GtkWidget* dry_run_btn = nullptr;
    GtkWidget* launch_btn = nullptr;

    std::vector<addiction::RunnerCandidate> detected_runners;
    std::atomic<bool> worker_busy{false};
    std::atomic<bool> closing{false};
    std::thread worker_thread;

    ~LauncherGui() {
        closing.store(true);
        if (worker_thread.joinable()) {
            worker_thread.join();
        }
    }
};

addiction::ProfileMode current_mode(const LauncherGui* gui) {
    if (gui->hdr_radio && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(gui->hdr_radio))) {
        return addiction::ProfileMode::Hdr;
    }
    return addiction::ProfileMode::Sdr;
}

std::optional<addiction::Resolution> current_resolution(const LauncherGui* gui) {
    return resolution_for_combo_index(gtk_combo_box_get_active(GTK_COMBO_BOX(gui->res_combo)));
}

addiction::LaunchOptions collect_options(const LauncherGui* gui, bool dry_run = false) {
    addiction::LaunchOptions opts;
    opts.mode = current_mode(gui);
    opts.windowed = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(gui->windowed_check)) != FALSE;
    opts.gamescope_hdr =
        gui->gamescope_hdr_check &&
        gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(gui->gamescope_hdr_check)) != FALSE;
    opts.resolution = current_resolution(gui);
    opts.dry_run = dry_run;

    const char* custom_txt = gtk_entry_get_text(GTK_ENTRY(gui->custom_runner_entry));
    if (custom_txt != nullptr && *custom_txt != '\0') {
        opts.custom_runner = std::filesystem::path(custom_txt);
    } else {
        const int idx = gtk_combo_box_get_active(GTK_COMBO_BOX(gui->runner_combo));
        if (idx >= 0 && static_cast<std::size_t>(idx) < gui->detected_runners.size()) {
            opts.custom_runner = gui->detected_runners[static_cast<std::size_t>(idx)].executable;
        }
    }
    return opts;
}

void set_status_markup(GtkWidget* label, const std::string& text, const char* css_class) {
    auto* ctx = gtk_widget_get_style_context(label);
    gtk_style_context_remove_class(ctx, "status-ok");
    gtk_style_context_remove_class(ctx, "status-warn");
    gtk_style_context_remove_class(ctx, "status-err");
    if (css_class != nullptr && *css_class != '\0') {
        gtk_style_context_add_class(ctx, css_class);
    }
    gtk_label_set_text(GTK_LABEL(label), text.c_str());
}

void set_action_buttons_sensitive(LauncherGui* gui, gboolean sensitive) {
    gtk_widget_set_sensitive(gui->import_dir_btn, sensitive);
    gtk_widget_set_sensitive(gui->import_archives_btn, sensitive);
    gtk_widget_set_sensitive(gui->verify_btn, sensitive);
    gtk_widget_set_sensitive(gui->launch_btn, sensitive);
}

void refresh_status(LauncherGui* gui) {
    const auto diag = addiction::collect_diagnostics(false);

    const char* src_tag = "[System]";
    if (diag.payload_source == addiction::PayloadSource::UserPayload) {
        src_tag = "[User]";
    } else if (diag.payload_source == addiction::PayloadSource::EnvOverride) {
        src_tag = "[Env]";
    }

    if (diag.payload.ok) {
        set_status_markup(gui->payload_status_lbl,
                          std::string("OK ") + src_tag + " (" +
                              diag.active_payload_root.string() + ")",
                          "status-ok");
    } else {
        set_status_markup(gui->payload_status_lbl,
                          std::string("INCOMPLETE ") + src_tag + ": " + diag.payload.error,
                          "status-err");
    }

    const auto exe_badge = format_exe_badge(diag.exe);
    set_status_markup(gui->exe_status_lbl, exe_badge.text, exe_badge.css_class.c_str());

    const auto pak_badge = format_pak_badge(diag.pak);
    set_status_markup(gui->pak_status_lbl, pak_badge.text, pak_badge.css_class.c_str());

    if (diag.system.nvidia_driver.detected) {
        const std::string ver = diag.system.nvidia_driver.version.empty()
                                    ? "Detected"
                                    : diag.system.nvidia_driver.version;
        set_status_markup(gui->nvidia_status_lbl, ver, "status-ok");
    } else {
        set_status_markup(gui->nvidia_status_lbl,
                          "Not detected (/proc/driver/nvidia/version)", "status-warn");
    }

    if (diag.system.vulkan_icds.empty()) {
        set_status_markup(gui->vulkan_status_lbl,
                          "No ICD JSON found in /usr/share/vulkan/icd.d", "status-warn");
    } else {
        std::ostringstream voss;
        bool has_nv = false;
        for (std::size_t i = 0; i < diag.system.vulkan_icds.size(); ++i) {
            if (i > 0) voss << ", ";
            voss << diag.system.vulkan_icds[i].filename;
            if (diag.system.vulkan_icds[i].is_nvidia) has_nv = true;
        }
        voss << (diag.vkd3d_proton_ready ? "  [VKD3D-Proton Ready]" : "  [VKD3D-Proton Missing]");
        if (diag.gamescope_available) {
            voss << "  [Gamescope OK]";
        }
        set_status_markup(gui->vulkan_status_lbl, voss.str(),
                          (has_nv && diag.vkd3d_proton_ready) ? "status-ok" : "status-warn");
    }

    gui->detected_runners = diag.system.runners;
    gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(gui->runner_combo));
    if (gui->detected_runners.empty()) {
        gtk_combo_box_text_append_text(
            GTK_COMBO_BOX_TEXT(gui->runner_combo),
            "No DX12/DXR runner auto-detected (use Browse or install umu-run/Proton)");
        gtk_combo_box_set_active(GTK_COMBO_BOX(gui->runner_combo), 0);
    } else {
        for (const auto& r : gui->detected_runners) {
            gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(gui->runner_combo),
                                           r.display_name.c_str());
        }
        gtk_combo_box_set_active(GTK_COMBO_BOX(gui->runner_combo), 0);
    }

    const auto profile_dir = addiction::resolve_profile_dir(current_mode(gui));
    const std::string wine_z = addiction::linux_path_to_wine_z(profile_dir);
    gtk_label_set_text(GTK_LABEL(gui->userdir_lbl), wine_z.c_str());
}

void on_mode_toggled(GtkToggleButton*, gpointer user_data) {
    auto* gui = static_cast<LauncherGui*>(user_data);
    const auto profile_dir = addiction::resolve_profile_dir(current_mode(gui));
    gtk_label_set_text(GTK_LABEL(gui->userdir_lbl),
                       addiction::linux_path_to_wine_z(profile_dir).c_str());
}

void on_gamescope_hdr_toggled(GtkToggleButton* toggle, gpointer user_data) {
    auto* gui = static_cast<LauncherGui*>(user_data);
    const bool enabled = gtk_toggle_button_get_active(toggle) != FALSE;
    const std::string preview = format_dxr_env_preview(enabled);
    gtk_label_set_text(GTK_LABEL(gui->env_preview_lbl), preview.c_str());
}

void on_refresh_clicked(GtkButton*, gpointer user_data) {
    auto* gui = static_cast<LauncherGui*>(user_data);
    refresh_status(gui);
    gtk_label_set_text(GTK_LABEL(gui->action_status_lbl), "System & payload probe refreshed.");
}

void on_browse_runner_clicked(GtkButton*, gpointer user_data) {
    auto* gui = static_cast<LauncherGui*>(user_data);
    GtkWidget* dlg = gtk_file_chooser_dialog_new(
        "Select DX12/DXR Runner Executable (umu-run / proton / wine64)",
        GTK_WINDOW(gui->window),
        GTK_FILE_CHOOSER_ACTION_OPEN,
        "_Cancel", GTK_RESPONSE_CANCEL,
        "_Select", GTK_RESPONSE_ACCEPT,
        nullptr);
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        char* filename = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dlg));
        if (filename != nullptr) {
            gtk_entry_set_text(GTK_ENTRY(gui->custom_runner_entry), filename);
            g_free(filename);
        }
    }
    gtk_widget_destroy(dlg);
}

void on_reset_profile_clicked(GtkButton*, gpointer user_data) {
    auto* gui = static_cast<LauncherGui*>(user_data);
    std::filesystem::path dir;
    std::string err;
    const auto mode = current_mode(gui);
    if (addiction::prepare_profile(mode, true, false, std::nullopt, &dir, &err)) {
        set_status_markup(gui->action_status_lbl,
                          "Profile reset and seeded: " + dir.string(), "status-ok");
    } else {
        set_status_markup(gui->action_status_lbl, "Profile reset failed: " + err, "status-err");
    }
}

void on_dry_run_clicked(GtkButton*, gpointer user_data) {
    auto* gui = static_cast<LauncherGui*>(user_data);
    const auto opts = collect_options(gui, true);
    const auto plan = addiction::build_launch_plan(opts, true);
    std::string msg = plan.ok ? addiction::format_launch_plan(plan) : ("Error: " + plan.error);

    GtkWidget* dlg = gtk_message_dialog_new(
        GTK_WINDOW(gui->window),
        GTK_DIALOG_MODAL,
        plan.ok ? GTK_MESSAGE_INFO : GTK_MESSAGE_ERROR,
        GTK_BUTTONS_CLOSE,
        "%s",
        plan.ok ? "Dry-Run Launch Plan" : "Dry-Run Failed");
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dlg), "%s", msg.c_str());
    gtk_dialog_run(GTK_DIALOG(dlg));
    gtk_widget_destroy(dlg);
}

struct WorkerProgressPayload {
    LauncherGui* gui;
    double fraction;
    std::string status;
};

struct WorkerDonePayload {
    LauncherGui* gui;
    bool ok;
    bool refresh_ui;
    std::optional<addiction::ExeVerifyResult> exe_res;
    std::optional<addiction::PakVerifyResult> pak_res;
    std::string message;
};

gboolean idle_update_progress(gpointer data) {
    std::unique_ptr<WorkerProgressPayload> p(static_cast<WorkerProgressPayload*>(data));
    if (!p->gui->closing.load()) {
        gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(p->gui->progress_bar),
                                      std::clamp(p->fraction, 0.0, 1.0));
        set_status_markup(p->gui->action_status_lbl, p->status, "status-warn");
    }
    return G_SOURCE_REMOVE;
}

gboolean idle_finish_worker(gpointer data) {
    std::unique_ptr<WorkerDonePayload> payload(static_cast<WorkerDonePayload*>(data));
    if (!payload->gui->closing.load()) {
        if (payload->refresh_ui) {
            refresh_status(payload->gui);
        }
        if (payload->exe_res.has_value()) {
            const auto eb = format_exe_badge(*payload->exe_res);
            set_status_markup(payload->gui->exe_status_lbl, eb.text, eb.css_class.c_str());
        }
        if (payload->pak_res.has_value()) {
            const auto pb = format_pak_badge(*payload->pak_res);
            set_status_markup(payload->gui->pak_status_lbl, pb.text, pb.css_class.c_str());
        }
        gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(payload->gui->progress_bar),
                                      payload->ok ? 1.0 : 0.0);
        set_status_markup(payload->gui->action_status_lbl, payload->message,
                          payload->ok ? "status-ok" : "status-err");
        set_action_buttons_sensitive(payload->gui, TRUE);
    }
    payload->gui->worker_busy.store(false);
    return G_SOURCE_REMOVE;
}

void on_import_dir_clicked(GtkButton*, gpointer user_data) {
    auto* gui = static_cast<LauncherGui*>(user_data);
    if (gui->worker_busy.load()) {
        return;
    }

    GtkWidget* dlg = gtk_file_chooser_dialog_new(
        "Select Local Addiction Demo Folder to Import",
        GTK_WINDOW(gui->window),
        GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER,
        "_Cancel", GTK_RESPONSE_CANCEL,
        "_Import Folder", GTK_RESPONSE_ACCEPT,
        nullptr);

    std::optional<std::filesystem::path> chosen_dir;
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        char* folder = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dlg));
        if (folder != nullptr) {
            chosen_dir = std::filesystem::path(folder);
            g_free(folder);
        }
    }
    gtk_widget_destroy(dlg);

    if (!chosen_dir.has_value()) {
        return;
    }
    if (gui->worker_busy.exchange(true)) {
        return;
    }
    if (gui->worker_thread.joinable()) {
        gui->worker_thread.join();
    }

    set_action_buttons_sensitive(gui, FALSE);
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(gui->progress_bar), 0.05);
    set_status_markup(gui->action_status_lbl,
                      "Importing demo directory into " +
                          addiction::resolve_user_payload_dir().string() + "...",
                      "status-warn");

    const std::filesystem::path src = *chosen_dir;
    gui->worker_thread = std::thread([gui, src]() {
        auto progress = [gui](double frac, std::string_view status) {
            g_idle_add(idle_update_progress,
                       new WorkerProgressPayload{gui, frac, std::string(status)});
        };
        const auto res = addiction::import_payload_directory(
            src, addiction::resolve_user_payload_dir(), progress);
        auto* done = new WorkerDonePayload{
            gui, res.ok, true, res.exe_verify, std::nullopt, res.message};
        g_idle_add(idle_finish_worker, done);
    });
}

void on_import_archives_clicked(GtkButton*, gpointer user_data) {
    auto* gui = static_cast<LauncherGui*>(user_data);
    if (gui->worker_busy.load()) {
        return;
    }

    GtkWidget* dlg = gtk_file_chooser_dialog_new(
        "Select Split .7z Release Archives (EXE_Runtime.7z and/or Assets_PAK.7z)",
        GTK_WINDOW(gui->window),
        GTK_FILE_CHOOSER_ACTION_OPEN,
        "_Cancel", GTK_RESPONSE_CANCEL,
        "_Import .7z", GTK_RESPONSE_ACCEPT,
        nullptr);
    gtk_file_chooser_set_select_multiple(GTK_FILE_CHOOSER(dlg), TRUE);

    GtkFileFilter* filter_7z = gtk_file_filter_new();
    gtk_file_filter_set_name(filter_7z, "7-Zip Archives (*.7z)");
    gtk_file_filter_add_pattern(filter_7z, "*.7z");
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dlg), filter_7z);

    GtkFileFilter* filter_all = gtk_file_filter_new();
    gtk_file_filter_set_name(filter_all, "All Files");
    gtk_file_filter_add_pattern(filter_all, "*");
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dlg), filter_all);

    std::vector<std::filesystem::path> archives;
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        GSList* list = gtk_file_chooser_get_filenames(GTK_FILE_CHOOSER(dlg));
        for (GSList* cur = list; cur != nullptr; cur = cur->next) {
            char* fn = static_cast<char*>(cur->data);
            if (fn != nullptr) {
                archives.emplace_back(fn);
                g_free(fn);
            }
        }
        g_slist_free(list);
    }
    gtk_widget_destroy(dlg);

    if (archives.empty()) {
        return;
    }
    if (gui->worker_busy.exchange(true)) {
        return;
    }
    if (gui->worker_thread.joinable()) {
        gui->worker_thread.join();
    }

    set_action_buttons_sensitive(gui, FALSE);
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(gui->progress_bar), 0.05);
    set_status_markup(gui->action_status_lbl,
                      "Extracting " + std::to_string(archives.size()) +
                          " .7z archive(s) via 7z...",
                      "status-warn");

    gui->worker_thread = std::thread([gui, archives]() {
        auto progress = [gui](double frac, std::string_view status) {
            g_idle_add(idle_update_progress,
                       new WorkerProgressPayload{gui, frac, std::string(status)});
        };
        const auto res = addiction::import_payload_archives(
            archives, addiction::resolve_user_payload_dir(), progress);
        auto* done = new WorkerDonePayload{
            gui, res.ok, true, res.exe_verify, std::nullopt, res.message};
        g_idle_add(idle_finish_worker, done);
    });
}

void on_verify_integrity_clicked(GtkButton*, gpointer user_data) {
    auto* gui = static_cast<LauncherGui*>(user_data);
    if (gui->worker_busy.exchange(true)) {
        return;
    }
    if (gui->worker_thread.joinable()) {
        gui->worker_thread.join();
    }
    set_action_buttons_sensitive(gui, FALSE);
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(gui->progress_bar), 0.15);
    set_status_markup(gui->action_status_lbl,
                      "Computing SHA-256 of Shipping EXE and Pak file...", "status-warn");

    gui->worker_thread = std::thread([gui]() {
        const auto root = addiction::resolve_payload_root();
        const auto exe_res = addiction::verify_exe_integrity(root);
        g_idle_add(idle_update_progress,
                   new WorkerProgressPayload{
                       gui, 0.5, "Shipping EXE verified; hashing Pak file..."});
        const auto pak_res = addiction::verify_pak_integrity(root);
        const bool both_ok = exe_res.ok && pak_res.ok;
        const std::string msg = !exe_res.ok ? exe_res.message
                                            : (!pak_res.ok ? pak_res.message
                                                           : (exe_res.message + " | " + pak_res.message));
        auto* payload = new WorkerDonePayload{gui, both_ok, false, exe_res, pak_res, msg};
        g_idle_add(idle_finish_worker, payload);
    });
}

void on_launch_clicked(GtkButton*, gpointer user_data) {
    auto* gui = static_cast<LauncherGui*>(user_data);
    if (gui->worker_busy.exchange(true)) {
        return;
    }
    if (gui->worker_thread.joinable()) {
        gui->worker_thread.join();
    }

    const auto opts = collect_options(gui, false);
    const auto plan = addiction::build_launch_plan(opts, true);
    if (!plan.ok) {
        gui->worker_busy.store(false);
        set_status_markup(gui->action_status_lbl, "Launch failed: " + plan.error, "status-err");
        return;
    }

    set_action_buttons_sensitive(gui, FALSE);
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(gui->progress_bar), 0.5);
    set_status_markup(gui->action_status_lbl,
                      "Running Addiction Demo via " +
                          plan.runner.executable.filename().string() +
                          (plan.gamescope_hdr ? " (Gamescope HDR)" : "") + "...",
                      "status-ok");

    gui->worker_thread = std::thread([gui, plan]() {
        std::string err;
        const int rc = addiction::execute_launch_plan(plan, &err);
        std::string msg = (rc == 0)
                              ? "Demo exited cleanly (code 0)."
                              : ("Demo exited with code " + std::to_string(rc) +
                                 (err.empty() ? "" : (": " + err)));
        auto* payload =
            new WorkerDonePayload{gui, rc == 0, false, std::nullopt, std::nullopt, msg};
        g_idle_add(idle_finish_worker, payload);
    });
}

GtkWidget* make_card(const char* title, GtkWidget** out_content_box) {
    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_style_context_add_class(gtk_widget_get_style_context(box), "rtx-card");

    GtkWidget* title_lbl = gtk_label_new(title);
    gtk_widget_set_halign(title_lbl, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(title_lbl), "card-title");
    gtk_box_pack_start(GTK_BOX(box), title_lbl, FALSE, FALSE, 0);

    *out_content_box = box;
    return box;
}

std::unique_ptr<LauncherGui> create_gui() {
    auto gui = std::make_unique<LauncherGui>();

    GtkCssProvider* css = gtk_css_provider_new();
    gtk_css_provider_load_from_data(css, kDarkRtxCss, -1, nullptr);
    GdkScreen* screen = gdk_screen_get_default();
    if (screen != nullptr) {
        gtk_style_context_add_provider_for_screen(
            screen, GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    }
    g_object_unref(css);

    gui->window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(gui->window),
                         "Addiction Demo 4.22.1 — NVIDIA RTX Linux Launcher");
    gtk_window_set_default_size(GTK_WINDOW(gui->window), 820, 680);
    gtk_container_set_border_width(GTK_CONTAINER(gui->window), 14);

    const char* icon_env = std::getenv("ADDICTION_DEMO_ICON");
    const std::filesystem::path icon_path =
        (icon_env != nullptr && *icon_env != '\0')
            ? std::filesystem::path(icon_env)
            : std::filesystem::path("/usr/share/pixmaps/addiction-demo-4.22.png");
    if (std::filesystem::exists(icon_path)) {
        gtk_window_set_icon_from_file(GTK_WINDOW(gui->window), icon_path.c_str(), nullptr);
    }

    GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_container_add(GTK_CONTAINER(gui->window), root);

    // Header banner
    GtkWidget* banner = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_style_context_add_class(gtk_widget_get_style_context(banner), "header-banner");
    if (std::filesystem::exists(icon_path)) {
        GdkPixbuf* pb = gdk_pixbuf_new_from_file_at_scale(icon_path.c_str(), 48, 48, TRUE, nullptr);
        if (pb != nullptr) {
            GtkWidget* img = gtk_image_new_from_pixbuf(pb);
            gtk_box_pack_start(GTK_BOX(banner), img, FALSE, FALSE, 0);
            g_object_unref(pb);
        }
    }
    GtkWidget* title_vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    GtkWidget* title_lbl = gtk_label_new("[A]ddiction Fuka Real-Time Ray Tracing Demo (UE 4.22.1)");
    gtk_widget_set_halign(title_lbl, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(title_lbl), "title-label");
    GtkWidget* sub_lbl = gtk_label_new(
        "Authentic 2020 UE 4.22.1 RTX Fix  •  DX12 / DXR via VKD3D-Proton, NVAPI & Gamescope HDR");
    gtk_widget_set_halign(sub_lbl, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(sub_lbl), "subtitle-label");
    gtk_box_pack_start(GTK_BOX(title_vbox), title_lbl, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(title_vbox), sub_lbl, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(banner), title_vbox, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(root), banner, FALSE, FALSE, 0);

    // Display & Profile Mode card
    GtkWidget* mode_card = nullptr;
    make_card("Profile Mode & Display", &mode_card);
    GtkWidget* mode_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 16);
    gui->sdr_radio = gtk_radio_button_new_with_label(nullptr, "SDR (Default 70% TAAU)");
    gui->hdr_radio = gtk_radio_button_new_with_label_from_widget(
        GTK_RADIO_BUTTON(gui->sdr_radio), "HDR Extreme (10-bit ST.2084 PQ)");
    gtk_box_pack_start(GTK_BOX(mode_row), gui->sdr_radio, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(mode_row), gui->hdr_radio, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(mode_card), mode_row, FALSE, FALSE, 0);

    GtkWidget* disp_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    GtkWidget* res_lbl = gtk_label_new("Resolution:");
    gui->res_combo = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(gui->res_combo), "Profile Default");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(gui->res_combo), "1920x1080 (Full HD)");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(gui->res_combo), "2560x1440 (QHD)");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(gui->res_combo), "3840x2160 (4K UHD)");
    gtk_combo_box_set_active(GTK_COMBO_BOX(gui->res_combo), 0);

    gui->windowed_check = gtk_check_button_new_with_label("Windowed Mode (-windowed)");
    gui->gamescope_hdr_check =
        gtk_check_button_new_with_label("Gamescope Wayland HDR (DXVK_HDR=1 / ENABLE_HDR_WSI=1)");
    gtk_box_pack_start(GTK_BOX(disp_row), res_lbl, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(disp_row), gui->res_combo, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(disp_row), gui->windowed_check, FALSE, FALSE, 4);
    gtk_box_pack_start(GTK_BOX(disp_row), gui->gamescope_hdr_check, FALSE, FALSE, 4);
    gtk_box_pack_start(GTK_BOX(mode_card), disp_row, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), mode_card, FALSE, FALSE, 0);

    // Runner card
    GtkWidget* runner_card = nullptr;
    make_card("DX12 / DXR Runner", &runner_card);
    GtkWidget* runner_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gui->runner_combo = gtk_combo_box_text_new();
    gui->refresh_btn = gtk_button_new_with_label("Refresh");
    gtk_box_pack_start(GTK_BOX(runner_row), gui->runner_combo, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(runner_row), gui->refresh_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(runner_card), runner_row, FALSE, FALSE, 0);

    GtkWidget* custom_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget* custom_lbl = gtk_label_new("Custom Override:");
    gui->custom_runner_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(gui->custom_runner_entry),
                                   "Optional path to umu-run, proton, or wine64");
    gui->browse_runner_btn = gtk_button_new_with_label("Browse...");
    gtk_box_pack_start(GTK_BOX(custom_row), custom_lbl, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(custom_row), gui->custom_runner_entry, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(custom_row), gui->browse_runner_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(runner_card), custom_row, FALSE, FALSE, 0);

    const std::string initial_env_preview = format_dxr_env_preview(false);
    gui->env_preview_lbl = gtk_label_new(initial_env_preview.c_str());
    gtk_widget_set_halign(gui->env_preview_lbl, GTK_ALIGN_START);
    gtk_label_set_ellipsize(GTK_LABEL(gui->env_preview_lbl), PANGO_ELLIPSIZE_END);
    gtk_style_context_add_class(gtk_widget_get_style_context(gui->env_preview_lbl), "mono-label");
    gtk_box_pack_start(GTK_BOX(runner_card), gui->env_preview_lbl, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), runner_card, FALSE, FALSE, 0);

    // Integrity & Probe card (EXE + PAK verification badges + user payload importer)
    GtkWidget* info_card = nullptr;
    make_card("Payload Integrity (EXE + PAK Badges) & System Status", &info_card);
    GtkWidget* grid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
    gtk_grid_set_row_spacing(GTK_GRID(grid), 5);

    auto add_info_row = [&](int row, const char* key, GtkWidget** out_val) {
        GtkWidget* klbl = gtk_label_new(key);
        gtk_widget_set_halign(klbl, GTK_ALIGN_START);
        GtkWidget* vlbl = gtk_label_new("...");
        gtk_widget_set_halign(vlbl, GTK_ALIGN_START);
        gtk_label_set_ellipsize(GTK_LABEL(vlbl), PANGO_ELLIPSIZE_MIDDLE);
        gtk_widget_set_hexpand(vlbl, TRUE);
        gtk_style_context_add_class(gtk_widget_get_style_context(vlbl), "mono-label");
        gtk_grid_attach(GTK_GRID(grid), klbl, 0, row, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), vlbl, 1, row, 1, 1);
        *out_val = vlbl;
    };

    add_info_row(0, "Payload Root:", &gui->payload_status_lbl);
    add_info_row(1, "EXE Badge:", &gui->exe_status_lbl);
    add_info_row(2, "PAK Badge:", &gui->pak_status_lbl);
    add_info_row(3, "NVIDIA Driver:", &gui->nvidia_status_lbl);
    add_info_row(4, "Vulkan / DXR:", &gui->vulkan_status_lbl);
    add_info_row(5, "Wine -UserDir:", &gui->userdir_lbl);
    gtk_box_pack_start(GTK_BOX(info_card), grid, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), info_card, FALSE, FALSE, 0);

    // Hotkey Guide card
    GtkWidget* hk_card = nullptr;
    make_card("In-Demo Hotkey Guide", &hk_card);
    GtkWidget* hk_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    for (const char* badge_text : {
             "[6] Native 4K (100% Render Scale)",
             "[8] HDR Extreme (BP_HDRControll)",
             "[Space] Pause / Free Camera",
         }) {
        GtkWidget* b = gtk_label_new(badge_text);
        gtk_style_context_add_class(gtk_widget_get_style_context(b), "hotkey-badge");
        gtk_box_pack_start(GTK_BOX(hk_row), b, FALSE, FALSE, 0);
    }
    gtk_box_pack_start(GTK_BOX(hk_card), hk_row, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), hk_card, FALSE, FALSE, 0);

    // Progress + Status bar
    gui->progress_bar = gtk_progress_bar_new();
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(gui->progress_bar), 0.0);
    gtk_box_pack_start(GTK_BOX(root), gui->progress_bar, FALSE, FALSE, 0);

    gui->action_status_lbl = gtk_label_new("Ready.");
    gtk_widget_set_halign(gui->action_status_lbl, GTK_ALIGN_START);
    gtk_label_set_ellipsize(GTK_LABEL(gui->action_status_lbl), PANGO_ELLIPSIZE_END);
    gtk_box_pack_start(GTK_BOX(root), gui->action_status_lbl, FALSE, FALSE, 0);

    // Action buttons
    GtkWidget* btn_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gui->import_dir_btn = gtk_button_new_with_label("Import Folder...");
    gui->import_archives_btn = gtk_button_new_with_label("Import .7z...");
    gui->verify_btn = gtk_button_new_with_label("Verify EXE & Pak");
    gui->reset_btn = gtk_button_new_with_label("Reset Profile");
    gui->dry_run_btn = gtk_button_new_with_label("Dry Run");
    gui->launch_btn = gtk_button_new_with_label("Launch Demo");
    gtk_style_context_add_class(gtk_widget_get_style_context(gui->launch_btn), "launch-btn");

    gtk_box_pack_start(GTK_BOX(btn_row), gui->import_dir_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(btn_row), gui->import_archives_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(btn_row), gui->verify_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(btn_row), gui->reset_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(btn_row), gui->dry_run_btn, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(btn_row), gui->launch_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), btn_row, FALSE, FALSE, 0);

    g_signal_connect(gui->sdr_radio, "toggled", G_CALLBACK(on_mode_toggled), gui.get());
    g_signal_connect(gui->hdr_radio, "toggled", G_CALLBACK(on_mode_toggled), gui.get());
    g_signal_connect(gui->gamescope_hdr_check, "toggled", G_CALLBACK(on_gamescope_hdr_toggled),
                     gui.get());
    g_signal_connect(gui->refresh_btn, "clicked", G_CALLBACK(on_refresh_clicked), gui.get());
    g_signal_connect(gui->browse_runner_btn, "clicked", G_CALLBACK(on_browse_runner_clicked),
                     gui.get());
    g_signal_connect(gui->import_dir_btn, "clicked", G_CALLBACK(on_import_dir_clicked), gui.get());
    g_signal_connect(gui->import_archives_btn, "clicked", G_CALLBACK(on_import_archives_clicked),
                     gui.get());
    g_signal_connect(gui->reset_btn, "clicked", G_CALLBACK(on_reset_profile_clicked), gui.get());
    g_signal_connect(gui->dry_run_btn, "clicked", G_CALLBACK(on_dry_run_clicked), gui.get());
    g_signal_connect(gui->verify_btn, "clicked", G_CALLBACK(on_verify_integrity_clicked),
                     gui.get());
    g_signal_connect(gui->launch_btn, "clicked", G_CALLBACK(on_launch_clicked), gui.get());

    refresh_status(gui.get());
    return gui;
}

int run_gui_self_test(int argc, char** argv) {
    std::string core_report;
    if (addiction::run_core_self_test(&core_report) != 0) {
        std::cerr << core_report;
        return 1;
    }

    std::string ui_err;
    if (run_headless_ui_logic_checks(&ui_err) != 0) {
        std::cerr << "[GUI SELF-TEST FAIL] " << ui_err << "\n";
        return 1;
    }

    if (!gtk_init_check(&argc, &argv)) {
        std::cout << "[GUI SELF-TEST PASS (headless)] Core + UI badge/options self-test OK; "
                     "no accessible X11/Wayland display\n";
        return 0;
    }

    auto gui = create_gui();
    if (!gui || !gui->window || !gui->sdr_radio || !gui->hdr_radio || !gui->res_combo ||
        !gui->windowed_check || !gui->gamescope_hdr_check || !gui->runner_combo ||
        !gui->payload_status_lbl || !gui->exe_status_lbl || !gui->pak_status_lbl ||
        !gui->progress_bar || !gui->import_dir_btn || !gui->import_archives_btn ||
        !gui->verify_btn || !gui->launch_btn) {
        std::cerr << "[GUI SELF-TEST FAIL] Missing GTK widgets\n";
        return 1;
    }

    gtk_widget_show_all(gui->window);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(gui->hdr_radio), TRUE);
    gtk_combo_box_set_active(GTK_COMBO_BOX(gui->res_combo), 3);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(gui->windowed_check), TRUE);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(gui->gamescope_hdr_check), TRUE);
    while (gtk_events_pending()) {
        gtk_main_iteration();
    }

    const auto opts = collect_options(gui.get(), true);
    if (opts.mode != addiction::ProfileMode::Hdr || !opts.windowed || !opts.gamescope_hdr ||
        !opts.resolution || opts.resolution->width != 3840 || opts.resolution->height != 2160) {
        std::cerr << "[GUI SELF-TEST FAIL] Widget state mismatch\n";
        return 1;
    }

    const char* env_lbl_txt = gtk_label_get_text(GTK_LABEL(gui->env_preview_lbl));
    if (env_lbl_txt == nullptr || std::string_view(env_lbl_txt).find("DXVK_HDR=1") == std::string_view::npos) {
        std::cerr << "[GUI SELF-TEST FAIL] Gamescope HDR env preview label did not update\n";
        return 1;
    }

    gtk_widget_destroy(gui->window);
    gui->window = nullptr;
    while (gtk_events_pending()) {
        gtk_main_iteration();
    }

    std::cout << "[GUI SELF-TEST PASS] GTK3 dark RTX window, EXE/PAK badges, importers, "
                 "Gamescope HDR toggle, and state verified\n";
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--version") {
            std::cout << addiction::kAppName << "-gui " << addiction::kAppVersion << "\n";
            return 0;
        }
        if (arg == "--self-test") {
            return run_gui_self_test(argc, argv);
        }
        if (arg == "-h" || arg == "--help") {
            std::cout << "Usage: " << argv[0] << " [--version] [--self-test]\n";
            return 0;
        }
    }

    if (!gtk_init_check(&argc, &argv)) {
        std::cerr << "Failed to initialize GTK3 display. Run under X11/Wayland or use "
                     "addiction-demo-4.22 CLI.\n";
        return 1;
    }

    auto gui = create_gui();
    g_signal_connect(gui->window, "destroy", G_CALLBACK(gtk_main_quit), nullptr);
    gtk_widget_show_all(gui->window);
    gtk_main();
    return 0;
}
