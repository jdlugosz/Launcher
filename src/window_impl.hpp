// Launcher - src/window_impl.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#include "launcher/windows_pch.hpp"

#ifndef __INTELLISENSE__
import jmd.files.watch;
import launcher.icons;
#else
#include <array>
#include <atomic>
#include <cstdint>
#include <initializer_list>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <jmd/file_watcher.hpp>
#include "launcher/icons.hpp"
#endif

#include "window.hpp"

#include "ambient_shadow.hpp"
#include "layered_frame.hpp"
#include "updater_integration.hpp"
#include "launcher/desktop_icons.hpp"
#include "launcher/dock.hpp"
#include "launcher/file_lookup.hpp"
#include "launcher/filesystem_error_log.hpp"
#include "launcher/filesystem_error_notice.hpp"
#include "launcher/app_notification.hpp"
#include "launcher/item_presentation.hpp"
#include "launcher/item_version_catalog.hpp"
#include "launcher/launch.hpp"
#include "launcher/log.hpp"
#include "launcher/menu_icons.hpp"
#include "launcher/restart.hpp"
#include "launcher/settings.hpp"
#include "launcher/shell_context_menu.hpp"
#include "launcher/version_discovery_runtime.hpp"
#include "win32/window_text_reply.hpp"

namespace launcher {
class PopupMenuDrawing;
}

namespace launcher::app {

using Microsoft::WRL::ComPtr;

inline constexpr UINT kIconOpenCommand = 10;
inline constexpr UINT kIconAlternateCommand = 14;
inline constexpr UINT kIconVersionFirst = 0x800;
inline constexpr UINT kIconShellFirst = 0x3000;
inline constexpr UINT kIconShellLast = 0x7fff;
inline constexpr wchar_t kInstalledVersionsHeading[] = L"Installed Versions";
inline constexpr UINT kFullscreenMessage = WM_APP + 1;
inline constexpr UINT kReconfigureMessage = WM_APP + 2;
inline constexpr UINT kDesktopSwitchMessage = WM_APP + 4;
inline constexpr UINT kDesktopIconSizeChangedMessage = WM_APP + 7;
inline constexpr UINT_PTR kGapPointerTimer = 51;
inline constexpr UINT_PTR kMotionTimer = 55;
inline constexpr UINT_PTR kDisplayRefreshTimer = 57;
inline constexpr UINT_PTR kVersionHeadingCueTimer = 58;
inline constexpr UINT kDisplaySettleMs = 500;
inline constexpr std::uint64_t kDisplayRefreshTimeoutMs = 5000;
inline constexpr std::array<DWORD, 5> kFullscreenObjectEvents{
    EVENT_OBJECT_DESTROY, EVENT_OBJECT_SHOW, EVENT_OBJECT_HIDE,
    EVENT_OBJECT_REORDER, EVENT_OBJECT_LOCATIONCHANGE};
inline constexpr float kTabVerticalPaddingEm = 0.2F;
inline constexpr float kTabRowOverlapEm = 0.25F;
inline constexpr float kTabActiveRiseEm = 0.15F;

struct SurfaceCache final {
    PixelRect shadow_clip;
    std::vector<D2D1_POINT_2F> outline;
    ComPtr<ID2D1LinearGradientBrush> brush;
    std::vector<launcher::ColorStop> stops;
    ComPtr<ID2D1Bitmap> key_shadow;
    D2D1_RECT_F shadow_bounds{};
    struct Wall {
        ComPtr<ID2D1PathGeometry> geometry;
        D2D1_COLOR_F color;
    };
    std::vector<Wall> walls;
};

struct FilesystemDiagnostics final {
    FilesystemDiagnostics(std::filesystem::path path, const launcher::FileLookup& files) : journal(std::move(path), 256 * 1024, files) {}
    launcher::FilesystemErrorLog journal;
    std::atomic<bool> write_failed = false;
};

struct TabVisual final {
    std::wstring label;
    const launcher::ColorScheme* colors{};
    D2D1_RECT_F bounds{}; // Oriented full-view DIPs, including the long stem.
    D2D1_RECT_F logical_bounds{}; // Tab-relative layout DIPs: parallel, depth.
    // logical_bounds is the short head/label box; bounds includes the stem.
    std::size_t row{};
};

struct DisplayTarget final {
    LUID adapter{};
    UINT32 id{};

    bool operator==(const DisplayTarget& other) const noexcept {
        return adapter.HighPart == other.adapter.HighPart && adapter.LowPart == other.adapter.LowPart &&
            id == other.id;
    }
};

struct Monitor final {
    HMONITOR handle{};
    MONITORINFOEXW information{};
    std::optional<DisplayTarget> numbered_target;
};

struct IconVisual final {
    launcher::IconSource source;
    std::wstring label;
    D2D1_RECT_F bounds{};
    ComPtr<IWICBitmapSource> image;
    ComPtr<ID2D1Bitmap> bitmap;
    std::size_t item_index = 0;
    std::wstring tooltip;
    launcher::PreparedLaunch launch;
    std::shared_ptr<const std::vector<launcher::TargetVersion>> catalog;
    launcher::ItemVersionCatalog versions;
    std::optional<std::filesystem::path> pinned_version;
    bool can_admin = false;
    bool can_reveal = false;
    std::uint64_t presentation_generation = 0;
};

using ItemBinding = std::pair<std::size_t, std::size_t>;

struct ItemPresentationJob final {
    std::uint64_t generation = 0;
    std::uint64_t visit = 0;
    launcher::ItemPresentationRequest request;
    std::shared_ptr<const std::vector<launcher::TargetVersion>> catalog;
    launcher::ItemVersionCatalog versions;
    std::optional<std::filesystem::path> pinned_version;
    std::optional<launcher::ItemPresentation> result;
    std::atomic<bool> ready = false;
    std::uint64_t bytes = 0;
    std::string error;
};

struct ItemPresentationRecord final {
    std::uint64_t generation = 0;
    std::shared_ptr<ItemPresentationJob> desired;
    std::shared_ptr<ItemPresentationJob> running;
    std::shared_ptr<ItemPresentationJob> adopted;
};

struct LazyShellMenu final {
    HWND owner = nullptr;
    std::wstring target;
    HMENU menu = nullptr;
    bool extended = false;
    bool initialized = false;
    std::unique_ptr<launcher::ShellContextMenu> shell;
    UINT first_command = kIconShellFirst;
    UINT last_command = kIconShellLast;
};

struct VersionMenuPage final {
    HMENU menu = nullptr;
    std::size_t first = 0;
    std::size_t count = 0;
    bool initialized = false;
};

struct OwnedPopupMenu final {
    HMENU menu = CreatePopupMenu();
    ~OwnedPopupMenu() { if (menu) { DestroyMenu(menu); } }
};

struct VersionMenuChoice final {
    std::size_t row = 0;
    UINT command = 0;
    POINT screen{};
    std::shared_ptr<OwnedPopupMenu> menu;
    std::shared_ptr<LazyShellMenu> shell;
};

struct VersionMenuSession final {
    launcher::Item item;
    ItemBinding source{};
    std::vector<launcher::TargetVersion> versions;
    std::optional<launcher::LaunchAction> normal_action;
    HMENU root = nullptr;
    HMENU more_versions = nullptr;
    std::vector<VersionMenuPage> pages;
    std::optional<std::pair<HMENU, UINT>> focused_row;
    std::optional<VersionMenuChoice> choice;
    bool tracking_child = false;
    bool choosing_default = false;
    bool heading_highlighted = false;
    std::uint64_t heading_cue_due = 0;
    launcher::PopupMenuDrawing* drawing = nullptr;
    bool limited = false;
    bool latest_known = false;
    bool saved_default = false;
    std::optional<std::filesystem::path> latest_version;
    HMENU child_menu = nullptr;
};

struct LaunchCompletion final {
    std::atomic<bool> ready = false;
    launcher::LaunchResult result;
    std::wstring label;
};

struct RestartCompletion final {
    std::atomic<bool> ready = false;
    launcher::LaunchResult result;
    launcher::SettingsErrorLocation settings_error;
    HANDLE cancel = nullptr;
    bool committed = false;
    ~RestartCompletion() {
        if (cancel) {
            if (!committed) { SetEvent(cancel); }
            CloseHandle(cancel);
        }
    }
};

struct PendingVersionLaunch final {
    launcher::Item item;
    std::wstring label;
    std::u8string verb;
    bool reveal = false;
    launcher::VersionSearchKey search;
    std::shared_ptr<const launcher::VersionDiscoveryAttempt> previous_attempt;
    std::optional<launcher::LaunchAction> resolved;
    bool terminal = false;
    std::pair<std::size_t, std::size_t> source{};
    std::optional<launcher::LaunchResult> failure;
    std::optional<std::filesystem::path> pinned_version;
};

// Shared by the window implementation files. Native callbacks and the window
// state belong to the same owner for the lifetime of the HWND.
class Window::Impl final {
public:
    Impl(HINSTANCE instance, launcher::Configuration configuration,
        std::filesystem::path config_path, launcher::FileLookup files, Log& log, launcher::NativeBackgroundExecutor& background
#if LAUNCHER_VERSION_TEST_HOOKS
        , std::shared_ptr<launcher::VersionScenarios> scenario = {}, std::filesystem::path scenario_path = {}
#endif
        );
    ~Impl();
    HRESULT initialize(bool smoke_test, bool test_ui, bool restart_pending, bool report_runtime_errors, bool monitor_startup);
    void show_pending_runtime_error();
    void show_recovery(const launcher::ConfigError& error);
    void reveal_after_restart();
    void reveal_from_launch();
    void collect_background();
    void adopt_background();
    void process_reloads();
    void enable_snapshot_hotkey();
    HRESULT render_preview(const std::filesystem::path& path, std::size_t page);
    HRESULT smoke_test();
#if LAUNCHER_VERSION_TEST_HOOKS
    void scenario_control(const launcher::VersionScenarioCommand& command);
#endif

private:
    struct Diagnostics final {
        std::uint64_t paints = 0;
        std::uint64_t paint_failures = 0;
        std::uint64_t mouse_moves = 0;
        std::uint64_t mouse_leaves = 0;
        std::uint64_t timers = 0;
        std::uint64_t timer_starts = 0;
        std::uint64_t sizes = 0;
        std::uint64_t dpi_changes = 0;
        std::uint64_t reconfigurations = 0;
        std::uint64_t state_applications = 0;
        std::uint64_t winevents = 0;
        std::uint64_t foreground_events = 0;
        std::uint64_t location_events = 0;
        std::uint64_t show_events = 0;
        std::uint64_t hide_events = 0;
        std::uint64_t destroy_events = 0;
        std::uint64_t reorder_events = 0;
        std::uint64_t fullscreen_filtered = 0;
        std::uint64_t fullscreen_coalesced = 0;
        std::uint64_t fullscreen_messages = 0;
        std::uint64_t fullscreen_scans = 0;
        std::uint64_t windows_visited = 0;
    };

    struct SkippedOverlay final {
        HWND window{};
        DWORD process{};
        std::array<wchar_t, 128> class_name{};
        launcher::WindowTransparency transparency;
    };

    struct DisplayState final {
        bool fullscreen = false;
        bool dock_covered = false;
    };

    struct DisplaySearch final {
        RECT monitor{};
        DisplayState state;
        HWND dock{};
        RECT dock_bounds{};
        bool seek_main_window = false;
        HWND candidate{};
        DWORD process{};
        RECT bounds{};
        std::array<wchar_t, 128> class_name{};
        bool ordinary_maximized = false;
        bool native_bounds = false;
        std::uint64_t visits = 0;
        SkippedOverlay overlay;
    };

    struct DragState final {
        launcher::RuntimeAdjustments original;
        POINT initial_pointer{};
        double initial_position = 0.5;
        int usable_span = 0;
    };

    // Lifetime, native messages and restart
    void scenario_checkpoint(std::string_view stage);
    void update_window_icons();
    void report_diagnostics(bool closing = false) noexcept;
    void set_interaction_hold(bool hold);
    void hide_to_taskbar();
    void restore_from_taskbar();
    void configure_restart_arguments();
    void watch_configuration();
    void start_restart();
    void finish_restart();
    LRESULT message(UINT message, WPARAM word, LPARAM parameter);
    static LRESULT CALLBACK dispatch(HWND window, UINT message, WPARAM word, LPARAM parameter);

    // Layout, text format and coordinate transforms
    bool vertical() const noexcept;
    bool tabs_above_page() const noexcept;
    bool baseline_toward_page() const noexcept;
    D2D1::Matrix3x2F tab_text_transform(D2D1_RECT_F head) const noexcept;
    D2D1_POINT_2F prism_view_direction() const noexcept;
    D2D1_POINT_2F view_to_canvas_vector(float x, float y) const noexcept;
    D2D1_POINT_2F layout_to_canvas_dip_point(float parallel, float depth) const noexcept;
    D2D1::Matrix3x2F canvas_to_view_transform() const noexcept;
    D2D1_POINT_2F layout_to_view_dip_point(float parallel, float depth) const noexcept;
    D2D1_RECT_F layout_to_canvas_dip_rect(D2D1_RECT_F logical) const noexcept;
    D2D1_RECT_F layout_to_view_dip_rect(D2D1_RECT_F logical) const noexcept;
    std::array<D2D1_POINT_2F, 6> tab_canvas_dip_points(const TabVisual& tab) const noexcept;
    D2D1_RECT_F grid_cell_view_dip_bounds(std::size_t page_column, std::size_t page_row) const noexcept;
    float tab_baseline_inset_dip() const noexcept;
    D2D1_RECT_F tab_label_bounds(D2D1_RECT_F bounds) const noexcept;
    float sheet_thickness_dip() const noexcept;
    int sheet_thickness_pixels() const noexcept;
    int prism_frame_padding_px() const noexcept;
    launcher::PixelRect native_destination(launcher::DockState state) const noexcept;
    float prism_outer_wall_dip() const noexcept;
    void create_text_format();
    void calculate_layout();

    // Monitor selection, placement, auto-hide and fullscreen
    std::optional<Monitor> select_monitor(bool initial, bool allow_fallback = true);
    void update_placement(bool log_placement = true);
    void cancel_motion() noexcept;
    void cache_motion_frame();
    void position_dock_frame(double expansion);
    void advance_motion(std::uint64_t now);
    void apply_state(bool force = false);
    void cancel_timer() noexcept;
    void sync_timer();
    bool pointer_inside_at(POINT cursor, HWND target) const noexcept;
    bool pointer_inside() const noexcept;
    void cancel_gap_tracking() noexcept;
    void sync_gap_tracking();
    void track_pointer();
    void cancel_pointer_tracking() noexcept;
    void pointer_changed(bool inside);
    static BOOL CALLBACK inspect_display_window(HWND window, LPARAM parameter);
    void log_overlay_change(const SkippedOverlay& overlay) const noexcept;
    DisplayState display_state() const noexcept;
    void check_fullscreen();
    bool fullscreen_event_relevant(DWORD event, HWND window, LONG object, LONG child) const noexcept;
    static void CALLBACK winevent(HWINEVENTHOOK, DWORD event, HWND window,
        LONG object, LONG child, DWORD, DWORD);
    void install_hooks();
    void remove_hooks() noexcept;
    void log_desktop_icon_baseline();
    void connect_desktop_icon_events();
    void stop_display_refresh() noexcept;
    void schedule_display_refresh();
    void refresh_display();

    // Drawing, snapshots and device recovery
    HRESULT create_device_resources();
    void discard_device_resources();
    HRESULT gradient(std::span<const D2D1_GRADIENT_STOP> stops,
        D2D1_POINT_2F first, D2D1_POINT_2F last,
        ComPtr<ID2D1LinearGradientBrush>& brush);
    HRESULT polygon_geometry(std::span<const D2D1_POINT_2F> points, ComPtr<ID2D1PathGeometry>& geometry);
    HRESULT prepare_surface(std::size_t index);
    PixelRect shadow_clip() const noexcept;
    HRESULT prepare_prism(SurfaceCache& surface);
    HRESULT present_frame(IWICBitmap* image, const WICRect* crop = nullptr);
    HRESULT draw_prism(std::size_t index);
    void draw_tab_label(const TabVisual& tab);
    HRESULT render();
    D2D1::Matrix3x2F frame_viewport_transform() const noexcept;
    HRESULT draw_page_surfaces(const D2D1::Matrix3x2F& viewport);
    std::optional<std::size_t> highlighted_icon() const noexcept;
    void draw_icon_hover();
    void draw_version_choices_badge(const IconVisual& icon);
    void draw_icons();
    struct ScrollControl {
        Edge edge{};
        RECT bar{}, button{};
    };
    std::array<ScrollControl, 4> scroll_controls() const noexcept;
    std::optional<Edge> scroll_at(POINT client) const noexcept;
    bool drawer_point(POINT client) const noexcept;
    void reveal_active_tab() noexcept;
    void scroll_drawer(Edge direction);
    void draw_scroll_controls();
    HRESULT render_frame();
    void recover_drawing();
    HRESULT copy_window_image(ComPtr<IWICBitmap>& image);
    void save_window_snapshot(IWICBitmapSource* image, UINT dpi);
    void capture_window_snapshot();

    // Hit testing, tooltips and runtime adjustments
    RECT icon_client_px_rect(const IconVisual& icon) const noexcept;
    RECT tooltip_rect(const IconVisual& icon) const noexcept;
    bool icon_tooltips_permitted() const noexcept;
    void clear_icon_tooltips(bool clear_interaction = true) noexcept;
    void destroy_icon_tooltips() noexcept;
    void create_icon_tooltips();
    void sync_icon_tooltips();
    D2D1_POINT_2F client_px_to_view_dip_point(POINT client) const noexcept;
    std::optional<std::size_t> tab_at(POINT client) const noexcept;
    bool select_tab(std::size_t index);
    bool blank_panel_point(POINT client) const noexcept;
    std::optional<std::size_t> icon_at(POINT client) const noexcept;
    void clear_hover() noexcept;
    void update_hover(POINT client);
    void sync_hover();
    bool rebuild_view(const launcher::RuntimeAdjustments& candidate,
        std::size_t selected_tab, std::wstring& error);
    std::wstring adjustment_description() const;
    bool persist_adjustments(const launcher::RuntimeAdjustments& candidate,
        std::wstring& error);
    void adjust_sizes();
    void begin_drag(POINT client);
    void update_drag();
    void finish_drag(bool commit);

    // Icon and label preparation
    void load_icons();
    std::wstring cold_item_label(const launcher::Item& item) const;
    ComPtr<IWICBitmapSource> fallback_item_image(UINT size);
    void prepare_pending_overlay(UINT size);
    bool pending_overlay_visible(std::size_t icon_index) const;
    void bind_item_presentation(IconVisual& icon, const ItemPresentationJob& job, bool reuse_image = false);
    void queue_item_presentation(const IconVisual& icon, UINT size);
    void admit_item_presentations();
    void collect_item_presentations();
    void adopt_item_presentations();
    void trim_item_presentations();

    // Installed version discovery and selection
    bool versioned_item(const launcher::Item& item) const;
    std::optional<launcher::VersionSearchKey> version_search(const launcher::Item& item) const;
    std::vector<launcher::VersionSearchKey> page_version_searches() const;
    std::shared_ptr<const std::vector<launcher::TargetVersion>> item_catalog(const launcher::Item& item) const;
    launcher::ItemVersionCatalog item_version_catalog(const launcher::Item& item) const;
    std::vector<launcher::TargetVersion> item_versions(const launcher::Item& item) const;
    std::optional<launcher::TargetVersion> latest_item_version(const launcher::Item& item) const;
    std::optional<std::filesystem::path> default_item_version(const launcher::Item& item) const;
    std::optional<launcher::TargetVersion> selected_item_version(const launcher::Item& item) const;
    launcher::PreparedLaunch prepared_icon_launch(std::size_t index) const;
    bool change_default_version(ItemBinding source, const std::optional<std::filesystem::path>& executable);
    std::wstring version_description(const launcher::Item& item) const;
    std::optional<launcher::LaunchAction> resolved_item_action(const launcher::Item& item,
        const launcher::TargetVersion* installation = nullptr) const;
    std::wstring resolved_item_label(const launcher::Item& item,
        const launcher::PreparedLaunch* prepared = nullptr) const;
    void refresh_version_icons();
    bool active_page_has_versions() const;
    bool version_adoption_held() const noexcept;
    void cancel_version_intents() noexcept;
    std::optional<launcher::LaunchResult> version_check_failure(const std::optional<launcher::VersionDiscoveryState>& state) const;
    std::optional<launcher::LaunchResult> version_selection_failure(const std::optional<launcher::VersionDiscoveryState>& state,
        const std::optional<std::filesystem::path>& pinned) const;
    void capture_version_results(bool admit_queued = true);
    void report_unmatched_adobe_targets(const launcher::VersionSearchKey& key, const launcher::VersionDiscoveryState& state);
    void adopt_version_results();
    void finish_version_discovery();
    void sync_version_activation();
    void request_item_versions(const launcher::Item& item);

    // Launch dispatch and completion
    void launch_icon(std::size_t index, std::u8string verb = {}, bool from_menu = false,
        bool reveal = false, const launcher::TargetVersion* installation = nullptr,
        const launcher::PreparedLaunch* snapshot = nullptr, bool alternate = false);
    void start_item_launch(const launcher::Item& item, const std::wstring& label,
        const std::u8string& verb, bool reveal, const launcher::TargetVersion* installation = nullptr,
        const launcher::PreparedLaunch* snapshot = nullptr, const launcher::LaunchAction* resolved_override = nullptr,
        bool resolved_only = false, const launcher::LaunchResult* resolution_failure = nullptr);
    void finish_launch();
    void open_filesystem_error_log(const std::filesystem::path& journal);
    void start_properties(const launcher::NativeLaunchAction& target, const std::wstring& label);

    // Native menus
    std::wstring version_menu_label(const launcher::TargetVersion& installed, bool latest, bool latest_known = false, bool active = false) const;
    std::vector<launcher::TargetVersion> append_installed_versions(HMENU menu,
        const launcher::Item& item, const std::optional<launcher::LaunchAction>& action, VersionMenuSession* session = nullptr);
    bool append_version_row(HMENU menu, const std::vector<launcher::TargetVersion>& versions,
        const std::optional<launcher::LaunchAction>& action, std::size_t index,
        const std::optional<std::filesystem::path>& latest, bool saved_default, bool latest_known = false);
    bool append_version_pages(HMENU parent, VersionMenuSession& session, std::size_t first, std::size_t end);
    void initialize_version_page(HMENU menu);
    std::optional<std::size_t> version_menu_row(HMENU menu, UINT position) const;
    void show_settings_problem(const launcher::SettingsErrorLocation& settings,
        const std::wstring& message, bool recovered);
    void edit_configuration(const std::filesystem::path& file, std::uint32_t line = 0, std::uint32_t column = 0);
    void open_configuration_folder();
    static LRESULT CALLBACK version_menu_filter(int code, WPARAM word, LPARAM parameter);
    void select_version_menu_row(HMENU menu, UINT command, UINT flags);
    void version_row_context_menu(HMENU parent, UINT position, POINT screen);
    HRESULT invoke_shell_command(LazyShellMenu& frame, UINT command, POINT screen, const launcher::PreparedLaunch& prepared);
    void dispatch_version_menu_choice(const VersionMenuSession& session, const std::wstring& label);
    static void append_activation_commands(HMENU menu, const launcher::Item& item, bool open_available);
    std::optional<std::filesystem::path> choose_default_version(VersionMenuSession& session, POINT screen, HMENU native_submenu);
    void icon_context_menu(std::size_t index, POINT screen);
    void decorate_context_menu(HMENU menu, std::initializer_list<std::pair<UINT, launcher::MenuIcon>> icons);
    std::wstring about_menu_label(const std::wstring& version, std::wstring_view folder_label,
        std::wstring_view file_label) const;
    void context_menu(LPARAM position);

    // Native drawing, layout and window checks
    HRESULT verify_dock_motion();
    HRESULT verify_scrolling();
    HRESULT verify_prism_frame();
    HRESULT verify_thickness_dialog();
    bool verify_adjustment_fields(HWND dialog);
    HRESULT verify_surface_cache();
    HRESULT verify_window_icons();
    bool verify_native_state(launcher::DockState expected);
    HRESULT verify_grid_spacing();
    HRESULT verify_grid_screen_order();
    HRESULT verify_font_axes();
    HRESULT verify_tab_metrics();
    HRESULT verify_drawing_recovery();
    HRESULT verify_display_refresh();
    HRESULT verify_taskbar_hide();
    HRESULT verify_snapshot_copy();

    // Native pointer, tooltip and tab checks
    HRESULT verify_icon_tooltips(bool expanded);
    HRESULT verify_icon_clicks(bool expanded);
    HRESULT verify_tab_selection();
    HRESULT verify_tab_gap_hover();
    HRESULT verify_tab_stacking();
    HRESULT verify_hover(bool expanded = true);

    // Native version, menu and presentation checks
    bool settle_version_discovery();
    HRESULT verify_installed_versions();
    HRESULT verify_version_activation();
    HRESULT verify_version_discovery();
    HRESULT verify_item_presentations();
    HRESULT verify_pending_overlay();
    HRESULT verify_version_menu_pagination();

    HINSTANCE instance_{};
    HWND window_{};
    HICON large_window_icon_{};
    HICON small_window_icon_{};
    launcher::Configuration configuration_;
    launcher::Layout layout_;
    std::size_t active_tab_ = 0;
    launcher::PeekController peek_;
    std::uint64_t launch_reveal_until_ = 0;
    std::filesystem::path config_path_;
    std::filesystem::path config_directory_;
    launcher::FileLookup files_;
    launcher::AutomaticUpdateSchedule updater_schedule_;
    std::filesystem::path runtime_path_;
    std::wstring pending_runtime_error_;
    Log& log_;
    launcher::NativeBackgroundExecutor& background_;
    std::shared_ptr<FilesystemDiagnostics> filesystem_diagnostics_;
    std::unique_ptr<launcher::AppNotification> filesystem_notification_;
    std::map<launcher::VersionSearchKey, launcher::PerSearchNoticeState> filesystem_notice_states_;
#if LAUNCHER_VERSION_TEST_HOOKS
    std::shared_ptr<launcher::VersionScenarios> scenario_;
    std::filesystem::path scenario_path_;
#endif
    launcher::RuntimeAdjustments runtime_;
    launcher::ActiveVersions active_versions_;
    launcher::EffectiveSettings effective_;
    launcher::NativeDesktopIconSize desktop_icons_;
    launcher::DesktopIconSizeSubscription desktop_icon_events_;
    UINT taskbar_created_message_ = 0;
    bool reconnect_desktop_icon_events_ = false;
    std::wstring resolved_font_family_;
    bool typographic_font_family_ = false;
    bool automatic_optical_size_ = false;
    UINT dpi_ = 96;
    float width_dip_ = 0.0F;
    float height_dip_ = 0.0F;
    float parallel_span_dip_ = 0.0F;
    float panel_depth_dip_ = 0.0F;
    float tab_depth_dip_ = 0.0F;
    float tab_slope_dip_ = 8.0F;
    float tab_label_padding_dip_ = 12.0F;
    float drawn_icon_size_dip_ = 0.0F;
    float icon_gap_dip_ = 0.0F;
    D2D1_RECT_F panel_bounds_{};
    POINT render_offset_px_{};
    Monitor monitor_;
    launcher::DockPlacement placement_;
    launcher::DockAnimation motion_;
    bool motion_active_ = false;
    ComPtr<IWICBitmap> motion_frame_;
    WICRect motion_crop_{};
    double expansion_ = 0;
    std::optional<launcher::DockState> applied_state_;
    bool smoke_mode_ = false;
    bool snapshot_hotkey_registered_ = false;
    bool restart_pending_ = false;
    std::optional<jmd::FileWatcher> settings_watcher_;
    bool settings_reload_pending_ = false;
    std::shared_ptr<RestartCompletion> restart_completion_;
    std::jthread restart_worker_;
    std::optional<win32::WindowTextReply> restart_arguments_reply_;
    bool test_ui_mode_ = false;
    bool diagnostics_enabled_ = false;
    bool diagnostics_reported_ = false;
    bool diagnostics_final_reported_ = false;
    ULONGLONG diagnostics_started_ = 0;
    mutable Diagnostics diagnostics_;
    bool arranging_ = false;
    bool interaction_hold_ = false;
    bool menu_active_ = false;
    bool hidden_to_taskbar_ = false;
    bool taskbar_transition_ = false;
    std::vector<LazyShellMenu*> active_shell_frames_;
    VersionMenuSession* active_version_menu_ = nullptr;
    inline static thread_local Impl* menu_key_target_ = nullptr;
    HWND tooltip_window_{};
    std::size_t tooltip_tool_count_ = 0;
    bool tooltip_active_ = false;
    bool tooltip_visible_notified_ = false;
    HWND adjustment_dialog_{};
    std::optional<DragState> drag_;
    std::optional<std::size_t> pressed_icon_;
    std::optional<std::size_t> hovered_icon_;
    std::optional<std::size_t> menu_icon_;
    std::optional<std::size_t> hovered_tab_;
    std::vector<std::shared_ptr<LaunchCompletion>> launch_completions_;
    bool launch_dialog_active_ = false;
    std::size_t smoke_launch_count_ = 0;
    std::size_t smoke_chirp_count_ = 0;
    std::optional<std::pair<std::size_t, std::size_t>> smoke_last_launch_;
    std::optional<launcher::LaunchAction> smoke_cached_launch_;
    std::wstring smoke_cached_launch_label_;
    std::wstring smoke_properties_target_;
    bool mouse_tracked_ = false;
    bool gap_tracking_ = false;
    bool fullscreen_message_pending_ = false;
    bool desktop_redraw_message_pending_ = false;
    bool refreshing_display_ = false;
    bool display_layout_failed_ = false;
    std::optional<std::uint64_t> display_change_at_;
    UINT_PTR timer_id_ = 0;
    UINT_PTR timer_generation_ = 0;
    launcher::Pending timer_pending_ = launcher::Pending::none;
    HWND initial_foreground_{};
    HWINEVENTHOOK foreground_hook_{};
    HWINEVENTHOOK desktop_hook_{};
    std::array<HWINEVENTHOOK, kFullscreenObjectEvents.size()> object_hooks_{};
    mutable HWND last_display_window_{};
    mutable SkippedOverlay logged_overlay_;
    mutable bool candidate_log_initialized_ = false;
    mutable HWND logged_candidate_{};
    mutable DWORD logged_candidate_process_ = 0;
    mutable bool logged_candidate_fullscreen_ = false;
    mutable bool logged_candidate_maximized_ = false;
    mutable bool logged_candidate_native_bounds_ = false;
    inline static Impl* event_target_ = nullptr;
    std::vector<TabVisual> tabs_;
    std::vector<std::size_t> tab_draw_order_;
    std::vector<IconVisual> icons_;
    launcher::icons::IconImages icon_images_;
    launcher::MenuIcons menu_icons_;
    std::map<ItemBinding, ItemPresentationRecord> item_presentations_;
    std::size_t active_presentations_ = 0;
    std::uint64_t admitted_presentation_bytes_ = 0;
    std::uint64_t presentation_visit_ = 0;
    ComPtr<IWICBitmapSource> fallback_item_image_;
    UINT fallback_item_size_ = 0;
    ComPtr<IWICBitmapSource> pending_overlay_image_;
    ComPtr<ID2D1Bitmap> pending_overlay_bitmap_;
    UINT pending_overlay_size_ = 0;
    unsigned pending_overlay_slats_ = 0;
    std::unique_ptr<launcher::VersionDiscoveryService> versions_;
    std::vector<launcher::VersionSearchKey> version_keys_;
    std::vector<std::pair<launcher::VersionSearchKey, std::wstring>> reported_adobe_targets_;
    std::map<launcher::VersionSearchKey, launcher::VersionDiscoveryState> version_presentations_;
    std::map<launcher::VersionSearchKey, std::shared_ptr<const launcher::VersionDiscoveryAttempt>> logged_version_attempts_;
    std::optional<std::size_t> shown_version_tab_;
    bool version_gesture_dispatch_ = false;
    bool version_adopting_ = false;
    bool version_view_rebuilding_ = false;
    std::vector<PendingVersionLaunch> pending_version_launches_;
    ComPtr<ID2D1Factory> d2d_factory_;
    ComPtr<IDWriteFactory> write_factory_;
    ComPtr<IWICImagingFactory> wic_factory_;
    ComPtr<IDWriteTextFormat> text_format_;
    ComPtr<ID2D1RenderTarget> drawing_target_;
    ComPtr<IWICBitmap> preview_bitmap_;
    ComPtr<IWICBitmap> window_bitmap_;
    LayeredFrame layered_frame_;
    std::vector<SurfaceCache> surfaces_;
    AmbientShadow ambient_;
    std::uint64_t surface_builds_ = 0;
    double surface_build_elapsed_ms_ = 0.0;
    ComPtr<ID2D1SolidColorBrush> outline_;
    ComPtr<ID2D1SolidColorBrush> text_brush_;
};

} // namespace launcher::app
