#include "canopus_supervisor_platform.h"
#include "canopus_runtime.h"

#include "../../manager/target/lvgl_v8/canopus_manager_target_lvgl_v8.c"

static struct canopus_supervisor_v1 supervisor;
static uint32_t arena[512];
static struct canopus_context_v1 context;

static void *alloc(void *cookie, uint32_t size)
{
    (void)cookie;
    return size <= sizeof(arena) ? arena : NULL;
}

static const struct canopus_sup_platform_v1 platform = {.heap_alloc = alloc};

struct canopus_supervisor_v1 *canopus_supervisor_get(void) { return &supervisor; }
const char *canopus_supervisor_resolve_bundled_path(
    const struct canopus_supervisor_v1 *sup, uint32_t slot,
    const char *path, char *buffer, uint32_t capacity)
{
    (void)sup; (void)slot; (void)buffer; (void)capacity;
    return path;
}

const struct canopus_context_v1 *canopus_supervisor_context(
    struct canopus_supervisor_v1 *sup, uint32_t slot)
{
    return sup == &supervisor && slot == 3u ? &context : NULL;
}

static int32_t open_page(const struct canopus_context_v1 *ctx,
                         struct canopus_ui_context_v1 *ui, void *data)
{
    struct canopus_ui_tree_v1 *tree;
    const struct canopus_ui_navigation_page_props_v1 props = {sizeof(props), "NeoMusic", 8u};
    int32_t rc;
    (void)ctx;
    (void)data;
    rc = canopus_ui_tree_begin(ui, &tree);
    if (rc == 0) rc = canopus_ui_navigation_page(tree, 1u, &props);
    if (rc == 0) rc = canopus_ui_end(tree);
    return rc == 0 ? canopus_ui_tree_commit(tree) : rc;
}

int canopus_supervisor_ui_entry(struct canopus_supervisor_v1 *sup, uint32_t slot,
                                struct canopus_ui_entry_v1 *out)
{
    if (sup != &supervisor || slot != 3u) return -1;
    *out = (struct canopus_ui_entry_v1){.struct_size = sizeof(*out), .on_open = open_page};
    return 0;
}
int canopus_supervisor_ui_label(struct canopus_supervisor_v1 *sup, uint32_t slot,
                                uint32_t locale, char out[CANOPUS_UI_ENTRY_LABEL_MAX])
{
    (void)locale;
    out[0] = '\0';
    return sup == &supervisor && slot == 3u ? 0 : -1;
}
int32_t canopus_supervisor_ui_post(const struct canopus_context_v1 *ctx,
                                  canopus_ui_task_fn callback, void *user_data)
{
    (void)ctx;
    (void)callback;
    (void)user_data;
    return CANOPUS_SVC_ERR_UNSUPPORTED;
}
int canopus_supervisor_restore_after_boot(void) { return 0; }
void canopus_supervisor_boot_ready(struct canopus_supervisor_v1 *sup) { (void)sup; }

int fixture_publish(void)
{
    const struct canopus_app_entry_v1 app = {
        .struct_size = sizeof(app), .label = "NeoMusic",
    };
    supervisor.platform = &platform;
    supervisor.modules[3].native_app_id = 0xccu;
    supervisor.modules[3].state = CANOPUS_STATE_ACTIVE;
    supervisor.modules[3].intent = CANOPUS_SUP_INTENT_ENABLED;
    supervisor.modules[3].native_app_status = CANOPUS_SUP_NATIVE_APP_PENDING;
    canopus_memcpy(supervisor.modules[3].module_id, "neomusic", sizeof("neomusic"));
    return canopus_manager_target_app_publish(3u, &app);
}

int fixture_step(void) { return canopus_manager_target_launcher_step(); }
int fixture_status(void) { return supervisor.modules[3].native_app_status; }

uint32_t fixture_address(uint32_t which)
{
    static const uint32_t addresses[] = {
        FW_APP_LOOKUP, FW_APP_INSTALL, FW_LAUNCHER_LOAD_APP_INFO,
        FW_LAUNCHER_PAGE_INSERT_ICON, FW_LAUNCHER_RESET_ORDER_INFO,
        FW_LAUNCHER_APP_INSTANCE, FW_LAUNCHER_ITEM_LIST, FW_LAUNCHER_ORDER_LIST,
        FW_LV_PAGE_TITLE_CREATE, FW_LV_OBJECT_CLEAR_FLAG, FW_LV_OBJECT_SCROLL_TO_Y,
        FW_LAUNCHER_ORDER_ALLOC,
        FW_ACTIVITY_DISPATCH_SLOT, FW_ACTIVITY_DISPATCH_TABLE, FW_APP_IS_QUICKAPP,
    };
    return addresses[which];
}

uint32_t fixture_callback(uint32_t which)
{
    switch (which) {
    case 0: return offsetof(struct firmware_page_descriptor, on_create);
    case 1: return offsetof(struct firmware_page_descriptor, on_destroy);
    case 2: return offsetof(struct firmware_app_descriptor, launcher_metadata_callback);
    default: return 0u;
    }
}

int fixture_is_open(void)
{
    struct canopus_target_page_context *page = &manager_pages[CANOPUS_TARGET_PAGE_MODULE_UI];
    return page->active && canopus_ui_current(&page->native.ui) != NULL;
}

uint32_t fixture_module_cache_policy(void)
{
    struct firmware_page_descriptor page;
    target_descriptor_init(&page, "module", 0u, 0xccu);
    return page.cache_policy;
}
