/* Host tests: Manager semantic native UI controller. */
#include "canopus_test.h"
#include "canopus_manager_native.h"
#include "canopus_client.h"
#include "canopus_memory.h"
#include "canopus_runtime.h"
#include <string.h>

struct manager_native_backend {
    struct canopus_ui_snapshot_v1 snapshot;
    uint32_t applies;
};

static uint32_t native_transport_command;
static uint32_t native_transport_calls;
static char native_transport_payload[CANOPUS_MANAGER_STAGE_TOKEN_MAX];

static int32_t native_apply(void *cookie,
                            const struct canopus_ui_snapshot_v1 *snapshot)
{
    struct manager_native_backend *backend =
        (struct manager_native_backend *)cookie;
    backend->snapshot = *snapshot;
    backend->applies++;
    return 0;
}

static const struct canopus_ui_backend_v1 native_backend_api = {
    sizeof(struct canopus_ui_backend_v1),
    CANOPUS_UI_ABI_MAJOR,
    CANOPUS_UI_ABI_MINOR,
    CANOPUS_UI_CAP_EXTENDED_COMPONENTS | CANOPUS_UI_CAP_STYLE |
        CANOPUS_UI_CAP_LAYOUT | CANOPUS_UI_CAP_VALUES |
        CANOPUS_UI_CAP_NAVIGATION_HEADER,
    native_apply,
    0,
};

static int32_t dispatch_activation(struct canopus_ui_context_v1 *ui,
                                   uint32_t generation, uint32_t key,
                                   uint32_t event_id)
{
    struct canopus_ui_event_v1 event = {0};
    event.struct_size = sizeof(event);
    event.generation = generation;
    event.key = key;
    event.event_id = event_id;
    event.type = CANOPUS_UI_EVENT_ACTIVATE;
    return canopus_ui_dispatch_event(ui, &event);
}

static int native_transport(const struct canopus_proto_request_v1 *request,
                            const void *payload,
                            struct canopus_proto_response_v1 *response,
                            void *cookie)
{
    uint32_t copy;
    (void)cookie;
    native_transport_command = request->command;
    native_transport_calls++;
    native_transport_payload[0] = '\0';
    if (payload != 0 && request->payload_size != 0u) {
        copy = request->payload_size;
        if (copy >= sizeof(native_transport_payload)) {
            copy = sizeof(native_transport_payload) - 1u;
        }
        canopus_memcpy(native_transport_payload, payload, copy);
        native_transport_payload[copy] = '\0';
    }
    canopus_proto_response_init(response, request->request_id,
                                CANOPUS_RESULT_ACCEPTED, 0);
    return 0;
}

static const struct canopus_ui_node_v1 *find_event(
    const struct canopus_ui_snapshot_v1 *snapshot, uint32_t event_id)
{
    uint16_t i;
    for (i = 0; i < snapshot->node_count; i++) {
        if (snapshot->nodes[i].event_id == event_id) {
            return &snapshot->nodes[i];
        }
    }
    return 0;
}

static const struct canopus_ui_node_v1 *find_primary(
    const struct canopus_ui_snapshot_v1 *snapshot, const char *text)
{
    uint16_t i;
    for (i = 0; i < snapshot->node_count; i++) {
        if (strcmp(snapshot->strings + snapshot->nodes[i].primary_off,
                   text) == 0) {
            return &snapshot->nodes[i];
        }
    }
    return 0;
}

static void add_native_module(struct canopus_manager_model_v1 *model,
                              uint32_t lifecycle_class)
{
    struct canopus_manager_module_v1 module;
    canopus_memset(&module, 0, sizeof(module));
    canopus_buf_copy(module.module_id, sizeof(module.module_id), "mod.hello");
    module.lifecycle_class = lifecycle_class;
    module.state = lifecycle_class == CANOPUS_LIFECYCLE_REMOVABLE ?
        CANOPUS_STATE_ACTIVE : CANOPUS_STATE_BOOT_RESIDENT;
    module.version = 7;
    module.has_previous = 1;
    CHECK(canopus_manager_upsert_module(model, &module) == 0);
}

TEST(manager_native_renders_device_prefabs)
{
    struct canopus_manager_model_v1 model;
    struct canopus_manager_native_v1 native;
    struct manager_native_backend backend;
    const struct canopus_ui_snapshot_v1 *snapshot;
    const struct canopus_ui_node_v1 *modules;
    const struct canopus_ui_node_v1 *manager;

    canopus_memset(&backend, 0, sizeof(backend));
    canopus_manager_init(&model, native_transport, 0);
    canopus_manager_set_identity(&model, "xiaomi-band-10-pro-3.101.030",
                                 "3.101.030", "CONBINE_LTALM078", 5);
    CHECK(canopus_manager_native_init(&native, &model, &native_backend_api,
                                      &backend) == CANOPUS_UI_OK);
    snapshot = canopus_ui_current(&native.ui);
    CHECK(snapshot != 0);
    CHECK(snapshot->generation == 1);
    CHECK(snapshot->nodes[0].type == CANOPUS_UI_NODE_NAVIGATION_PAGE);
    CHECK(strcmp(snapshot->strings + snapshot->nodes[0].primary_off,
                 "Canopus") == 0);
    CHECK(snapshot->styles[0].text_style == CANOPUS_UI_TEXT_TITLE);
    manager = find_primary(snapshot, "管理器");
    CHECK(manager != 0);
    CHECK(strcmp(snapshot->strings + manager->secondary_off,
                 "原生 UI ABI 2.0") == 0);
    CHECK(find_primary(snapshot, "固件") != 0);
    CHECK(find_primary(snapshot, "构建") != 0);
    CHECK(find_primary(snapshot, "目标设备") != 0);
    modules = find_event(snapshot, CANOPUS_MANAGER_EVENT_SHOW_MODULES);
    CHECK(modules != 0);
    CHECK(modules->type == CANOPUS_UI_NODE_ACTION_ROW);
    CHECK(find_event(snapshot, CANOPUS_MANAGER_EVENT_SAFE_MODE) == 0);
    CHECK(find_event(snapshot, CANOPUS_MANAGER_EVENT_INSTALL) != 0);
    CHECK((find_event(snapshot, CANOPUS_MANAGER_EVENT_INSTALL)->flags &
           CANOPUS_UI_NODE_FLAG_ENABLED) == 0u);
}

TEST(manager_native_overview_surfaces_supervisor_error)
{
    struct canopus_manager_model_v1 model;
    struct canopus_manager_native_v1 native;
    struct manager_native_backend backend;
    const struct canopus_ui_snapshot_v1 *snapshot;
    const struct canopus_ui_node_v1 *error;

    canopus_memset(&backend, 0, sizeof(backend));
    canopus_manager_init(&model, native_transport, 0);
    canopus_manager_set_identity(&model, "xiaomi-band-10-pro-3.101.030",
                                 "3.101.030", "CONBINE_LTALM078", 5);
    /* a silently-failed registry write/restore must be visible, not hidden */
    model.error_code = -11; /* CANOPUS_SUP_ERR_REGISTRY */
    CHECK(canopus_manager_native_init(&native, &model, &native_backend_api,
                                      &backend) == CANOPUS_UI_OK);
    snapshot = canopus_ui_current(&native.ui);
    CHECK(snapshot != 0);
    error = find_primary(snapshot, "错误");
    CHECK(error != 0);
    CHECK(strcmp(snapshot->strings + error->secondary_off,
                 "err -11 registry corrupt") == 0);

    model.error_code = -16;
    model.supervisor_flags = (3u << 24) | (18u << 8) | 5u;
    CHECK(canopus_manager_native_render(&native) == CANOPUS_UI_OK);
    snapshot = canopus_ui_current(&native.ui);
    error = find_primary(snapshot, "错误");
    CHECK(error != 0);
    CHECK(strcmp(snapshot->strings + error->secondary_off,
                 "err -16 registry rename failed") == 0);
    CHECK(strcmp(snapshot->strings + find_primary(snapshot, "注册表")->secondary_off,
                 "重命名注册表") == 0);
    CHECK(strcmp(snapshot->strings + find_primary(snapshot, "文件系统错误号")->secondary_off,
                 "18") == 0);
    CHECK(strcmp(snapshot->strings + find_primary(snapshot, "已验证保存次数")->secondary_off,
                 "3") == 0);

    /* a clean supervisor shows no error row */
    model.error_code = 0;
    model.supervisor_flags = 0u;
    CHECK(canopus_manager_native_render(&native) == CANOPUS_UI_OK);
    snapshot = canopus_ui_current(&native.ui);
    CHECK(find_primary(snapshot, "错误") == 0);
}

TEST(manager_native_surfaces_module_query_failure)
{
    struct canopus_manager_model_v1 model;
    struct canopus_manager_native_v1 native;
    struct manager_native_backend backend;
    const struct canopus_ui_snapshot_v1 *snapshot;
    const struct canopus_ui_node_v1 *error;

    canopus_memset(&backend, 0, sizeof(backend));
    canopus_manager_init(&model, native_transport, 0);
    canopus_manager_set_identity(&model, "xiaomi-band-10-pro-3.101.030",
                                 "3.101.030", "CONBINE_LTALM078", 5);
    model.reported_module_count = 1u;
    model.module_query_error = CANOPUS_CLIENT_ERR_PROTOCOL;
    model.module_query_error_slot = 0u;
    CHECK(canopus_manager_native_init(&native, &model, &native_backend_api,
                                      &backend) == CANOPUS_UI_OK);
    snapshot = canopus_ui_current(&native.ui);
    CHECK(snapshot != 0);
    error = find_primary(snapshot, "模块查询");
    CHECK(error != 0);
    CHECK(strcmp(snapshot->strings + error->secondary_off,
                 "slot 0 query failed 4") == 0);
    CHECK(find_event(snapshot, CANOPUS_MANAGER_EVENT_SHOW_MODULES) != 0);
}

TEST(manager_native_navigates_list_and_detail)
{
    struct canopus_manager_model_v1 model;
    struct canopus_manager_native_v1 native;
    struct manager_native_backend backend;
    const struct canopus_ui_snapshot_v1 *snapshot;
    const struct canopus_ui_node_v1 *node;

    canopus_memset(&backend, 0, sizeof(backend));
    canopus_manager_init(&model, native_transport, 0);
    add_native_module(&model, CANOPUS_LIFECYCLE_REMOVABLE);
    CHECK(canopus_manager_native_init(&native, &model, &native_backend_api,
                                      &backend) == CANOPUS_UI_OK);
    snapshot = canopus_ui_current(&native.ui);
    node = find_event(snapshot, CANOPUS_MANAGER_EVENT_SHOW_MODULES);
    CHECK(node != 0);
    CHECK(dispatch_activation(&native.ui, snapshot->generation,
                                    node->key, node->event_id) == CANOPUS_UI_OK);
    CHECK(model.view == CANOPUS_MANAGER_VIEW_MODULE_LIST);

    snapshot = canopus_ui_current(&native.ui);
    CHECK(snapshot->generation == 2);
    node = find_event(snapshot, CANOPUS_MANAGER_EVENT_OPEN_MODULE_BASE);
    CHECK(node != 0);
    CHECK(strcmp(snapshot->strings + node->primary_off, "mod.hello") == 0);
    CHECK(dispatch_activation(&native.ui, snapshot->generation,
                                    node->key, node->event_id) == CANOPUS_UI_OK);
    CHECK(model.view == CANOPUS_MANAGER_VIEW_MODULE_DETAIL);

    snapshot = canopus_ui_current(&native.ui);
    CHECK(snapshot->generation == 3);
    CHECK(find_event(snapshot, CANOPUS_MANAGER_EVENT_DISABLE) != 0);
    CHECK(find_event(snapshot, CANOPUS_MANAGER_EVENT_REMOVE) != 0);
    CHECK(find_event(snapshot, CANOPUS_MANAGER_EVENT_ROLLBACK) != 0);
}

TEST(manager_native_ready_module_requires_manual_activation_confirmation)
{
    struct canopus_manager_model_v1 model;
    struct canopus_manager_native_v1 native;
    struct manager_native_backend backend;
    struct canopus_manager_module_v1 module;
    const struct canopus_ui_snapshot_v1 *snapshot;

    native_transport_calls = 0;
    native_transport_command = 0;
    canopus_memset(&backend, 0, sizeof(backend));
    canopus_manager_init(&model, native_transport, 0);
    canopus_memset(&module, 0, sizeof(module));
    canopus_buf_copy(module.module_id, sizeof(module.module_id), "mod.ready");
    module.lifecycle_class = CANOPUS_LIFECYCLE_RESIDENT_AFTER_ACTIVATION;
    module.state = CANOPUS_STATE_READY;
    CHECK(canopus_manager_upsert_module(&model, &module) == 0);
    model.view = CANOPUS_MANAGER_VIEW_MODULE_DETAIL;
    CHECK(canopus_manager_native_init(&native, &model, &native_backend_api,
                                      &backend) == CANOPUS_UI_OK);
    snapshot = canopus_ui_current(&native.ui);
    CHECK(find_event(snapshot, CANOPUS_MANAGER_EVENT_ACTIVATE) != 0);
    CHECK(native_transport_calls == 0);
    {
        const struct canopus_ui_node_v1 *node =
            find_event(snapshot, CANOPUS_MANAGER_EVENT_ACTIVATE);
        CHECK(dispatch_activation(&native.ui, snapshot->generation,
                                        node->key, node->event_id) == CANOPUS_UI_OK);
        CHECK(native_transport_calls == 0);
        snapshot = canopus_ui_current(&native.ui);
        node = find_event(snapshot, CANOPUS_MANAGER_EVENT_CONFIRM);
        CHECK(node != 0);
        CHECK(dispatch_activation(&native.ui, snapshot->generation,
                                        node->key, node->event_id) == CANOPUS_UI_OK);
        CHECK(native_transport_calls == 1);
        CHECK(native_transport_command == CANOPUS_CMD_ACTIVATE);
    }
    model.modules[0].state = CANOPUS_STATE_ENABLED;
    CHECK(canopus_manager_can_activate(&model, 0));
    model.safe_mode = 1;
    CHECK(!canopus_manager_can_activate(&model, 0));
    CHECK(canopus_manager_op_activate(&model, 0) == CANOPUS_RESULT_DISALLOWED);
    model.safe_mode = 0;
    model.modules[0].state = CANOPUS_STATE_BOOT_RESIDENT;
    CHECK(!canopus_manager_can_activate(&model, 0));
    model.modules[0].state = CANOPUS_STATE_ENABLED;
    model.modules[0].lifecycle_class = CANOPUS_LIFECYCLE_PATCH_REBOOT_REQUIRED;
    CHECK(!canopus_manager_can_activate(&model, 0));
    CHECK(native_transport_calls == 1);
}

TEST(manager_native_dispatches_real_model_operations)
{
    struct canopus_manager_model_v1 model;
    struct canopus_manager_native_v1 native;
    struct manager_native_backend backend;
    const struct canopus_ui_snapshot_v1 *snapshot;
    const struct canopus_ui_node_v1 *node;

    native_transport_calls = 0;
    native_transport_command = 0;
    canopus_memset(&backend, 0, sizeof(backend));
    canopus_manager_init(&model, native_transport, 0);
    add_native_module(&model, CANOPUS_LIFECYCLE_REMOVABLE);
    model.view = CANOPUS_MANAGER_VIEW_MODULE_DETAIL;
    model.selected = 0;
    CHECK(canopus_manager_native_init(&native, &model, &native_backend_api,
                                      &backend) == CANOPUS_UI_OK);
    snapshot = canopus_ui_current(&native.ui);
    node = find_event(snapshot, CANOPUS_MANAGER_EVENT_DISABLE);
    CHECK(node != 0);
    CHECK(dispatch_activation(&native.ui, snapshot->generation,
                                    node->key, node->event_id) == CANOPUS_UI_OK);
    CHECK(native_transport_calls == 0);
    snapshot = canopus_ui_current(&native.ui);
    node = find_event(snapshot, CANOPUS_MANAGER_EVENT_CONFIRM);
    CHECK(node != 0);
    CHECK(dispatch_activation(&native.ui, snapshot->generation,
                                    node->key, node->event_id) == CANOPUS_UI_OK);
    CHECK(native_transport_calls == 1);
    CHECK(native_transport_command == CANOPUS_CMD_DISABLE);
    CHECK(model.pending_op == CANOPUS_CMD_DISABLE);
    CHECK(backend.applies == 3);
}

TEST(manager_native_band10_install_scans_and_displays_result)
{
    struct canopus_manager_model_v1 model;
    struct canopus_manager_native_v1 native;
    struct manager_native_backend backend = {0};
    const struct canopus_ui_snapshot_v1 *snapshot;
    const struct canopus_ui_node_v1 *node;

    native_transport_calls = 0u;
    canopus_manager_init(&model, native_transport, 0);
    canopus_manager_set_identity(&model, "xiaomi-band-10-3.1.28", "3.1.28", "", 1u);
    CHECK_EQ(canopus_manager_native_init(&native, &model, &native_backend_api,
                                        &backend), CANOPUS_UI_OK);
    snapshot = canopus_ui_current(&native.ui);
    node = find_primary(snapshot, "安装软件包");
    CHECK(node != 0);
    CHECK_EQ(node->event_id, CANOPUS_MANAGER_EVENT_SCAN);
    CHECK_EQ(dispatch_activation(&native.ui, snapshot->generation,
                                 node->key, node->event_id), CANOPUS_UI_OK);
    CHECK_EQ(native_transport_calls, 0u);
    snapshot = canopus_ui_current(&native.ui);
    node = find_event(snapshot, CANOPUS_MANAGER_EVENT_CONFIRM);
    CHECK(node != 0);
    CHECK_EQ(dispatch_activation(&native.ui, snapshot->generation,
                                 node->key, node->event_id), CANOPUS_UI_OK);
    CHECK_EQ(native_transport_command, CANOPUS_CMD_SCAN);
    model.pending_state = CANOPUS_RESULT_COMPLETED;
    CHECK_EQ(canopus_manager_native_render(&native), CANOPUS_UI_OK);
    snapshot = canopus_ui_current(&native.ui);
    node = find_primary(snapshot, "安装结果");
    CHECK(node != 0);
    CHECK(strcmp(snapshot->strings + node->secondary_off, "没有待安装包") == 0);
}

TEST(manager_native_stage_token_is_bounded_and_installable)
{
    struct canopus_manager_model_v1 model;
    struct canopus_manager_native_v1 native;
    struct manager_native_backend backend;
    const struct canopus_ui_snapshot_v1 *snapshot;
    const struct canopus_ui_node_v1 *node;

    native_transport_calls = 0;
    native_transport_payload[0] = '\0';
    canopus_memset(&backend, 0, sizeof(backend));
    canopus_manager_init(&model, native_transport, 0);
    CHECK(canopus_manager_native_init(&native, &model, &native_backend_api,
                                      &backend) == CANOPUS_UI_OK);
    CHECK(canopus_manager_native_set_stage_token(&native, "../escape") ==
          CANOPUS_UI_ERR_ARGUMENT);
    CHECK(canopus_manager_native_set_stage_token(&native, ".") ==
          CANOPUS_UI_ERR_ARGUMENT);
    CHECK(canopus_manager_native_set_stage_token(&native, "pkg-001") ==
          CANOPUS_UI_OK);
    CHECK(canopus_manager_native_render(&native) == CANOPUS_UI_OK);

    snapshot = canopus_ui_current(&native.ui);
    node = find_event(snapshot, CANOPUS_MANAGER_EVENT_INSTALL);
    CHECK(node != 0);
    CHECK((node->flags & CANOPUS_UI_NODE_FLAG_ENABLED) != 0u);
    CHECK(dispatch_activation(&native.ui, snapshot->generation,
                                    node->key, node->event_id) == CANOPUS_UI_OK);
    CHECK(native_transport_calls == 0);
    snapshot = canopus_ui_current(&native.ui);
    node = find_event(snapshot, CANOPUS_MANAGER_EVENT_CONFIRM);
    CHECK(node != 0);
    CHECK(dispatch_activation(&native.ui, snapshot->generation,
                                    node->key, node->event_id) == CANOPUS_UI_OK);
    CHECK(native_transport_calls == 1);
    CHECK(native_transport_command == CANOPUS_CMD_INSTALL);
    CHECK(strcmp(native_transport_payload, "pkg-001") == 0);
}

TEST(manager_native_enable_is_confirmable_and_dispatches)
{
    struct canopus_manager_model_v1 model;
    struct canopus_manager_module_v1 module;
    struct canopus_manager_native_v1 native;
    struct manager_native_backend backend;
    const struct canopus_ui_snapshot_v1 *snapshot;
    const struct canopus_ui_node_v1 *node;

    native_transport_calls = 0;
    native_transport_command = 0;
    canopus_memset(&backend, 0, sizeof(backend));
    canopus_manager_init(&model, native_transport, 0);
    canopus_memset(&module, 0, sizeof(module));
    canopus_buf_copy(module.module_id, sizeof(module.module_id), "mod.hello");
    module.lifecycle_class = CANOPUS_LIFECYCLE_REMOVABLE;
    module.state = CANOPUS_STATE_INSTALLED; /* disabled by default */
    module.version = 7;
    CHECK(canopus_manager_upsert_module(&model, &module) == 0);
    model.view = CANOPUS_MANAGER_VIEW_MODULE_DETAIL;
    model.selected = 0;
    CHECK(canopus_manager_native_init(&native, &model, &native_backend_api,
                                      &backend) == CANOPUS_UI_OK);

    /* an INSTALLED (disabled) module offers Enable, never a fake disable */
    snapshot = canopus_ui_current(&native.ui);
    node = find_event(snapshot, CANOPUS_MANAGER_EVENT_ENABLE);
    CHECK(node != 0);
    CHECK(find_event(snapshot, CANOPUS_MANAGER_EVENT_DISABLE) == 0);

    /* Enable is next-boot: it goes through confirmation, then dispatches */
    CHECK(dispatch_activation(&native.ui, snapshot->generation,
                                    node->key, node->event_id) == CANOPUS_UI_OK);
    CHECK(native_transport_calls == 0);
    snapshot = canopus_ui_current(&native.ui);
    node = find_event(snapshot, CANOPUS_MANAGER_EVENT_CONFIRM);
    CHECK(node != 0);
    CHECK(dispatch_activation(&native.ui, snapshot->generation,
                                    node->key, node->event_id) == CANOPUS_UI_OK);
    CHECK(native_transport_calls == 1);
    CHECK(native_transport_command == CANOPUS_CMD_ENABLE);
}

struct native_refresh_sink {
    uint32_t calls;
};

static int32_t native_refresh_sink_fn(void *cookie)
{
    struct native_refresh_sink *sink = (struct native_refresh_sink *)cookie;
    sink->calls++;
    return CANOPUS_UI_OK;
}

TEST(manager_native_refreshes_model_after_operation)
{
    struct canopus_manager_model_v1 model;
    struct canopus_manager_module_v1 module;
    struct canopus_manager_native_v1 native;
    struct manager_native_backend backend;
    struct native_refresh_sink sink;
    const struct canopus_ui_snapshot_v1 *snapshot;
    const struct canopus_ui_node_v1 *node;

    native_transport_calls = 0;
    canopus_memset(&backend, 0, sizeof(backend));
    canopus_memset(&sink, 0, sizeof(sink));
    canopus_manager_init(&model, native_transport, 0);
    canopus_memset(&module, 0, sizeof(module));
    canopus_buf_copy(module.module_id, sizeof(module.module_id), "mod.hello");
    module.lifecycle_class = CANOPUS_LIFECYCLE_REMOVABLE;
    module.state = CANOPUS_STATE_ACTIVE;
    module.version = 7;
    CHECK(canopus_manager_upsert_module(&model, &module) == 0);
    model.view = CANOPUS_MANAGER_VIEW_MODULE_DETAIL;
    model.selected = 0;
    CHECK(canopus_manager_native_init(&native, &model, &native_backend_api,
                                      &backend) == CANOPUS_UI_OK);
    canopus_manager_native_set_refresh(&native, native_refresh_sink_fn, &sink);

    /* disable -> confirm -> the model is re-read before the re-render, so
     * the page reflects the committed disabled-next-boot state */
    snapshot = canopus_ui_current(&native.ui);
    node = find_event(snapshot, CANOPUS_MANAGER_EVENT_DISABLE);
    CHECK(node != 0);
    CHECK(dispatch_activation(&native.ui, snapshot->generation,
                                    node->key, node->event_id) == CANOPUS_UI_OK);
    snapshot = canopus_ui_current(&native.ui);
    node = find_event(snapshot, CANOPUS_MANAGER_EVENT_CONFIRM);
    CHECK(node != 0);
    CHECK(dispatch_activation(&native.ui, snapshot->generation,
                                    node->key, node->event_id) == CANOPUS_UI_OK);
    CHECK(native_transport_command == CANOPUS_CMD_DISABLE);
    CHECK(sink.calls == 1); /* refresh ran after the committed operation */
}

struct native_route_sink {
    uint32_t last_route;
    uint32_t calls;
};

static int32_t native_route_sink_fn(void *cookie,
                                    struct canopus_manager_native_v1 *native,
                                    uint32_t route)
{
    struct native_route_sink *sink = (struct native_route_sink *)cookie;
    (void)native;
    sink->calls++;
    sink->last_route = route;
    return CANOPUS_UI_OK;
}

TEST(manager_native_shows_safe_mode_state_without_a_way_in_and_enforces_it)
{
    struct canopus_manager_model_v1 model;
    struct canopus_manager_native_v1 native;
    struct manager_native_backend backend;
    const struct canopus_ui_snapshot_v1 *snapshot;
    const struct canopus_ui_node_v1 *install;

    canopus_memset(&backend, 0, sizeof(backend));
    canopus_manager_init(&model, native_transport, 0);
    model.safe_mode = 1u;
    model.safe_mode_reason = 2u;
    add_native_module(&model, CANOPUS_LIFECYCLE_REMOVABLE);
    model.modules[0].state = CANOPUS_STATE_INSTALLED;
    model.modules[0].activation_error = -25;
    CHECK(canopus_manager_native_init(&native, &model, &native_backend_api,
                                      &backend) == CANOPUS_UI_OK);
    CHECK(canopus_manager_native_set_stage_token(&native, "pkg-001") ==
          CANOPUS_UI_OK);
    CHECK(canopus_manager_native_render(&native) == CANOPUS_UI_OK);

    snapshot = canopus_ui_current(&native.ui);
    CHECK(find_event(snapshot, CANOPUS_MANAGER_EVENT_SAFE_MODE) == 0);
    /* The state is shown (the device may have entered it on its own) with the
     * ways out, never a control to enter it. */
    CHECK(find_primary(snapshot, "安全模式") != 0);
    CHECK(find_primary(snapshot, "模块仍已安装，本次暂不加载。") != 0);
    {
        const struct canopus_ui_node_v1 *reason = find_primary(snapshot, "原因");
        CHECK(reason != 0);
        CHECK(strcmp(snapshot->strings + reason->secondary_off, "模块连续启动失败") == 0);
    }
    CHECK(find_event(snapshot, CANOPUS_MANAGER_EVENT_EXIT_SAFE_KEEP) != 0);
    CHECK(find_event(snapshot, CANOPUS_MANAGER_EVENT_EXIT_SAFE_DISABLE) != 0);
    install = find_event(snapshot, CANOPUS_MANAGER_EVENT_INSTALL);
    CHECK(install != 0);
    CHECK((install->flags & CANOPUS_UI_NODE_FLAG_ENABLED) == 0u);
    CHECK(canopus_manager_goto(&model, CANOPUS_MANAGER_VIEW_MODULE_LIST, 0u) == 0);
    CHECK(canopus_manager_native_render(&native) == CANOPUS_UI_OK);
    snapshot = canopus_ui_current(&native.ui);
    CHECK(find_primary(snapshot, "mod.hello") != 0);
    model.safe_mode = 0u;
    CHECK(canopus_manager_native_render(&native) == CANOPUS_UI_OK);
    snapshot = canopus_ui_current(&native.ui);
    CHECK(strstr(snapshot->strings + find_primary(snapshot, "mod.hello")->secondary_off,
                  "因连续启动失败已停用") != 0);
}

TEST(manager_native_router_receives_navigation_routes)
{
    struct canopus_manager_model_v1 model;
    struct canopus_manager_native_v1 native;
    struct manager_native_backend backend;
    struct native_route_sink sink;
    const struct canopus_ui_snapshot_v1 *snapshot;
    const struct canopus_ui_node_v1 *modules;

    canopus_memset(&backend, 0, sizeof(backend));
    canopus_memset(&sink, 0, sizeof(sink));
    canopus_manager_init(&model, native_transport, 0);
    CHECK(canopus_manager_native_init(&native, &model, &native_backend_api,
                                      &backend) == CANOPUS_UI_OK);
    canopus_manager_native_set_router(&native, native_route_sink_fn, &sink);
    snapshot = canopus_ui_current(&native.ui);
    modules = find_event(snapshot, CANOPUS_MANAGER_EVENT_SHOW_MODULES);
    CHECK(modules != 0);
    CHECK(dispatch_activation(&native.ui, snapshot->generation,
                                    modules->key, modules->event_id) ==
          CANOPUS_UI_OK);
    CHECK(sink.calls == 1);
    CHECK(sink.last_route == CANOPUS_MANAGER_ROUTE_MODULES);
    CHECK(model.view == CANOPUS_MANAGER_VIEW_MODULE_LIST);
}

TEST(manager_native_router_preserves_second_module_selection)
{
    struct canopus_manager_model_v1 model;
    struct canopus_manager_native_v1 native;
    struct manager_native_backend backend;
    struct native_route_sink sink;
    struct canopus_manager_module_v1 module;
    const struct canopus_ui_snapshot_v1 *snapshot;
    const struct canopus_ui_node_v1 *second;

    canopus_memset(&backend, 0, sizeof(backend));
    canopus_memset(&sink, 0, sizeof(sink));
    canopus_manager_init(&model, native_transport, 0);
    add_native_module(&model, CANOPUS_LIFECYCLE_REMOVABLE);
    canopus_memset(&module, 0, sizeof(module));
    canopus_buf_copy(module.module_id, sizeof(module.module_id), "mod.second");
    module.lifecycle_class = CANOPUS_LIFECYCLE_RESIDENT_AFTER_ACTIVATION;
    module.state = CANOPUS_STATE_BOOT_RESIDENT;
    module.version = 9u;
    CHECK(canopus_manager_upsert_module(&model, &module) == 1);
    model.view = CANOPUS_MANAGER_VIEW_MODULE_LIST;

    CHECK(canopus_manager_native_init(&native, &model, &native_backend_api,
                                      &backend) == CANOPUS_UI_OK);
    canopus_manager_native_set_router(&native, native_route_sink_fn, &sink);
    snapshot = canopus_ui_current(&native.ui);
    second = find_event(snapshot, CANOPUS_MANAGER_EVENT_OPEN_MODULE_BASE + 1u);
    CHECK(second != 0);
    CHECK(strcmp(snapshot->strings + second->primary_off, "mod.second") == 0);
    CHECK(dispatch_activation(&native.ui, snapshot->generation,
                                    second->key, second->event_id) ==
          CANOPUS_UI_OK);
    CHECK(model.view == CANOPUS_MANAGER_VIEW_MODULE_DETAIL);
    CHECK(model.selected == 1u);
    CHECK(sink.calls == 1);
    CHECK(sink.last_route == CANOPUS_MANAGER_ROUTE_MODULE_DETAIL);
}

TEST(manager_native_detail_offers_the_module_page_only_when_it_has_one_and_runs)
{
    struct canopus_manager_model_v1 model;
    struct canopus_manager_native_v1 native;
    struct manager_native_backend backend;
    struct native_route_sink sink;
    const struct canopus_ui_snapshot_v1 *snapshot;
    const struct canopus_ui_node_v1 *node;

    canopus_memset(&backend, 0, sizeof(backend));
    canopus_memset(&sink, 0, sizeof(sink));
    canopus_manager_init(&model, native_transport, 0);
    add_native_module(&model, CANOPUS_LIFECYCLE_REMOVABLE);
    model.view = CANOPUS_MANAGER_VIEW_MODULE_DETAIL;

    /* a running module without an entry has nothing to open */
    CHECK(canopus_manager_native_init(&native, &model, &native_backend_api,
                                      &backend) == CANOPUS_UI_OK);
    CHECK(find_event(canopus_ui_current(&native.ui), CANOPUS_MANAGER_EVENT_OPEN_UI) == 0);
    CHECK(dispatch_activation(&native.ui, 1u, 1u, CANOPUS_MANAGER_EVENT_OPEN_UI) ==
          CANOPUS_UI_ERR_ARGUMENT);

    /* with an entry the row shows the module's label as its detail */
    model.modules[0].has_ui = 1u;
    canopus_buf_copy(model.modules[0].ui_label, sizeof(model.modules[0].ui_label), "设置");
    CHECK(canopus_manager_native_render(&native) == CANOPUS_UI_OK);
    snapshot = canopus_ui_current(&native.ui);
    node = find_event(snapshot, CANOPUS_MANAGER_EVENT_OPEN_UI);
    CHECK(node != 0);
    CHECK(strcmp(snapshot->strings + node->primary_off, "打开界面") == 0);
    CHECK(strcmp(snapshot->strings + node->secondary_off, "设置") == 0);

    /* choosing it routes to the module page of the selected module */
    canopus_manager_native_set_router(&native, native_route_sink_fn, &sink);
    CHECK(dispatch_activation(&native.ui, snapshot->generation, node->key,
                                    node->event_id) == CANOPUS_UI_OK);
    CHECK(sink.calls == 1);
    CHECK(sink.last_route == CANOPUS_MANAGER_ROUTE_MODULE_UI);
    CHECK(model.selected == 0u);

    /* a module that is not running offers nothing, entry or not */
    model.modules[0].state = CANOPUS_STATE_ENABLED;
    CHECK(canopus_manager_native_render(&native) == CANOPUS_UI_OK);
    CHECK(find_event(canopus_ui_current(&native.ui), CANOPUS_MANAGER_EVENT_OPEN_UI) == 0);
}

TEST(manager_native_confirmation_is_a_dialog_in_message_box_order)
{
    struct canopus_manager_model_v1 model;
    struct canopus_manager_native_v1 native;
    struct manager_native_backend backend;
    const struct canopus_ui_snapshot_v1 *snapshot;
    const struct canopus_ui_node_v1 *remove;
    uint16_t dialog = 0xFFFFu, text = 0xFFFFu, cancel = 0xFFFFu, confirm = 0xFFFFu, i;

    canopus_memset(&backend, 0, sizeof(backend));
    canopus_manager_init(&model, native_transport, 0);
    add_native_module(&model, CANOPUS_LIFECYCLE_REMOVABLE);
    model.view = CANOPUS_MANAGER_VIEW_MODULE_DETAIL;
    CHECK(canopus_manager_native_init(&native, &model, &native_backend_api,
                                      &backend) == CANOPUS_UI_OK);
    snapshot = canopus_ui_current(&native.ui);
    remove = find_event(snapshot, CANOPUS_MANAGER_EVENT_REMOVE);
    CHECK(remove != 0);
    CHECK(dispatch_activation(&native.ui, snapshot->generation, remove->key,
                                    remove->event_id) == CANOPUS_UI_OK);
    snapshot = canopus_ui_current(&native.ui);
    for (i = 0; i < snapshot->node_count; i++) {
        const struct canopus_ui_node_v1 *node = &snapshot->nodes[i];
        if (node->type == CANOPUS_UI_NODE_DIALOG) dialog = i;
        if (node->type == CANOPUS_UI_NODE_TEXT) text = i;
        if (node->event_id == CANOPUS_MANAGER_EVENT_CANCEL) cancel = i;
        if (node->event_id == CANOPUS_MANAGER_EVENT_CONFIRM) confirm = i;
    }
    /* message, then cancel, then confirm: the stock message box's left to right */
    CHECK(dialog != 0xFFFFu && text != 0xFFFFu && cancel != 0xFFFFu && confirm != 0xFFFFu);
    CHECK(dialog < text && text < cancel && cancel < confirm);
    CHECK(snapshot->nodes[cancel].parent == snapshot->nodes[dialog].key ||
          snapshot->nodes[cancel].parent == dialog);
}

TEST(manager_native_empty_module_list_is_valid)
{
    struct canopus_manager_model_v1 model;
    struct canopus_manager_native_v1 native;
    struct manager_native_backend backend;
    const struct canopus_ui_snapshot_v1 *snapshot;
    uint16_t i;
    int found = 0;

    canopus_memset(&backend, 0, sizeof(backend));
    canopus_manager_init(&model, native_transport, 0);
    model.view = CANOPUS_MANAGER_VIEW_MODULE_LIST;
    CHECK(canopus_manager_native_init(&native, &model, &native_backend_api,
                                      &backend) == CANOPUS_UI_OK);
    snapshot = canopus_ui_current(&native.ui);
    for (i = 0; i < snapshot->node_count; i++) {
        if (snapshot->nodes[i].type == CANOPUS_UI_NODE_TEXT &&
            strcmp(snapshot->strings + snapshot->nodes[i].primary_off,
                   "暂无已安装模块") == 0) {
            found = 1;
        }
    }
    CHECK(found);
    CHECK(canopus_manager_goto(&model, CANOPUS_MANAGER_VIEW_MODULE_LIST, 0) == 0);
}

static const struct test_registry manager_native_tests[] = {
    { "manager_native_renders_device_prefabs",
      manager_native_renders_device_prefabs_wrapper },
    { "manager_native_overview_surfaces_supervisor_error",
      manager_native_overview_surfaces_supervisor_error_wrapper },
    { "manager_native_surfaces_module_query_failure",
      manager_native_surfaces_module_query_failure_wrapper },
    { "manager_native_navigates_list_and_detail",
      manager_native_navigates_list_and_detail_wrapper },
    { "manager_native_detail_offers_the_module_page_only_when_it_has_one_and_runs",
      manager_native_detail_offers_the_module_page_only_when_it_has_one_and_runs_wrapper },
    { "manager_native_confirmation_is_a_dialog_in_message_box_order",
      manager_native_confirmation_is_a_dialog_in_message_box_order_wrapper },
    { "manager_native_ready_module_requires_manual_activation_confirmation",
      manager_native_ready_module_requires_manual_activation_confirmation_wrapper },
    { "manager_native_dispatches_real_model_operations",
      manager_native_dispatches_real_model_operations_wrapper },
    { "manager_native_enable_is_confirmable_and_dispatches",
      manager_native_enable_is_confirmable_and_dispatches_wrapper },
    { "manager_native_refreshes_model_after_operation",
      manager_native_refreshes_model_after_operation_wrapper },
    { "manager_native_stage_token_is_bounded_and_installable",
      manager_native_stage_token_is_bounded_and_installable_wrapper },
    { "manager_native_band10_install_scans_and_displays_result",
      manager_native_band10_install_scans_and_displays_result_wrapper },
    { "manager_native_shows_safe_mode_state_without_a_way_in_and_enforces_it",
      manager_native_shows_safe_mode_state_without_a_way_in_and_enforces_it_wrapper },
    { "manager_native_router_receives_navigation_routes",
      manager_native_router_receives_navigation_routes_wrapper },
    { "manager_native_router_preserves_second_module_selection",
      manager_native_router_preserves_second_module_selection_wrapper },
    { "manager_native_empty_module_list_is_valid",
      manager_native_empty_module_list_is_valid_wrapper },
};

int run_manager_native_tests(void)
{
    RUN_TESTS(manager_native_tests,
              sizeof(manager_native_tests) / sizeof(manager_native_tests[0]));
}
