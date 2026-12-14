#include "addiction/launcher.hpp"

#include <gtk/gtk.h>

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

struct LauncherGui {
    GtkWidget* window = nullptr;
    GtkWidget* sdr_radio = nullptr;
    GtkWidget* hdr_radio = nullptr;
    GtkWidget* res_combo = nullptr;
    GtkWidget* windowed_check = nullptr;
    GtkWidget* runner_combo = nullptr;
    GtkWidget* custom_runner_entry = nullptr;
    GtkWidget* browse_runner_btn = nullptr;
    GtkWidget* refresh_btn = nullptr;

    GtkWidget* payload_status_lbl = nullptr;
    GtkWidget* pak_status_lbl = nullptr;
    GtkWidget* vulkan_status_lbl = nullptr;
    GtkWidget* nvidia_status_lbl = nullptr;
    GtkWidget* userdir_lbl = nullptr;
    GtkWidget* env_preview_lbl = nullptr;
    GtkWidget* action_status_lbl = nullptr;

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
    const int idx = gtk_combo_box_get_active(GTK_COMBO_BOX(gui->res_combo));
    switch (idx) {
        case 1: return addiction::Resolution{1920, 1080};
        case 2: return addiction::Resolution{2560, 1440};
        case 3: return addiction::Resolution{3840, 2160};
        default: return std::nullopt;
    }
}

addiction::LaunchOptions collect_options(const LauncherGui* gui, bool dry_run = false) {
    addiction::LaunchOptions opts;
    opts.mode = current_mode(gui);
    opts.windowed = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(gui->windowed_check)) != FALSE;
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

void refresh_status(LauncherGui* gui) {
    const auto payload = addiction::check_payload();
    const auto probe = addiction::probe_system();

    if (payload.ok) {
        std::uint64_t pak_bytes = 0;
        for (const auto& e : payload.entries) {
            if (e.relative_path == addiction::kRelPakFile) {
                pak_bytes = e.size_bytes;
            }
        }
        const double gib = static_cast<double>(pak_bytes) / (1024.0 * 1024.0 * 1024.0);
        std::ostringstream oss;
        oss.precision(2);
        oss << std::fixed << "OK (" << payload.root.string() << ")";
        set_status_markup(gui->payload_status_lbl, oss.str(), "status-ok");

        std::ostringstream pak_oss;
        pak_oss.precision(2);
        pak_oss << std::fixed << pak_bytes << " bytes (" << gib << " GiB) — "
                << (pak_bytes == addiction::kAuthenticPakSize ? "Authentic 4.22.1 size"
                                                             : "Custom/Stub size");
        set_status_markup(gui->pak_status_lbl, pak_oss.str(),
                          pak_bytes == addiction::kAuthenticPakSize ? "status-ok" : "status-warn");
    } else {
        set_status_markup(gui->payload_status_lbl, "FAILED: " + payload.error, "status-err");
        set_status_markup(gui->pak_status_lbl, "Missing or unreadable", "status-err");
    }

    if (probe.nvidia_driver.detected) {
        const std::string ver = probe.nvidia_driver.version.empty()
                                    ? "Detected"
                                    : probe.nvidia_driver.version;
        set_status_markup(gui->nvidia_status_lbl, ver, "status-ok");
    } else {
        set_status_markup(gui->nvidia_status_lbl, "Not detected (/proc/driver/nvidia/version)", "status-warn");
    }

    if (probe.vulkan_icds.empty()) {
        set_status_markup(gui->vulkan_status_lbl, "No ICD JSON found in /usr/share/vulkan/icd.d", "status-warn");
    } else {
        std::ostringstream voss;
        bool has_nv = false;
        for (std::size_t i = 0; i < probe.vulkan_icds.size(); ++i) {
            if (i > 0) voss << ", ";
            voss << probe.vulkan_icds[i].filename;
            if (probe.vulkan_icds[i].is_nvidia) has_nv = true;
        }
        set_status_markup(gui->vulkan_status_lbl, voss.str(), has_nv ? "status-ok" : "status-warn");
    }

    gui->detected_runners = probe.runners;
    gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(gui->runner_combo));
    if (gui->detected_runners.empty()) {
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(gui->runner_combo),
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

void on_refresh_clicked(GtkButton*, gpointer user_data) {
    auto* gui = static_cast<LauncherGui*>(user_data);
    refresh_status(gui);
    gtk_label_set_text(GTK_LABEL(gui->action_status_lbl), "System probe refreshed.");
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

struct WorkerDonePayload {
    LauncherGui* gui;
    bool ok;
    std::string message;
};

gboolean idle_finish_worker(gpointer data) {
    std::unique_ptr<WorkerDonePayload> payload(static_cast<WorkerDonePayload*>(data));
    if (!payload->gui->closing.load()) {
        set_status_markup(payload->gui->action_status_lbl, payload->message,
                          payload->ok ? "status-ok" : "status-err");
        gtk_widget_set_sensitive(payload->gui->verify_btn, TRUE);
        gtk_widget_set_sensitive(payload->gui->launch_btn, TRUE);
    }
    payload->gui->worker_busy.store(false);
    return G_SOURCE_REMOVE;
}

void on_verify_pak_clicked(GtkButton*, gpointer user_data) {
    auto* gui = static_cast<LauncherGui*>(user_data);
    if (gui->worker_busy.exchange(true)) {
        return;
    }
    if (gui->worker_thread.joinable()) {
        gui->worker_thread.join();
    }
    gtk_widget_set_sensitive(gui->verify_btn, FALSE);
    gtk_widget_set_sensitive(gui->launch_btn, FALSE);
    set_status_markup(gui->action_status_lbl, "Computing SHA-256 of pak file...", "status-warn");

    gui->worker_thread = std::thread([gui]() {
        const auto res = addiction::verify_pak_integrity();
        auto* payload = new WorkerDonePayload{gui, res.ok, res.message};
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

    gtk_widget_set_sensitive(gui->verify_btn, FALSE);
    gtk_widget_set_sensitive(gui->launch_btn, FALSE);
    set_status_markup(gui->action_status_lbl,
                      "Running Addiction Demo via " + plan.runner.executable.filename().string() + "...",
                      "status-ok");

    gui->worker_thread = std::thread([gui, plan]() {
        std::string err;
        const int rc = addiction::execute_launch_plan(plan, &err);
        std::string msg = (rc == 0)
                              ? "Demo exited cleanly (code 0)."
                              : ("Demo exited with code " + std::to_string(rc) +
                                 (err.empty() ? "" : (": " + err)));
        auto* payload = new WorkerDonePayload{gui, rc == 0, msg};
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
    gtk_window_set_default_size(GTK_WINDOW(gui->window), 760, 620);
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
        "Authentic 2020 UE 4.22.1 RTX Fix  •  DX12 / DXR via VKD3D-Proton & NVAPI");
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
    gtk_box_pack_start(GTK_BOX(disp_row), res_lbl, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(disp_row), gui->res_combo, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(disp_row), gui->windowed_check, FALSE, FALSE, 8);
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

    gui->env_preview_lbl = gtk_label_new(
        "DXR Env: VKD3D_CONFIG=dxr11,dxr  PROTON_ENABLE_NVAPI=1  DXVK_NVAPI_ALLOW_OTHER_DRIVERS=1");
    gtk_widget_set_halign(gui->env_preview_lbl, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(gui->env_preview_lbl), "mono-label");
    gtk_box_pack_start(GTK_BOX(runner_card), gui->env_preview_lbl, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), runner_card, FALSE, FALSE, 0);

    // Integrity & Probe card
    GtkWidget* info_card = nullptr;
    make_card("Integrity & System Status", &info_card);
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

    add_info_row(0, "Payload:", &gui->payload_status_lbl);
    add_info_row(1, "Pak File:", &gui->pak_status_lbl);
    add_info_row(2, "NVIDIA Driver:", &gui->nvidia_status_lbl);
    add_info_row(3, "Vulkan ICDs:", &gui->vulkan_status_lbl);
    add_info_row(4, "Wine -UserDir:", &gui->userdir_lbl);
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

    // Action bar
    gui->action_status_lbl = gtk_label_new("Ready.");
    gtk_widget_set_halign(gui->action_status_lbl, GTK_ALIGN_START);
    gtk_label_set_ellipsize(GTK_LABEL(gui->action_status_lbl), PANGO_ELLIPSIZE_END);
    gtk_box_pack_start(GTK_BOX(root), gui->action_status_lbl, FALSE, FALSE, 0);

    GtkWidget* btn_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gui->verify_btn = gtk_button_new_with_label("Verify Pak SHA-256");
    gui->reset_btn = gtk_button_new_with_label("Reset Profile");
    gui->dry_run_btn = gtk_button_new_with_label("Dry Run");
    gui->launch_btn = gtk_button_new_with_label("Launch Demo");
    gtk_style_context_add_class(gtk_widget_get_style_context(gui->launch_btn), "launch-btn");

    gtk_box_pack_start(GTK_BOX(btn_row), gui->verify_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(btn_row), gui->reset_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(btn_row), gui->dry_run_btn, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(btn_row), gui->launch_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), btn_row, FALSE, FALSE, 0);

    g_signal_connect(gui->sdr_radio, "toggled", G_CALLBACK(on_mode_toggled), gui.get());
    g_signal_connect(gui->hdr_radio, "toggled", G_CALLBACK(on_mode_toggled), gui.get());
    g_signal_connect(gui->refresh_btn, "clicked", G_CALLBACK(on_refresh_clicked), gui.get());
    g_signal_connect(gui->browse_runner_btn, "clicked", G_CALLBACK(on_browse_runner_clicked), gui.get());
    g_signal_connect(gui->reset_btn, "clicked", G_CALLBACK(on_reset_profile_clicked), gui.get());
    g_signal_connect(gui->dry_run_btn, "clicked", G_CALLBACK(on_dry_run_clicked), gui.get());
    g_signal_connect(gui->verify_btn, "clicked", G_CALLBACK(on_verify_pak_clicked), gui.get());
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

    const bool has_display = (std::getenv("DISPLAY") != nullptr && *std::getenv("DISPLAY") != '\0') ||
                             (std::getenv("WAYLAND_DISPLAY") != nullptr &&
                              *std::getenv("WAYLAND_DISPLAY") != '\0');
    if (!gtk_init_check(&argc, &argv)) {
        if (has_display) {
            std::cerr << "[GUI SELF-TEST FAIL] Display set but gtk_init_check failed\n";
            return 1;
        }
        std::cout << "[GUI SELF-TEST PASS (headless)] Core self-test OK; no X11/Wayland display\n";
        return 0;
    }

    auto gui = create_gui();
    if (!gui || !gui->window || !gui->sdr_radio || !gui->hdr_radio || !gui->res_combo ||
        !gui->windowed_check || !gui->runner_combo || !gui->payload_status_lbl ||
        !gui->pak_status_lbl || !gui->launch_btn) {
        std::cerr << "[GUI SELF-TEST FAIL] Missing GTK widgets\n";
        return 1;
    }

    gtk_widget_show_all(gui->window);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(gui->hdr_radio), TRUE);
    gtk_combo_box_set_active(GTK_COMBO_BOX(gui->res_combo), 3);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(gui->windowed_check), TRUE);
    while (gtk_events_pending()) {
        gtk_main_iteration();
    }

    const auto opts = collect_options(gui.get(), true);
    if (opts.mode != addiction::ProfileMode::Hdr || !opts.windowed || !opts.resolution ||
        opts.resolution->width != 3840 || opts.resolution->height != 2160) {
        std::cerr << "[GUI SELF-TEST FAIL] Widget state mismatch\n";
        return 1;
    }

    gtk_widget_destroy(gui->window);
    gui->window = nullptr;
    while (gtk_events_pending()) {
        gtk_main_iteration();
    }

    std::cout << "[GUI SELF-TEST PASS] GTK3 dark RTX window, widgets, and state verified\n";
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
