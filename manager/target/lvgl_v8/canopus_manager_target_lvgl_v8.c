/*
 * Xiaomi Band 9 LVGL v8 Manager target backend.
 *
 * Target identity and firmware addresses are supplied by the selected target config. It is
 * resident-first: its constructor only records target identity. The supervisor
 * invokes the exported install entry from a /dev/canopus write made by miwear,
 * then install registers one writable page descriptor and one launcher record.
 * The page maps the portable Manager snapshot to stock LVX rows; firmware widget
 * pointers remain private to this target backend. Device testing must treat
 * reboot as the reliable recovery path until concurrent callback drain is proven.
 */
#include <stddef.h>
#include <stdint.h>

#include "canopus_manager_target.h"
#include "canopus_target_config.h"
#include "canopus_veneer.h"
#include "canopus_client.h"
#include "canopus_manager_native.h"
#include "canopus_memory.h"
#include "canopus_supervisor.h"
#include "canopus_i18n.h"
#include "canopus_supervisor_platform.h"

/* Capability defaults: layout macros (CANOPUS_MGR_APPINFO_1028 / 190) only select
 * firmware struct offsets; UI, style, color, and launcher-publish features are
 * controlled by orthogonal capability macros below.
 *
 * n66 (Band 9 3.1.35) needs HAS_MODULE_UI too. It is the lane that publishes
 * module pages at all -- canopus_manager_target_app_publish has an n66 branch --
 * but it selects neither APPINFO_1028 nor APPINFO_190, so without this every
 * module-page branch compiled out. A module's NAVIGATION_HEADER then fell
 * through the pre-scan to the "not a row" refusal and the whole tree was
 * rejected with ERR_BACKEND: a module page that renders nothing. */
#if defined(CANOPUS_MGR_APPINFO_1028)
#ifndef CANOPUS_MGR_COLOR_ARGB8888
#define CANOPUS_MGR_COLOR_ARGB8888 1
#endif
#ifndef CANOPUS_MGR_STYLE_V9
#define CANOPUS_MGR_STYLE_V9 1
#endif
#ifndef CANOPUS_MGR_HAS_MODULE_UI
#define CANOPUS_MGR_HAS_MODULE_UI 1
#endif
#ifndef CANOPUS_MGR_HAS_LAUNCHER_PUBLISH
#define CANOPUS_MGR_HAS_LAUNCHER_PUBLISH 1
#endif
#elif defined(CANOPUS_MGR_APPINFO_190)
#ifndef CANOPUS_MGR_COLOR_ARGB8888
#define CANOPUS_MGR_COLOR_ARGB8888 1
#endif
#elif defined(CANOPUS_MGR_APPINFO_N66)
#ifndef CANOPUS_MGR_HAS_MODULE_UI
#define CANOPUS_MGR_HAS_MODULE_UI 1
#endif
#endif

/* Overview, module list, module detail, and a fourth page for module UIs
 * (ctx->ui). */
#define CANOPUS_TARGET_MANAGER_SLOTS 4u /* OVERVIEW, MODULES/DEVICE_INFO, DETAIL, MODULE_UI */
#define CANOPUS_TARGET_PAGE_COUNT 5u
#define CANOPUS_TARGET_PAGE_MODULE_UI 3u
#define CANOPUS_TARGET_PAGE_OVERVIEW 0u
#define CANOPUS_TARGET_PAGE_MODULES 1u
#define CANOPUS_TARGET_PAGE_DETAIL 2u
#define CANOPUS_TARGET_PAGE_DEVICE_INFO 4u
/* The static page contexts dominate BSS on this target. The exact Kmem heap
 * only leaves ~139 KiB, so a bring-up build can lower the row ceiling without
 * changing the code path. Production stays at 25. */
#ifndef CANOPUS_TARGET_UI_MAX_ROWS
#define CANOPUS_TARGET_UI_MAX_ROWS 25u
#endif
#define CANOPUS_TARGET_UI_MAX_LABELS 6u
#define CANOPUS_TARGET_UI_MAX_IMAGES 2u
#define CANOPUS_TARGET_UI_MAX_PROGRESS 4u
/* A module page draws the rounded cards it groups rows under as sections that
 * carry only a background; the Manager's own pages use sections as captions. */
#define CANOPUS_TARGET_UI_MAX_CARDS 4u
#define CANOPUS_TARGET_MODULE_FLAG_SIGNATURE_OK (1u << 0)
#define CANOPUS_TARGET_ROW_STATUS 1u
#define CANOPUS_TARGET_ROW_ACTION 2u
#define CANOPUS_TARGET_ROW_SWITCH 3u
#define CANOPUS_TARGET_TRAILING_NONE 0u
#define CANOPUS_TARGET_TRAILING_SWITCH 1u
#define CANOPUS_TARGET_TRAILING_FORWARD 12u
#define CANOPUS_TARGET_ALIGN_TOP_MID 2u
#define CANOPUS_TARGET_ALIGN_LEFT_MID 7u
#define CANOPUS_TARGET_ALIGN_RIGHT_MID 8u
#define CANOPUS_TARGET_ALIGN_OUT_BOTTOM_MID 14u
#ifndef CANOPUS_TARGET_FONT_FAMILY
#define CANOPUS_TARGET_FONT_FAMILY "MiSans-Regular"
#endif
/* The three v8 panels differ (192x490, 336x480, 212x520); everything is laid
 * out against the real panel width. */
#ifndef CANOPUS_MGR_SCREEN_WIDTH
#ifdef CANOPUS_SUP_DISPLAY_WIDTH
#define CANOPUS_MGR_SCREEN_WIDTH CANOPUS_SUP_DISPLAY_WIDTH
#else
#define CANOPUS_MGR_SCREEN_WIDTH 336
#endif
#endif
#ifndef CANOPUS_MGR_CONTENT_TOP
#define CANOPUS_MGR_CONTENT_TOP 68
#endif
/* Look of the stock Settings / About pages, measured on 3.1.28 (212x520):
 * big dark cards with ~28 px corners, 26 px titles, grey 20 px captions above
 * 26 px white values. Cards and info blocks are one column, centred with a
 * small margin; text sits CANOPUS_UI_INSET px inside it. */
#define CANOPUS_UI_MARGIN 8
#define CANOPUS_UI_WIDTH (CANOPUS_MGR_SCREEN_WIDTH - 2 * CANOPUS_UI_MARGIN)
#define CANOPUS_UI_INSET 14
#define CANOPUS_UI_TEXT_WIDTH (CANOPUS_UI_WIDTH - 2 * CANOPUS_UI_INSET)
#define CANOPUS_UI_FONT_BODY 26
#define CANOPUS_UI_FONT_SMALL 20
#define CANOPUS_UI_FONT_TITLE 22
#define CANOPUS_UI_LINE_BODY 32
#define CANOPUS_UI_LINE_SMALL 24
#define CANOPUS_UI_CARD_HEIGHT 84
#define CANOPUS_UI_CARD_RADIUS 28
#define CANOPUS_UI_BLOCK_PAD 8
#define CANOPUS_UI_CONTENT_PAD_BOTTOM 32
#define CANOPUS_UI_SWITCH_WIDTH 96
/* Colour values are the firmware's own lv_color_t: 32-bit on 3.1.28 and
 * 3.1.190, RGB565 on 3.1.32 (#8E8E93 caption grey, white text). */
#if defined(CANOPUS_MGR_COLOR_ARGB8888)
#define CANOPUS_UI_COLOR_CAPTION 0xFF8E8E93u
#define CANOPUS_UI_COLOR_TEXT 0xFFFFFFFFu
#else
#define CANOPUS_UI_COLOR_CAPTION 0x8C72u
#define CANOPUS_UI_COLOR_TEXT 0xFFFFu
#endif
#ifndef CANOPUS_SUP_DISPLAY_HEIGHT
#if CANOPUS_MGR_SCREEN_WIDTH <= 192
#define CANOPUS_SUP_DISPLAY_HEIGHT 490
#elif CANOPUS_MGR_SCREEN_WIDTH <= 212
#define CANOPUS_SUP_DISPLAY_HEIGHT 520
#else
#define CANOPUS_SUP_DISPLAY_HEIGHT 480
#endif
#endif
/* One ASCII glyph is about half the font size wide, a CJK glyph a full size,
 * so text is measured in half-size units. */
#define CANOPUS_UI_UNITS(width, font) ((uint32_t)((width) * 2 / (font)))
#define CANOPUS_UI_TEXT_MAX 96u
/* Local-style property numbers. 3.1.28 follows the v9 numbering; the Band 9
 * images use the older one (docs/v8-manager-bringup.md, style tables). */
#if defined(CANOPUS_MGR_STYLE_V9)
#define CANOPUS_STYLE_RADIUS 12
#define CANOPUS_STYLE_BG_COLOR 28
#define CANOPUS_STYLE_BG_OPA 29
#define CANOPUS_STYLE_BORDER_WIDTH 48
#define CANOPUS_STYLE_TEXT_COLOR 88
#else
#define CANOPUS_STYLE_RADIUS 11
#define CANOPUS_STYLE_BG_COLOR 32
#define CANOPUS_STYLE_BG_OPA 33
#define CANOPUS_STYLE_BORDER_WIDTH 50
#define CANOPUS_STYLE_BG_COLOR 32
#define CANOPUS_STYLE_TEXT_COLOR 85
#endif
#if defined(CANOPUS_MGR_STYLE_V9)
#define CANOPUS_STYLE_TEXT_ALIGN 94
#else
#define CANOPUS_STYLE_TEXT_ALIGN 91
#endif
#define CANOPUS_UI_ALIGN_LEFT 1u
#define CANOPUS_UI_ALIGN_CENTER 2u
#define CANOPUS_UI_ALIGN_RIGHT 3u
#define CANOPUS_STYLE_PAD_TOP 16
#define CANOPUS_STYLE_PAD_BOTTOM 17
#define CANOPUS_STYLE_PAD_LEFT 18
#define CANOPUS_STYLE_PAD_RIGHT 19
#define CANOPUS_TARGET_ALIGN_TOP_LEFT 1u
#define CANOPUS_TARGET_EVENT_ALL 0u
#define CANOPUS_TARGET_EVENT_CLICKED 7u
#define CANOPUS_TARGET_EVENT_VALUE_CHANGED 30u

struct firmware_page_descriptor;

typedef int (*page_signal_fn)(struct firmware_page_descriptor *, uint32_t,
                              void *);
typedef int (*page_create_fn)(struct firmware_page_descriptor *, void *,
                              void *);
typedef int (*page_lifecycle_fn)(struct firmware_page_descriptor *);
typedef int (*page_foreground_data_fn)(struct firmware_page_descriptor *,
                                       void *);

#if !defined(CANOPUS_MGR_APPINFO_1028)
/* 3.1.32 and 3.1.190 page managers read the page one dword shorter before the
 * lifecycle state (no async_destroy_state), so the view sits at +0x2c, the
 * signal at +0x30 and create/resume/foreground at +0x48/+0x4c/+0x50; pause,
 * destroy and ui_destroy are back at +0x58/+0x5c/+0x60 after one extra dword.
 * Recovered from on_resume_wrapped (screen gate, state byte +0x24, view +0x2c,
 * callbacks +0x30/+0x4c/+0x50) and set_page_is_anim ({app,page} at +0x16/+0x14,
 * animation count +0x20). */
struct firmware_page_descriptor {
    void *parent_descriptor;                 /* +0x00 */
    uint8_t _pad_04[12];                     /* +0x04 */
    const char *page_name;                    /* +0x10 */
    uint16_t page_id;                         /* +0x14 */
    uint16_t app_id;                          /* +0x16 */
    uint16_t flags;                           /* +0x18 */
    uint8_t _pad_1a[2];                      /* +0x1a */
    int32_t scheduler_deadline;               /* +0x1c */
    int32_t animation_count;                  /* +0x20 */
    uint8_t lifecycle_state;                  /* +0x24 */
    uint8_t cache_policy;                     /* +0x25 */
    uint8_t page_kind;                        /* +0x26 */
    uint8_t _pad_27;                         /* +0x27 */
    void *activity_context;                   /* +0x28 */
    void *root_object;                        /* +0x2c */
    page_signal_fn on_signal;                 /* +0x30 */
    void *runtime_default_56;                 /* +0x34 */
    uint8_t _pad_38[4];                      /* +0x38 */
    void *registry_prev;                      /* +0x3c */
    void *registry_next;                      /* +0x40 */
    void *runtime_parent;                     /* +0x44 */
    page_create_fn on_create;                 /* +0x48 */
    page_lifecycle_fn on_resume;              /* +0x4c */
    page_foreground_data_fn on_foreground_data; /* +0x50 */
    void *unknown_54;                         /* +0x54 */
    page_lifecycle_fn on_pause;               /* +0x58 */
    page_lifecycle_fn on_destroy;             /* +0x5c */
    page_lifecycle_fn on_ui_destroy;          /* +0x60 */
    void *extension_callback_100;             /* +0x64 */
    void *extension_callback_104;             /* +0x68 */
    void *extension_callback_108;             /* +0x6c */
};
#else
struct firmware_page_descriptor {
    void *parent_descriptor;                 /* +0x00 */
    uint8_t _pad_04[12];                     /* +0x04 */
    const char *page_name;                    /* +0x10 */
    uint16_t page_id;                         /* +0x14 */
    uint16_t app_id;                          /* +0x16 */
    uint16_t flags;                           /* +0x18 */
    uint8_t _pad_1a[2];                      /* +0x1a */
    int32_t scheduler_deadline;               /* +0x1c */
    int32_t scheduler_priority;               /* +0x20 */
    uint32_t async_destroy_state;             /* +0x24 */
    uint8_t lifecycle_state;                  /* +0x28 */
    uint8_t cache_policy;                     /* +0x29 */
    uint8_t page_kind;                        /* +0x2a */
    uint8_t _pad_2b;                         /* +0x2b */
    void *activity_context;                   /* +0x2c */
    void *root_object;                        /* +0x30 */
    page_signal_fn on_signal;                 /* +0x34 */
    void *runtime_default_56;                 /* +0x38 */
    uint8_t _pad_3c[4];                      /* +0x3c */
    void *registry_prev;                      /* +0x40 */
    void *registry_next;                      /* +0x44 */
    void *runtime_parent;                     /* +0x48 */
    page_create_fn on_create;                 /* +0x4c */
    page_lifecycle_fn on_resume;              /* +0x50 */
    page_foreground_data_fn on_foreground_data; /* +0x54 */
    void *unknown_58;                         /* +0x58 */
    /* The firmware's pause step (sub_C44B850) calls +0x5c and the following
     * step (sub_C44B890) +0x60: the callbacks sit one slot after the 3.1.32
     * offsets, like everything behind the extra async_destroy_state dword. */
    page_lifecycle_fn on_pause;               /* +0x5c */
    page_lifecycle_fn on_destroy;             /* +0x60 */
    page_lifecycle_fn on_ui_destroy;          /* +0x64 */
    void *extension_callback_104;             /* +0x68 */
    void *extension_callback_108;             /* +0x6c */
};
#endif

/* screen_off_cb (3.1.32 0xc325f00) starts the ten-second return to the watchface
 * unless the top page's flags (+0x18) satisfy (flags & 0x180) == 0x80
 * (predicate sub_C45C018). Pages with that value stay up while the screen is
 * off, as 3.1.190 does without any flag, so it does not set it. Verified on
 * 3.1.32 and 3.1.28. */
#define CANOPUS_TARGET_PAGE_KEEP_ON_SCREEN_OFF 0x0080u

struct firmware_app_descriptor {
#if defined(CANOPUS_MGR_APPINFO_190)
    /* 3.1.190 (Band 9 Pro / Band 10) launcher ABI: launcher_load_app_info
     * reads the metadata callback at +0x1c and app_install copies 0x3c
     * bytes, so the 3.1.32 layout (+0x14 callback) calls the null
     * page_registry slot instead. */
    uint32_t registry_prev;                   /* +0x00 */
    uint32_t registry_next;                   /* +0x04 */
    const char *package_name;                 /* +0x08 */
    const char *launcher_icon_resource;       /* +0x0c */
    uint16_t app_id;                          /* +0x10 */
    uint8_t flags;                            /* +0x12 */
    uint8_t _pad_13;                          /* +0x13 */
    const char *owned_string_20;              /* +0x14 */
    const char *owned_string_24;              /* +0x18 */
    const char *(*launcher_metadata_callback)(void); /* +0x1c */
    uint8_t _pad_20[0x18];                   /* +0x20 */
    uint8_t hidden_flags;                     /* +0x38 */
    uint8_t _tail_39[3];                      /* +0x39 */
#elif defined(CANOPUS_MGR_APPINFO_1028)
    /* 3.1.28 (Band 10 o66) launcher ABI: callback at +0x1c, hidden flag at
     * +0x3c, app_install copies 0x40 bytes. */
    uint32_t registry_prev;                   /* +0x00 */
    uint32_t registry_next;                   /* +0x04 */
    const char *package_name;                 /* +0x08 */
    const char *launcher_icon_resource;       /* +0x0c */
    uint16_t app_id;                          /* +0x10 */
    uint8_t flags;                            /* +0x12 */
    uint8_t _pad_13;                          /* +0x13 */
    const char *owned_string_20;              /* +0x14 */
    const char *owned_string_24;              /* +0x18 */
    const char *(*launcher_metadata_callback)(void); /* +0x1c */
    uint8_t _pad_20[0x1c];                   /* +0x20 */
    uint8_t hidden_flags;                     /* +0x3c */
    uint8_t _tail_3d[3];                      /* +0x3d */
#else
    /* 3.1.32 (Band 9 n66) launcher ABI: metadata callback at +0x14,
     * app_install copies 0x2c bytes. */
    uint32_t registry_prev;                   /* +0x00 */
    uint32_t registry_next;                   /* +0x04 */
    const char *package_name;                 /* +0x08 */
    const char *launcher_icon_resource;       /* +0x0c */
    uint16_t app_id;                          /* +0x10 */
    uint8_t flags;                            /* +0x12 */
    uint8_t _pad_13;                         /* +0x13 */
    const char *(*launcher_metadata_callback)(void); /* +0x14 */
    void *launcher_activate_callback;         /* +0x18 */
    void *page_registry;                      /* +0x1c */
    void *secondary_page_registry;            /* +0x20 */
    void *extension_callback;                 /* +0x24 */
    uint8_t hidden_flags;                     /* +0x28 */
    uint8_t _tail_29[3];                     /* +0x29 */
#endif
};

#ifdef CANOPUS_MGR_HAS_MODULE_UI
enum module_launcher_state {
    MODULE_LAUNCHER_QUEUED,
    MODULE_LAUNCHER_INSTALLED,
    MODULE_LAUNCHER_READY,
    MODULE_LAUNCHER_FAILED,
};

struct module_launcher_entry {
    struct firmware_app_descriptor app;
    struct firmware_page_descriptor pages[CANOPUS_UI_ENTRY_PAGES_MAX];
    uint32_t page_count;
    char package[sizeof("com.canopus.module.") + CANOPUS_INSTALL_MODULE_ID_SIZE];
    char label[CANOPUS_LAUNCHER_LABEL_MAX];
    char icon[CANOPUS_LAUNCHER_ICON_MAX];
    uint32_t slot;
    enum module_launcher_state state;
};

static struct module_launcher_entry *module_launchers[CANOPUS_LAUNCHER_ENTRIES];
#elif defined(CANOPUS_MGR_APPINFO_N66)
/* Band 9 (n66) launcher entries. The n66 app_install links the descriptor
 * pointer itself into the registry instead of copying it (0x0c45967e..0x0c45968c),
 * so the whole entry must stay heap-resident for the lifetime of the app; a
 * stack descriptor would be published and then dangle. See
 * targets/xiaomi-band-9-3.1.35/evidence/EVID-BAND9-N66-LAUNCHER-001.json. */
enum module_launcher_state {
    MODULE_LAUNCHER_QUEUED,
    MODULE_LAUNCHER_INSTALLED,
    MODULE_LAUNCHER_READY,
    MODULE_LAUNCHER_FAILED,
};

struct module_launcher_entry {
    struct firmware_app_descriptor app;
    struct firmware_page_descriptor pages[CANOPUS_UI_ENTRY_PAGES_MAX];
    uint32_t page_count;
    char package[sizeof("com.canopus.module.") + CANOPUS_INSTALL_MODULE_ID_SIZE];
    char label[CANOPUS_LAUNCHER_LABEL_MAX];
    char icon[CANOPUS_LAUNCHER_ICON_MAX];
    uint32_t slot;
    enum module_launcher_state state;
};

static struct module_launcher_entry *module_launchers[CANOPUS_LAUNCHER_ENTRIES];
#endif

struct canopus_target_ui_binding {
    uint32_t generation;
    canopus_ui_node_id key;
    uint32_t event_id;
};

struct canopus_target_msgbox_button {
    void (*callback)(void *event);
    const char *text;
    void *user_data;
    const void *visual;
    uint32_t reserved;
};

struct canopus_target_dialog {
    void *overlay;
    void *card;
    void *title;
    void *message;
    void *buttons[2];
    void *button_labels[2];
    struct canopus_target_ui_binding cancel_binding;
    struct canopus_target_ui_binding confirm_binding;
    uint8_t active;
    uint8_t dispatching;
};

struct canopus_target_ui_backend {
    void *root;
    void *page_shell;
    void *page_title;
    void *content_root;
    void *custom_root;
#ifdef CANOPUS_MGR_HAS_MODULE_UI
    char header_title[CANOPUS_UI_TEXT_MAX];
#ifdef CANOPUS_MGR_TITLE_PLAIN
    /* TITLE_PLAIN builds the page title as a plain container whose only child is
     * a label, so a later title change updates that label directly: this target
     * has no FW_LV_PAGE_TITLE_SET_TEXT. */
    void *header_title_label;
#endif
#ifdef CANOPUS_MGR_TITLE_USER_DATA
    void *header_titles[2];
    struct canopus_target_ui_binding header_binding;
#endif
    uint8_t header_mounted;
    uint8_t next_scroll_slot;
    uint32_t scroll_key;
    struct {
        uint32_t key;
        int32_t y;
    } route_scroll[8];
#endif
    void *rows[CANOPUS_TARGET_UI_MAX_ROWS];
    void *row_labels[CANOPUS_TARGET_UI_MAX_ROWS];
    void *row_values[CANOPUS_TARGET_UI_MAX_ROWS];
    void *row_tracks[CANOPUS_TARGET_UI_MAX_ROWS]; /* switch rows: the track, its knob is the child */
    void *row_knobs[CANOPUS_TARGET_UI_MAX_ROWS];
    uint8_t row_switch_on[CANOPUS_TARGET_UI_MAX_ROWS]; /* firmware switch: the state it was last given */
    void *labels[CANOPUS_TARGET_UI_MAX_LABELS];
    void *images[CANOPUS_TARGET_UI_MAX_IMAGES];
    void *cards[CANOPUS_TARGET_UI_MAX_CARDS];
    void *progress[CANOPUS_TARGET_UI_MAX_PROGRESS];
    uint32_t image_resources[CANOPUS_TARGET_UI_MAX_IMAGES];
    int32_t progress_minimum[CANOPUS_TARGET_UI_MAX_PROGRESS];
    int32_t progress_maximum[CANOPUS_TARGET_UI_MAX_PROGRESS];
    int32_t progress_value[CANOPUS_TARGET_UI_MAX_PROGRESS];
    uint8_t row_kinds[CANOPUS_TARGET_UI_MAX_ROWS];
    canopus_ui_node_id row_keys[CANOPUS_TARGET_UI_MAX_ROWS];
    struct canopus_target_ui_binding bindings[CANOPUS_TARGET_UI_MAX_ROWS];
    struct firmware_page_descriptor *firmware_page;
    struct canopus_target_dialog dialog;
    uint32_t row_count;
    uint32_t label_count;
    uint32_t rendered_generation;
    uint32_t rendered_signature;
    uint8_t page_index;
};

struct canopus_target_page_context {
    struct canopus_target_ui_backend backend;
    struct canopus_manager_native_v1 native;
    uint8_t active;
    uint8_t interactive;
    uint8_t paused;
    uint8_t route;
};

static struct canopus_manager_model_v1 manager_model;
static struct canopus_client_v1 manager_client;
static struct canopus_target_page_context
    manager_pages[CANOPUS_TARGET_MANAGER_SLOTS];
static struct firmware_page_descriptor
    manager_pages_desc[CANOPUS_TARGET_PAGE_COUNT];
static uint32_t manager_active_pages;
static uint32_t manager_pending_detail;
static uint32_t manager_pending_ui_slot; /* module slot + 1, set by the route */
static uint32_t module_ui_slot;
static uint8_t manager_session_ready;
#ifdef CANOPUS_MGR_HAS_MODULE_UI
static struct canopus_target_page_context *module_subpages[CANOPUS_UI_ENTRY_PAGES_MAX - 1u];
static struct canopus_target_page_context *module_top;
static uint32_t module_destination;
static uint8_t module_closing;
static uint8_t module_session_active;
#endif

static struct canopus_target_page_context *target_context(uint32_t index)
{
    if (index < CANOPUS_TARGET_MANAGER_SLOTS) return &manager_pages[index];
#ifdef CANOPUS_MGR_HAS_MODULE_UI
    index -= CANOPUS_TARGET_MANAGER_SLOTS;
    if (index < CANOPUS_UI_ENTRY_PAGES_MAX - 1u) return module_subpages[index];
#endif
    return NULL;
}

#ifdef CANOPUS_MGR_HAS_MODULE_UI
#define TARGET_CONTEXT_COUNT (CANOPUS_TARGET_MANAGER_SLOTS + CANOPUS_UI_ENTRY_PAGES_MAX - 1u)
#else
#define TARGET_CONTEXT_COUNT CANOPUS_TARGET_MANAGER_SLOTS
#endif


_Static_assert(CANOPUS_MANAGER_TARGET_APP_ID <= UINT16_C(0x00FF),
               "system launch animation requires an 8-bit app id");
_Static_assert(sizeof(struct firmware_page_descriptor) == 112,
               "firmware page descriptor size");
_Static_assert(offsetof(struct firmware_page_descriptor, page_name) == 16,
               "page name offset");
#if !defined(CANOPUS_MGR_APPINFO_1028)
_Static_assert(offsetof(struct firmware_page_descriptor, root_object) == 44,
               "page root offset");
_Static_assert(offsetof(struct firmware_page_descriptor, on_create) == 72,
               "page create offset");
_Static_assert(offsetof(struct firmware_page_descriptor, on_resume) == 76,
               "page resume offset");
#else
_Static_assert(offsetof(struct firmware_page_descriptor, root_object) == 48,
               "page root offset");
_Static_assert(offsetof(struct firmware_page_descriptor, on_create) == 76,
               "page create offset");
#endif
#if defined(CANOPUS_MGR_APPINFO_1028)
_Static_assert(offsetof(struct firmware_page_descriptor, on_pause) == 92,
               "page pause offset");
_Static_assert(offsetof(struct firmware_page_descriptor, on_destroy) == 96,
               "page destroy offset");
#else
_Static_assert(offsetof(struct firmware_page_descriptor, on_destroy) == 92,
               "page destroy offset");
#endif
#if defined(CANOPUS_MGR_APPINFO_190)
_Static_assert(sizeof(struct firmware_app_descriptor) == 60,
               "firmware app descriptor size (3.1.190)");
#elif defined(CANOPUS_MGR_APPINFO_1028)
_Static_assert(sizeof(struct firmware_app_descriptor) == 64,
               "firmware app descriptor size (3.1.28)");
#else
_Static_assert(sizeof(struct firmware_app_descriptor) == 44,
               "firmware app descriptor size");
#endif

static const char package_name[] = "com.canopus.manager";
static const char page_name_overview[] = "main";
static const char page_name_modules[] = "modules";
static const char page_name_detail[] = "module_detail";
static const char page_name_module_ui[] = "module_ui";
static const char page_name_device_info[] = "device_info";
static const char display_name[] = "Canopus 管理器";
/* The installer's Run step stages the Manager icon here; the launcher loads
 * image sources from the same VFS the stock /resource/app/<app>/launcher.bin
 * paths live on. */
static const char launcher_icon[] = "/data/canopus/manager_icon.bin";

__attribute__((used, visibility("default"), section(".data.canopus_manager_target")))
volatile struct canopus_manager_target_record canopus_manager_target_record;

void canopus_manager_target_render_diagnostics(uint8_t out[36])
{
    const volatile uint32_t *source =
        &canopus_manager_target_record.build_id;
    uint32_t i;

    if (out == NULL) return;
    for (i = 0u; i < 9u; i++) {
        uint32_t value = source[i];
        out[i * 4u] = (uint8_t)value;
        out[i * 4u + 1u] = (uint8_t)(value >> 8);
        out[i * 4u + 2u] = (uint8_t)(value >> 16);
        out[i * 4u + 3u] = (uint8_t)(value >> 24);
    }
}

static int strings_differ(const char *left, const char *right)
{
    while (*left != '\0' && *right != '\0') {
        if (*left != *right) {
            return 1;
        }
        ++left;
        ++right;
    }
    return *left != *right;
}

static int identity_guard(void)
{
    const char *version = (const char *)(uintptr_t)FW_VERSION_ADDRESS;
    const char *expected = CANOPUS_TARGET_FIRMWARE_VERSION;

    /* 3.1.32 stores the version as a build.prop line: the token is followed by
     * LF, not NUL. Accept exactly NUL/LF/CR at the token boundary. */
    while (*expected != '\0' && *version == *expected) {
        ++version;
        ++expected;
    }
    if (*expected != '\0') return -1;
    return (*version == '\0' || *version == '\n' || *version == '\r') ? 0 : -1;
}

static const char *manager_display_name(void)
{
    return display_name;
}

static int manager_on_signal(struct firmware_page_descriptor *page,
                             uint32_t event, void *payload)
{
    (void)page;
    (void)event;
    (void)payload;
    return 0;
}

static int32_t target_device_open(void *cookie, const char *path)
{
    typedef int (*open_fn)(const char *, int, ...);
    open_fn open_device = (open_fn)(uintptr_t)FW_NUTTX_OPEN;
    (void)cookie;
    return open_device(path, 3); /* O_RDWR in this NuttX image. */
}

static int32_t target_device_close(void *cookie, int32_t fd)
{
    typedef int (*close_fn)(int);
    close_fn close_device = (close_fn)(uintptr_t)FW_NUTTX_CLOSE;
    (void)cookie;
    return close_device(fd);
}

static int32_t target_device_read(void *cookie, int32_t fd, void *buffer,
                                  uint32_t count)
{
    typedef int32_t (*read_fn)(int, void *, uint32_t);
    read_fn read_device = (read_fn)(uintptr_t)FW_NUTTX_READ;
    (void)cookie;
    return read_device(fd, buffer, count);
}

static int32_t target_device_write(void *cookie, int32_t fd,
                                   const void *buffer, uint32_t count)
{
    typedef int32_t (*write_fn)(int, const void *, uint32_t);
    write_fn write_device = (write_fn)(uintptr_t)FW_NUTTX_WRITE;
    (void)cookie;
    return write_device(fd, buffer, count);
}

static const struct canopus_client_io_v1 target_device_io = {
    sizeof(struct canopus_client_io_v1),
    CANOPUS_CLIENT_ABI_MAJOR,
    CANOPUS_CLIENT_ABI_MINOR,
    target_device_open,
    target_device_close,
    target_device_read,
    target_device_write,
};

static uint32_t target_next_request_id(void)
{
    uint32_t id = manager_model.next_request_id;
    manager_model.next_request_id++;
    if (id == 0u) {
        id = manager_model.next_request_id++;
    }
    if (manager_model.next_request_id == 0u) {
        manager_model.next_request_id = 1u;
    }
    return id;
}

static int target_refresh_model(void)
{
    struct canopus_client_device_snapshot_v1 device;
    char selected_id[CANOPUS_MANAGER_MODULE_ID_MAX];
    uint32_t old_view = manager_model.view;
    uint32_t slot;
    uint32_t found = 0u;
    uint32_t selected_found = 0u;

    canopus_memset(selected_id, 0, sizeof(selected_id));
    if (old_view == CANOPUS_MANAGER_VIEW_MODULE_DETAIL &&
        manager_model.selected < manager_model.module_count) {
        canopus_memcpy(selected_id,
                       manager_model.modules[manager_model.selected].module_id,
                       sizeof(selected_id));
    }
    if (canopus_client_query_device(&manager_client,
                                    target_next_request_id(), &device) !=
        CANOPUS_CLIENT_OK || device.module_count > CANOPUS_MANAGER_MAX_MODULES) {
        return -1;
    }
    manager_model.framework_revision = device.framework_revision;
    manager_model.safe_mode = device.safe_mode;
    manager_model.safe_mode_reason = device.safe_mode_reason;
    manager_model.error_code = device.error_code;
    manager_model.supervisor_flags = device.flags;
    manager_model.reported_module_count = device.module_count;
    manager_model.locale = device.locale;
    manager_model.module_query_error = 0;
    manager_model.module_query_error_slot = 0u;
    manager_model.module_count = 0u;
    for (slot = 0; slot < CANOPUS_MANAGER_MAX_MODULES; slot++) {
        struct canopus_client_module_snapshot_v1 source;
        struct canopus_manager_module_v1 module;
        {
            int32_t query_rc = canopus_client_query_module(
                &manager_client, target_next_request_id(), slot, &source);
            if (query_rc == CANOPUS_CLIENT_ERR_NOT_FOUND) {
                continue;
            }
            if (query_rc != CANOPUS_CLIENT_OK) {
                if (manager_model.module_query_error == 0 &&
                    found < device.module_count) {
                    manager_model.module_query_error = query_rc;
                    manager_model.module_query_error_slot = slot;
                }
                continue;
            }
        }
        canopus_memset(&module, 0, sizeof(module));
        canopus_memcpy(module.module_id, source.module_id,
                       sizeof(module.module_id));
        module.lifecycle_class = source.lifecycle_class;
        module.state = source.state;
        module.flags = source.flags;
        module.has_previous = (source.flags & CANOPUS_SUP_FLAG_HAS_PREV) != 0u;
        module.version = source.version;
        module.activation_error = source.activation_error;
        module.slot = slot;
        module.risk = source.lifecycle_class == CANOPUS_LIFECYCLE_REMOVABLE ?
            CANOPUS_MANAGER_RISK_MODERATE :
            CANOPUS_MANAGER_RISK_RESIDENT_CRITICAL;
        {
            int index = canopus_manager_upsert_module(&manager_model, &module);
            if (index < 0) {
                return -1;
            }
            if (selected_id[0] != '\0' &&
                strings_differ(selected_id, module.module_id) == 0) {
                manager_model.selected = (uint32_t)index;
                selected_found = 1u;
            }
        }
        found++;
    }
    if (old_view == CANOPUS_MANAGER_VIEW_MODULE_DETAIL && !selected_found) {
        manager_model.view = CANOPUS_MANAGER_VIEW_MODULE_LIST;
        manager_model.selected = 0u;
    }
    return 0;
}

#if defined(CANOPUS_TARGET_UI_DIAG) || defined(CANOPUS_MGR_TRACE)
/* Bring-up only: two-byte markers appended to /data/canopus/diag.txt so the
 * click/route sequence can be read back offline. Never shipped.
 * CANOPUS_MGR_TRACE enables the marks without the dump payloads that push a
 * diagnostic build past the loader's size limit. */
/* One file per marker: /data/canopus/dm-<a><b>. A file that exists proves the
 * marker ran, and opening without append would otherwise overwrite the previous
 * marker (which it did in the first version of this probe). */
#define DIAG_DIR "/data/canopus/dm-"

static void diag_name(char a, char b, char *out)
{
    uint32_t i;
    for (i = 0u; i < sizeof(DIAG_DIR) - 1u; i++) {
        out[i] = DIAG_DIR[i];
    }
    out[i] = a;
    out[i + 1u] = b;
    out[i + 2u] = '\0';
}

static void diag_mark(char a, char b)
{
    typedef int (*open_fn)(const char *, int, ...);
    typedef int (*close_fn)(int);
    char path[24];
    int fd;

    diag_name(a, b, path);
    fd = ((open_fn)(uintptr_t)FW_NUTTX_OPEN)(path, 2 | 4, 0666);
    if (fd < 0) {
        return;
    }
    (void)((close_fn)(uintptr_t)FW_NUTTX_CLOSE)(fd);
}

#if defined(CANOPUS_TARGET_UI_DIAG)
static void diag_dump(char a, char b, const void *data, uint32_t len)
{
    typedef int (*open_fn)(const char *, int, ...);
    typedef int (*write_fn)(int, const void *, uint32_t);
    typedef int (*close_fn)(int);
    char path[24];
    int fd;

    if (data == 0 || len > 32u) {
        return;
    }
    diag_name(a, b, path);
    fd = ((open_fn)(uintptr_t)FW_NUTTX_OPEN)(path, 2 | 4, 0666);
    if (fd < 0) {
        return;
    }
    (void)((write_fn)(uintptr_t)FW_NUTTX_WRITE)(fd, data, len);
    (void)((close_fn)(uintptr_t)FW_NUTTX_CLOSE)(fd);
}
#else
#define diag_dump(a, b, data, len) ((void)0)
#endif
#else
#define diag_mark(a, b) ((void)0)
#define diag_dump(a, b, data, len) ((void)0)
#endif

static void target_dispatch_row(uint32_t row_index, void *event)
{
    uint32_t page_index;
    uint32_t code;

    if (event == NULL || row_index >= CANOPUS_TARGET_UI_MAX_ROWS) return;
    diag_dump('E', (char)('0' + (row_index % 10u)), event, 32u);
    /* The event code is the first byte of the field at +8: the bytes above it
     * belong to the neighbouring field, so a 32-bit read yields a word such as
     * 0x3c350007 for CLICKED. Every code this firmware sends fits in a byte. */
    code = (uint32_t)((const uint8_t *)event)[8];
#if defined(CANOPUS_TARGET_UI_DIAG)
    /* Which codes a row receives in one run: SHORT_CLICKED (4) and CLICKED (7)
     * for the same release, RELEASED (8), and the periodic refresh (35). */
    diag_mark('Q', code < 10u ? (char)('0' + code)
                              : (char)('A' + ((code - 10u) % 26u)));
#endif
    for (page_index = 0; page_index < TARGET_CONTEXT_COUNT; page_index++) {
        struct canopus_target_page_context *context = target_context(page_index);
        struct canopus_target_ui_binding *binding;
        int32_t rc;

        if (context == NULL || !context->active || !context->interactive ||
            context->backend.rows[row_index] == NULL) continue;
        if (context->backend.dialog.active) return;
        diag_mark('U', (char)('0' + (row_index % 10u)));
        /* A tap releases as SHORT_CLICKED and then CLICKED. Only CLICKED
         * dispatches: after the first one re-renders the page in place, the
         * second would hit whatever row the new content bound there and, for
         * the confirm dialog, cancel it again. */
        if (code != CANOPUS_TARGET_EVENT_CLICKED) {
            return;
        }
        binding = &context->backend.bindings[row_index];
#if defined(CANOPUS_TARGET_UI_DIAG)
        {
            /* Which action a click actually resolves to: row index, binding
             * key and event id, so a row that lies about its label shows up. */
            uint32_t probe[4];
            probe[0] = row_index;
            probe[1] = binding->key;
            probe[2] = binding->event_id;
            probe[3] = context->backend.page_index;
            diag_dump('K', (char)('0' + (row_index % 10u)), probe, sizeof(probe));
        }
#endif
        if (binding->event_id == 0u) {
            diag_mark('W', (char)('0' + (row_index % 10u)));
            return;
        }
        canopus_manager_target_record.click_count += 1u;
        diag_mark('C', (char)('0' + (row_index % 10u)));
        canopus_manager_target_record.clicked_row = row_index;
        canopus_manager_target_record.clicked_generation = binding->generation;
        canopus_manager_target_record.clicked_key = binding->key;
        canopus_manager_target_record.clicked_event = binding->event_id;
        canopus_manager_target_record.selected_before = manager_model.selected;
        {
            struct canopus_ui_event_v1 event;
            canopus_memset(&event, 0, sizeof(event));
            event.struct_size = sizeof(event);
            event.generation = binding->generation;
            event.key = binding->key;
            event.event_id = binding->event_id;
            event.type = CANOPUS_UI_EVENT_ACTIVATE;
            rc = canopus_ui_dispatch_event(&context->native.ui, &event);
            /* A click that the ui context drops leaves the page visibly dead;
             * say why (S=stale generation, A=key/event mismatch, U=no
             * capability) instead of a bare C<row>. */
            if (rc != CANOPUS_UI_OK) {
                diag_mark('D', rc == CANOPUS_UI_ERR_STALE ? 'S'
                             : rc == CANOPUS_UI_ERR_ARGUMENT ? 'A'
                             : rc == CANOPUS_UI_ERR_UNSUPPORTED ? 'U' : 'E');
            }
        }
        canopus_manager_target_record.selected_after = manager_model.selected;
        if (rc == CANOPUS_UI_ERR_DISABLED) {
            (void)canopus_manager_native_render(&context->native);
        }
        return;
    }
}

#if defined(CANOPUS_TARGET_UI_DIAG)
/* Does LVGL's indev reach our screen at all? Mark any press that lands here. */
static void diag_root_press(void *event)
{
    uint32_t code = (uint32_t)((const uint8_t *)event)[8];
    diag_mark('R', (char)('0' + (code % 10u)));
}

static void diag_probe_press(void *event)
{
    uint32_t code = (uint32_t)((const uint8_t *)event)[8];
    diag_mark('H', (char)('0' + (code % 10u)));
}
#endif

#define CANOPUS_TARGET_ROW_CALLBACK(index) \
    static void target_row_event_##index(void *event) \
    { \
        target_dispatch_row(index, event); \
    }

#if CANOPUS_TARGET_UI_MAX_ROWS > 0
CANOPUS_TARGET_ROW_CALLBACK(0)
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 1
CANOPUS_TARGET_ROW_CALLBACK(1)
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 2
CANOPUS_TARGET_ROW_CALLBACK(2)
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 3
CANOPUS_TARGET_ROW_CALLBACK(3)
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 4
CANOPUS_TARGET_ROW_CALLBACK(4)
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 5
CANOPUS_TARGET_ROW_CALLBACK(5)
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 6
CANOPUS_TARGET_ROW_CALLBACK(6)
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 7
CANOPUS_TARGET_ROW_CALLBACK(7)
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 8
CANOPUS_TARGET_ROW_CALLBACK(8)
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 9
CANOPUS_TARGET_ROW_CALLBACK(9)
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 10
CANOPUS_TARGET_ROW_CALLBACK(10)
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 11
CANOPUS_TARGET_ROW_CALLBACK(11)
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 12
CANOPUS_TARGET_ROW_CALLBACK(12)
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 13
CANOPUS_TARGET_ROW_CALLBACK(13)
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 14
CANOPUS_TARGET_ROW_CALLBACK(14)
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 15
CANOPUS_TARGET_ROW_CALLBACK(15)
#endif

#if CANOPUS_TARGET_UI_MAX_ROWS > 16
CANOPUS_TARGET_ROW_CALLBACK(16)
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 17
CANOPUS_TARGET_ROW_CALLBACK(17)
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 18
CANOPUS_TARGET_ROW_CALLBACK(18)
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 19
CANOPUS_TARGET_ROW_CALLBACK(19)
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 20
CANOPUS_TARGET_ROW_CALLBACK(20)
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 21
CANOPUS_TARGET_ROW_CALLBACK(21)
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 22
CANOPUS_TARGET_ROW_CALLBACK(22)
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 23
CANOPUS_TARGET_ROW_CALLBACK(23)
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 24
CANOPUS_TARGET_ROW_CALLBACK(24)
#endif

static void (*const target_row_events[CANOPUS_TARGET_UI_MAX_ROWS])(void *) = {
#if CANOPUS_TARGET_UI_MAX_ROWS > 0
    target_row_event_0,
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 1
    target_row_event_1,
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 2
    target_row_event_2,
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 3
    target_row_event_3,
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 4
    target_row_event_4,
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 5
    target_row_event_5,
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 6
    target_row_event_6,
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 7
    target_row_event_7,
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 8
    target_row_event_8,
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 9
    target_row_event_9,
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 10
    target_row_event_10,
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 11
    target_row_event_11,
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 12
    target_row_event_12,
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 13
    target_row_event_13,
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 14
    target_row_event_14,
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 15
    target_row_event_15,
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 16
    target_row_event_16,
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 17
    target_row_event_17,
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 18
    target_row_event_18,
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 19
    target_row_event_19,
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 20
    target_row_event_20,
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 21
    target_row_event_21,
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 22
    target_row_event_22,
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 23
    target_row_event_23,
#endif
#if CANOPUS_TARGET_UI_MAX_ROWS > 24
    target_row_event_24,
#endif
};

#undef CANOPUS_TARGET_ROW_CALLBACK

/* Module pages need per-size text. lvx_font_create(family, size, weight)
 * returns an LVGL font handle for any pixel size (it falls back to the default
 * face for unknown families), so sizes are created once and cached. The upper
 * bound has to cover authored module titles: Corona's narrow layout asks for
 * 30 and 32 px, which the original 24 ceiling silently dropped. */
#define CANOPUS_FONT_CACHE_MIN 6
#define CANOPUS_FONT_CACHE_MAX 40
static void *target_font_cache[CANOPUS_FONT_CACHE_MAX + 1];

static void *target_module_font(int16_t size)
{
    typedef void *(*font_create_fn)(const char *, int16_t, int16_t);
    font_create_fn font_create = (font_create_fn)(uintptr_t)FW_LVX_FONT_CREATE;
    if (size < CANOPUS_FONT_CACHE_MIN || size > CANOPUS_FONT_CACHE_MAX) {
        return NULL;
    }
    if (target_font_cache[size] == NULL) {
        target_font_cache[size] = font_create("MiSans-Regular", size, 0);
    }
    return target_font_cache[size];
}

/* Module-page scroll bookkeeping. No target in this tree has a recovered
 * scrollable widget for the v8 module surface, and a module that declares
 * virtual content lays its own rows out absolutely from its offset, so the
 * backend is not the thing that moves pixels: it records the metrics the module
 * published and clamps the offset the caller asks for. CAP_SCROLL and
 * CAP_VIRTUAL_CONTENT therefore describe a real contract (query/scroll-to on a
 * scroll node) without pretending LVGL scrolls a container that does not exist.
 * A drag gesture is only possible once the module forwards one; the offset it
 * passes back is applied by the module itself on the next render. */
#define TARGET_SCROLL_SLOTS 4u
struct target_scroll_state {
    uint32_t key;
    int32_t y;
    int32_t viewport;
    int32_t content;
};
static struct target_scroll_state target_scroll[TARGET_SCROLL_SLOTS];

static void target_scroll_record(canopus_ui_node_id key, int32_t y,
                                 int32_t viewport, int32_t content)
{
    struct target_scroll_state *slot = NULL;
    uint32_t i;
    for (i = 0u; i < TARGET_SCROLL_SLOTS; i++) {
        if (target_scroll[i].key == key) {
            slot = &target_scroll[i];
            break;
        }
    }
    if (slot == NULL) {
        for (i = 0u; i < TARGET_SCROLL_SLOTS; i++) {
            if (target_scroll[i].key == 0u) {
                slot = &target_scroll[i];
                break;
            }
        }
    }
    if (slot == NULL) return;
    slot->key = key;
    slot->y = y > 0 ? y : 0;
    slot->viewport = viewport > 0 ? viewport : 0;
    slot->content = content > 0 ? content : 0;
}

static struct target_scroll_state *target_scroll_find(canopus_ui_node_id key)
{
    uint32_t i;
    for (i = 0u; i < TARGET_SCROLL_SLOTS; i++) {
        if (target_scroll[i].key == key) return &target_scroll[i];
    }
    return NULL;
}

static int32_t target_control(void *cookie, uint32_t generation,
                              canopus_ui_node_id key, uint32_t op,
                              int32_t a, int32_t b, void *out)
{
    struct canopus_target_ui_backend *backend =
        (struct canopus_target_ui_backend *)cookie;
    struct target_scroll_state *slot;
    if (backend == NULL || key == 0u) return CANOPUS_UI_ERR_ARGUMENT;
    if (backend->rendered_generation != generation) return CANOPUS_UI_ERR_STALE;
    slot = target_scroll_find(key);
    if (slot == NULL) return CANOPUS_UI_ERR_STALE;
    if (op == CANOPUS_UI_CONTROL_SCROLL_QUERY) {
        struct canopus_ui_scroll_metrics_v1 *metrics =
            (struct canopus_ui_scroll_metrics_v1 *)out;
        if (metrics == NULL || a != 0 || b != 0) return CANOPUS_UI_ERR_ARGUMENT;
        metrics->y = slot->y;
        metrics->viewport_height = slot->viewport;
        metrics->content_height = slot->content;
        return CANOPUS_UI_OK;
    }
    if (op == CANOPUS_UI_CONTROL_SCROLL_TO) {
        int32_t maximum = slot->content - slot->viewport;
        if (out != NULL || b != 0 || a < 0) return CANOPUS_UI_ERR_ARGUMENT;
        if (maximum < 0) maximum = 0;
        slot->y = a > maximum ? maximum : a;
        return CANOPUS_UI_OK;
    }
    return CANOPUS_UI_ERR_UNSUPPORTED;
}

static uint8_t target_row_kind(uint16_t node_type)
{
    if (node_type == CANOPUS_UI_NODE_SWITCH_ROW) {
        return CANOPUS_TARGET_ROW_SWITCH;
    }
    /* CHECKBOX and RADIO_ROW are selectable rows: they need the same tappable
     * card geometry as an action row, and the checked state rides in
     * CANOPUS_UI_NODE_FLAG_CHECKED, which target_apply_row_style reads. */
    if (node_type == CANOPUS_UI_NODE_BUTTON ||
        node_type == CANOPUS_UI_NODE_ACTION_ROW ||
        node_type == CANOPUS_UI_NODE_CHECKBOX ||
        node_type == CANOPUS_UI_NODE_RADIO_ROW) {
        return CANOPUS_TARGET_ROW_ACTION;
    }
    return CANOPUS_TARGET_ROW_STATUS;
}

static int target_snapshot_uses_row(
    const struct canopus_ui_snapshot_v1 *snapshot, uint8_t kind,
    canopus_ui_node_id key)
{
    uint16_t i;
    for (i = 0u; i < snapshot->node_count; i++) {
        if (snapshot->nodes[i].key == key &&
            target_row_kind(snapshot->nodes[i].type) == kind &&
            snapshot->nodes[i].type != CANOPUS_UI_NODE_SECTION &&
            snapshot->nodes[i].type != CANOPUS_UI_NODE_NAVIGATION_PAGE &&
            snapshot->nodes[i].type != CANOPUS_UI_NODE_TEXT) {
            return 1;
        }
    }
    return 0;
}

static int target_find_row(struct canopus_target_ui_backend *backend,
                           const struct canopus_ui_snapshot_v1 *snapshot,
                           uint8_t kind, canopus_ui_node_id key,
                           uint32_t used_mask)
{
    uint32_t i;
    int reusable = -1;
    int empty = -1;
    int restyle = -1;

    for (i = 0; i < CANOPUS_TARGET_UI_MAX_ROWS; i++) {
        uint8_t old_kind = backend->row_kinds[i];
        if ((used_mask & (UINT32_C(1) << i)) != 0u) continue;
        if (backend->rows[i] == NULL) {
            if (empty < 0) empty = (int)i;
            continue;
        }
        if (old_kind == kind && backend->row_keys[i] == key) return (int)i;
        if (target_snapshot_uses_row(snapshot, old_kind, backend->row_keys[i])) continue;
        if (old_kind == kind) {
            if (reusable < 0) reusable = (int)i;
        } else if (restyle < 0) {
            restyle = (int)i;
        }
    }
    if (reusable >= 0) return reusable;
    return empty >= 0 ? empty : restyle;
}


/* LVGL v8 flags: CLICKABLE is bit 1, HIDDEN bit 0, SCROLLABLE bit 4. A plain
 * lv_obj is not clickable, so a row only receives LV_EVENT_CLICKED once this
 * flag is set. */
#define CANOPUS_TARGET_FLAG_CLICKABLE UINT32_C(0x02)
#define CANOPUS_TARGET_FLAG_HIDDEN UINT32_C(0x01)
/* LVGL v8 obj_flag_t. The firmware clears 0x10 on containers it wants fixed
 * (four call sites in this image, e.g. 0x0C2D2B66 and 0x0C4502B4), which
 * identifies it as LV_OBJ_FLAG_SCROLLABLE; 0x05 is HIDDEN|CLICKABLE. */
#define CANOPUS_TARGET_FLAG_SCROLLABLE UINT32_C(0x10)

static void target_set_flag(void *object, uint32_t flag, uint32_t on)
{
    typedef void (*flag_fn)(void *, uint32_t);
    flag_fn set_flag = (flag_fn)(uintptr_t)(on != 0u
        ? FW_LV_OBJECT_ADD_FLAG : FW_LV_OBJECT_CLEAR_FLAG);
    if (object != NULL) set_flag(object, flag);
}

static void target_set_hidden(void *object, uint32_t hidden)
{
    target_set_flag(object, CANOPUS_TARGET_FLAG_HIDDEN, hidden);
}

/* Objects made on a fresh screen do not inherit the theme's text font, so a
 * Chinese label renders as .notdef boxes. Stock pages read the font off a
 * global holder; here the same family is created once and applied per label. */
#define CANOPUS_LABEL_BODY 0u
#define CANOPUS_LABEL_SMALL 1u
#define CANOPUS_LABEL_TITLE 2u
#define CANOPUS_LABEL_ROLES 3u

/* Labels are given a fixed box, so long text is broken into lines here: at
 * most max_lines lines of `units` half-width units, the rest is cut. The
 * result is in ui_text (one render runs at a time on the UI task) and the
 * return value is the number of lines used. */
static char ui_text[2u * CANOPUS_UI_STRING_CAPACITY];

static uint32_t ui_wrap_flow(const char *value, uint32_t len, uint32_t units,
                             uint32_t max_lines, uint32_t ellipsis)
{
    uint32_t used = 0u;
    uint32_t column = 0u;
    uint32_t lines = 1u;
    uint32_t i = 0u;
    int32_t brk = -1;
    uint32_t brk_column = 0u;
    uint32_t brk_space = 0u;

    while (i < len) {
        uint32_t step = 1u;
        uint32_t width = 1u;
        char c = value[i];
        if (c == '\n') {
            if (lines == max_lines || used + 2u >= sizeof(ui_text)) break;
            ui_text[used++] = '\n';
            ++i;
            ++lines;
            column = 0u;
            brk = -1;
            continue;
        }
        if ((unsigned char)c >= 0x80u) {
            width = 2u;
            while (i + step < len &&
                   ((unsigned char)value[i + step] & 0xC0u) == 0x80u) {
                step++;
            }
        }
        if (column + width > units) {
            if (lines == max_lines || used + 2u >= sizeof(ui_text)) break;
            if (brk >= 0) {
                /* Break at the last space (replaced) or after the last
                 * separator of the line instead of inside a word. */
                if (brk_space == 0u) {
                    uint32_t at = (uint32_t)brk;
                    uint32_t k = used;
                    while (k > at) {
                        ui_text[k] = ui_text[k - 1u];
                        k--;
                    }
                    used++;
                }
                ui_text[brk] = '\n';
                column -= brk_column;
                brk = -1;
            } else {
                ui_text[used++] = '\n';
                column = 0u;
            }
            lines++;
        }
        if (used + step + 2u > sizeof(ui_text)) break;
        if (c == ' ') {
            brk = (int32_t)used;
            brk_column = column + width;
            brk_space = 1u;
        }
        column += width;
        while (step-- > 0u) {
            ui_text[used++] = value[i++];
        }
        if (c == '_' || c == '-' || c == '.' || c == '/' || c == ':') {
            brk = (int32_t)used;
            brk_column = column;
            brk_space = 0u;
        }
    }
    if (ellipsis != 0u && i < len) {
        /* Text was cut at the last line: make room for "..." there. */
        while (used > 0u && ui_text[used - 1u] != '\n' &&
               (column + 3u > units || ui_text[used - 1u] == ' ')) {
            unsigned char last;
            used--;
            last = (unsigned char)ui_text[used];
            if (last >= 0x80u) {
                while (used > 0u && ((unsigned char)ui_text[used] & 0xC0u) == 0x80u) {
                    used--;
                }
                column -= column >= 2u ? 2u : column;
            } else {
                column -= column >= 1u ? 1u : column;
            }
        }
        if (used + 4u <= sizeof(ui_text)) {
            ui_text[used++] = '.';
            ui_text[used++] = '.';
            ui_text[used++] = '.';
        }
    }
    ui_text[used] = '\0';
    return lines;
}

static uint32_t ui_wrap(const char *value, uint32_t len, uint32_t units,
                        uint32_t max_lines)
{
    return ui_wrap_flow(value, len, units, max_lines, 0u);
}

/* Text flow of a node (style.reserved, CANOPUS_UI_CAP_TEXT_FLOW). A zero field keeps the
 * default, so a module that never sets it renders as before. */
static uint32_t flow_lines(uint32_t wanted, uint32_t fallback)
{
    return wanted != 0u ? wanted : fallback;
}

static void target_style(void *object, uint32_t property, uintptr_t value)
{
#if defined(FW_LV_OBJECT_SET_LOCAL_STYLE_PROP)
    if (object != NULL) {
        (void)((int32_t (*)(void *, uint32_t, uintptr_t, uint32_t))(uintptr_t)
                   FW_LV_OBJECT_SET_LOCAL_STYLE_PROP)(object, property, value,
                                                      0u);
    }
#else
    (void)object;
    (void)property;
    (void)value;
#endif
}

/* An object without the theme's card look: no fill, border or padding, so its
 * children are placed by plain offsets. */
static void target_unpadded(void *object)
{
    target_style(object, CANOPUS_STYLE_PAD_TOP, 0u);
    target_style(object, CANOPUS_STYLE_PAD_BOTTOM, 0u);
    target_style(object, CANOPUS_STYLE_PAD_LEFT, 0u);
    target_style(object, CANOPUS_STYLE_PAD_RIGHT, 0u);
    target_style(object, CANOPUS_STYLE_BORDER_WIDTH, 0u);
}

static void target_transparent(void *object)
{
    target_style(object, CANOPUS_STYLE_BG_OPA, 0u);
    target_style(object, CANOPUS_STYLE_RADIUS, 0u);
}


/* Text font for a role. Only the stock font manager creates CJK-capable
 * fonts, and a label built without one walks a NULL font descriptor on the
 * Band 9 generation, so the font is also put on the container a label is
 * created under: text_font is inherited, which lets the label's constructor
 * see a real font before its first refresh. */
/* LV_STYLE_TEXT_FONT differs per v8 generation: 0x57 on the Band 9 images
 * (font id 0x30057 in the style table; 0x5a is text_decor), 90 on 3.1.28. */
#ifndef CANOPUS_MGR_TEXT_FONT_PROP
#define CANOPUS_MGR_TEXT_FONT_PROP 90
#endif
static void *target_font_create(uint32_t role)
{
    static void *fonts[CANOPUS_LABEL_ROLES];
    static const int16_t sizes[CANOPUS_LABEL_ROLES] = {
        CANOPUS_UI_FONT_BODY, CANOPUS_UI_FONT_SMALL, CANOPUS_UI_FONT_TITLE};
    int16_t size = sizes[role];
    void *font = fonts[role];

    if (font != NULL) {
        return font;
    }
#if defined(FW_LVX_FONT_CREATE)
    font = ((void *(*)(const char *, int16_t, int16_t))(uintptr_t)
                FW_LVX_FONT_CREATE)(CANOPUS_TARGET_FONT_FAMILY, size, 0);
#endif
    fonts[role] = font;
    return font;
}

static void target_apply_font(void *object, uint32_t role)
{
    void *font;

    if (object == NULL) {
        return;
    }
    font = target_font_create(role);
    if (font == NULL) {
        return;
    }
#if defined(FW_LV_OBJECT_SET_TEXT_FONT)
    (void)((int32_t (*)(void *, void *, uint32_t))(uintptr_t)
               FW_LV_OBJECT_SET_TEXT_FONT)(object, font, 0u);
#elif defined(FW_LV_OBJECT_SET_LOCAL_STYLE_PROP)
    (void)((int32_t (*)(void *, uint32_t, void *, uint32_t))(uintptr_t)
               FW_LV_OBJECT_SET_LOCAL_STYLE_PROP)(object,
                                                  CANOPUS_MGR_TEXT_FONT_PROP,
                                                  font, 0u);
#else
    (void)font;
#endif
}

static void *manager_label_create(void *parent, uint32_t role)
{
    void *label;

    target_apply_font(parent, role);
    label = ((void *(*)(void *))(uintptr_t)FW_LV_LABEL_CREATE)(parent);
    if (label == NULL) {
        return NULL;
    }
    target_apply_font(label, role);
    return label;
}

static uint32_t target_rgb_to_native(uint32_t rgb)
{
#if defined(CANOPUS_MGR_APPINFO_1028) || defined(CANOPUS_MGR_APPINFO_190)
    return UINT32_C(0xFF000000) | (rgb & UINT32_C(0x00FFFFFF));
#else
    return ((rgb >> 8) & UINT32_C(0xF800)) |
           ((rgb >> 5) & UINT32_C(0x07E0)) |
           ((rgb >> 3) & UINT32_C(0x001F));
#endif
}

/* Matches canopus_ui_host.c host_color() palette. */
static uint32_t target_color(uint16_t role)
{
    static const uint32_t colors[] = {
        0xffffffu, 0x000000u, 0x222222u, 0xffffffu, 0x999999u,
        0x3498ffu, 0x43d17bu, 0xffbd44u, 0xff5c5cu, 0x666666u, 0x000000u,
    };
    uint32_t rgb = role < sizeof(colors) / sizeof(colors[0])
        ? colors[role] : 0xffffffu;
    return target_rgb_to_native(rgb);
}

static uint32_t target_resolve_fg(const struct canopus_ui_style_v1 *style,
                                  const struct canopus_ui_visual_v1 *visual,
                                  uint32_t fallback)
{
    if (visual->flags & CANOPUS_UI_VISUAL_FLAG_FOREGROUND_RGB) {
        return target_rgb_to_native(visual->foreground_rgb);
    }
    if (style->foreground != CANOPUS_UI_COLOR_INHERIT) {
        return target_color(style->foreground);
    }
    if (style->variant == CANOPUS_UI_VARIANT_DESTRUCTIVE) {
        return target_color(CANOPUS_UI_COLOR_DANGER);
    }
    return fallback;
}

static void target_apply_row_style(void *object, void *label, void *value,
                                   uint8_t kind,
                                   const struct canopus_ui_style_v1 *st,
                                   const struct canopus_ui_visual_v1 *vis)
{
    int status = kind == CANOPUS_TARGET_ROW_STATUS;
    int action = kind == CANOPUS_TARGET_ROW_ACTION;
    int has_bg_rgb = (vis->flags & CANOPUS_UI_VISUAL_FLAG_BACKGROUND_RGB) != 0u;
    int transparent = !has_bg_rgb && st->background == CANOPUS_UI_COLOR_TRANSPARENT;
    int filled = has_bg_rgb ||
                 (st->background != CANOPUS_UI_COLOR_INHERIT && !transparent) ||
                 st->variant == CANOPUS_UI_VARIANT_FILLED ||
                 st->variant == CANOPUS_UI_VARIANT_TONAL;
    uint32_t fg;

    if (status && !filled) {
        target_transparent(object);
    } else {
        target_style(object, CANOPUS_STYLE_BG_OPA, transparent ? 0u : 255u);
        target_style(object, CANOPUS_STYLE_RADIUS,
                     st->corner_radius >= 0 ? (uint32_t)st->corner_radius
                                            : CANOPUS_UI_CARD_RADIUS);
        if (!transparent) {
            uint32_t bg = has_bg_rgb
                ? target_rgb_to_native(vis->background_rgb)
                : target_color(st->background != CANOPUS_UI_COLOR_INHERIT
                                   ? st->background
                                   : CANOPUS_UI_COLOR_SURFACE_ALT);
            target_style(object, CANOPUS_STYLE_BG_COLOR, bg);
        }
    }
    fg = target_resolve_fg(st, vis, CANOPUS_UI_COLOR_TEXT);
    target_style(label, CANOPUS_STYLE_TEXT_COLOR,
                 status ? CANOPUS_UI_COLOR_CAPTION : fg);
    target_style(value, CANOPUS_STYLE_TEXT_COLOR,
                 status ? fg : (action ? CANOPUS_UI_COLOR_CAPTION : fg));
}

/* The switch of a switch row: a rounded track with a round knob, made of plain objects, so it
 * needs no firmware switch widget and looks the same on every v8 target. The row's own click
 * toggles it; neither object takes input. Returns the track, or NULL if it could not be made. */
#define CANOPUS_UI_TRACK_WIDTH 52
#define CANOPUS_UI_TRACK_HEIGHT 30
#define CANOPUS_UI_KNOB_SIZE 24

#if defined(FW_LV_SWITCH_CLASS) && defined(FW_LV_CLASS_CREATE_OBJECT) && defined(FW_LV_CLASS_INIT_OBJECT) && \
    defined(FW_LV_OBJECT_ADD_STATE) && defined(FW_LV_OBJECT_CLEAR_STATE) && defined(FW_LV_EVENT_SEND)
/* The firmware's own switch widget: the theme gives it the system colours, and its value-changed
 * event runs the system's slide animation. The first state is set before the first draw, so a page
 * that opens shows it without sliding; a later change is announced with the event. */
#define CANOPUS_TARGET_STATE_CHECKED UINT32_C(0x01)
/* The code the switch's own event callback starts its slide on (case 29 in all three firmwares). */
#define CANOPUS_TARGET_SWITCH_SLIDE_EVENT 29u

static void *target_native_switch(struct canopus_target_ui_backend *backend,
                                  int slot, void *row, int checked)
{
    typedef void *(*class_create_fn)(const void *, void *);
    typedef void (*class_init_fn)(void *, void *);
    typedef void (*state_fn)(void *, uint32_t);
    typedef int32_t (*event_send_fn)(void *, uint32_t, void *);
    typedef void (*align_to_fn)(void *, void *, uint32_t, int32_t, int32_t);
    void *sw = backend->row_tracks[slot];

    if (sw == NULL) {
        sw = ((class_create_fn)(uintptr_t)FW_LV_CLASS_CREATE_OBJECT)(
            (const void *)(uintptr_t)FW_LV_SWITCH_CLASS, row);
        if (sw == NULL) {
            return NULL;
        }
        ((class_init_fn)(uintptr_t)FW_LV_CLASS_INIT_OBJECT)(sw, NULL);
        target_set_flag(sw, CANOPUS_TARGET_FLAG_CLICKABLE, 0u);   /* the row's own click toggles it */
        if (checked) {
            ((state_fn)(uintptr_t)FW_LV_OBJECT_ADD_STATE)(sw, CANOPUS_TARGET_STATE_CHECKED);
        }
        backend->row_tracks[slot] = sw;
        backend->row_switch_on[slot] = checked ? 1u : 0u;
    } else if ((backend->row_switch_on[slot] != 0u) != (checked != 0)) {
        ((state_fn)(uintptr_t)(checked ? FW_LV_OBJECT_ADD_STATE : FW_LV_OBJECT_CLEAR_STATE))(
            sw, CANOPUS_TARGET_STATE_CHECKED);
        ((event_send_fn)(uintptr_t)FW_LV_EVENT_SEND)(sw, CANOPUS_TARGET_SWITCH_SLIDE_EVENT, NULL);
        backend->row_switch_on[slot] = checked ? 1u : 0u;
    }
    target_set_hidden(sw, 0u);
    ((align_to_fn)(uintptr_t)FW_LV_ALIGN_TO)(sw, row, CANOPUS_TARGET_ALIGN_RIGHT_MID,
                                             -CANOPUS_UI_INSET, 0);
    return sw;
}
#endif

static void *target_switch_track(struct canopus_target_ui_backend *backend,
                                 int slot, void *row, int checked)
{
#if defined(FW_LV_SWITCH_CLASS) && defined(FW_LV_CLASS_CREATE_OBJECT) && defined(FW_LV_CLASS_INIT_OBJECT) && \
    defined(FW_LV_OBJECT_ADD_STATE) && defined(FW_LV_OBJECT_CLEAR_STATE) && defined(FW_LV_EVENT_SEND)
    if (backend->row_knobs[slot] == NULL) {
        void *native = target_native_switch(backend, slot, row, checked);
        if (native != NULL) {
            return native;
        }
    }
#endif
    typedef void *(*object_create_fn)(void *, void *);
    typedef void (*set_size_fn)(void *, int32_t, int32_t);
    typedef void (*align_to_fn)(void *, void *, uint32_t, int32_t, int32_t);
    void *track = backend->row_tracks[slot];
    void *knob = backend->row_knobs[slot];

    if (track == NULL) {
        track = ((object_create_fn)(uintptr_t)FW_LV_OBJECT_CREATE)(row, 0);
        if (track == NULL) {
            return NULL;
        }
        knob = ((object_create_fn)(uintptr_t)FW_LV_OBJECT_CREATE)(track, 0);
        if (knob == NULL) {
            target_set_hidden(track, 1u);
            return NULL;
        }
        target_unpadded(track);
        target_unpadded(knob);
        target_set_flag(track, CANOPUS_TARGET_FLAG_CLICKABLE, 0u);
        target_set_flag(knob, CANOPUS_TARGET_FLAG_CLICKABLE, 0u);
        target_style(track, CANOPUS_STYLE_BG_OPA, 255u);
        target_style(track, CANOPUS_STYLE_RADIUS, CANOPUS_UI_TRACK_HEIGHT / 2);
        target_style(knob, CANOPUS_STYLE_BG_OPA, 255u);
        target_style(knob, CANOPUS_STYLE_RADIUS, CANOPUS_UI_KNOB_SIZE / 2);
        target_style(knob, CANOPUS_STYLE_BG_COLOR, target_color(CANOPUS_UI_COLOR_TEXT_PRIMARY));
        ((set_size_fn)(uintptr_t)FW_LV_OBJECT_SET_SIZE)(track, CANOPUS_UI_TRACK_WIDTH,
                                                        CANOPUS_UI_TRACK_HEIGHT);
        ((set_size_fn)(uintptr_t)FW_LV_OBJECT_SET_SIZE)(knob, CANOPUS_UI_KNOB_SIZE,
                                                        CANOPUS_UI_KNOB_SIZE);
        backend->row_tracks[slot] = track;
        backend->row_knobs[slot] = knob;
    }
    target_style(track, CANOPUS_STYLE_BG_COLOR,
                 target_color(checked ? CANOPUS_UI_COLOR_SUCCESS : CANOPUS_UI_COLOR_DISABLED));
    target_set_hidden(track, 0u);
    ((align_to_fn)(uintptr_t)FW_LV_ALIGN_TO)(track, row, CANOPUS_TARGET_ALIGN_RIGHT_MID,
                                             -CANOPUS_UI_INSET, 0);
    ((align_to_fn)(uintptr_t)FW_LV_ALIGN_TO)(knob, track,
        checked ? CANOPUS_TARGET_ALIGN_RIGHT_MID : CANOPUS_TARGET_ALIGN_LEFT_MID,
        checked ? -3 : 3, 0);
    return track;
}

static void target_dialog_dismiss(struct canopus_target_ui_backend *backend)
{
    void *scroll_target;
    if (backend == NULL || !backend->dialog.active) return;
    backend->dialog.active = 0u;
    if (backend->dialog.overlay != NULL) {
        target_set_hidden(backend->dialog.overlay, 1u);
    }
    scroll_target = backend->content_root != NULL ? backend->content_root
                                                  : backend->root;
    if (scroll_target != NULL) {
        target_set_flag(scroll_target, UINT32_C(0x10), 1u);
    }
}

static void target_dialog_dispatch(uint32_t which, void *event)
{
    uint32_t page_index;
    uint32_t code;

    if (event == NULL || which > 1u) return;
    code = (uint32_t)((const uint8_t *)event)[8];
    if (code != CANOPUS_TARGET_EVENT_CLICKED) return;
    for (page_index = 0; page_index < TARGET_CONTEXT_COUNT; page_index++) {
        struct canopus_target_page_context *context = target_context(page_index);
        struct canopus_target_ui_binding binding;
        struct canopus_ui_event_v1 semantic;
        int32_t rc;

        if (context == NULL || !context->active || !context->interactive ||
            !context->backend.dialog.active ||
            context->backend.dialog.dispatching) {
            continue;
        }
        binding = which == 0u ? context->backend.dialog.cancel_binding
                              : context->backend.dialog.confirm_binding;
        if (binding.event_id == 0u) return;
        context->backend.dialog.dispatching = 1u;
        canopus_memset(&semantic, 0, sizeof(semantic));
        semantic.struct_size = sizeof(semantic);
        semantic.generation = binding.generation;
        semantic.key = binding.key;
        semantic.event_id = binding.event_id;
        semantic.type = CANOPUS_UI_EVENT_ACTIVATE;
        rc = canopus_ui_dispatch_event(&context->native.ui, &semantic);
        if (context->active) {
            context->backend.dialog.dispatching = 0u;
            if (rc == CANOPUS_UI_ERR_DISABLED) {
                (void)canopus_manager_native_render(&context->native);
            }
        }
        return;
    }
}

static void target_dialog_cancel_event(void *event)
{
    target_dialog_dispatch(0u, event);
}

static void target_dialog_confirm_event(void *event)
{
    target_dialog_dispatch(1u, event);
}

static int target_find_dialog(const struct canopus_ui_snapshot_v1 *snapshot,
                              const struct canopus_ui_node_v1 **dialog_out,
                              const struct canopus_ui_node_v1 **message_out,
                              const struct canopus_ui_node_v1 *buttons[2])
{
    uint16_t i;
    uint16_t count = 0u;

    *dialog_out = NULL;
    *message_out = NULL;
    for (i = 0; i < snapshot->node_count; i++) {
        const struct canopus_ui_node_v1 *node = &snapshot->nodes[i];
        if (*dialog_out == NULL) {
            if (node->type == CANOPUS_UI_NODE_DIALOG) *dialog_out = node;
            continue;
        }
        if (node->type == CANOPUS_UI_NODE_TEXT && *message_out == NULL) {
            *message_out = node;
        } else if ((node->type == CANOPUS_UI_NODE_BUTTON ||
                    node->type == CANOPUS_UI_NODE_ACTION_ROW) && count < 2u) {
            buttons[count++] = node;
        }
    }
    if (*dialog_out == NULL) return 0;
    return (*message_out != NULL && count == 2u) ? 1 : -1;
}

static int32_t target_dialog_show(
    struct canopus_target_ui_backend *backend,
    const struct canopus_ui_snapshot_v1 *snapshot,
    const struct canopus_ui_node_v1 *dialog_node,
    const struct canopus_ui_node_v1 *message,
    const struct canopus_ui_node_v1 *const buttons[2])
{
    typedef void *(*object_create_fn)(void *, void *);
    typedef void (*set_label_text_fn)(void *, const char *);
    typedef void (*add_event_fn)(void *, void (*)(void *), uint32_t, void *);
    typedef void (*align_to_fn)(void *, void *, uint32_t, int32_t, int32_t);
    typedef void (*set_size_fn)(void *, int32_t, int32_t);
    object_create_fn object_create = (object_create_fn)(uintptr_t)FW_LV_OBJECT_CREATE;
    set_label_text_fn set_label_text = (set_label_text_fn)(uintptr_t)FW_LV_LABEL_SET_TEXT;
    add_event_fn add_event = (add_event_fn)(uintptr_t)FW_LV_EVENT_ADD;
    align_to_fn align_to = (align_to_fn)(uintptr_t)FW_LV_ALIGN_TO;
    set_size_fn set_size = (set_size_fn)(uintptr_t)FW_LV_OBJECT_SET_SIZE;
    struct canopus_target_dialog *d = &backend->dialog;
    uint32_t lines;
    int32_t msg_h, btn_y, btn_w, card_h, card_y;
    const int32_t btn_gap = 8;
    const int32_t btn_h = 56;
    uint32_t i;

    if (d->overlay == NULL) {
        void *overlay = object_create(backend->root, 0);
        void *card = overlay != NULL ? object_create(overlay, 0) : NULL;
        void *title = card != NULL ? manager_label_create(card, CANOPUS_LABEL_SMALL) : NULL;
        void *msg = card != NULL ? manager_label_create(card, CANOPUS_LABEL_BODY) : NULL;
        void *b0 = card != NULL ? object_create(card, 0) : NULL;
        void *l0 = b0 != NULL ? manager_label_create(b0, CANOPUS_LABEL_TITLE) : NULL;
        void *b1 = card != NULL ? object_create(card, 0) : NULL;
        void *l1 = b1 != NULL ? manager_label_create(b1, CANOPUS_LABEL_TITLE) : NULL;
        if (overlay == NULL || card == NULL || title == NULL || msg == NULL ||
            b0 == NULL || l0 == NULL || b1 == NULL || l1 == NULL) {
            if (overlay != NULL) target_set_hidden(overlay, 1u);
            return -1;
        }
        target_unpadded(overlay);
        target_style(overlay, CANOPUS_STYLE_RADIUS, 0u);
        target_style(overlay, CANOPUS_STYLE_BG_COLOR, target_rgb_to_native(0x000000u));
        target_style(overlay, CANOPUS_STYLE_BG_OPA, 204u);
        set_size(overlay, CANOPUS_MGR_SCREEN_WIDTH, CANOPUS_SUP_DISPLAY_HEIGHT);
        target_set_flag(overlay, CANOPUS_TARGET_FLAG_CLICKABLE, 1u);
        target_set_flag(overlay, UINT32_C(0x10), 0u);

        target_unpadded(card);
        target_style(card, CANOPUS_STYLE_BG_COLOR, target_color(CANOPUS_UI_COLOR_SURFACE_ALT));
        target_style(card, CANOPUS_STYLE_BG_OPA, 255u);
        target_style(card, CANOPUS_STYLE_RADIUS, CANOPUS_UI_CARD_RADIUS);
        target_set_flag(card, UINT32_C(0x10), 0u);

        target_style(title, CANOPUS_STYLE_TEXT_COLOR, CANOPUS_UI_COLOR_CAPTION);
        target_style(title, CANOPUS_STYLE_TEXT_ALIGN, CANOPUS_UI_ALIGN_CENTER);
        target_style(msg, CANOPUS_STYLE_TEXT_COLOR, CANOPUS_UI_COLOR_TEXT);
        target_style(msg, CANOPUS_STYLE_TEXT_ALIGN, CANOPUS_UI_ALIGN_CENTER);

        target_unpadded(b0);
        target_style(b0, CANOPUS_STYLE_BG_COLOR, target_rgb_to_native(0x333333u));
        target_style(b0, CANOPUS_STYLE_BG_OPA, 255u);
        target_style(b0, CANOPUS_STYLE_RADIUS, 28u);
        target_set_flag(b0, CANOPUS_TARGET_FLAG_CLICKABLE, 1u);
        target_set_flag(b0, UINT32_C(0x10), 0u);
        target_style(l0, CANOPUS_STYLE_TEXT_COLOR, CANOPUS_UI_COLOR_TEXT);
        target_style(l0, CANOPUS_STYLE_TEXT_ALIGN, CANOPUS_UI_ALIGN_CENTER);
        add_event(b0, target_dialog_cancel_event, CANOPUS_TARGET_EVENT_ALL, NULL);

        target_unpadded(b1);
        target_style(b1, CANOPUS_STYLE_BG_OPA, 255u);
        target_style(b1, CANOPUS_STYLE_RADIUS, 28u);
        target_set_flag(b1, CANOPUS_TARGET_FLAG_CLICKABLE, 1u);
        target_set_flag(b1, UINT32_C(0x10), 0u);
        target_style(l1, CANOPUS_STYLE_TEXT_ALIGN, CANOPUS_UI_ALIGN_CENTER);
        add_event(b1, target_dialog_confirm_event, CANOPUS_TARGET_EVENT_ALL, NULL);

        d->overlay = overlay;
        d->card = card;
        d->title = title;
        d->message = msg;
        d->buttons[0] = b0;
        d->buttons[1] = b1;
        d->button_labels[0] = l0;
        d->button_labels[1] = l1;
    }

    set_label_text(d->title, dialog_node->primary_len != 0u
                                 ? snapshot->strings + dialog_node->primary_off
                                 : "确认操作");
    set_size(d->title, CANOPUS_UI_TEXT_WIDTH, CANOPUS_UI_LINE_SMALL);

    lines = ui_wrap(snapshot->strings + message->primary_off, message->primary_len,
                    CANOPUS_UI_UNITS(CANOPUS_UI_TEXT_WIDTH, CANOPUS_UI_FONT_BODY), 5u);
    msg_h = (int32_t)(lines * CANOPUS_UI_LINE_BODY);
    set_label_text(d->message, ui_text);
    set_size(d->message, CANOPUS_UI_TEXT_WIDTH, msg_h);

    btn_y = 46 + msg_h + 16;
    btn_w = (CANOPUS_UI_TEXT_WIDTH - btn_gap) / 2;
    card_h = btn_y + btn_h + 16;
    card_y = (CANOPUS_SUP_DISPLAY_HEIGHT - card_h) / 2;
    if (card_y < 16) card_y = 16;

    {
        uint32_t confirm_idx = (uint32_t)(buttons[1] - snapshot->nodes);
        const struct canopus_ui_style_v1 *cst = &snapshot->styles[confirm_idx];
        const struct canopus_ui_visual_v1 *cvis = &snapshot->visuals[confirm_idx];
        int destructive = cst->variant == CANOPUS_UI_VARIANT_DESTRUCTIVE ||
                          cst->foreground == CANOPUS_UI_COLOR_DANGER;
        target_style(d->buttons[1], CANOPUS_STYLE_BG_COLOR,
                     destructive ? target_rgb_to_native(0x3D1D1Du)
                                 : target_color(CANOPUS_UI_COLOR_ACCENT));
        target_style(d->button_labels[1], CANOPUS_STYLE_TEXT_COLOR,
                     destructive ? target_resolve_fg(cst, cvis, target_color(CANOPUS_UI_COLOR_DANGER))
                                 : CANOPUS_UI_COLOR_TEXT);
    }

    set_size(d->card, CANOPUS_UI_WIDTH, card_h);
    align_to(d->title, d->card, CANOPUS_TARGET_ALIGN_TOP_MID, 0, 16);
    align_to(d->message, d->card, CANOPUS_TARGET_ALIGN_TOP_MID, 0, 46);
    for (i = 0u; i < 2u; i++) {
        int32_t bx = CANOPUS_UI_INSET + (int32_t)i * (btn_w + btn_gap);
        ui_wrap(snapshot->strings + buttons[i]->primary_off, buttons[i]->primary_len,
                CANOPUS_UI_UNITS(btn_w - 8, CANOPUS_UI_FONT_TITLE), 1u);
        set_label_text(d->button_labels[i], ui_text);
        set_size(d->buttons[i], btn_w, btn_h);
        set_size(d->button_labels[i], btn_w, CANOPUS_UI_LINE_SMALL);
        align_to(d->buttons[i], d->card, CANOPUS_TARGET_ALIGN_TOP_LEFT, bx, btn_y);
        align_to(d->button_labels[i], d->buttons[i], CANOPUS_TARGET_ALIGN_LEFT_MID, 0, 0);
    }

    d->cancel_binding.generation = snapshot->generation;
    d->cancel_binding.key = buttons[0]->key;
    d->cancel_binding.event_id = buttons[0]->event_id;
    d->confirm_binding.generation = snapshot->generation;
    d->confirm_binding.key = buttons[1]->key;
    d->confirm_binding.event_id = buttons[1]->event_id;
    d->active = 1u;

    align_to(d->overlay, backend->root, CANOPUS_TARGET_ALIGN_TOP_MID, 0, 0);
    align_to(d->card, d->overlay, CANOPUS_TARGET_ALIGN_TOP_MID, 0, card_y);
    target_set_flag(backend->content_root != NULL ? backend->content_root
                                                  : backend->root,
                    UINT32_C(0x10), 0u);
    /* A reused overlay may predate rows added after enable/activate. LVGL
     * paints and hit-tests siblings in child order: keep this modal last. */
#ifdef CANOPUS_MGR_HAS_MODULE_UI
    canopus_fw_lv_obj_move_to_index(d->overlay, -1);
#endif
    target_set_hidden(d->overlay, 0u);
    return 0;
}

#if defined(CANOPUS_MGR_HAS_MODULE_UI) && defined(CANOPUS_MGR_TITLE_USER_DATA)
/* n67's stock title passes user_data at event+12; icon/label are +36/+40.
 * Bind its real back icon to the semantic header rather than stock page exit. */
static void target_module_header_back(void *event)
{
    struct canopus_target_ui_backend *owner =
        *(struct canopus_target_ui_backend **)((uint8_t *)event + 12u);
    void *target = *(void **)((uint8_t *)event + 4u);
    for (uint32_t i = 0u; i < TARGET_CONTEXT_COUNT; ++i) {
        struct canopus_target_page_context *context = target_context(i);
        if (context == NULL || &context->backend != owner ||
            !context->active || !context->interactive) continue;
        const struct canopus_target_ui_binding *binding = &owner->header_binding;
        if (binding->event_id == 0u || binding->generation != owner->rendered_generation ||
            (target != *(void **)((uint8_t *)owner->page_title + 36u) &&
             target != *(void **)((uint8_t *)owner->page_title + 40u))) return;
        struct canopus_ui_event_v1 semantic = {0};
        semantic.struct_size = sizeof(semantic);
        semantic.generation = binding->generation;
        semantic.key = binding->key;
        semantic.event_id = binding->event_id;
        semantic.type = CANOPUS_UI_EVENT_ACTIVATE;
        (void)canopus_ui_dispatch_event(&context->native.ui, &semantic);
        return;
    }
}

static int target_module_header_select(struct canopus_target_ui_backend *backend,
                                      const struct canopus_ui_snapshot_v1 *snapshot,
                                      const struct canopus_ui_node_v1 *header)
{
    const char *text = snapshot->strings + header->primary_off;
    unsigned back = (header->flags & CANOPUS_UI_NODE_FLAG_HEADER_BACK) != 0u;
    void *title = backend->header_titles[back];
    unsigned created = title == NULL;
    if (created) {
        title = ((void *(*)(void *, const char *, uint32_t, void (*)(void *), void *))
                     (uintptr_t)FW_LV_PAGE_TITLE_CREATE)(
            backend->root, text, back, back ? target_module_header_back : NULL, backend);
        if (title == NULL) return -1;
        backend->header_titles[back] = title;
    }
    if (backend->page_title != title || canopus_strcmp(backend->header_title, text) != 0) {
        if (!created)
            ((void (*)(void *, const char *))(uintptr_t)FW_LV_PAGE_TITLE_SET_TEXT)(title, text);
        canopus_memcpy(backend->header_title, text, header->primary_len);
        backend->header_title[header->primary_len] = '\0';
    }
    if (backend->page_title != NULL && backend->page_title != title)
        target_set_hidden(backend->page_title, 1u);
    backend->page_title = title;
    backend->header_binding = (struct canopus_target_ui_binding){
        snapshot->generation, header->key, back ? header->event_id : 0u};
    return 0;
}
#endif

static int32_t target_ui_apply(
    void *cookie, const struct canopus_ui_snapshot_v1 *snapshot)
{
    /* v8 forwards its second argument (0 here) to lv_obj_class_init_obj. */
    typedef void *(*object_create_fn)(void *, void *);
    typedef void (*set_label_text_fn)(void *, const char *);
#if !defined(CANOPUS_MGR_TITLE_USER_DATA) && !defined(CANOPUS_MGR_TITLE_PLAIN)
    typedef void *(*create_page_title_fn)(void *, const char *, uint32_t,
                                          void (*)(void *));
#endif
    typedef void (*add_event_fn)(void *, void (*)(void *), uint32_t, void *);
    typedef void (*align_to_fn)(void *, void *, uint32_t, int32_t, int32_t);
    typedef void (*set_size_fn)(void *, int32_t, int32_t);
    typedef void *(*image_create_fn)(void *);
    typedef void (*image_set_src_fn)(void *, const void *);
    typedef void *(*bar_create_fn)(void *);
    typedef void (*bar_set_range_fn)(void *, int32_t, int32_t);
    typedef void (*bar_set_value_fn)(void *, int32_t, uint32_t);
    struct canopus_target_ui_backend *backend =
        (struct canopus_target_ui_backend *)cookie;
    object_create_fn object_create =
        (object_create_fn)(uintptr_t)FW_LV_OBJECT_CREATE;
    set_label_text_fn set_label_text =
        (set_label_text_fn)(uintptr_t)FW_LV_LABEL_SET_TEXT;
#if !defined(CANOPUS_MGR_TITLE_USER_DATA) && !defined(CANOPUS_MGR_TITLE_PLAIN)
    create_page_title_fn create_page_title =
        (create_page_title_fn)(uintptr_t)FW_LV_PAGE_TITLE_CREATE;
#endif
    add_event_fn add_event = (add_event_fn)(uintptr_t)FW_LV_EVENT_ADD;
    align_to_fn align_to = (align_to_fn)(uintptr_t)FW_LV_ALIGN_TO;
    set_size_fn set_size = (set_size_fn)(uintptr_t)FW_LV_OBJECT_SET_SIZE;
    image_create_fn image_create =
        (image_create_fn)(uintptr_t)FW_LV_IMAGE_CREATE;
    image_set_src_fn image_set_src =
        (image_set_src_fn)(uintptr_t)FW_LV_IMAGE_SET_SRC;
    bar_create_fn bar_create = (bar_create_fn)(uintptr_t)FW_LV_BAR_CREATE;
    bar_set_range_fn bar_set_range =
        (bar_set_range_fn)(uintptr_t)FW_LV_BAR_SET_RANGE;
    bar_set_value_fn bar_set_value =
        (bar_set_value_fn)(uintptr_t)FW_LV_BAR_SET_VALUE;
    uint16_t i;
    uint32_t visible_rows = 0u;
    uint32_t visible_labels = 0u;
    uint32_t visible_images = 0u;
    uint32_t visible_cards = 0u;
    uint32_t visible_progress = 0u;
    uint32_t used_mask = 0u;
    uint32_t label_used = 0u;
    uint32_t image_used = 0u;
    uint32_t card_used = 0u;
    uint32_t progress_used = 0u;
    void *previous = NULL;
    void *first = NULL;
#ifdef CANOPUS_MGR_HAS_MODULE_UI
    const struct canopus_ui_node_v1 *header = NULL;
    uint32_t incoming_scroll_key = 0u;
    int32_t incoming_scroll_y = 0;
#endif

    if (backend == NULL || backend->root == NULL || snapshot == NULL ||
        snapshot->node_count == 0u ||
        backend->page_index >= CANOPUS_TARGET_PAGE_COUNT) {
        return -1;
    }
    if (backend->content_root == NULL) {
        backend->content_root = backend->root;
    }
    {
        const struct canopus_ui_node_v1 *dialog_node = NULL;
        const struct canopus_ui_node_v1 *dialog_msg = NULL;
        const struct canopus_ui_node_v1 *dialog_btns[2] = {NULL, NULL};
        int dialog_rc = target_find_dialog(snapshot, &dialog_node, &dialog_msg,
                                           dialog_btns);
        if (dialog_rc < 0) {
            return -1;
        }
        if (dialog_rc > 0) {
            int32_t rc = target_dialog_show(backend, snapshot, dialog_node,
                                            dialog_msg, dialog_btns);
            if (rc == 0) {
                backend->rendered_generation = snapshot->generation;
            }
            return rc;
        }
        target_dialog_dismiss(backend);
    }
    for (i = 0; i < snapshot->node_count; i++) {
        uint16_t type = snapshot->nodes[i].type;
        if (type == CANOPUS_UI_NODE_NAVIGATION_PAGE) {
            continue;
        }
#ifdef CANOPUS_MGR_HAS_MODULE_UI
        if (type == CANOPUS_UI_NODE_NAVIGATION_HEADER &&
            backend->page_index == CANOPUS_TARGET_PAGE_MODULE_UI &&
            snapshot->nodes[i].parent == 0u) {
            if (header == NULL && (snapshot->nodes[i].flags & CANOPUS_UI_NODE_FLAG_VISIBLE))
                header = &snapshot->nodes[i];
            continue;
        }
#endif
        /* A section is only a grouping container in the semantic tree; this
         * firmware has no recovered section widget, so its title is drawn as
         * an ordinary label. */
        if ((type == CANOPUS_UI_NODE_SECTION && snapshot->nodes[i].primary_len != 0u) ||
            type == CANOPUS_UI_NODE_TEXT) {
            visible_labels++;
            continue;
        }
        if (type == CANOPUS_UI_NODE_SECTION) {
            /* A module page draws its own cards: an empty section that carries a
             * background and an authored box is the rounded panel a group of
             * rows sits in, so it owns an object of its own. */
            if (backend->page_index == CANOPUS_TARGET_PAGE_MODULE_UI &&
                (snapshot->visuals[i].flags &
                 CANOPUS_UI_VISUAL_FLAG_BACKGROUND_RGB) != 0u &&
                snapshot->layouts[i].width > 0 &&
                snapshot->layouts[i].height > 0) {
                visible_cards++;
            }
            continue;
        }
        if (type == CANOPUS_UI_NODE_IMAGE) {
            visible_images++;
            continue;
        }
        if (type == CANOPUS_UI_NODE_PROGRESS) {
            visible_progress++;
            continue;
        }
        /* LIST and SCROLL are grouping containers: this firmware has no
         * recovered scrollable list widget, so their children are laid out
         * absolutely against the content root like every other module node.
         * DIALOG is handled earlier by target_find_dialog. A node that declares
         * virtual content also publishes the metrics control() answers with. */
        if (type == CANOPUS_UI_NODE_LIST || type == CANOPUS_UI_NODE_SCROLL ||
            type == CANOPUS_UI_NODE_DIALOG) {
            if (type != CANOPUS_UI_NODE_DIALOG &&
                (snapshot->visuals[i].flags &
                 CANOPUS_UI_VISUAL_FLAG_VIRTUAL_CONTENT) != 0u) {
                target_scroll_record(snapshot->nodes[i].key,
                                     snapshot->visuals[i].scroll_y,
                                     snapshot->layouts[i].height,
                                     (int32_t)snapshot->visuals[i].content_height);
            }
            continue;
        }
        /* DIVIDER and SPACER carry no object of their own; they only affect
         * geometry the module already encodes in the margins. */
        if (type == CANOPUS_UI_NODE_DIVIDER || type == CANOPUS_UI_NODE_SPACER) {
            continue;
        }
        if (type != CANOPUS_UI_NODE_STATUS_ROW &&
            type != CANOPUS_UI_NODE_BUTTON &&
            type != CANOPUS_UI_NODE_ACTION_ROW &&
            type != CANOPUS_UI_NODE_SWITCH_ROW &&
            type != CANOPUS_UI_NODE_CHECKBOX &&
            type != CANOPUS_UI_NODE_RADIO_ROW) {
            return -1;
        }
        visible_rows++;
    }
    if (visible_labels > CANOPUS_TARGET_UI_MAX_LABELS ||
        visible_rows > CANOPUS_TARGET_UI_MAX_ROWS ||
        visible_images > CANOPUS_TARGET_UI_MAX_IMAGES ||
        visible_cards > CANOPUS_TARGET_UI_MAX_CARDS ||
        visible_progress > CANOPUS_TARGET_UI_MAX_PROGRESS) {
        return -1;
    }

#if defined(CANOPUS_MGR_HAS_MODULE_UI) && defined(FW_LV_OBJECT_SCROLL_TO_Y) && \
    defined(FW_UI_OBJECT_GET_SCROLL_Y)
    if (header != NULL && visible_rows != 0u) incoming_scroll_key = snapshot->nodes[0].key;
    if (backend->header_mounted && incoming_scroll_key != backend->scroll_key) {
        if (backend->scroll_key != 0u) {
            unsigned slot;
            for (slot = 0; slot < 8u && backend->route_scroll[slot].key != backend->scroll_key; ++slot) {}
            if (slot == 8u) {
                slot = backend->next_scroll_slot;
                backend->next_scroll_slot = (uint8_t)((slot + 1u) % 8u);
            }
            int32_t y = ((int32_t (*)(const void *))(uintptr_t)FW_UI_OBJECT_GET_SCROLL_Y)(backend->content_root);
            backend->route_scroll[slot].key = backend->scroll_key;
            backend->route_scroll[slot].y = y > 0 ? y : 0;
        }
        if (incoming_scroll_key) {
            for (unsigned slot = 0; slot < 8u; ++slot)
                if (backend->route_scroll[slot].key == incoming_scroll_key)
                    incoming_scroll_y = backend->route_scroll[slot].y;
        }
    }
#endif
    for (i = 0; i < snapshot->node_count; i++) {
        const struct canopus_ui_node_v1 *node = &snapshot->nodes[i];
        const char *primary;
        uint8_t kind;
        int slot;
        void *object;
        int32_t gap = 4;

        /* A node with no primary string still has an offset, and offset 0 is the
         * first interned string -- the page title. Taking the pointer without
         * checking the length drew "Corona" as the label of every button and
         * caption the module left empty. */
        primary = node->primary_len != 0u
                      ? snapshot->strings + node->primary_off
                      : "";
#if defined(CANOPUS_MGR_HAS_MODULE_UI) && defined(CANOPUS_MGR_TITLE_USER_DATA)
        if (node->type == CANOPUS_UI_NODE_NAVIGATION_PAGE &&
            backend->page_index == CANOPUS_TARGET_PAGE_MODULE_UI) {
            const struct canopus_ui_node_v1 *title = header != NULL ? header : node;
            if (title->primary_len >= sizeof(backend->header_title) ||
                target_module_header_select(backend, snapshot, title) != 0) return -1;
        }
#endif
        if (node->type == CANOPUS_UI_NODE_NAVIGATION_PAGE) {
#if !defined(CANOPUS_MGR_TITLE_PLAIN)
            uint32_t title_mode = backend->page_index ==
                CANOPUS_TARGET_PAGE_OVERVIEW ? 0u : 1u;
#ifdef CANOPUS_MGR_HAS_MODULE_UI
            if (backend->page_index == CANOPUS_TARGET_PAGE_MODULE_UI) title_mode = 0u;
#endif
#endif

            if (backend->page_title == NULL) {
                diag_mark('T', '0');
#if defined(CANOPUS_MGR_TITLE_PLAIN)
                /* 3.1.32 cannot take the stock title (T0 with no T1), and a
                 * label created directly on the page-manager container hangs
                 * the same way, so the header is a plain container with the
                 * page name as its only child. */
                void *header = object_create(backend->root, 0);
                backend->page_title = header;
                if (header != NULL) {
                    void *title_label =
                        manager_label_create(header, CANOPUS_LABEL_TITLE);
#ifdef CANOPUS_MGR_HAS_MODULE_UI
                    backend->header_title_label = title_label;
#endif
                    diag_mark('T', title_label != NULL ? '2' : '3');
                    target_unpadded(header);
                    target_transparent(header);
                    set_size(header, CANOPUS_UI_WIDTH, CANOPUS_UI_LINE_BODY);
                    if (title_label != NULL) {
                        /* The stock title is a small centred caption. */
                        ui_wrap(primary, canopus_strlen(primary),
                                CANOPUS_UI_UNITS(CANOPUS_UI_TEXT_WIDTH,
                                                 CANOPUS_UI_FONT_TITLE), 1u);
                        set_label_text(title_label, ui_text);
                        diag_mark('T', '4');
                        set_size(title_label, CANOPUS_UI_TEXT_WIDTH,
                                 CANOPUS_UI_LINE_BODY);
                        target_style(title_label, CANOPUS_STYLE_TEXT_ALIGN,
                                     CANOPUS_UI_ALIGN_CENTER);
                        align_to(title_label, header,
                                 CANOPUS_TARGET_ALIGN_TOP_MID, 0, 4);
                        diag_mark('T', '6');
                    }
                    align_to(header, backend->root,
                             CANOPUS_TARGET_ALIGN_TOP_MID, 0, 8);
                    diag_mark('T', '5');
                }
#elif defined(CANOPUS_MGR_TITLE_USER_DATA)
                /* 3.1.190's lvx_page_title_create takes a fifth argument (the
                 * user data handed to the back button's event), and stock
                 * callers pass 0. Without it the register keeps a stale
                 * pointer. */
                backend->page_title =
                    ((void *(*)(void *, const char *, uint32_t,
                                void (*)(void *), void *))(
                         uintptr_t)FW_LV_PAGE_TITLE_CREATE)(
                        backend->root, primary, title_mode, NULL, NULL);
#else
                backend->page_title = create_page_title(
                    backend->root, primary, title_mode, NULL);
#endif
                if (backend->page_title == NULL) {
                    return -1;
                }
                diag_mark('T', '1');
            }
            /* The stock page title owns the header, right-side time, the back
             * affordance and the content inset. It is created once per firmware
             * page: updating its title contract is not recovered, so a page
             * keeps the name it was created with. */
            target_set_hidden(backend->page_title, 0u);
#if defined(CANOPUS_TARGET_UI_DIAG)
            {
                /* A plain clickable object at a known place: if it never sees a
                 * press either, the hit test of our whole screen is the issue,
                 * not the rows. */
                typedef void (*add_event_fn)(void *, void (*)(void *), uint32_t,
                                             void *);
                void *probe = object_create(backend->root, 0);
                ((add_event_fn)(uintptr_t)FW_LV_EVENT_ADD)(backend->root,
                                                          diag_root_press, 0u,
                                                          NULL);
                target_set_flag(backend->root, CANOPUS_TARGET_FLAG_CLICKABLE, 1u);
                if (probe != NULL) {
                    set_size(probe, 80, 80);
                    target_set_flag(probe, CANOPUS_TARGET_FLAG_CLICKABLE, 1u);
                    add_event(probe, diag_probe_press, CANOPUS_TARGET_EVENT_ALL,
                              NULL);
                    align_to(probe, backend->root,
                             CANOPUS_TARGET_ALIGN_TOP_MID, 0, 200);
                }
            }
#endif
#ifdef CANOPUS_MGR_HAS_MODULE_UI
            if (header != NULL) {
                if (!backend->header_mounted) {
                    void *body = object_create(backend->root, 0);
                    if (body == NULL) return -1;
                    target_unpadded(body);
                    /* Upstream's 32 px bottom safe area: the last row scrolls
                     * clear of the rounded screen edge. */
                    target_style(body, CANOPUS_STYLE_PAD_BOTTOM, CANOPUS_UI_CONTENT_PAD_BOTTOM);
                    /* The page owns its surface. With a transparent body the
                     * panel kept whatever the launcher had drawn there, so a
                     * photo watch face showed through every gap between the
                     * module's own nodes. */
                    target_style(body, CANOPUS_STYLE_BG_COLOR,
                                 target_color(CANOPUS_UI_COLOR_SURFACE));
                    target_style(body, CANOPUS_STYLE_BG_OPA, 255u);
                    target_style(body, CANOPUS_STYLE_RADIUS, 0u);
                    set_size(body, CANOPUS_MGR_SCREEN_WIDTH,
                             CANOPUS_SUP_DISPLAY_HEIGHT - CANOPUS_MGR_CONTENT_TOP);
                    align_to(body, backend->root, CANOPUS_TARGET_ALIGN_TOP_MID,
                             0, CANOPUS_MGR_CONTENT_TOP);
                    backend->content_root = body;
                    backend->header_mounted = 1u;
                }
                uint32_t length = header->primary_len;
                if (length >= sizeof(backend->header_title)) return -1;
                const char *title = snapshot->strings + header->primary_off;
                if (canopus_strcmp(backend->header_title, title) != 0) {
                    canopus_memcpy(backend->header_title, title, length);
                    backend->header_title[length] = '\0';
#if defined(CANOPUS_MGR_TITLE_PLAIN)
                    /* The plain header owns its label, so a module's title goes
                     * through the ordinary label setter. */
                    if (backend->header_title_label != NULL)
                        set_label_text(backend->header_title_label,
                                       backend->header_title);
#elif defined(FW_LV_PAGE_TITLE_SET_TEXT)
                    ((void (*)(void *, const char *))(uintptr_t)FW_LV_PAGE_TITLE_SET_TEXT)(
                        backend->page_title, backend->header_title);
#endif
                }
                /* The module surface does keep the native vertical drag: it is
                 * the only scroll source this firmware has for it. The horizontal
                 * pan that came with it was the module's own content exceeding
                 * the panel width, so the fix belongs in that content, not in a
                 * flag that also removes the scroll the user needs. */
                target_set_flag(backend->content_root, UINT32_C(0x10), 1u);
                target_set_hidden(backend->content_root, 0u);
                continue;
            }
            if (backend->header_mounted) {
                target_set_hidden(backend->content_root, 1u);
            }
#endif
            previous = backend->page_title;
            first = backend->page_title;
            continue;
        }
#ifdef CANOPUS_MGR_HAS_MODULE_UI
        if (node->type == CANOPUS_UI_NODE_NAVIGATION_HEADER) continue;
        /* A module page's captionless section that carries a background and an
         * authored box is the rounded card a group of rows sits in -- Corona's
         * status panel. Without this the module's whole card was dropped and its
         * text floated on the page background. */
        if (node->type == CANOPUS_UI_NODE_SECTION &&
            backend->page_index == CANOPUS_TARGET_PAGE_MODULE_UI &&
            (snapshot->visuals[i].flags &
             CANOPUS_UI_VISUAL_FLAG_BACKGROUND_RGB) != 0u &&
            snapshot->layouts[i].width > 0 && snapshot->layouts[i].height > 0) {
            const struct canopus_ui_layout_v1 *card_layout =
                &snapshot->layouts[i];
            object = backend->cards[card_used];
            if (object == NULL) {
                object = object_create(backend->content_root, 0);
                if (object == NULL) {
                    return -1;
                }
                target_unpadded(object);
                backend->cards[card_used] = object;
            }
            set_size(object, card_layout->width, card_layout->height);
            target_style(object, CANOPUS_STYLE_BG_COLOR,
                         target_rgb_to_native(
                             snapshot->visuals[i].background_rgb));
            target_style(object, CANOPUS_STYLE_BG_OPA, 255u);
            target_style(object, CANOPUS_STYLE_RADIUS,
                         snapshot->styles[i].corner_radius >= 0
                             ? (uint32_t)snapshot->styles[i].corner_radius
                             : CANOPUS_UI_CARD_RADIUS);
            target_set_hidden(object, 0u);
            align_to(object, backend->content_root,
                     CANOPUS_TARGET_ALIGN_TOP_LEFT, card_layout->margin_left,
                     card_layout->margin_top);
            card_used++;
            continue;
        }
#endif
        if (node->type == CANOPUS_UI_NODE_SECTION && node->primary_len == 0u) {
            continue;
        }
        /* Grouping and decoration nodes own no object here: LIST/SCROLL have no
         * recovered scrollable widget, and DIVIDER/SPACER only affect geometry
         * the module already encodes in the margins. DIALOG was handled above. */
        if (node->type == CANOPUS_UI_NODE_LIST ||
            node->type == CANOPUS_UI_NODE_SCROLL ||
            node->type == CANOPUS_UI_NODE_DIALOG ||
            node->type == CANOPUS_UI_NODE_DIVIDER ||
            node->type == CANOPUS_UI_NODE_SPACER) {
            continue;
        }
        if (node->type == CANOPUS_UI_NODE_TEXT ||
            node->type == CANOPUS_UI_NODE_SECTION) {
            /* A section is the grey caption of a group, a text node the white
             * message body; a slot can switch role between two renders, so
             * font and colour are set every time. */
            uint32_t role = node->type == CANOPUS_UI_NODE_TEXT
                                ? CANOPUS_LABEL_BODY : CANOPUS_LABEL_SMALL;
            uint32_t line = role == CANOPUS_LABEL_BODY ? CANOPUS_UI_LINE_BODY
                                                       : CANOPUS_UI_LINE_SMALL;
            uint32_t lines;

            object = backend->labels[label_used];
            if (object == NULL) {
                object = manager_label_create(backend->content_root, role);
                if (object == NULL) {
                    return -1;
                }
                backend->labels[label_used] = object;
                backend->label_count++;
            }
            /* Module pages draw UI text, not prose: the body role is ~20 px and
             * overflows a 14 px design, so every module label uses the small
             * role. Manager pages keep the role the row kind implies.
             *
             * An explicit visual->font_px wins over layout.gap. The runtime only
             * lets a caller set it when CAP_FONT is declared, and module pages
             * author a size per label (titles 30/32, subtitles 17..26). */
            uint16_t font_px = snapshot->visuals[i].font_px;
            if (backend->page_index == CANOPUS_TARGET_PAGE_MODULE_UI) {
                void *font = target_module_font(font_px != 0u
                    ? (int16_t)font_px : snapshot->layouts[i].gap);
                if (font != NULL) {
#ifdef CANOPUS_MGR_TEXT_FONT_PROP
                    target_style(object, CANOPUS_MGR_TEXT_FONT_PROP,
                                 (uint32_t)(uintptr_t)font);
#else
                    target_apply_font(object, CANOPUS_LABEL_SMALL);
#endif
                } else {
                    target_apply_font(object, CANOPUS_LABEL_SMALL);
                }
            } else {
                target_apply_font(object, role);
            }
            {
                const struct canopus_ui_style_v1 *st = &snapshot->styles[i];
                uint32_t default_fg = node->type == CANOPUS_UI_NODE_TEXT
                    ? (st->text_style == CANOPUS_UI_TEXT_WARNING
                           ? target_color(CANOPUS_UI_COLOR_WARNING)
                           : CANOPUS_UI_COLOR_TEXT)
                    : CANOPUS_UI_COLOR_CAPTION;
                target_style(object, CANOPUS_STYLE_TEXT_COLOR,
                             target_resolve_fg(st, &snapshot->visuals[i], default_fg));
            }
            /* An authored size also changes the wrap width and the line height;
             * reusing the role constants would clip the glyphs or overflow the
             * box. */
            int32_t wrap_font = font_px != 0u
                ? (int32_t)font_px
                : (role == CANOPUS_LABEL_BODY ? CANOPUS_UI_FONT_BODY
                                              : CANOPUS_UI_FONT_SMALL);
            int32_t line_h = font_px != 0u ? (int32_t)font_px + 6 : line;
            lines = ui_wrap(primary, node->primary_len,
                            CANOPUS_UI_UNITS(CANOPUS_UI_TEXT_WIDTH, wrap_font),
                            role == CANOPUS_LABEL_BODY ? 4u : CANOPUS_UI_STRING_CAPACITY);
            set_label_text(object, ui_text);
            set_size(object, CANOPUS_UI_TEXT_WIDTH, (int32_t)(lines * line_h));
            target_set_hidden(object, 0u);
            if (backend->page_index == CANOPUS_TARGET_PAGE_MODULE_UI) {
                /* Module pages position every node from the authored layout:
                 * width/height come from the node and x/y ride in the margins. */
                const struct canopus_ui_layout_v1 *tl = &snapshot->layouts[i];
                if (tl->width > 0) {
                    set_size(object, tl->width, (int32_t)(lines * line_h));
                }
                align_to(object, backend->content_root,
                         CANOPUS_TARGET_ALIGN_TOP_LEFT, tl->margin_left,
                         tl->margin_top);
                if (first == NULL) {
                    first = object;
                }
                previous = object;
                label_used++;
                continue;
            }
            if (previous == NULL) {
                align_to(object, backend->content_root,
                         CANOPUS_TARGET_ALIGN_TOP_MID, 0, 0);
                first = object;
            } else {
                gap = node->type == CANOPUS_UI_NODE_TEXT ? 8 : 12;
                align_to(object, previous,
                         CANOPUS_TARGET_ALIGN_OUT_BOTTOM_MID, 0, gap);
            }
            previous = object;
            label_used++;
            continue;
        }
        if (node->type == CANOPUS_UI_NODE_IMAGE) {
            const struct canopus_ui_layout_v1 *layout = &snapshot->layouts[i];
            uint32_t resource = snapshot->values[i].resource_id;
            if (primary[0] == '\0' || resource == 0u ||
                layout->width <= 0 || layout->height <= 0) return -1;
            object = backend->images[image_used];
            if (object == NULL) {
                object = image_create(backend->content_root);
                if (object == NULL) return -1;
                backend->images[image_used] = object;
            }
            {
                static char resolved_image_path[CANOPUS_FS_PATH_MAX];
                const char *source = primary;
                if (backend->page_index == CANOPUS_TARGET_PAGE_MODULE_UI) {
                    source = canopus_supervisor_resolve_bundled_path(
                        canopus_supervisor_get(), module_ui_slot, primary,
                        resolved_image_path, sizeof(resolved_image_path));
                }
                image_set_src(object, source);
            }
            backend->image_resources[image_used] = resource;
            set_size(object, layout->width, layout->height);
            target_set_hidden(object, 0u);
            if (backend->page_index == CANOPUS_TARGET_PAGE_MODULE_UI) {
                align_to(object, backend->content_root,
                         CANOPUS_TARGET_ALIGN_TOP_LEFT, layout->margin_left,
                         layout->margin_top);
                if (first == NULL) {
                    first = object;
                }
                previous = object;
                image_used++;
                continue;
            }
            if (previous == NULL) {
                align_to(object, backend->content_root,
                         CANOPUS_TARGET_ALIGN_TOP_MID, 0, 0);
                first = object;
            } else {
                align_to(object, previous,
                         CANOPUS_TARGET_ALIGN_OUT_BOTTOM_MID, 0, 8);
            }
            previous = object;
            image_used++;
            continue;
        }
        if (node->type == CANOPUS_UI_NODE_PROGRESS) {
            const struct canopus_ui_layout_v1 *layout = &snapshot->layouts[i];
            const struct canopus_ui_value_v1 *value = &snapshot->values[i];
            if (layout->width <= 0 || layout->height <= 0 ||
                value->minimum >= value->maximum) return -1;
            object = backend->progress[progress_used];
            if (object == NULL) {
                object = bar_create(backend->content_root);
                if (object == NULL) return -1;
                backend->progress[progress_used] = object;
                bar_set_range(object, value->minimum, value->maximum);
                bar_set_value(object, value->value, 0u);
                backend->progress_minimum[progress_used] = value->minimum;
                backend->progress_maximum[progress_used] = value->maximum;
                backend->progress_value[progress_used] = value->value;
            } else {
                if (backend->progress_minimum[progress_used] != value->minimum ||
                    backend->progress_maximum[progress_used] != value->maximum) {
                    bar_set_range(object, value->minimum, value->maximum);
                    backend->progress_minimum[progress_used] = value->minimum;
                    backend->progress_maximum[progress_used] = value->maximum;
                }
                if (backend->progress_value[progress_used] != value->value) {
                    bar_set_value(object, value->value, 0u);
                    backend->progress_value[progress_used] = value->value;
                }
            }
            set_size(object, layout->width, layout->height);
            target_set_hidden(object, 0u);
            if (backend->page_index == CANOPUS_TARGET_PAGE_MODULE_UI) {
                align_to(object, backend->content_root,
                         CANOPUS_TARGET_ALIGN_TOP_LEFT, layout->margin_left,
                         layout->margin_top);
                if (first == NULL) {
                    first = object;
                }
                previous = object;
                progress_used++;
                continue;
            }
            if (previous == NULL) {
                align_to(object, backend->content_root,
                         CANOPUS_TARGET_ALIGN_TOP_MID, 0, 0);
                first = object;
            } else {
                align_to(object, previous,
                         CANOPUS_TARGET_ALIGN_OUT_BOTTOM_MID, 0, 8);
            }
            previous = object;
            progress_used++;
            continue;
        }
        /* Module pages render BUTTON as a real control instead of a stock
         * card row: one centred label inside a rounded, clickable object whose
         * size comes from the module's node_set_layout. Manager pages keep the
         * row path untouched (their hit-testing depends on it). The row slot is
         * still allocated so target_row_events[slot] dispatches the same way. */
        if (node->type == CANOPUS_UI_NODE_BUTTON &&
            backend->page_index == CANOPUS_TARGET_PAGE_MODULE_UI) {
            const struct canopus_ui_layout_v1 *blayout = &snapshot->layouts[i];
            int32_t bw = blayout->width > 0 ? blayout->width : 44;
            int32_t bh = blayout->height > 0 ? blayout->height : 30;
            slot = target_find_row(backend, snapshot, CANOPUS_TARGET_ROW_ACTION,
                                   node->key, used_mask);
            if (slot < 0) {
                return -1;
            }
            object = backend->rows[slot];
            if (object == NULL) {
                void *button_label;
                object = object_create(backend->content_root, 0);
                if (object == NULL) {
                    return -1;
                }
                backend->rows[slot] = object;
                button_label = manager_label_create(object, CANOPUS_LABEL_BODY);
                if (button_label == NULL) {
                    return -1;
                }
                target_unpadded(object);
                target_style(object, CANOPUS_STYLE_RADIUS, (uint32_t)(bh / 2));
                target_set_flag(object, CANOPUS_TARGET_FLAG_CLICKABLE, 1u);
                add_event(object, target_row_events[slot],
                          CANOPUS_TARGET_EVENT_ALL, NULL);
                target_style(button_label, CANOPUS_STYLE_TEXT_ALIGN,
                             CANOPUS_UI_ALIGN_CENTER);
                set_label_text(button_label, primary);
                align_to(button_label, object, CANOPUS_TARGET_ALIGN_TOP_MID, 0,
                         (bh - CANOPUS_UI_LINE_BODY) / 2);
            }
            set_size(object, bw, bh);
            target_set_hidden(object, 0u);
            /* A button with no label is a pure hit target: Corona's card-wide
             * reload area and the reload-image wrapper both use one. Painting
             * the theme default background turned it into an opaque pill that
             * covered the card text and the reload art. Keep it clickable but
             * invisible; a labelled button keeps the filled look. Set every
             * render because a reused slot may switch between the two. */
            target_style(object, CANOPUS_STYLE_BG_OPA,
                         node->primary_len == 0u ? 0u : 255u);
            /* The portable layout struct carries no x/y, so module pages use
             * margin_left/margin_top as absolute coordinates relative to the
             * content root. Without this every control stacks vertically and a
             * row of transport buttons becomes a column. */
            align_to(object, backend->content_root, CANOPUS_TARGET_ALIGN_TOP_LEFT,
                     blayout->margin_left, blayout->margin_top);
            if (first == NULL) {
                first = object;
            }
            previous = object;
            /* target_dispatch_row reads this binding; a module-page BUTTON
             * allocated a row slot but never wrote it, so every click on it
             * saw event_id == 0 and was dropped (Corona's card-wide reload
             * area and its reload button both did nothing). */
            backend->bindings[slot] = (struct canopus_target_ui_binding){
                snapshot->generation, node->key, node->event_id};
            used_mask |= (uint32_t)(1u << slot);
            continue;
        }

        kind = target_row_kind(node->type);
        slot = target_find_row(backend, snapshot, kind, node->key,
                               used_mask);
        if (slot < 0) {
            return -1;
        }
        object = backend->rows[slot];
        if (object == NULL) {
            void *label;
            void *value;
            diag_mark('B', '0');
            object = object_create(backend->content_root, 0);
            if (object == NULL) {
                return -1;
            }
            diag_mark('B', '1');
            /* A status row is an info block (grey caption over a white value,
             * no card); an action or switch row is a stock card. */
            label = manager_label_create(
                object, kind == CANOPUS_TARGET_ROW_STATUS
                            ? CANOPUS_LABEL_SMALL : CANOPUS_LABEL_BODY);
            diag_mark('L', label != NULL ? '1' : '0');
            value = manager_label_create(object, kind == CANOPUS_TARGET_ROW_ACTION
                                                    ? CANOPUS_LABEL_SMALL : CANOPUS_LABEL_BODY);
            diag_mark('V', value != NULL ? '1' : '0');
            if (label == NULL || value == NULL) {
                return -1;
            }
            target_unpadded(object);
            add_event(object, target_row_events[slot], CANOPUS_TARGET_EVENT_ALL, NULL);
            backend->rows[slot] = object;
            backend->row_labels[slot] = label;
            backend->row_values[slot] = value;
            backend->row_count++;
        }
        if (backend->row_kinds[slot] != kind) {
            int status = kind == CANOPUS_TARGET_ROW_STATUS;
            int action = kind == CANOPUS_TARGET_ROW_ACTION;
            void *label = backend->row_labels[slot];
            void *value = backend->row_values[slot];
            target_apply_font(label, status ? CANOPUS_LABEL_SMALL : CANOPUS_LABEL_BODY);
            target_apply_font(value, action ? CANOPUS_LABEL_SMALL : CANOPUS_LABEL_BODY);
            target_style(label, CANOPUS_STYLE_TEXT_ALIGN, CANOPUS_UI_ALIGN_LEFT);
            target_style(value, CANOPUS_STYLE_TEXT_ALIGN,
                         kind == CANOPUS_TARGET_ROW_SWITCH ? CANOPUS_UI_ALIGN_RIGHT : CANOPUS_UI_ALIGN_LEFT);

            backend->row_kinds[slot] = kind;
        }
        target_apply_row_style(object, backend->row_labels[slot],
                               backend->row_values[slot], kind,
                               &snapshot->styles[i], &snapshot->visuals[i]);
        target_set_flag(object, CANOPUS_TARGET_FLAG_CLICKABLE,
                        kind != CANOPUS_TARGET_ROW_STATUS && node->event_id != 0u &&
                        (node->flags & CANOPUS_UI_NODE_FLAG_ENABLED) != 0u);
        /* A label here takes its text's size back when the text is set, so
         * each box is fixed after its text and only then aligned. */
        diag_mark('S', '0');
        if (kind == CANOPUS_TARGET_ROW_STATUS) {
            uint32_t lines;
            uint32_t plines;
            uint32_t flow = snapshot->styles[i].reserved;
            uint32_t ellipsis = CANOPUS_UI_TEXT_FLOW_OVERFLOW(flow) ==
                                CANOPUS_UI_TEXT_OVERFLOW_ELLIPSIS;

            plines = ui_wrap_flow(primary, node->primary_len,
                    CANOPUS_UI_UNITS(CANOPUS_UI_TEXT_WIDTH,
                                     CANOPUS_UI_FONT_SMALL),
                    flow_lines(CANOPUS_UI_TEXT_FLOW_PRIMARY(flow), 1u), ellipsis);
            set_label_text(backend->row_labels[slot], ui_text);
            lines = ui_wrap_flow(snapshot->strings + node->secondary_off,
                            node->secondary_len,
                            CANOPUS_UI_UNITS(CANOPUS_UI_TEXT_WIDTH,
                                             CANOPUS_UI_FONT_BODY),
                            flow_lines(CANOPUS_UI_TEXT_FLOW_SECONDARY(flow), 3u),
                            ellipsis);
            set_label_text(backend->row_values[slot], ui_text);
            set_size(object, CANOPUS_UI_WIDTH,
                     2 * CANOPUS_UI_BLOCK_PAD +
                         (int32_t)(plines * CANOPUS_UI_LINE_SMALL) +
                         (int32_t)(lines * CANOPUS_UI_LINE_BODY));
            set_size(backend->row_labels[slot], CANOPUS_UI_TEXT_WIDTH,
                     (int32_t)(plines * CANOPUS_UI_LINE_SMALL));
            set_size(backend->row_values[slot], CANOPUS_UI_TEXT_WIDTH,
                     (int32_t)(lines * CANOPUS_UI_LINE_BODY));
            align_to(backend->row_labels[slot], object,
                     CANOPUS_TARGET_ALIGN_TOP_LEFT, CANOPUS_UI_INSET,
                     CANOPUS_UI_BLOCK_PAD);
            align_to(backend->row_values[slot], object,
                     CANOPUS_TARGET_ALIGN_TOP_LEFT, CANOPUS_UI_INSET,
                     CANOPUS_UI_BLOCK_PAD +
                         (int32_t)(plines * CANOPUS_UI_LINE_SMALL));
            gap = 0;
        } else {
            uint32_t side = kind == CANOPUS_TARGET_ROW_SWITCH
                                ? CANOPUS_UI_SWITCH_WIDTH : 0u;
            int has_detail = node->secondary_len != 0u;
            uint32_t flow = snapshot->styles[i].reserved;
            uint32_t ellipsis = CANOPUS_UI_TEXT_FLOW_OVERFLOW(flow) ==
                                CANOPUS_UI_TEXT_OVERFLOW_ELLIPSIS;
            uint32_t lines = ui_wrap_flow(primary, node->primary_len,
                CANOPUS_UI_UNITS(CANOPUS_UI_TEXT_WIDTH - (int32_t)side,
                                 CANOPUS_UI_FONT_BODY),
                flow_lines(CANOPUS_UI_TEXT_FLOW_PRIMARY(flow),
                           has_detail ? 1u : 2u), ellipsis);
            int32_t height;
            void *track = NULL;
            set_label_text(backend->row_labels[slot], ui_text);
            if (has_detail) {
                uint32_t detail_lines = ui_wrap_flow(
                    snapshot->strings + node->secondary_off, node->secondary_len,
                    CANOPUS_UI_UNITS(CANOPUS_UI_TEXT_WIDTH - (int32_t)side,
                                     CANOPUS_UI_FONT_SMALL),
                    flow_lines(CANOPUS_UI_TEXT_FLOW_SECONDARY(flow), 1u), ellipsis);
                int32_t detail_y = 14 + (int32_t)(lines * CANOPUS_UI_LINE_BODY);
                set_label_text(backend->row_values[slot], ui_text);
                height = detail_y + (int32_t)(detail_lines * CANOPUS_UI_LINE_SMALL) + 14;
                if (height < CANOPUS_UI_CARD_HEIGHT) height = CANOPUS_UI_CARD_HEIGHT;
                set_size(object, CANOPUS_UI_WIDTH, height);
                set_size(backend->row_labels[slot],
                         CANOPUS_UI_TEXT_WIDTH - (int32_t)side,
                         (int32_t)(lines * CANOPUS_UI_LINE_BODY));
                set_size(backend->row_values[slot],
                         CANOPUS_UI_TEXT_WIDTH - (int32_t)side,
                         (int32_t)(detail_lines * CANOPUS_UI_LINE_SMALL));
                align_to(backend->row_labels[slot], object, CANOPUS_TARGET_ALIGN_TOP_LEFT,
                         CANOPUS_UI_INSET, 14);
                align_to(backend->row_values[slot], object, CANOPUS_TARGET_ALIGN_TOP_LEFT,
                         CANOPUS_UI_INSET, detail_y);
            } else {
                height = (int32_t)(lines * CANOPUS_UI_LINE_BODY) + 20;
                if (height < CANOPUS_UI_CARD_HEIGHT) height = CANOPUS_UI_CARD_HEIGHT;
                set_label_text(backend->row_values[slot], "");
                set_size(object, CANOPUS_UI_WIDTH, height);
                set_size(backend->row_labels[slot],
                         CANOPUS_UI_TEXT_WIDTH - (int32_t)side,
                         (int32_t)(lines * CANOPUS_UI_LINE_BODY));
                set_size(backend->row_values[slot], 8, CANOPUS_UI_LINE_BODY);
                align_to(backend->row_labels[slot], object,
                         CANOPUS_TARGET_ALIGN_LEFT_MID, CANOPUS_UI_INSET, 0);
                align_to(backend->row_values[slot], object,
                         CANOPUS_TARGET_ALIGN_RIGHT_MID, -CANOPUS_UI_INSET, 0);
            }
            if (kind == CANOPUS_TARGET_ROW_SWITCH) {
                track = target_switch_track(backend, slot, object,
                                            (node->flags & CANOPUS_UI_NODE_FLAG_CHECKED) != 0u);
                if (track == NULL && !has_detail) {
                    /* No track object: keep the plain text state. */
                    set_label_text(backend->row_values[slot],
                                   (node->flags & CANOPUS_UI_NODE_FLAG_CHECKED) != 0u
                                       ? "开" : "关");
                    set_size(backend->row_values[slot], (int32_t)side,
                             CANOPUS_UI_LINE_BODY);
                    target_style(backend->row_values[slot], CANOPUS_STYLE_TEXT_ALIGN,
                                 CANOPUS_UI_ALIGN_RIGHT);
                }
            }
            if (track == NULL && backend->row_tracks[slot] != NULL) {
                target_set_hidden(backend->row_tracks[slot], 1u);
            }
            gap = 6;
        }
        diag_mark('S', '1');
#if defined(CANOPUS_TARGET_UI_DIAG)
        if (slot == 0) {
            /* 3.1.28's lv_obj_align_to reads x1,y1,x2,y2 as four int32 at
             * +0x1c; 3.1.32 uses four int16 at +0x14, so this dump is only
             * meaningful on the 3.1.28 target. */
            diag_dump('G', 'R', (const uint8_t *)backend->root + 0x1c, 16u);
            diag_dump('G', 'r', (const uint8_t *)object + 0x1c, 16u);
            diag_dump('G', 't', (const uint8_t *)backend->row_labels[slot] + 0x1c, 16u);
            diag_dump('G', 'v', (const uint8_t *)backend->row_values[slot] + 0x1c, 16u);
        }
#endif
        target_set_hidden(object, 0u);
        diag_mark('A', '0');
        if (backend->page_index == CANOPUS_TARGET_PAGE_MODULE_UI &&
            snapshot->layouts[i].margin_top != 0) {
            /* A module that gives a row a vertical position means it: the home
             * page puts its two cards at authored offsets the flow cannot
             * predict, because the nodes above them are absolutely placed. A
             * virtual list leaves margin_top at 0 and keeps flowing, which is
             * what its window arithmetic assumes. */
            align_to(object, backend->content_root,
                     CANOPUS_TARGET_ALIGN_TOP_LEFT,
                     snapshot->layouts[i].margin_left,
                     snapshot->layouts[i].margin_top);
            if (first == NULL) {
                first = object;
            }
        } else if (previous == NULL) {
            int32_t origin_y = 0;
#ifdef FW_UI_OBJECT_GET_SCROLL_Y
            /* align_to(parent) includes its scroll offset. Keep the first
             * row anchored to the content origin during same-page updates. */
            origin_y = -((int32_t (*)(const void *))(uintptr_t)
                         FW_UI_OBJECT_GET_SCROLL_Y)(backend->content_root);
#endif
            align_to(object, backend->content_root,
                     CANOPUS_TARGET_ALIGN_TOP_MID, 0, origin_y);
            first = object;
        } else {
            align_to(object, previous, CANOPUS_TARGET_ALIGN_OUT_BOTTOM_MID, 0,
                     gap);
        }
        diag_mark('A', '1');
        previous = object;
        backend->row_keys[slot] = node->key;
        backend->bindings[slot].generation = snapshot->generation;
        backend->bindings[slot].key = node->key;
        backend->bindings[slot].event_id = node->event_id;
        used_mask |= UINT32_C(1) << (uint32_t)slot;
    }
    for (i = 0; i < CANOPUS_TARGET_UI_MAX_ROWS; i++) {
        if (backend->rows[i] != NULL &&
            (used_mask & (UINT32_C(1) << i)) == 0u) {
            target_set_hidden(backend->rows[i], 1u);
            canopus_memset(&backend->bindings[i], 0,
                           sizeof(backend->bindings[i]));
        }
    }
    for (i = (uint16_t)label_used; i < CANOPUS_TARGET_UI_MAX_LABELS; i++) {
        if (backend->labels[i] != NULL) target_set_hidden(backend->labels[i], 1u);
    }
    for (i = (uint16_t)image_used; i < CANOPUS_TARGET_UI_MAX_IMAGES; i++) {
        if (backend->images[i] != NULL) target_set_hidden(backend->images[i], 1u);
    }
    for (i = (uint16_t)card_used; i < CANOPUS_TARGET_UI_MAX_CARDS; i++) {
        if (backend->cards[i] != NULL) target_set_hidden(backend->cards[i], 1u);
    }
    for (i = (uint16_t)progress_used; i < CANOPUS_TARGET_UI_MAX_PROGRESS; i++) {
        if (backend->progress[i] != NULL) target_set_hidden(backend->progress[i], 1u);
    }
#if defined(FW_LV_OBJECT_SCROLL_TO_Y)
    {
        /* A page that was scrolled and is then redrawn with other content (the
         * overview turning into a confirmation, a list into a detail) keeps its
         * old scroll offset and would show a blank gap above the title. The
         * signature only follows node types and keys, so a plain refresh of the
         * same page keeps the reader's position. */
        uint32_t signature = snapshot->node_count;

        for (i = 0; i < snapshot->node_count; i++) {
            signature = signature * 31u + snapshot->nodes[i].key * 7u +
                        snapshot->nodes[i].type;
        }
#ifdef CANOPUS_MGR_HAS_MODULE_UI
        if (header != NULL || backend->scroll_key != 0u) {
            if (incoming_scroll_key != backend->scroll_key) {
                ((void (*)(void *, int32_t, uint32_t))(uintptr_t)
                     FW_LV_OBJECT_SCROLL_TO_Y)(backend->content_root, incoming_scroll_y, 0u);
                backend->scroll_key = incoming_scroll_key;
            }
            backend->rendered_signature = signature;
        } else
#endif
        if (signature != backend->rendered_signature) {
            backend->rendered_signature = signature;
            ((void (*)(void *, int32_t, uint32_t))(uintptr_t)
                 FW_LV_OBJECT_SCROLL_TO_Y)(backend->content_root, 0, 0u);
        }
    }
#endif
    diag_mark('Z', '1');
    backend->rendered_generation = snapshot->generation;
    canopus_manager_target_record.list_row = (uintptr_t)first;
    return 0;
}

/* Native headers, semantic styles (matching the v9 palette), and modal
 * confirmation dialogs on LVGL v8. */
static const struct canopus_ui_backend_v1 target_ui_backend_api = {
    sizeof(struct canopus_ui_backend_v1),
    CANOPUS_UI_ABI_MAJOR,
    CANOPUS_UI_ABI_MINOR,
    CANOPUS_UI_CAP_EXTENDED_COMPONENTS | CANOPUS_UI_CAP_STYLE |
        CANOPUS_UI_CAP_NAVIGATION_HEADER | CANOPUS_UI_CAP_TEXT_FLOW,
    target_ui_apply,
    0,
};

/* Module pages additionally get layout, values, images and progress. The
 * capability mask is read once per tree, so granting them globally would also
 * change the Manager's own pages: with CAP_LAYOUT on, their rows take a
 * different geometry than the one the input layer hit-tests, which made every
 * enable/disable/remove tap miss. Only module_page_create binds this one.
 *
 * CAP_FONT is real here: target_module_font() builds a font at the requested
 * pixel size and target_ui_apply prefers visual->font_px over the layout gap.
 * CAP_IMAGE_FIT_CONTAIN is bounded by the firmware: no target in this tree has
 * a recovered zoom or scale setter for the v8 image widget, so a source is
 * never resampled. The backend honours the authored box, which is exact when
 * the asset already matches it and clips (rather than shrinks) when it does
 * not. Declaring the cap lets a module author a box instead of a bitmap size;
 * it does not promise resampling. */
static const struct canopus_ui_backend_v1 module_ui_backend_api = {
    sizeof(struct canopus_ui_backend_v1),
    CANOPUS_UI_ABI_MAJOR,
    CANOPUS_UI_ABI_MINOR,
#if defined(CANOPUS_MGR_APPINFO_N66)
    CANOPUS_UI_CAP_NAVIGATION_HEADER | CANOPUS_UI_CAP_LAYOUT |
        CANOPUS_UI_CAP_VALUES | CANOPUS_UI_CAP_IMAGE | CANOPUS_UI_CAP_PROGRESS |
        CANOPUS_UI_CAP_STYLE | CANOPUS_UI_CAP_EXTENDED_COMPONENTS |
        CANOPUS_UI_CAP_VISUAL | CANOPUS_UI_CAP_FONT |
        CANOPUS_UI_CAP_IMAGE_FIT_CONTAIN | CANOPUS_UI_CAP_SCROLL |
        CANOPUS_UI_CAP_VIRTUAL_CONTENT,
#else
    CANOPUS_UI_CAP_EXTENDED_COMPONENTS | CANOPUS_UI_CAP_STYLE |
        CANOPUS_UI_CAP_NAVIGATION_HEADER | CANOPUS_UI_CAP_TEXT_FLOW,
#endif
    target_ui_apply,
    target_control,
};

static struct canopus_target_page_context *context_for_native(
    struct canopus_manager_native_v1 *native)
{
    uint32_t i;

    if (native == NULL) {
        return NULL;
    }
    for (i = 0; i < TARGET_CONTEXT_COUNT; i++) {
        struct canopus_target_page_context *context = target_context(i);
        if (context != NULL && &context->native == native) {
            return context;
        }
    }
    return NULL;
}

#ifdef CANOPUS_MGR_HAS_MODULE_UI
static struct module_launcher_entry *module_launcher_for_app(uint16_t app_id)
{
    uint32_t i;

    for (i = 0u; i < CANOPUS_LAUNCHER_ENTRIES; i++) {
        struct module_launcher_entry *entry = module_launchers[i];
        if (entry != NULL && entry->app.app_id == app_id &&
            (entry->state == MODULE_LAUNCHER_INSTALLED ||
             entry->state == MODULE_LAUNCHER_READY)) return entry;
    }
    return NULL;
}
#endif

static uint32_t manager_slot_for_page(uint32_t page_index)
{
    return page_index == CANOPUS_TARGET_PAGE_DEVICE_INFO
        ? CANOPUS_TARGET_PAGE_MODULES : page_index;
}

static struct canopus_target_page_context *context_for_page(
    const struct firmware_page_descriptor *page)
{
    uint32_t i;

    if (page == NULL) {
        return NULL;
    }
    for (i = 0; i < CANOPUS_TARGET_PAGE_COUNT; i++) {
        if (&manager_pages_desc[i] == page) {
            return &manager_pages[manager_slot_for_page(i)];
        }
    }
    /* A push can hand on_create a copy of the registered descriptor, so fall
     * back to the (app id, page id) pair the registry keys pages by. */
    if (page->app_id == CANOPUS_MANAGER_TARGET_APP_ID &&
        (uint32_t)page->page_id < CANOPUS_TARGET_PAGE_COUNT) {
        return &manager_pages[manager_slot_for_page((uint32_t)page->page_id)];
    }
#ifdef CANOPUS_MGR_HAS_MODULE_UI
    if (module_launcher_for_app(page->app_id) != NULL) {
        struct canopus_target_page_context *context = page->page_id == 0u
            ? &manager_pages[CANOPUS_TARGET_PAGE_MODULE_UI]
            : page->page_id < CANOPUS_UI_ENTRY_PAGES_MAX ? module_subpages[page->page_id - 1u] : NULL;
        if (context != NULL && context->backend.firmware_page == page) return context;
    }
#endif
    return NULL;
}

static uint32_t target_page_key(uint32_t page_index)
{
    return ((uint32_t)CANOPUS_MANAGER_TARGET_APP_ID << 16) | page_index;
}

static int target_select_page_view(
    const struct canopus_target_page_context *context)
{
    uint32_t selected;

    if (context == NULL) {
        return -1;
    }
    switch (context->backend.page_index) {
    case CANOPUS_TARGET_PAGE_OVERVIEW:
        return canopus_manager_goto(&manager_model,
                                    CANOPUS_MANAGER_VIEW_DEVICE, 0u);
    case CANOPUS_TARGET_PAGE_MODULES:
        return canopus_manager_goto(&manager_model,
                                    CANOPUS_MANAGER_VIEW_MODULE_LIST, 0u);
    case CANOPUS_TARGET_PAGE_DETAIL:
        selected = manager_model.selected;
        if (selected >= manager_model.module_count) {
            return -1;
        }
        struct canopus_manager_module_v1 *module = &manager_model.modules[selected];
        module->has_ui = canopus_supervisor_ui_label(canopus_supervisor_get(), module->slot,
                                                      manager_model.locale, module->ui_label) == 0;
        return canopus_manager_goto(&manager_model,
                                    CANOPUS_MANAGER_VIEW_MODULE_DETAIL,
                                    selected);
    case CANOPUS_TARGET_PAGE_DEVICE_INFO:
        return canopus_manager_goto(&manager_model,
                                    CANOPUS_MANAGER_VIEW_DEVICE_INFO, 0u);
    default:
        return -1;
    }
}

/* Re-read the device model after an operation so the page immediately shows
 * the committed pending state instead of the pre-operation snapshot. */
static int32_t target_refresh(void *cookie)
{
    struct canopus_target_page_context *context =
        (struct canopus_target_page_context *)cookie;
    if (context == NULL) {
        return CANOPUS_UI_ERR_ARGUMENT;
    }
    if (target_refresh_model() != 0) {
        return CANOPUS_UI_ERR_STATE;
    }
    return target_select_page_view(context) == 0
               ? CANOPUS_UI_OK : CANOPUS_UI_ERR_STATE;
}

/* Routes a semantic view change to the real firmware page stack. Forward
 * routes push the target page through the stock page_goto transition; backward
 * routes finish the source page so the paused page below it resumes. The push
 * runs inline: page_goto/pause keeps the source page's objects alive across the
 * transition, verified on 3.1.28 (click -> page 1 created, page stays up) and
 * 3.1.32/3.1.190 use the same stock call. */
static int target_route_schedule(uint32_t key, uint32_t detail,
                                 uint32_t finish)
{
    if (finish < CANOPUS_TARGET_PAGE_COUNT) {
        (void)((int32_t (*)(void *))(uintptr_t)FW_ACTIVITY_FINISH)(
            &manager_pages_desc[finish]);
    } else if (key != 0u) {
        int32_t rc = ((int32_t (*)(uint32_t, uint32_t, uint32_t, uint32_t))(
                          uintptr_t)FW_ACTIVITY_NAVIGATE)(key, detail, 0u, 0u);
        (void)rc;
        diag_mark(rc < 0 ? 'X' : 'K', 'P');
    }
    return 0;
}

static int32_t target_route(void *cookie,
                            struct canopus_manager_native_v1 *native,
                            uint32_t route)
{
    struct canopus_target_page_context *source;
    uint32_t target_page;
    uint32_t source_page;

    (void)cookie;
    diag_mark('j', (char)('0' + (route > 9u ? 9u : route)));
    switch (route) {
    case CANOPUS_MANAGER_ROUTE_OVERVIEW:
        target_page = CANOPUS_TARGET_PAGE_OVERVIEW;
        break;
    case CANOPUS_MANAGER_ROUTE_MODULES:
        target_page = CANOPUS_TARGET_PAGE_MODULES;
        break;
    case CANOPUS_MANAGER_ROUTE_MODULE_DETAIL:
        target_page = CANOPUS_TARGET_PAGE_DETAIL;
        manager_pending_detail = manager_model.selected + 1u;
        break;
    case CANOPUS_MANAGER_ROUTE_MODULE_UI:
#ifdef CANOPUS_MGR_HAS_MODULE_UI
        for (uint32_t i = 0u; i < CANOPUS_LAUNCHER_ENTRIES; ++i) {
            struct module_launcher_entry *entry = module_launchers[i];
            if (entry != NULL && entry->slot == manager_model.selected) {
                if (entry->state != MODULE_LAUNCHER_INSTALLED &&
                    entry->state != MODULE_LAUNCHER_READY) return CANOPUS_UI_ERR_STATE;
                source = context_for_native(native);
                if (source == NULL || !source->active || !source->interactive) return CANOPUS_UI_ERR_STATE;
                source->interactive = 0u;
                return target_route_schedule((uint32_t)entry->app.app_id << 16, 0u, CANOPUS_TARGET_PAGE_COUNT);
            }
        }
#endif
        manager_pending_ui_slot = manager_model.selected + 1u;
        target_page = CANOPUS_TARGET_PAGE_MODULE_UI;
        break;
    case CANOPUS_MANAGER_ROUTE_DEVICE_INFO:
        target_page = CANOPUS_TARGET_PAGE_DEVICE_INFO;
        break;
    default:
        return CANOPUS_UI_ERR_ARGUMENT;
    }
    source = context_for_native(native);
    if (source == NULL || !source->active || !source->interactive) {
        diag_mark('m', source == NULL ? 'n' : (source->active ? 'i' : 'a'));
        return CANOPUS_UI_ERR_STATE;
    }
    source_page = (uint32_t)source->backend.page_index;
    if (target_page == source_page) {
        return canopus_manager_native_render(native);
    }
    source->interactive = 0u;
    if (target_page < source_page) {
        target_route_schedule(0u, 0u, source_page);
    } else {
        target_route_schedule(target_page_key(target_page),
                              target_page == CANOPUS_TARGET_PAGE_DETAIL
                                  ? manager_pending_detail : 0u,
                              CANOPUS_TARGET_PAGE_COUNT);
    }
    /* A push pauses the source. Rendering the destination snapshot into that
     * paused root caused the old two-tap/mixed-content defect. */
    return CANOPUS_UI_OK;
}

/* ---- the page modules open through ctx->ui (ADR-CAN-010) -------------- */

/* The module's registered entry while its page is shown; nonzero once the
 * module was unloaded or replaced the entry. */
static int module_page_entry(struct canopus_target_page_context *context,
                             struct canopus_ui_entry_v1 *entry,
                             const struct canopus_context_v1 **ctx)
{
    struct canopus_supervisor_v1 *sup = canopus_supervisor_get();

    if (context == NULL || !context->active ||
        canopus_supervisor_ui_entry(sup, module_ui_slot, entry) != 0) {
        return -1;
    }
    *ctx = canopus_supervisor_context(sup, module_ui_slot);
    return *ctx != NULL ? 0 : -1;
}

static int32_t module_page_event(void *cookie,
                                 const struct canopus_ui_event_v1 *event)
{
    struct canopus_target_page_context *context =
        (struct canopus_target_page_context *)cookie;
    struct canopus_ui_entry_v1 entry;
    const struct canopus_context_v1 *ctx;
    int32_t rc;

    if (!context->interactive || module_page_entry(context, &entry, &ctx) != 0 || entry.on_event == NULL) {
        return CANOPUS_UI_ERR_STATE;
    }
    rc = entry.on_event(ctx, &context->native.ui, event, entry.user_data);
    if (context->active) { /* the event may have closed its own page */
        canopus_ui_context_abort_pending(&context->native.ui);
    }
    return rc;
}

#ifdef CANOPUS_MGR_HAS_MODULE_UI
static int module_page_system_back(struct firmware_page_descriptor *page,
                                   const uint8_t *payload)
{
    struct canopus_target_page_context *context = context_for_page(page);
    struct canopus_ui_entry_v1 entry;
    const struct canopus_context_v1 *ctx;
    /* Zero keeps the stock exit transition */
#if defined(CANOPUS_MGR_APPINFO_1028)
    if (payload == NULL || payload[8] != 0x48u || payload[9] != 0u ||
#elif defined(CANOPUS_MGR_APPINFO_N66)
    /* n66's system-back handler is sub_C45E80C: it calls this descriptor slot
     * (+0x64) with (page, event + 4), then compares the byte at event + 0x0C
     * (payload[8]) with 0x36 before it builds the page-out animation. Only
     * that completion phase may invoke the module's on_back; an earlier phase
     * must return 0 untouched, otherwise the gate never passes (no exit
     * animation) and the return gesture is consumed too early. */
    if (payload == NULL || payload[8] != 0x36u ||
#else
    if (payload == NULL || payload[8] != 0x36u ||
#endif
        context == NULL || !context->active || !context->interactive ||
        context->backend.firmware_page != page ||
        module_page_entry(context, &entry, &ctx) != 0 || entry.on_back == NULL) return 0;
    int handled = entry.on_back(ctx, &context->native.ui, entry.user_data) == 0;
    if (!context->active || !context->interactive || context->backend.firmware_page != page)
        return 1;
    canopus_ui_context_abort_pending(&context->native.ui);
    return handled;
}
#endif

static void module_page_pause(struct canopus_target_page_context *context)
{
    struct canopus_ui_entry_v1 entry;
    const struct canopus_context_v1 *ctx;
    if (context == NULL || !context->active || context->paused) return;
    context->interactive = 0u;
    context->paused = 1u;
    if (module_page_entry(context, &entry, &ctx) == 0 && entry.on_pause != NULL)
        entry.on_pause(ctx, context->route, entry.user_data);
}

static int module_page_create(struct canopus_target_page_context *context,
                              uint32_t slot)
{
    struct canopus_supervisor_v1 *sup = canopus_supervisor_get();
    struct canopus_ui_entry_v1 entry;
    const struct canopus_context_v1 *ctx;
    ctx = canopus_supervisor_context(sup, slot);
    if (ctx == NULL || canopus_supervisor_ui_entry(sup, slot, &entry) != 0 ||
        entry.on_open == NULL) {
        return -1;
    }
#ifdef CANOPUS_MGR_HAS_MODULE_UI
    if (module_top != context) module_page_pause(module_top);
#endif
    module_ui_slot = slot;
    if (canopus_ui_context_init(&context->native.ui, &module_ui_backend_api,
                                &context->backend, module_page_event, context) !=
        CANOPUS_UI_OK) {
        return -1;
    }
    context->paused = 0u;
    context->active = 1u;
    manager_active_pages++;
    context->interactive = 1u;
#ifdef CANOPUS_MGR_HAS_MODULE_UI
    module_top = context;
    if (module_destination == (uint32_t)context->route + 1u) module_destination = 0u;
#endif
    int first_open = context->route == 0u;
#ifdef CANOPUS_MGR_HAS_MODULE_UI
    first_open = first_open && !module_session_active;
#endif
    int32_t rc = first_open
        ? entry.on_open(ctx, &context->native.ui, entry.user_data)
        : entry.on_resume != NULL ? entry.on_resume(ctx, &context->native.ui, context->route, entry.user_data)
                                  : CANOPUS_UI_ERR_UNSUPPORTED;
    if (rc != 0) {
        return -1;
    }
#ifdef CANOPUS_MGR_HAS_MODULE_UI
    module_session_active = 1u;
#endif
    canopus_ui_context_abort_pending(&context->native.ui);
    return canopus_ui_current(&context->native.ui) != NULL ? 0 : -1;
}

#ifdef CANOPUS_MGR_HAS_MODULE_UI
static void module_navigate(const struct canopus_context_v1 *ctx, void *unused)
{
    struct canopus_target_page_context *source = module_top;
    (void)unused;
    if (source == NULL || !source->active || ctx->slot != module_ui_slot) {
        module_destination = module_closing = 0u;
        return;
    }
    struct canopus_ui_entry_v1 entry;
    const struct canopus_context_v1 *module_ctx;
    if (module_page_entry(source, &entry, &module_ctx) != 0) return;
    module_page_pause(source);
    int32_t rc;
    if (module_closing || source->route + 1u > module_destination) {
        rc = ((int32_t (*)(void *))(uintptr_t)FW_ACTIVITY_FINISH)(source->backend.firmware_page);
    } else {
        uint32_t key = ((uint32_t)source->backend.firmware_page->app_id << 16) | (module_destination - 1u);
        rc = ((int32_t (*)(uint32_t, uint32_t, uint32_t, uint32_t))
               (uintptr_t)FW_ACTIVITY_NAVIGATE)(key, 0u, 0u, 0u);
    }
    if (rc < 0 && module_top == source && source->active) {
        module_destination = module_closing = 0u;
        source->interactive = 1u;
        source->paused = 0u;
        if (entry.on_resume != NULL)
            (void)entry.on_resume(module_ctx, &source->native.ui, source->route, entry.user_data);
    }
}

static int module_schedule(struct canopus_target_page_context *source)
{
    const struct canopus_context_v1 *ctx = canopus_supervisor_context(canopus_supervisor_get(), module_ui_slot);
    int rc = canopus_supervisor_ui_post(ctx, module_navigate, NULL);
    if (rc == 0) source->interactive = 0u;
    return rc;
}
#endif

int canopus_manager_target_module_page_close(uint32_t slot)
{
#ifdef CANOPUS_MGR_HAS_MODULE_UI
    if (module_top == NULL || !module_top->active || module_ui_slot != slot) return 0;
    module_closing = 1u;
    if (module_schedule(module_top) != 0) { module_closing = 0u; return -1; }
    return 1;
#else
    struct canopus_target_page_context *context = &manager_pages[CANOPUS_TARGET_PAGE_MODULE_UI];
    if (!context->active || module_ui_slot != slot) return 0;
    context->interactive = 0u;
    (void)((int32_t (*)(void *))(uintptr_t)FW_ACTIVITY_FINISH)(context->backend.firmware_page);
    return 1;
#endif
}

static int manager_page_on_create(struct firmware_page_descriptor *page,
                                  void *root, void *start_data)
{
    struct canopus_target_page_context *context;
    uint32_t requested_detail = 0u;
    char stage = (char)('0' + (page->page_id % 10u));
    int32_t rc;

    (void)stage; /* only the diag marks below read it */
    /* Per-page marks: the shared c/q/v/n markers collide between page builds,
     * so a page that died before I<page> cannot be told from one that never
     * started. g/h/k/w/x<page> pin down which step a page reached. */
    diag_mark('g', stage);
#if defined(CANOPUS_TARGET_UI_DIAG)
    {
        /* Stack depth at entry, one word per page: page 2 dies inside the
         * model refresh, and a much lower stack pointer would say why. */
        const void *sp = &stage;
        diag_dump('K', stage, &sp, sizeof(sp));
    }
#endif
    /* Raw page descriptor per page: pages 0/1 show a view in the root slot,
     * page 2 does not, so the offsets have to be compared byte for byte.
     * diag_dump caps a record at 32 bytes, so the interesting window
     * (0x10..0x4F, the root slot at 0x2C included) takes two dumps. */
    diag_dump('M', stage, (const uint8_t *)page + 16u, 32u);
    diag_dump('J', stage, (const uint8_t *)page + 32u, 32u);
    context = context_for_page(page);
#ifdef CANOPUS_MGR_HAS_MODULE_UI
    struct module_launcher_entry *module = module_launcher_for_app(page->app_id);
    if (module != NULL && page->page_id < module->page_count) {
        if (module_top != NULL && module_top->active && module_ui_slot != module->slot) return -1;
        if (page->page_id == 0u) context = &manager_pages[CANOPUS_TARGET_PAGE_MODULE_UI];
        else {
            struct canopus_target_page_context **slot = &module_subpages[page->page_id - 1u];
            if (*slot == NULL) {
                struct canopus_supervisor_v1 *sup = canopus_supervisor_get();
                *slot = sup->platform->heap_alloc(sup->platform_cookie, sizeof(**slot));
                if (*slot == NULL) return -1;
                canopus_memset(*slot, 0, sizeof(**slot));
            }
            context = *slot;
        }
    }
#endif
    if (context == NULL ||
        (context->active && context->backend.page_index == CANOPUS_TARGET_PAGE_MODULE_UI)) {
        diag_mark('c', '0');
        return -1;
    }
    diag_mark('c', '1');
    if ((uint32_t)page->page_id == CANOPUS_TARGET_PAGE_DETAIL) {
        requested_detail = (uint32_t)(uintptr_t)start_data;
        if (requested_detail == 0u) {
            requested_detail = manager_pending_detail;
        }
    }
    diag_mark('h', stage);
    canopus_manager_target_record.create_count += 1u;
    diag_mark('z', stage);
#if defined(CANOPUS_MGR_PAGE_ROOT_SLOT)
    /* 3.1.32/3.1.190 hand on_create a non-pointer second argument (the page
     * state), while the view the pagemanager created for us sits in the page
     * descriptor at this offset - verified with a breakpoint on lv_obj_create:
     * the argument was 5 and the slot held the Umem view. */
    root = *(void **)((uint8_t *)page + CANOPUS_MGR_PAGE_ROOT_SLOT);
#endif
    {
        /* The firmware's own page container is what gets displayed, so the
         * rows go there when it is given. lvx_page_title_create on that
         * container never returns on 3.1.32, so a container root renders its
         * title as a plain label instead. */
        typedef void *(*object_create_fn)(void *, void *);
        object_create_fn object_create =
            (object_create_fn)(uintptr_t)FW_LV_OBJECT_CREATE;
        if (root == NULL) {
            root = object_create(NULL, 0);
            if (root == NULL) {
                diag_mark('r', '0');
                return -1;
            }
            diag_mark('r', '1');
        }
    }
    canopus_manager_target_record.root_object = (uintptr_t)root;
#if defined(CANOPUS_MGR_VIEW_PROBE)
    /* Bring-up probe: paint the page view solid red. If the panel turns red
     * the view is on the display and the rows are what is invisible; if it
     * stays black the view itself is not displayed. */
    {
        typedef int32_t (*set_prop_fn)(void *, uint32_t, void *, uint32_t);
        set_prop_fn set_prop =
            (set_prop_fn)(uintptr_t)FW_LV_OBJECT_SET_LOCAL_STYLE_PROP;
        uint16_t red = 0xF800u;
        uint16_t opa = 0xFFu;
        (void)set_prop(root, 0x07u /* LV_STYLE_BG_COLOR */, &red, 0u);
        (void)set_prop(root, 0x06u /* LV_STYLE_BG_OPA */, &opa, 0u);
    }
#endif
    diag_mark('a', stage);
    canopus_memset(&context->backend, 0, sizeof(context->backend));
    diag_mark('b', stage);
    context->backend.root = root;
    context->backend.firmware_page = page;
    context->backend.page_index = (uint8_t)page->page_id;
    if (context == &manager_pages[CANOPUS_TARGET_PAGE_MODULE_UI]
#ifdef CANOPUS_MGR_HAS_MODULE_UI
        || module != NULL
#endif
        ) {
        uint32_t slot = manager_pending_ui_slot - 1u;
#ifdef CANOPUS_MGR_HAS_MODULE_UI
        struct module_launcher_entry *entry = module_launcher_for_app(page->app_id);
        if (entry != NULL) slot = entry->slot;
#endif
        if (page->app_id == CANOPUS_MANAGER_TARGET_APP_ID) manager_pending_ui_slot = 0u;
        if (slot >= CANOPUS_SUP_MODULE_SLOTS) return -1;
        context->backend.page_index = CANOPUS_TARGET_PAGE_MODULE_UI;
#ifdef CANOPUS_MGR_HAS_MODULE_UI
        context->route = module != NULL ? (uint8_t)page->page_id : 0u;
#endif
        return module_page_create(context, slot);
    }
    diag_mark('d', stage);
    diag_mark('p', stage);
    /* Restore only after the supervisor's stock `insmod` constructor returns;
     * nested module loads need the regular page-owner task's stack. */
    (void)canopus_supervisor_restore_after_boot();
    diag_mark('u', stage);
    if (!manager_session_ready) {
        rc = canopus_client_init(&manager_client, &target_device_io, NULL);
        diag_mark('l', rc == CANOPUS_CLIENT_OK ? '1' : '0');
        if (rc != CANOPUS_CLIENT_OK ||
            canopus_client_open(&manager_client) != CANOPUS_CLIENT_OK) {
            diag_mark('o', '0');
            return -1;
        }
        diag_mark('o', '1');
        canopus_manager_init(&manager_model, canopus_client_transport,
                             &manager_client);
        canopus_manager_set_identity(
            &manager_model, CANOPUS_TARGET_ID, CANOPUS_TARGET_FIRMWARE_VERSION,
            CANOPUS_TARGET_FIRMWARE_BUILD, 1u);
        if (target_refresh_model() != 0) {
            diag_mark('q', '0');
            (void)canopus_client_close(&manager_client);
            manager_client.fd = -1;
            return -1;
        }
        diag_mark('q', '1');
        manager_session_ready = 1u;
    }
    if (context->backend.page_index == CANOPUS_TARGET_PAGE_DETAIL &&
        requested_detail != 0u) {
        uint32_t selected = requested_detail - 1u;
        if (selected >= manager_model.module_count) {
            return -1;
        }
        manager_model.selected = selected;
        canopus_manager_target_record.detail_selected = selected;
    }
    diag_mark('y', stage);
    /* A page can be pushed long after the session was opened (a module was
     * installed in between), so re-read the device model before selecting the
     * view instead of showing the snapshot taken at session open. */
    if (target_refresh_model() != 0) {
        diag_mark('q', '2');
        return -1;
    }
    diag_mark('k', stage);
    if (target_select_page_view(context) != 0) {
        diag_mark('v', '0');
        return -1;
    }
    diag_mark('v', '1');
    diag_mark('w', stage);
    if (context->backend.page_index == CANOPUS_TARGET_PAGE_DETAIL) {
        manager_pending_detail = 0u;
    }
    rc = canopus_manager_native_init(&context->native, &manager_model,
                                     &target_ui_backend_api, &context->backend);
    if (rc != CANOPUS_UI_OK) {
        if (!manager_active_pages) canopus_i18n_release(&canopus_supervisor_get()->catalog_io);
        diag_mark('n', (char)('0' + (rc < 0 && rc > -10 ? -rc : 9)));
        return -1;
    }
    diag_mark('n', '1');
    diag_mark('x', stage);
    canopus_manager_native_set_router(&context->native, target_route, NULL);
    canopus_manager_native_set_refresh(&context->native, target_refresh,
                                       context);
    if (!context->active) {
        context->active = 1u;
        manager_active_pages++;
    }
    context->interactive = 1u;
    diag_mark('I', (char)('0' + (context->backend.page_index % 10u)));
    return 0;
}

static int manager_page_on_resume(struct firmware_page_descriptor *page)
{
    struct canopus_target_page_context *context;

    context = context_for_page(page);
    if (context == NULL || !context->active) {
        return -1;
    }
    canopus_manager_target_record.resume_count += 1u;
    context->interactive = 1u;
    if (context->backend.page_index == CANOPUS_TARGET_PAGE_MODULE_UI) {
#ifdef CANOPUS_MGR_HAS_MODULE_UI
        if (module_top != context) module_page_pause(module_top);
        module_top = context;
        if (module_closing || (module_destination && context->route + 1u > module_destination))
            return module_schedule(context);
        module_destination = 0u;
#endif
        if (context->paused) {
            struct canopus_ui_entry_v1 entry;
            const struct canopus_context_v1 *ctx;
            context->paused = 0u;
            if (module_page_entry(context, &entry, &ctx) != 0) return -1;
            if (entry.on_resume != NULL)
                return entry.on_resume(ctx, &context->native.ui, context->route, entry.user_data);
        }
        return 0;
    }
    if (manager_session_ready && target_refresh_model() == 0 &&
        target_select_page_view(context) == 0) {
        (void)canopus_manager_native_render(&context->native);
    }
    return 0;
}

static int manager_page_on_pause(struct firmware_page_descriptor *page)
{
    struct canopus_target_page_context *context;

    context = context_for_page(page);
    if (context == NULL) {
        return -1;
    }
    context->interactive = 0u;
    if (context->backend.page_index == CANOPUS_TARGET_PAGE_MODULE_UI)
        module_page_pause(context);
    canopus_manager_target_record.pause_count += 1u;
    return 0;
}

static int manager_page_on_destroy(struct firmware_page_descriptor *page)
{
    struct canopus_target_page_context *context;

    context = context_for_page(page);
    if (context == NULL || context->backend.firmware_page != page) {
        return -1;
    }
    canopus_manager_target_record.destroy_count += 1u;
    int final_close = context->backend.page_index == CANOPUS_TARGET_PAGE_MODULE_UI && context->route == 0u;
#ifdef CANOPUS_MGR_HAS_MODULE_UI
    final_close = final_close && module_destination == 0u &&
                  (module_top == NULL || module_top == context);
#endif
    if (final_close) {
        struct canopus_ui_entry_v1 entry;
        const struct canopus_context_v1 *module_ctx;

        if (module_page_entry(context, &entry, &module_ctx) == 0) {
            if (entry.on_close) entry.on_close(module_ctx, entry.user_data);
            if (module_ctx->i18n) module_ctx->i18n->release(module_ctx);
        }
    }
    canopus_manager_target_record.list_row = 0u;
    canopus_manager_target_record.root_object = 0u;
    if (context->active) {
        context->active = 0u;
        if (manager_active_pages > 0u) {
            manager_active_pages--;
        }
    }
    canopus_memset(&context->backend, 0, sizeof(context->backend));
    canopus_memset(&context->native, 0, sizeof(context->native));
#ifdef CANOPUS_MGR_HAS_MODULE_UI
    if (module_top == context) module_top = NULL;
    if (final_close) {
        module_destination = module_closing = module_session_active = 0u;
    }
    if (context != &manager_pages[CANOPUS_TARGET_PAGE_MODULE_UI]) {
        for (unsigned i = 0u; i < CANOPUS_UI_ENTRY_PAGES_MAX - 1u; ++i) {
            if (module_subpages[i] == context) {
                struct canopus_supervisor_v1 *sup = canopus_supervisor_get();
                module_subpages[i] = NULL;
                sup->platform->heap_release(sup->platform_cookie, context);
                break;
            }
        }
    }
#endif
    if (!manager_active_pages) canopus_i18n_release(&canopus_supervisor_get()->catalog_io);
    /* The session stays open across pages: closing it here ran a device
     * round trip inside the page transition, and the stock back gesture from a
     * Manager page reset the watch on 3.1.28. The client is process-wide, so
     * nothing leaks by keeping it. */
    return 0;
}

static const struct firmware_app_descriptor manager_app = {
    .package_name = package_name,
    .launcher_icon_resource = launcher_icon,
    .app_id = CANOPUS_MANAGER_TARGET_APP_ID,
    .launcher_metadata_callback = manager_display_name,
#if defined(CANOPUS_MGR_APPINFO_190)
    /* 3.1.190's launcher_load_app_info copies bit 2 of this byte into the
     * launcher entry's "show in app list" bit (entry+20 bit 1) and logs the
     * same bit as "can't be uninstalled". Without it the entry is hidden, so
     * the Manager never appears in the app list. */
    .flags = 0x04,
#endif
#if defined(CANOPUS_MGR_APPINFO_1028) || !defined(CANOPUS_MGR_APPINFO_190)
    /* launcher_load_app_info copies bit 1 of this byte into the launcher
     * entry's "show in app list" flag (entry+16, bit 2); the launcher's draw
     * loop skips every entry without it. Verified on 3.1.28 (byte +0x3C) and
     * 3.1.32 (byte +0x28); the 3.1.190 layout is not verified yet. Bit 0
     * (hidden) must stay 0. */
    .hidden_flags = 0x02,
#endif
};

/* lvx_notification_insert_message (EVID-NOTIFY-9132/9190/1028-001): the
 * firmware copies the 88-byte message and duplicates every string before it
 * returns, so all of it can be borrowed for the call; the return value is
 * free() residue. +0x0c is the app line above the title at +0x10. 3.1.32 keeps
 * start_reminder at +0x4c and user_data at +0x50, 3.1.190 / 3.1.28 at +0x50 /
 * +0x54. uid bit 63 marks a phone message and every callback must stay NULL:
 * with either, the firmware dereferences user_data. On 3.1.28 the reminder
 * subscriber also reads user_data+0x0d unconditionally, so local messages
 * with no phone metadata must remain in the notification list without
 * starting a reminder. UI/app-loop thread only. */
#if defined(CANOPUS_MGR_APPINFO_1028) || defined(CANOPUS_MGR_APPINFO_190)
#define FW_NOTIFICATION_REMINDER_OFFSET 0x50u
#else
#define FW_NOTIFICATION_REMINDER_OFFSET 0x4cu
#endif
struct firmware_notification_message {
    uint64_t uid;                 /* +0x00 */
    uint32_t message_id;          /* +0x08 */
    const char *source;           /* +0x0c */
    const char *title;            /* +0x10 */
    const char *body;             /* +0x14 */
    const char *auxiliary_text;   /* +0x18 */
    const char *icon;             /* +0x1c, NULL: firmware default */
    const char *small_icon;       /* +0x20, NULL: firmware default */
    const char *button_text;      /* +0x24 */
    const char *phone;            /* +0x28 */
    uint32_t timestamp;           /* +0x2c, 0: now */
    uint8_t callbacks[FW_NOTIFICATION_REMINDER_OFFSET - 0x30u];
    uint8_t start_reminder;
    uint8_t flags[3];
    void *user_data;
#if FW_NOTIFICATION_REMINDER_OFFSET == 0x4cu
    uint32_t tail;                /* +0x54, not copied */
#endif
};
_Static_assert(sizeof(struct firmware_notification_message) == 88u,
               "notification message size");
_Static_assert(offsetof(struct firmware_notification_message, start_reminder) ==
                   FW_NOTIFICATION_REMINDER_OFFSET,
               "notification start_reminder offset");

static const char notification_title[] = "Canopus";
static const char module_notification_body[] =
    "新模块已安装但处于禁用状态。打开 Canopus 管理器即可启用。";

static int target_notify(const char *source, const char *title, const char *body,
                         const char *icon)
{
    typedef void (*notification_insert_fn)(const struct firmware_notification_message *);
    static uint32_t counter;
    struct firmware_notification_message message;

    if (identity_guard() != 0) {
        return -1;
    }
    canopus_memset(&message, 0, sizeof(message));
    message.uid = UINT64_C(0x43414E4F50555310) + (counter++ & 0xffu);
    message.source = source;
    message.title = title;
    message.body = body;
    message.icon = icon;
    message.small_icon = icon;
#if !defined(CANOPUS_MGR_APPINFO_1028)
    message.start_reminder = 1u;
#endif
    ((notification_insert_fn)(uintptr_t)FW_NOTIFICATION_INSERT)(&message);
    return 0;
}

int canopus_manager_native_notify_module_installed(void)
{
    return target_notify(notification_title, notification_title,
                         module_notification_body, launcher_icon);
}

static void __attribute__((constructor, used)) canopus_manager_target_init(void)
{
    canopus_manager_target_record.magic = CANOPUS_MANAGER_TARGET_MAGIC;
    canopus_manager_target_record.build_id = CANOPUS_MANAGER_TARGET_BUILD_ID;
    canopus_manager_target_record.identity_result = identity_guard();
    diag_mark('S', 'T');
}

static void target_descriptor_init(struct firmware_page_descriptor *page,
                                   const char *name, uint16_t page_id,
                                   uint16_t app_id)
{
    canopus_memset(page, 0, sizeof(*page));
    page->page_name = name;
    page->page_id = page_id;
    page->app_id = app_id;
#if !defined(CANOPUS_MGR_APPINFO_190)
    page->flags = CANOPUS_TARGET_PAGE_KEEP_ON_SCREEN_OFF;
#endif
    page->on_signal = manager_on_signal;
    page->on_create = manager_page_on_create;
    page->on_resume = manager_page_on_resume;
    page->on_pause = manager_page_on_pause;
    page->on_destroy = manager_page_on_destroy;
#ifdef CANOPUS_MGR_HAS_MODULE_UI
    if (page_id == CANOPUS_TARGET_PAGE_MODULE_UI || app_id != CANOPUS_MANAGER_TARGET_APP_ID) {
        /* 3.1.28/33 cache policy 6 pauses retained module views. The default
         * policy 4 destroys them on push, invalidating module-owned objects.
         * finish_page still runs pause/destroy and frees the view on pop. */
        page->cache_policy = 6u;
#if defined(CANOPUS_MGR_APPINFO_1028)
        page->extension_callback_104 = (void *)module_page_system_back;
#else
        page->extension_callback_100 = (void *)module_page_system_back;
#endif
    }
#endif
}

static const struct firmware_app_descriptor *target_app_lookup(uint16_t app_id)
{
    typedef const struct firmware_app_descriptor *(*lookup_fn)(uint16_t);
    return ((lookup_fn)(uintptr_t)FW_APP_LOOKUP)(app_id);
}

#ifdef CANOPUS_MGR_HAS_LAUNCHER_PUBLISH
/* Both stock lists use an offset from the payload to its embedded links.
 * Recovered from o66 launcher_page_more_update_layout and sort_apps. */
static const uint8_t *launcher_find(uint32_t list, uint16_t app_id)
{
    const uint32_t *header = (const uint32_t *)(uintptr_t)list;
    const uint8_t *node = (const uint8_t *)(uintptr_t)header[1];

    while (node != NULL) {
        if (*(const uint16_t *)node == app_id) return node;
        node = *(const uint8_t *const *)(node + header[0] + 4u);
    }
    return NULL;
}

static const uint8_t *launcher_order_find(const struct firmware_app_descriptor *app)
{
#if defined(CANOPUS_MGR_APPINFO_190)
    /* N67 persists package names in 128 bytes followed by one flags byte.
     * Its sort_apps (0xc2a46d4) matches this name against item->package_name. */
    const uint32_t *header = (const uint32_t *)(uintptr_t)FW_LAUNCHER_ORDER_LIST;
    const uint8_t *node = (const uint8_t *)(uintptr_t)header[1];
    while (node != NULL) {
        if (strings_differ((const char *)node, app->package_name) == 0) return node;
        node = *(const uint8_t *const *)(node + header[0] + 4u);
    }
    return NULL;
#else
    return launcher_find(FW_LAUNCHER_ORDER_LIST, app->app_id);
#endif
}
#endif

/* 3.1.28's insert returns a log result while the launcher is closed.
 * Its reset routine is safe only while the launcher UI is alive. */
static int target_launcher_publish(const struct firmware_app_descriptor *app)
{
    typedef void *(*launcher_load_fn)(const struct firmware_app_descriptor *);
    typedef int (*launcher_insert_fn)(void *);
    void *item;

    if (app == NULL) return -100;
#ifdef FW_LAUNCHER_APP_INSTANCE
    if (*(volatile uint32_t *)(uintptr_t)FW_LAUNCHER_APP_INSTANCE == 0u) return -103;
#endif
#ifdef CANOPUS_MGR_HAS_LAUNCHER_PUBLISH
    item = (void *)launcher_find(FW_LAUNCHER_ITEM_LIST, app->app_id);
    if (item != NULL && launcher_order_find(app) != NULL) {
        return 0;
    }
    if (item == NULL)
#endif
        item = ((launcher_load_fn)(uintptr_t)FW_LAUNCHER_LOAD_APP_INFO)(app);
    if (item == NULL) return -102;
#ifdef CANOPUS_MGR_HAS_LAUNCHER_PUBLISH
    /* N67 has a separate icon source at +12 and tile at +16; o66's tile is
     * at +12. insert_icon returns a log result, not the created object. */
#if defined(CANOPUS_MGR_APPINFO_190)
    const uint32_t tile_offset = 16u;
#else
    const uint32_t tile_offset = 12u;
#endif
    if (*(void **)((uint8_t *)item + tile_offset) == NULL)
        (void)((launcher_insert_fn)(uintptr_t)FW_LAUNCHER_PAGE_INSERT_ICON)(item);
    if (*(void **)((uint8_t *)item + tile_offset) == NULL) return -102;
    /* Stock reset_order_info drops every ID > 0x5c as a QuickApp. Append
     * this registered native entry with the same list allocator and flags. */
    if (launcher_order_find(app) == NULL) {
        uint8_t *order = ((uint8_t *(*)(void *))(uintptr_t)FW_LAUNCHER_ORDER_ALLOC)(
            (void *)(uintptr_t)FW_LAUNCHER_ORDER_LIST);
        if (order == NULL) return -102;
#if defined(CANOPUS_MGR_APPINFO_190)
        canopus_memset(order, 0, 129u);
        canopus_memcpy(order, app->package_name, canopus_strlen(app->package_name) + 1u);
        order[128] = (((uint8_t *)item)[20] & 1u) | 2u;
#else
        *(uint16_t *)order = app->app_id;
        order[2] = ((uint8_t *)item)[16] & 7u;
        order[3] = 0u;
#endif
    }
    return 0;
#else
    return ((launcher_insert_fn)(uintptr_t)FW_LAUNCHER_PAGE_INSERT_ICON)(item);
#endif
}

static int manager_launcher_publish(void)
{
#ifdef FW_LAUNCHER_APP_INSTANCE
    static uint32_t published_instance;
    uint32_t instance = *(volatile uint32_t *)(uintptr_t)FW_LAUNCHER_APP_INSTANCE;

    if (instance == 0u) return -103;
    if (instance == published_instance) return 0;
#endif
    int rc = target_launcher_publish(target_app_lookup(CANOPUS_MANAGER_TARGET_APP_ID));

    canopus_manager_target_record.launcher_add_result = rc;
#ifdef FW_LAUNCHER_APP_INSTANCE
    if (rc >= 0) published_instance = instance;
#endif
    diag_mark('i', rc == -103 ? 'w' : (rc < 0 ? 'n' : 'y'));
    return rc;
}

#if defined(CANOPUS_MGR_HAS_LAUNCHER_PUBLISH) && defined(FW_ACTIVITY_DISPATCH_SLOT)
static int module_activity_dispatch_install(void);
#endif

int canopus_manager_native_install(void)
{
    typedef int (*app_install_fn)(const struct firmware_app_descriptor *,
                                  struct firmware_page_descriptor *const *,
                                  uint32_t);
    typedef void *(*app_lookup_fn)(uint16_t);
    struct firmware_page_descriptor *pages[CANOPUS_TARGET_PAGE_COUNT];
    app_install_fn app_install = (app_install_fn)(uintptr_t)FW_APP_INSTALL;
    app_lookup_fn app_lookup = (app_lookup_fn)(uintptr_t)FW_APP_LOOKUP;
    void *installed_app;

    if (canopus_manager_target_record.identity_result != 0) {
        return canopus_manager_target_record.identity_result;
    }
#if defined(CANOPUS_MGR_HAS_LAUNCHER_PUBLISH) && defined(FW_ACTIVITY_DISPATCH_SLOT)
    /* Stock classification treats our app IDs as QuickApps and bypasses
     * native entry animations. Manager needs this before any module exists. */
    if (module_activity_dispatch_install() != 0) return -1;
#endif
    installed_app = app_lookup(CANOPUS_MANAGER_TARGET_APP_ID);
    if (installed_app != NULL) {
        const char *installed_package =
            *(const char **)((uint8_t *)installed_app + 8u);
        diag_mark('i', '9');
        return installed_package != NULL &&
                       strings_differ(installed_package, package_name) == 0
                   ? 0
                   : -101;
    }
    diag_mark('i', '0');
    target_descriptor_init(&manager_pages_desc[0], page_name_overview, 0u,
                           CANOPUS_MANAGER_TARGET_APP_ID);
    target_descriptor_init(&manager_pages_desc[1], page_name_modules, 1u,
                           CANOPUS_MANAGER_TARGET_APP_ID);
    target_descriptor_init(&manager_pages_desc[2], page_name_detail, 2u,
                           CANOPUS_MANAGER_TARGET_APP_ID);
    pages[0] = &manager_pages_desc[0];
    pages[1] = &manager_pages_desc[1];
    pages[2] = &manager_pages_desc[2];
    target_descriptor_init(&manager_pages_desc[3], page_name_module_ui, 3u,
                           CANOPUS_MANAGER_TARGET_APP_ID);
    pages[3] = &manager_pages_desc[3];
    target_descriptor_init(&manager_pages_desc[4], page_name_device_info, 4u,
                           CANOPUS_MANAGER_TARGET_APP_ID);
    pages[4] = &manager_pages_desc[4];
    canopus_manager_target_record.app_install_result =
        app_install(&manager_app, pages, CANOPUS_TARGET_PAGE_COUNT);
    installed_app = app_lookup(CANOPUS_MANAGER_TARGET_APP_ID);
    if (installed_app == NULL) {
        canopus_manager_target_record.app_install_result = -100;
        return -100;
    }
    (void)manager_launcher_publish();
#if defined(FW_LAUNCHER_RESET_ORDER_INFO) && !defined(CANOPUS_MGR_HAS_LAUNCHER_PUBLISH)
    /* insert_icon only fills the launcher's icon list; draw_page_with_list
     * walks the order list, which reset_order_info_list rebuilds from it and
     * persists (boot logs "reset_order_info_list: appid ... in more"). Run it
     * once per install, not on every icon retry. */
    if (canopus_manager_target_record.launcher_add_result >= 0) {
        (void)((int32_t (*)(uint32_t))(uintptr_t)FW_LAUNCHER_RESET_ORDER_INFO)(
            0u);
    }
#endif
    canopus_manager_target_record.notification_result = 0;
    return 0;
}

int canopus_manager_target_module_page_route(uint32_t slot, uint32_t route)
{
#ifdef CANOPUS_MGR_HAS_MODULE_UI
    struct canopus_ui_entry_v1 entry;
    const struct canopus_context_v1 *ctx;
    if (module_top == NULL || module_ui_slot != slot ||
        module_page_entry(module_top, &entry, &ctx) != 0) return CANOPUS_SVC_ERR_STATE;
    if (route >= entry.page_count || entry.page_count == 0u) return CANOPUS_SVC_ERR_UNSUPPORTED;
    if (!module_top->interactive || module_destination || module_closing) return CANOPUS_SVC_ERR_BUSY;
    if (route == module_top->route) return 0;
    module_destination = route + 1u;
    int rc = module_schedule(module_top);
    if (rc != 0) module_destination = 0u;
    return rc;
#else
    (void)slot;
    (void)route;
    return CANOPUS_SVC_ERR_UNSUPPORTED;
#endif
}

#if defined(CANOPUS_MGR_HAS_LAUNCHER_PUBLISH) || defined(CANOPUS_MGR_APPINFO_N66)
#define MODULE_LAUNCHER_LABEL(n) \
    static const char *module_launcher_label_##n(void) { return module_launchers[n]->label; }
MODULE_LAUNCHER_LABEL(0)
MODULE_LAUNCHER_LABEL(1)
MODULE_LAUNCHER_LABEL(2)
MODULE_LAUNCHER_LABEL(3)
MODULE_LAUNCHER_LABEL(4)
MODULE_LAUNCHER_LABEL(5)
MODULE_LAUNCHER_LABEL(6)
MODULE_LAUNCHER_LABEL(7)
static const char *(*const module_launcher_labels[])(void) = {
    module_launcher_label_0, module_launcher_label_1, module_launcher_label_2,
    module_launcher_label_3, module_launcher_label_4, module_launcher_label_5,
    module_launcher_label_6, module_launcher_label_7,
};

int canopus_manager_target_native_app_id_in_use(uint16_t app_id)
{
    if (canopus_manager_target_record.identity_result != 0) return -1;
    return target_app_lookup(app_id) != NULL;
}

static void launcher_copy(char *to, uint32_t capacity, const char *from)
{
    uint32_t i = 0u;
    while (i + 1u < capacity && from[i] != '\0') {
        to[i] = from[i];
        i++;
    }
    to[i] = '\0';
}
#endif

/* The show_app interception below is o66-only: it patches FW_APP_SHOW_SLOT and,
 * when present, the activity dispatch table. Band 9 (n66) has neither, so there
 * is nothing to intercept and the n66 launcher_step never calls it. */
#ifdef CANOPUS_MGR_APPINFO_1028
/* 3.1.28 navigator calls show_app through this RAM dispatch slot. The
 * stock handler treats every app ID > 0x5c as a QuickApp while a QuickApp
 * controller exists. Managed native pages use page_goto directly. */
typedef int32_t (*o66_show_app_fn)(uint32_t, uint32_t, uint32_t, uint32_t);

static int32_t module_show_app(uint32_t app_id, uint32_t data,
                                uint32_t arg2, uint32_t arg3)
{
    struct module_launcher_entry *entry = app_id <= UINT16_MAX
        ? module_launcher_for_app((uint16_t)app_id) : NULL;
    if (entry != NULL) {
        return ((o66_show_app_fn)(uintptr_t)FW_ACTIVITY_NAVIGATE)(
            ((uint32_t)entry->app.app_id << 16) | entry->pages[0].page_id,
            data, arg2, arg3);
    }
    return ((o66_show_app_fn)(uintptr_t)FW_APP_SHOW)(app_id, data, arg2, arg3);
}

#ifdef FW_ACTIVITY_DISPATCH_SLOT
enum { ACTIVITY_DISPATCH_ENTRIES = 34, ACTIVITY_CLASSIFIER_INDEX = 13 };
static uintptr_t module_activity_dispatch[ACTIVITY_DISPATCH_ENTRIES];

static int32_t module_is_quickapp(uint32_t app_id)
{
    if (app_id == CANOPUS_MANAGER_TARGET_APP_ID ||
        (app_id <= UINT16_MAX && module_launcher_for_app((uint16_t)app_id) != NULL))
        return 0;
    return ((int32_t (*)(uint32_t))(uintptr_t)FW_APP_IS_QUICKAPP)(app_id);
}

static int module_activity_dispatch_install(void)
{
    uintptr_t **slot = (uintptr_t **)(uintptr_t)FW_ACTIVITY_DISPATCH_SLOT;
    uintptr_t *current = __atomic_load_n(slot, __ATOMIC_ACQUIRE);
    if (current == module_activity_dispatch) return 0;
    if ((uintptr_t)current != FW_ACTIVITY_DISPATCH_TABLE ||
        current[ACTIVITY_CLASSIFIER_INDEX] != FW_APP_IS_QUICKAPP) return -1;
    canopus_memcpy(module_activity_dispatch, current, sizeof(module_activity_dispatch));
    module_activity_dispatch[ACTIVITY_CLASSIFIER_INDEX] = (uintptr_t)module_is_quickapp;
    return __atomic_compare_exchange_n(slot, &current, module_activity_dispatch, 0,
                                       __ATOMIC_RELEASE, __ATOMIC_RELAXED) ? 0 : -1;
}
#endif

static int module_dispatch_install(void)
{
    o66_show_app_fn *slot = (o66_show_app_fn *)(uintptr_t)FW_APP_SHOW_SLOT;
    o66_show_app_fn current = __atomic_load_n(slot, __ATOMIC_ACQUIRE);
    if (current != module_show_app && (uintptr_t)current != FW_APP_SHOW) return -1;
#ifdef FW_ACTIVITY_DISPATCH_SLOT
    if (module_activity_dispatch_install() != 0) return -1;
#endif
    if (current == module_show_app) return 0;
    __atomic_store_n(slot, module_show_app, __ATOMIC_RELEASE);
    return 0;
}
#endif

/* Needed by both launcher ABIs; the o66 block above no longer defines it. */
static int module_launcher_failed(struct module_launcher_entry *entry, int rc)
{
    entry->state = MODULE_LAUNCHER_FAILED;
    canopus_supervisor_get()->modules[entry->slot].native_app_status =
        CANOPUS_SUP_NATIVE_APP_FAILED;
    return rc;
}

int canopus_manager_target_app_publish(uint32_t slot,
                                       const struct canopus_app_entry_v1 *definition)
{
#if defined(CANOPUS_MGR_HAS_LAUNCHER_PUBLISH) && defined(CANOPUS_MGR_APPINFO_1028)
    static const char prefix[] = "com.canopus.module.";
    struct canopus_supervisor_v1 *sup = canopus_supervisor_get();
    struct canopus_ui_entry_v1 ui;
    struct module_launcher_entry *entry;
    uint32_t i;

    if (slot >= CANOPUS_SUP_MODULE_SLOTS || sup->modules[slot].native_app_id == 0u)
        return CANOPUS_SVC_ERR_ARGUMENT;
    if (definition->page_count != 0u ||
        canopus_supervisor_ui_entry(sup, slot, &ui) != 0)
        return CANOPUS_SVC_ERR_UNSUPPORTED;

    for (i = 0u; i < CANOPUS_LAUNCHER_ENTRIES && module_launchers[i] != NULL; i++) {}
    if (i == CANOPUS_LAUNCHER_ENTRIES || sup->platform->heap_alloc == NULL)
        return CANOPUS_SVC_ERR_NOMEM;
    entry = sup->platform->heap_alloc(sup->platform_cookie, sizeof(*entry));
    if (entry == NULL) return CANOPUS_SVC_ERR_NOMEM;
    canopus_memset(entry, 0, sizeof(*entry));
    canopus_memcpy(entry->package, prefix, sizeof(prefix) - 1u);
    launcher_copy(entry->package + sizeof(prefix) - 1u,
                  sizeof(entry->package) - sizeof(prefix) + 1u,
                  (const char *)sup->modules[slot].module_id);
    launcher_copy(entry->label, sizeof(entry->label), definition->label);
    if (definition->icon != NULL)
        launcher_copy(entry->icon, sizeof(entry->icon), definition->icon);
    entry->app.package_name = entry->package;
    entry->app.launcher_icon_resource = entry->icon[0] != '\0' ? entry->icon : launcher_icon;
    entry->app.app_id = sup->modules[slot].native_app_id;
    entry->app.launcher_metadata_callback = module_launcher_labels[i];
#if defined(CANOPUS_MGR_APPINFO_190)
    entry->app.flags = 0x04u;
#else
    entry->app.hidden_flags = 0x02u;
#endif
    entry->page_count = ui.page_count ? ui.page_count : 1u;
    for (uint32_t route = 0u; route < entry->page_count; ++route)
        target_descriptor_init(&entry->pages[route], page_name_module_ui, (uint16_t)route, entry->app.app_id);
    entry->slot = slot;
    entry->state = MODULE_LAUNCHER_QUEUED;
    module_launchers[i] = entry;
    return 0;
#elif defined(CANOPUS_MGR_APPINFO_N66)
    /* Band 9 (n66). Same queueing shape as the o66 path, but the entry is
     * heap-resident because n66's app_install links the descriptor pointer into
     * the registry instead of copying it. hidden_flags bit 1 shows the entry in
     * the app list (launcher_load_app_info reads +0x28); bit 0 must stay clear.
     * The metadata callback is at +0x14 on n66, not +0x1c. */
    static const char prefix[] = "com.canopus.module.";
    struct canopus_supervisor_v1 *sup = canopus_supervisor_get();
    struct canopus_ui_entry_v1 ui;
    struct module_launcher_entry *entry;
    uint32_t i;

    if (slot >= CANOPUS_SUP_MODULE_SLOTS || sup->modules[slot].native_app_id == 0u)
        return CANOPUS_SVC_ERR_ARGUMENT;
    /* Band 9 also carries modules that bring their own firmware page
     * descriptors (page_count >= 1). They need no ui->set_entry: the page
     * callbacks come from the module and the module builds the view itself on
     * the root the firmware hands to on_create. */
    if (definition->page_count > CANOPUS_UI_ENTRY_PAGES_MAX)
        return CANOPUS_SVC_ERR_UNSUPPORTED;
    canopus_memset(&ui, 0, sizeof(ui));
    if (definition->page_count == 0u &&
        canopus_supervisor_ui_entry(sup, slot, &ui) != 0)
        return CANOPUS_SVC_ERR_UNSUPPORTED;

    for (i = 0u; i < CANOPUS_LAUNCHER_ENTRIES && module_launchers[i] != NULL; i++) {}
    if (i == CANOPUS_LAUNCHER_ENTRIES || sup->platform->heap_alloc == NULL)
        return CANOPUS_SVC_ERR_NOMEM;
    entry = sup->platform->heap_alloc(sup->platform_cookie, sizeof(*entry));
    if (entry == NULL) return CANOPUS_SVC_ERR_NOMEM;
    canopus_memset(entry, 0, sizeof(*entry));
    canopus_memcpy(entry->package, prefix, sizeof(prefix) - 1u);
    launcher_copy(entry->package + sizeof(prefix) - 1u,
                  sizeof(entry->package) - sizeof(prefix) + 1u,
                  (const char *)sup->modules[slot].module_id);
    launcher_copy(entry->label, sizeof(entry->label), definition->label);
    if (definition->icon != NULL)
        launcher_copy(entry->icon, sizeof(entry->icon), definition->icon);
    entry->app.package_name = entry->package;
    /* launcher_load_app_info returns 0 when launcher_icon_resource is NULL, so
     * fall back to the Manager's own icon resource. */
    entry->app.launcher_icon_resource = entry->icon[0] != '\0' ? entry->icon : launcher_icon;
    entry->app.app_id = sup->modules[slot].native_app_id;
    entry->app.launcher_metadata_callback = module_launcher_labels[i];
    entry->app.hidden_flags = 0x02u;
    entry->page_count = ui.page_count ? ui.page_count : 1u;
    if (definition->page_count != 0u) {
        /* Native pages: copy the module's descriptors into the heap-resident
         * entry. n66's app_install links the page pointers into the registry
         * instead of copying them, so the descriptor itself must live as long
         * as the app; only the module's page_name/callbacks have to stay put,
         * and the module guarantees that (static storage). */
        for (uint32_t route = 0u; route < definition->page_count; ++route) {
            const struct firmware_page_descriptor *source =
                (const struct firmware_page_descriptor *)definition->pages[route];
            if (source == NULL || source->on_create == NULL) {
                if (sup->platform->heap_release != NULL)
                    sup->platform->heap_release(sup->platform_cookie, entry);
                return CANOPUS_SVC_ERR_UNSUPPORTED;
            }
            canopus_memcpy(&entry->pages[route], source,
                           sizeof(entry->pages[route]));
            entry->pages[route].app_id = entry->app.app_id;
            entry->pages[route].page_id = (uint16_t)route;
            /* Same cache policy as a module page: keep the view on push so the
             * module's own LVGL objects are not destroyed under it. */
            entry->pages[route].cache_policy = 6u;
        }
        entry->page_count = definition->page_count;
    } else {
        if (entry->page_count > CANOPUS_UI_ENTRY_PAGES_MAX) return CANOPUS_SVC_ERR_NOMEM;
        for (uint32_t route = 0u; route < entry->page_count; ++route)
            target_descriptor_init(&entry->pages[route], page_name_module_ui, (uint16_t)route, entry->app.app_id);
    }
    entry->slot = slot;
    entry->state = MODULE_LAUNCHER_QUEUED;
    module_launchers[i] = entry;
    return 0;
#else
    (void)slot;
    (void)definition;
    return CANOPUS_SVC_ERR_UNSUPPORTED;
#endif
}

int canopus_manager_target_launcher_step(void)
{
#if defined(CANOPUS_MGR_HAS_LAUNCHER_PUBLISH) && defined(CANOPUS_MGR_APPINFO_1028)
    typedef int (*install_fn)(const struct firmware_app_descriptor *,
                              struct firmware_page_descriptor *const *, uint32_t);
    uint32_t i;

    for (i = 0u; i < CANOPUS_LAUNCHER_ENTRIES; i++) {
        struct module_launcher_entry *entry = module_launchers[i];
        struct firmware_page_descriptor *pages[CANOPUS_UI_ENTRY_PAGES_MAX];
        const struct firmware_app_descriptor *installed;
        if (entry == NULL || entry->state != MODULE_LAUNCHER_QUEUED) continue;
        if (canopus_manager_target_record.identity_result != 0)
            return module_launcher_failed(entry, CANOPUS_SVC_ERR_STATE);
        if (target_app_lookup(entry->app.app_id) != NULL)
            return module_launcher_failed(entry, CANOPUS_SVC_ERR_EXIST);
        if (module_dispatch_install() != 0)
            return module_launcher_failed(entry, CANOPUS_SVC_ERR_STATE);
        for (uint32_t route = 0u; route < entry->page_count; ++route) pages[route] = &entry->pages[route];
        (void)((install_fn)(uintptr_t)FW_APP_INSTALL)(&entry->app, pages, entry->page_count);
        installed = target_app_lookup(entry->app.app_id);
        if (installed == NULL || installed->package_name == NULL ||
            strings_differ(installed->package_name, entry->package) != 0)
            return module_launcher_failed(entry, CANOPUS_SVC_ERR_IO);
        entry->state = MODULE_LAUNCHER_INSTALLED;
        return 1;
    }

    for (i = 0u; i < CANOPUS_LAUNCHER_ENTRIES; i++) {
        struct module_launcher_entry *entry = module_launchers[i];
        int rc;
        if (entry == NULL || entry->state != MODULE_LAUNCHER_INSTALLED) continue;
        if (canopus_manager_target_record.identity_result != 0)
            return module_launcher_failed(entry, CANOPUS_SVC_ERR_STATE);
        if (module_dispatch_install() != 0)
            return module_launcher_failed(entry, CANOPUS_SVC_ERR_STATE);
        rc = target_launcher_publish(target_app_lookup(entry->app.app_id));
        if (rc == -103) return 1; /* wait for the launcher to open */
        if (rc < 0) return module_launcher_failed(entry, CANOPUS_SVC_ERR_IO);
        entry->state = MODULE_LAUNCHER_READY;
        canopus_supervisor_get()->modules[entry->slot].native_app_status =
            CANOPUS_SUP_NATIVE_APP_READY;
        return 1;
    }
#elif defined(CANOPUS_MGR_APPINFO_N66)
    /* Band 9 (n66). The same two turns, minus module_dispatch_install: FW_APP_SHOW
     * and its RAM dispatch slot are o66-only and Band 9 has no equivalent, so
     * there is no show_app interception to install. This is the shape the Manager
     * itself uses on n66 (canopus_manager_native_install): app_install, confirm
     * through app_lookup, then target_launcher_publish. */
    typedef int (*install_fn)(const struct firmware_app_descriptor *,
                              struct firmware_page_descriptor *const *, uint32_t);
    uint32_t i;

    for (i = 0u; i < CANOPUS_LAUNCHER_ENTRIES; i++) {
        struct module_launcher_entry *entry = module_launchers[i];
        struct firmware_page_descriptor *pages[CANOPUS_UI_ENTRY_PAGES_MAX];
        const struct firmware_app_descriptor *installed;
        if (entry == NULL || entry->state != MODULE_LAUNCHER_QUEUED) continue;
        if (canopus_manager_target_record.identity_result != 0)
            return module_launcher_failed(entry, CANOPUS_SVC_ERR_STATE);
        if (target_app_lookup(entry->app.app_id) != NULL)
            return module_launcher_failed(entry, CANOPUS_SVC_ERR_EXIST);
        for (uint32_t route = 0u; route < entry->page_count; ++route) pages[route] = &entry->pages[route];
        (void)((install_fn)(uintptr_t)FW_APP_INSTALL)(&entry->app, pages, entry->page_count);
        installed = target_app_lookup(entry->app.app_id);
        if (installed == NULL || installed->package_name == NULL ||
            strings_differ(installed->package_name, entry->package) != 0)
            return module_launcher_failed(entry, CANOPUS_SVC_ERR_IO);
        entry->state = MODULE_LAUNCHER_INSTALLED;
        return 1;
    }

    for (i = 0u; i < CANOPUS_LAUNCHER_ENTRIES; i++) {
        struct module_launcher_entry *entry = module_launchers[i];
        int rc;
        if (entry == NULL || entry->state != MODULE_LAUNCHER_INSTALLED) continue;
        if (canopus_manager_target_record.identity_result != 0)
            return module_launcher_failed(entry, CANOPUS_SVC_ERR_STATE);
        rc = target_launcher_publish(target_app_lookup(entry->app.app_id));
        if (rc == -103) return 1; /* wait for the launcher to open */
        if (rc < 0) return module_launcher_failed(entry, CANOPUS_SVC_ERR_IO);
        entry->state = MODULE_LAUNCHER_READY;
        canopus_supervisor_get()->modules[entry->slot].native_app_status =
            CANOPUS_SUP_NATIVE_APP_READY;
        return 1;
    }
#endif
    return 0;
}

int canopus_manager_native_notify(const char *source, const char *title,
                                  const char *body, const char *icon)
{
    return target_notify(source, title, body, icon != 0 ? icon : launcher_icon);
}

/* The launcher builds its icon list when its page is created, from the apps in
 * the running list and the persisted order list. Both lose the Manager once its
 * pages are popped (3.1.28), and the icon can only be added while the launcher
 * page is alive, which the installer face's timer is the one thing here that
 * can catch. Adds it the way the firmware's own quickapp registration does:
 * load_app_info, insert_icon, then reset_order_info_list to persist it. */
int canopus_manager_native_publish_launcher(void)
{
#if defined(FW_LAUNCHER_APP_INSTANCE) && defined(FW_LAUNCHER_RESET_ORDER_INFO)
    uint32_t instance = *(volatile uint32_t *)(uintptr_t)FW_LAUNCHER_APP_INSTANCE;

    if (instance == 0u) return -103;
    if (manager_launcher_publish() < 0) return -1;
#if !defined(CANOPUS_MGR_HAS_LAUNCHER_PUBLISH)
    (void)((int32_t (*)(uint32_t))(uintptr_t)FW_LAUNCHER_RESET_ORDER_INFO)(0u);
#endif
    return 0;
#else
    return -1;
#endif
}

int canopus_manager_native_open(void)
{
    typedef int32_t (*page_goto_fn)(uint32_t, uint32_t, uint32_t, uint32_t);
    page_goto_fn page_goto = (page_goto_fn)(uintptr_t)FW_ACTIVITY_NAVIGATE;

    if (canopus_manager_target_record.identity_result != 0) return -1;
#if defined(CANOPUS_TARGET_UI_DIAG) && defined(FW_PAGE_LOOKUP)
    {
        /* Which key shape does the page registry hold? 'F<idx>Y/N'. */
        typedef void *(*lookup_fn)(uint32_t);
        static const uint32_t keys[4] = {
            ((uint32_t)CANOPUS_MANAGER_TARGET_APP_ID << 16) | 0u,
            ((uint32_t)CANOPUS_MANAGER_TARGET_APP_ID << 8) | 0u,
            (uint32_t)CANOPUS_MANAGER_TARGET_APP_ID,
            ((uint32_t)CANOPUS_MANAGER_TARGET_APP_ID << 16) | 1u};
        uint32_t i;
        for (i = 0u; i < 4u; i++) {
            void *node = ((lookup_fn)(uintptr_t)FW_PAGE_LOOKUP)(keys[i]);
            diag_mark('F', (char)('0' + i));
            diag_mark(node != NULL ? 'Y' : 'N', (char)('0' + i));
        }
    }
#endif
    /* 3.1.32 drops an app from the page manager's list as soon as its last page
     * finishes (finish_page -> remove_app_from_list), and the firmware finishes
     * every page ten seconds after the screen sleeps to return to the watchface.
     * Registering and pushing in the same call reset the SoC on 3.1.28, so when
     * the app has to come back, this call only registers and the next
     * OPEN_MANAGER (one more user action) pushes from a settled state. */
    if (canopus_manager_native_install() != 0) return -1;
    if (canopus_manager_target_record.launcher_add_result < 0) {
        (void)manager_launcher_publish();
    }
#if defined(FW_SCREEN_STATE_GET) && !defined(CANOPUS_MGR_NO_SCREEN_GATE)
    /* Page pushes require an awake panel to complete the resume transition */
    if (((int32_t (*)(void))(uintptr_t)FW_SCREEN_STATE_GET)() != 2) {
        return 0;
    }
#endif
    /* Opening the Manager has no source page of our own, so the push is safe to
     * run inline; only row routes have to wait for the next tick. 3.1.28's
     * goto returns 0 when the key is unknown (it only logs "Please register
     * this page"), so pick the key shape the page registry actually holds
     * instead of trusting ours. */
#if defined(FW_PAGE_LOOKUP)
    {
        typedef void *(*lookup_fn)(uint32_t);
        lookup_fn lookup = (lookup_fn)(uintptr_t)FW_PAGE_LOOKUP;
        /* Canopus opens straight into the module list: the overview page is no
         * longer the landing screen. */
        static const uint32_t shapes[4] = {
            ((uint32_t)CANOPUS_MANAGER_TARGET_APP_ID << 16) |
                (uint32_t)CANOPUS_TARGET_PAGE_MODULES,
            ((uint32_t)CANOPUS_MANAGER_TARGET_APP_ID << 8) |
                (uint32_t)CANOPUS_TARGET_PAGE_MODULES,
            (uint32_t)CANOPUS_TARGET_PAGE_MODULES,
            ((uint32_t)CANOPUS_TARGET_PAGE_MODULES << 16) |
                (uint32_t)CANOPUS_MANAGER_TARGET_APP_ID};
        uint32_t i;
        uint8_t hit = 0xFFu;
        for (i = 0u; i < 4u; i++) {
            if (lookup(shapes[i]) != NULL) {
                hit = (uint8_t)i;
                break;
            }
        }
        if (hit != 0xFFu) {
            return page_goto(shapes[hit], 0u, 0u, 0u) < 0 ? -1 : 0;
        }
    }
#endif
    return page_goto(target_page_key(CANOPUS_TARGET_PAGE_MODULES), 0u, 0u, 0u) < 0
               ? -1 : 0;
}
