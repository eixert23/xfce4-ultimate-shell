#ifndef SHELL_PLUGIN_H
#define SHELL_PLUGIN_H

#include <gtk/gtk.h>
#include "i18n.h"
#include <libxfce4panel/libxfce4panel.h>
#include <xfconf/xfconf.h>
#include "window-tracker.h"

typedef enum {
    LAYOUT_MACOS = 0,
    LAYOUT_WINDOWS = 1
} ShellLayoutMode;

/* The one palette everything in the shell is drawn with */
/* The three panels the shell offers. One is active at a time, decided by the
   layout mode, but each keeps its own arrangement so switching does not lose
   what you set up. */
typedef enum {
    SHELL_ARR_WIN = 0,     /* bottom panel, Windows layouts */
    SHELL_ARR_MAC,         /* top bar, macOS                */
    SHELL_ARR_GNOME,       /* top bar, GNOME                */
    SHELL_ARR_COUNT
} ShellArrangement;

/* Sections of the panel a built-in widget can be placed in. */
typedef enum {
    SHELL_SEC_LEFT = 0,
    SHELL_SEC_CENTER,
    SHELL_SEC_RIGHT,
    SHELL_SEC_COUNT
} ShellSection;

typedef struct {
    GdkRGBA bg, fg, accent, accent_fg, hover, border;
    gboolean dark;
} ShellPalette;

typedef enum {
    START_STYLE_DEFAULT    = 0,
    START_STYLE_WIN7       = 1,
    START_STYLE_WIN11      = 2,
    START_STYLE_WHISKER    = 3,
    START_STYLE_FULLSCREEN = 4,
    START_STYLE_WIN10      = 5,   /* Windows 10 Tiles Menu */
    START_STYLE_GNOME      = 6    /* GNOME App Grid */
} StartMenuStyle;
#define START_STYLE_COUNT 7

typedef enum {
    START_BTN_MODE_ICON_LABEL = 0,
    START_BTN_MODE_ICON_ONLY  = 1,
    START_BTN_MODE_LABEL_ONLY = 2
} StartButtonMode;

typedef enum {
    START_CAT_DISPLAY_ICON_LABEL = 0,
    START_CAT_DISPLAY_ICON_ONLY  = 1,
    START_CAT_DISPLAY_LABEL_ONLY = 2,
    START_CAT_DISPLAY_HIDDEN     = 3    /* Launchpad only: no category row, one A-Z run of pages */
} StartCatDisplayMode;

typedef enum {
    START_SEARCH_POS_DEFAULT = 0,
    START_SEARCH_POS_TOP     = 1,
    START_SEARCH_POS_BOTTOM  = 2
} StartSearchPosMode;

typedef enum {
    CAL_STYLE_WIN7  = 0,
    CAL_STYLE_WIN10 = 1,
    CAL_STYLE_WIN11 = 2,
    CAL_STYLE_GNOME = 3
} CalendarStyle;

typedef enum {
    CLOCK_FMT_TIME_TOP  = 0,
    CLOCK_FMT_DATE_TOP  = 1,
    CLOCK_FMT_TIME_ONLY = 2,
    CLOCK_FMT_TIME_ONLY_PURE = 3
} ClockFormatMode;

typedef enum {
    DOCK_POS_BOTTOM = 0,
    DOCK_POS_LEFT   = 1,
    DOCK_POS_RIGHT  = 2
} DockPositionMode;

typedef enum {
    DOCK_HIDE_NEVER       = 0,
    DOCK_HIDE_INTELLIGENT = 1,
    DOCK_HIDE_ALWAYS      = 2,
    DOCK_HIDE_GRID        = 3     /* out of sight, except in the App Grid (vanilla GNOME) */
} DockAutohideMode;

typedef enum {
    IND_STYLE_WIN11  = 0,
    IND_STYLE_WIN10  = 1,
    IND_STYLE_PLASMA = 2,
    IND_STYLE_NONE   = 3
} TaskbarIndicatorStyle;

typedef enum {
    DOCK_IND_DOT  = 0,   /* macOS dot */
    DOCK_IND_PILL = 1,   /* wide pill (default) */
    DOCK_IND_DOTS = 2,   /* one dot per window, up to 3 */
    DOCK_IND_LINE = 3,
    DOCK_IND_NONE = 4
} DockIndicatorStyle;

typedef enum {
    TASKBAR_ALIGN_CENTER = 0,
    TASKBAR_ALIGN_LEFT   = 1
} TaskbarAlignMode;

typedef struct {
    XfcePanelPlugin       *plugin;
    XfconfChannel         *channel;
    ShellLayoutMode        mode;
    gboolean               gnome_style;
    gboolean               super_key_start;   /* the Super (Windows) key opens the start menu */   /* LAYOUT_MACOS shaped as GNOME: [WS App] [Clock] [Tray QS] + dock */
    StartMenuStyle         start_style;
    CalendarStyle          cal_style;
    ClockFormatMode        clock_format;
    TaskbarIndicatorStyle  ind_style;

    /* Per-Mode Panel Row Size Persistence */
    gint                   win_panel_size;
    gint                   win_panel_gap;    /* Windows panel: extra room above and below its items */
    gint                   mac_panel_size;
    gint                   panel_length[SHELL_ARR_COUNT];      /* XFCE panel length in percent (10..100) */
    gboolean               applying_layout_size;
    gint64                 size_guard_until;   /* ignore panel size reports until then (startup, layout switch) */

    /* Clock & Date Text Customization Options */
    gint                   clock_time_pt;
    gint                   clock_date_pt;
    gint                   clock_time_weight;
    gint                   clock_date_weight;
    gboolean               clock_24h;
    gboolean               clock_show_seconds;
    gint                   clock_date_fmt;
    gint                   clock_line_spacing;
    gchar                 *clock_date_custom;   /* strftime text for "Custom" */
    gboolean               clock_mac_show_day;
    gboolean               clock_mac_show_date;
    gboolean               cal_week_numbers;

    /* Network speed indicator */
    gboolean               net_speed_show;


    /* Taskbar & Hover Preview Options */
    TaskbarAlignMode       tb_align;
    gint                   tb_icon_size;
    gint                   tb_icon_spacing;
    gint                   tb_icon_padding;
    gboolean               tb_show_inactive_ind;
    gint                   dock_ind_style;      /* DockIndicatorStyle */
    gboolean               dock_ind_urgent_pulse;
    gchar                 *dock_ind_color;
    gchar                 *dock_ind_inactive_color;
    gchar                 *dock_ind_urgent_color;
    gboolean               ind_urgent_pulse;    /* orange pulse on apps that need attention */
    gchar                 *ind_color;           /* active,   "" = follow the accent colour */
    gchar                 *ind_inactive_color;  /* inactive, "" = same as active */
    gchar                 *ind_urgent_color;    /* attention, "" = orange */
    gboolean               show_thumbnails;
    gboolean              tb_middle_click_close;
    gboolean               gtk4_colours;        /* the theme's colours in libadwaita apps too */
    gboolean               tb_all_workspaces;   /* FALSE: only the windows of the current workspace */
    gboolean               show_desktop_enabled;
    gint                   show_desktop_width;  /* its height on an upright panel */
    gboolean               show_notif_icon;

    /* Start Button & Per-Style Menu Customization Options */
    StartButtonMode        start_btn_mode;
    gchar                 *ui_language;         /* "" = follow the system language, else "es", "fr", … */
    gchar                 *start_btn_label;
    gchar                 *start_btn_icon;
    gint                   start_menu_w;
    gint                   start_menu_h;
    gint                   start_style_w[START_STYLE_COUNT];
    gint                   start_style_h[START_STYLE_COUNT];
    gint                   start_style_cat_icon[START_STYLE_COUNT];
    gint                   start_style_cat_pt[START_STYLE_COUNT];
    gint                   start_style_cat_weight[START_STYLE_COUNT];
    gint                   start_style_cat_spacing[START_STYLE_COUNT];
    gint                   start_style_list_icon[START_STYLE_COUNT];
    gint                   start_style_grid_icon[START_STYLE_COUNT];
    gint                   start_style_label_pt[START_STYLE_COUNT];
    /* Launchpad and App Grid only: room between the icons. Below START_AUTO_* = by the screen. */
    gint                   start_style_gap_x[START_STYLE_COUNT];
    gint                   start_style_gap_y[START_STYLE_COUNT];
    gint                   start_style_grid_cols[START_STYLE_COUNT];
    gint                   start_style_fs_rows;
    gint                   start_gnome_rows;    /* GNOME App Grid rows (Launchpad uses start_style_fs_rows) */
    gchar                 *win10_tile_sizes;
    gchar                 *win10_tile_pos;
    gchar                 *win10_groups;       /* tile group names, ";"-separated, in order */     /* "app.desktop=col,row;..." free tile placement */   /* "app.desktop=s;other.desktop=w" (s/m/w) */
    StartCatDisplayMode    start_style_cat_mode[START_STYLE_COUNT];
    StartSearchPosMode     start_style_search_pos[START_STYLE_COUNT];
    gboolean               start_style_show_desc[START_STYLE_COUNT];
    gboolean               start_style_hover_cat[START_STYLE_COUNT];

    /* Favorites & Windows 7 Extra Shortcuts */
    gchar                 *start_favorites;
    gboolean               win7_show_pictures;
    gboolean               win7_show_music;
    gboolean               win7_show_videos;
    gboolean               win7_show_trash;
    gboolean               win7_show_terminal;
    gint           win7_places_weight;

    /* Shared Start Menu Visual & Footer Options */
    gint                   start_opacity;
    gint                   card_opacity;
    gboolean               popup_blur;               /* blur what is behind popups and menus */
    gboolean               bar_blur;                 /* the same behind the panel and the dock */
    gint                   bar_prev_panel, bar_prev_dock, bar_prev_dock_u;
    gint                   blur_prev_pop, blur_prev_card;   /* opacities from before it was ticked, 0 = none */
    gboolean               start_hover_effect;
    gboolean               start_generic_names;
    gint                   search_btn_style;        /* 0 icon, 1 search box (taskbar) */
    gboolean               search_files;            /* searches find files in the home folder too */
    gboolean               start_show_recommended;   /* Recent & Recommended section (off by default) */
    gboolean               start_recommend_files;
    gboolean               start_whisker_grid;       /* Whisker: show apps as icons */
    gboolean               win10_show_tiles;         /* Windows 10 menu: pinned tiles pane */
    gboolean               start_show_user_header;
    gint                   start_launcher_buttons;   /* user and power buttons in Launchpad / App Grid: 1 = show, 0 and 2 = hide */
    gboolean               start_show_lock;
    gboolean               start_show_logout;
    gboolean               start_show_restart;
    gboolean               start_show_shutdown;
    guint                  rebuild_debounce_id;

    /* System Tray & PulseAudio Customization Options */
    gboolean               tray_show_all;
    gboolean       tray_menu_is_primary;
    gboolean       tray_quick_settings;   /* Sound / Network / Power (+ Bluetooth, mic) as one Quick Settings panel */
    gboolean       tray_qs_bluetooth;     /* Bluetooth icon joins the Quick Settings group */
    gint           tray_qs_style;         /* Quick Settings look: 0 = automatic (follows the layout), 1 = Windows 11, 2 = macOS, 3 = GNOME */
    gboolean       tray_request_symbolic;
    gboolean               tray_hide_new_default;
    gboolean               tray_enable_network;
    gboolean               tray_enable_audio;
    gboolean               tray_enable_battery;
    gboolean               tray_enable_clipboard;
    gboolean              tray_enable_removable;
    gboolean              tray_enable_bluetooth;
    gboolean              tray_enable_screenshot;
    gint                   tray_icon_size;
    gint                   tray_icon_spacing;
    gboolean               audio_key_shortcuts;
    gboolean               audio_show_rec_ind;
    gint                   audio_vol_step;
    gint                   audio_max_vol;
    gint                   audio_notif_mode;
    gchar                 *audio_mixer_cmd;
    gboolean               audio_mpris_enabled;
    gboolean               audio_mpris_keys;
    gboolean               audio_mpris_all;
    gboolean               audio_mpris_focus;
    gchar                 *audio_known_players;
    gchar                 *audio_persistent_players;
    gchar                 *audio_ignored_players;

    /* macOS Top Bar Windowck Customization Options */
    gboolean               winck_enabled;
    gint                   titlebar_btn_side; /* 0 = title bars follow the top-bar side, 3 = don't touch */
    gint                   winck_pos; /* WINCK_*: the side and order of the window buttons */
    gchar                 *desktop_label;   /* global menu: name shown with no window focused ("" = Finder) */

    /* macOS Dock Customization Options */
    DockPositionMode       dock_pos;
    DockAutohideMode       dock_autohide;
    gint                   dock_icon_size;
    gboolean               dock_magnify;
    gboolean              dock_show_tooltips;
    gint                   panel_opacity;     /* the panel's own background; the dock has its own */
    gint                   dock_opacity;
    gboolean               dock_full_width;   /* bottom: full width; left/right: full height */
    gint                   dock_style;        /* 0 = macOS dock, 1 = Ubuntu dock (left, full height, no zoom) */
    gint                  dock_full_width_layout;
    gboolean               gm_show_icon;
    gint                   gm_icon_size;
    gboolean               gm_show_name;
    gint                   gm_name_weight;     /* 0 regular, 1 medium, 2 bold */
    gint                   gm_name_max;
    gchar                 *dock_slots[SHELL_SEC_COUNT];   /* dock arrangement, per style */
    GHashTable            *hosted;      /* module name -> hosted native plugin widget */
    gboolean               dock_show_trash;
    gboolean               dock_show_launchpad;
    gint                   dock_border_w;
    gint                   dock_radius_val;
    gint                   dock_pad_h;
    gint                   dock_pad_v;
    gint                   dock_zoom_scale;
    gboolean               dock_icon_shadow;
    gint      dock_ubu_mode;            /* Ubuntu dock: 0 strip, 1 macOS-style, 2 panel */
    gboolean  dock_use_panel_widgets;   /* panel mode: offer the panel's items too */
    gint                   dock_Icon_shadow_pad;
    gint                   prefs_w;
    gint                   prefs_h;
    gchar                 *dock_border_color;
    gchar                 *dock_launchpad_icon;
    gchar                 *mac_apple_icon;
    gint                   start_btn_icon_size;
    gint                   mac_apple_icon_size;
    gint                   dock_border_opacity;
    gint                   dock_edge_dist;
    gint                   dock_ends;           /* full-length Ubuntu dock: space at both ends */
    gint                  dock_hide_delay_sec;
    gint                   winck_btn_pad;
    gint                  winck_btn_size;

    gboolean               dark_mode;
    gchar                 *ui_font;            /* "" = system font */
    gint                   ui_radius;          /* -1 = theme default (popups & Start Menu) */
    gint                   ui_btn_radius;      /* -1 = theme default (panel buttons) */
    gint                   ui_border_w;        /* -1 = theme default */
    gchar                 *ui_border_color;    /* "" = theme default */
    gchar                 *ui_hover_color;     /* "" = theme default */
    gboolean               ui_popup_shadow;
    gboolean               ui_panel_frameless; /* make xfce4-panel's own background + edge line invisible */
    gboolean               ui_panel_shadow;    /* shell-drawn shadow under the panel */
    gboolean               wm_fill_maximized;  /* maximized terminals fill the screen (no character-size steps) */
    gboolean               win_panel_expand[SHELL_ARR_COUNT];   /* panel auto-expands when full */
    gint                   win_panel_pos;      /* a WIN_PANEL_* */
    gboolean               win_panel_defloat_max[SHELL_ARR_COUNT]; /* dock to edge + 100% length when a window is maximized */
    gboolean               win_panel_max_active;  /* runtime: maximized window on active workspace */
    guint                  win_panel_defloat_idle; /* coalesced idle source for Wnck defloat updates */
    gint                   win_panel_edge_dist[SHELL_ARR_COUNT];/* panel edge margin (0–64 px) */
    gint                   win_panel_radius[SHELL_ARR_COUNT];   /* panel corner radius (0–24 px) */
    gint                   panel_ends[SHELL_ARR_COUNT];         /* space before the first and after the last item */
    gchar                 *specific_theme_name;

    GtkCssProvider        *dynamic_css;
    UltimateWindowTracker *tracker;

    /* Root Panel Containers */
    GtkWidget *root_box;
    GtkWidget *left_box;
    GtkWidget *center_box;
    GtkWidget *right_box;

    /* Module Widgets */
    GtkWidget *start_btn;
    GtkWidget *mac_top_Controls_box;
    GtkWidget *windowck_widget;
    GtkWidget *global_menu_widget;
    gboolean   gm_standby;   /* AM was unticked: own D-Bus registrar before GM is ticked */
    GtkWidget *taskbar_box;
    GtkWidget *systray_widget;
    GtkWidget             *net_speed_widget;
    GtkWidget *clock_widget;
    GtkWidget *notif_widget;
    GtkWidget *show_desktop_btn;

    /* Standalone macOS Dock Window */
    GtkWidget *dock_window;
    GtkWidget *dock_inner_box;
    GtkWidget *dock_trash_btn;
    /* workspace indicator */
    GtkWidget *ws_widget;
    GtkWidget *app_title_widget;   /* GNOME mode: focused app icon + name */
    GtkWidget *center_group;     /* centered group inside center_box (Windows layouts) */
    gboolean   ws_enabled;
    gint       ws_style;         /* 0 GNOME pills, 1 dots, 2 numbers */
    gint       ws_size;          /* dot size, px */
    gboolean   ws_scroll;
    gboolean   ws_wrap;
    gboolean   ws_hide_single;
    /* Workspace View (Windows 11 Task View style button + overview) */
    GtkWidget *search_btn;
    GtkWidget *workspace_view_btn;

    /* ---- Panel section model (0.6) --------------------------------------
       Which built-in widget sits in which section of the panel, and in what
       order. Captured from the live tree the first time, so it reproduces the
       hardcoded layouts exactly, then edited by the user from then on.
       Windows layouts only for now: macOS/GNOME keep their own placement,
       because several widgets move into the dock there. */
    gchar     *layout_slots[SHELL_ARR_COUNT][SHELL_SEC_COUNT];  /* ";"-separated slot ids */
    gboolean   layout_model;                    /* place from the model     */
    gboolean   ws_view_enabled;
    gboolean   ws_view_hover;
    gint       ws_view_delay_ms;
    gboolean   ws_view_live;
    gint       ws_view_style, gnome_ws_view_style;   /* 0 Windows, 1 GNOME; the GNOME layout has its own */
    gboolean   ws_view_super_tab, gnome_ws_view_super_tab;   /* the GNOME layout has its own: off */
    gint       win_layout;
    gboolean   tray_ibus_modern;
    gint       anim_mode;     /* 0 off, 1 fade, 2 slide */
    gint       anim_style;    /* 1 fade, 2 slide - kept while animations are off */
    gint       anim_speed;    /* percent: 50 = twice as fast, 200 = half speed */   /* run IBus with the StatusNotifier tray icon */       /* Windows panel layout, see WIN_LAYOUT_* */
} UltimateShell;

enum {
    WIN_LAYOUT_CLASSIC   = 0,  /* [Start Taskbar]          ...        [WS Tray Clock] */
    WIN_LAYOUT_WS_LEFT   = 1,  /* [WS]       [Start Taskbar]          [Tray Clock]    */
    WIN_LAYOUT_START_WS  = 2,  /* [Start WS] [Taskbar]                [Tray Clock]    */
    WIN_LAYOUT_WIN11     = 3   /* [ ]        [Start Taskbar]          [WS Tray Clock] */
};

void shell_apply_layout(UltimateShell *shell, ShellLayoutMode new_mode);
void shell_apply_theme(UltimateShell *shell);
void shell_apply_appearance_css(UltimateShell *shell);
void shell_palette_get(UltimateShell *shell, ShellPalette *out);
/* Panel section model (see shell-plugin.c) */
ShellArrangement shell_arrangement   (UltimateShell *shell);
void     shell_layout_capture        (UltimateShell *shell);
void     shell_layout_store          (UltimateShell *shell);
void     shell_layout_reset_to_preset(UltimateShell *shell);
gchar  **shell_layout_saved_names    (UltimateShell *shell);   /* g_strfreev() */
gboolean shell_layout_save_named     (UltimateShell *shell, const gchar *name);
gboolean shell_layout_load_named     (UltimateShell *shell, const gchar *name);
gboolean shell_layout_delete_named   (UltimateShell *shell, const gchar *name);
void     shell_layout_apply_model    (UltimateShell *shell);
/* A dock treated as a panel can carry panel items; these say which, and
   whether it is doing so now, so the dock can resolve them to widgets. */
gboolean    shell_dock_panel_slot        (const gchar *id);
/* Gap between the dock and the screen edge as it applies now */
gint        shell_dock_edge_gap          (UltimateShell *shell);
/* A maximized window keeps the same gap from a floating dock or panel as that has
   from the screen edge, up to this many pixels: the space is taken twice. */
#define SHELL_WINDOW_GAP_MAX 10
gboolean    shell_dock_hosts_panel_widgets(UltimateShell *shell);
GtkWidget  *shell_dock_panel_widget      (UltimateShell *shell, const gchar *id);
gboolean    shell_dock_claims            (UltimateShell *shell, const gchar *id);

gboolean shell_layout_model_is_empty (UltimateShell *shell);
gboolean shell_slot_is_placed        (UltimateShell *shell, const gchar *id);
gboolean     shell_os_is_like        (const gchar *id);   /* "debian", "ubuntu", "fedora"… */
const gchar *shell_appmenu_help      (void);   /* how to get the app-menu helper on this system */

GtkWidget *shell_create_popup_window(GtkWidget *toggle_btn, gint width, gint height, gboolean resizable);
void shell_toggle_popup_window(GtkToggleButton *btn, GtkWidget *popup_win);
void shell_reposition_popup_window(GtkToggleButton *btn, GtkWidget *popup_win);
/* saved as numbers: close, minimize, maximize - minimize, maximize, close - close, maximize, minimize */
enum { WINCK_MACOS = 0, WINCK_RIGHT = 1, WINCK_LEFT = 2 };
gboolean shell_winck_on_left(UltimateShell *shell);
gint     shell_anim_ms(gint base_ms);   /* 0 when animations are off */
void     shell_popup_hide(GtkWidget *win);          /* close with the exit animation */
void     shell_popup_cancel_close(GtkWidget *win);
void     shell_tip_yields(GtkWidget *btn);           /* no tip while a popup is open */
/* The Windows panel's screen edge. On the left and right it runs from top to bottom. */
enum { WIN_PANEL_BOTTOM = 0, WIN_PANEL_TOP, WIN_PANEL_LEFT, WIN_PANEL_RIGHT };
GtkPositionType shell_panel_edge(UltimateShell *shell);
gboolean        shell_panel_vertical(UltimateShell *shell);
void            shell_label_fit_width(GtkLabel *l, gint room);     /* breaks its text, then makes it smaller */
/* the same for one item: the dock may hold it instead of the panel */
GtkPositionType shell_item_edge(UltimateShell *shell, const gchar *id);
gboolean        shell_item_vertical(UltimateShell *shell, const gchar *id);
void            shell_dock_items_align(UltimateShell *shell);      /* the panel items in a dock on its side */
gint            shell_item_text_width(UltimateShell *shell, const gchar *id);
gint            shell_panel_text_width(UltimateShell *shell);      /* room for text in an upright panel */
void     shell_popup_hide_now(GtkWidget *win);      /* without an animation */
gboolean shell_popup_is_open(GtkWidget *win);       /* visible and not fading out */
gboolean shell_place_popup_at_button(GtkWidget *btn, gint pw, gint ph, gboolean centered, gint *x, gint *y);
void shell_popup_menu_at_button(GtkMenu *menu, GtkWidget *btn, const GdkEvent *ev);

/* Items that change the style of something from its right-click menu */
typedef enum { SHELL_STYLE_START, SHELL_STYLE_CALENDAR, SHELL_STYLE_QUICK, SHELL_STYLE_WS } ShellStyleKind;
/* Launchpad and App Grid: the slider's first step, one below the smallest size, is "Automatic" */
#define START_AUTO_ICON 30
#define START_GNOME_COLS 7                   /* App Grid: 7 x 3 */
#define START_AUTO_PT    7
#define START_AUTO_GAP  (-4)
GtkWidget *shell_style_menu_item(UltimateShell *shell, ShellStyleKind kind);
#define ULT_WM_CLASS "Ultimate Shell"        /* the settings window and its questions */
/* The shell's own icons for the button that opens a menu or the apps, and which one each button starts with */
#define ULT_ICON            "ultimateshell-start-"
#define ULT_ICON_APPLE      ULT_ICON "spiral-symbolic"
#define ULT_ICON_START      ULT_ICON "sea"
#define ULT_START_ICON_PX   32
#define ULT_ICON_LAUNCHPAD  ULT_ICON "violet"
#define ULT_ICON_APPGRID    ULT_ICON "grid-dark"
const gchar *dock_apps_icon_default(UltimateShell *shell);
GtkWidget *shell_layout_menu_item(UltimateShell *shell);        /* Switch Layout */
GtkWidget *shell_quick_settings_menu_item(UltimateShell *shell);        /* turns it off, or on again */
/* for a button without a menu of its own: adds the items to the panel's menu */
void       shell_style_attach(UltimateShell *shell, GtkWidget *btn, ShellStyleKind kind);

GtkWidget *shell_create_badged_icon(GtkWidget *base_icon, GtkWidget **out_badge_label);
void shell_set_badge_count(GtkWidget *badge_label, guint count);

void windowck_apply_settings(UltimateShell *shell);

void shell_launch_app_info(GAppInfo *app);
/* Colour for running-app indicators on both the taskbar and the dock */
void shell_indicator_rgba(UltimateShell *shell, GdkRGBA *out);
void shell_indicator_colors(UltimateShell *shell, GdkRGBA *active, GdkRGBA *inactive, GdkRGBA *urgent);
void shell_taskbar_mark_colors(UltimateShell *shell, GdkRGBA *active, GdkRGBA *inactive, GdkRGBA *urgent);
gint shell_panel_inset(UltimateShell *shell);   /* from the panel's edge to a highlight in it, 0 = none */
void shell_dock_indicator_colors(UltimateShell *shell, GdkRGBA *active, GdkRGBA *inactive, GdkRGBA *urgent);

#endif
