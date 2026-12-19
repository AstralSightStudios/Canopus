/* canopus_manager_native.c — wearable Manager rendered as semantic native UI. */
#include "canopus_manager_native.h"
#include "canopus_i18n.h"
#ifndef CANOPUS_HOST
#include "canopus_supervisor.h"
#endif
#include "canopus_memory.h"
#include "canopus_runtime.h"

#define UI_KEY_ROOT                1u
#define UI_KEY_FRAMEWORK          11u
#define UI_KEY_MODULES            12u
#define UI_KEY_DEVICE_INFO        13u
#define UI_KEY_INSTALL            14u
#define UI_KEY_SYSTEM_SECTION     20u
#define UI_KEY_MANAGER            21u
#define UI_KEY_FIRMWARE           22u
#define UI_KEY_TARGET             23u
#define UI_KEY_BUILD              24u
#define UI_KEY_ACTIONS_SECTION    25u
#define UI_KEY_ERROR              26u
#define UI_KEY_PERSIST_STAGE      27u
#define UI_KEY_PERSIST_ERRNO      28u
#define UI_KEY_PERSIST_SAVES      29u
#define UI_KEY_MODULE_QUERY_ERROR 32u
#define UI_KEY_LAST_OPERATION    33u
#define UI_KEY_MODULE_SECTION     30u
#define UI_KEY_MODULE_EMPTY       31u
#define UI_KEY_SAFE_MODE          34u
#define UI_KEY_EXIT_SAFE_KEEP     35u
#define UI_KEY_EXIT_SAFE_DISABLE  36u
#define UI_KEY_SAFE_SECTION       37u
#define UI_KEY_SAFE_EXPLANATION   38u
#define UI_KEY_ALERT_SECTION      39u
#define UI_KEY_DEVICE_INFO_SECTION 40u
#define UI_KEY_MODULE_BASE       100u
#define UI_KEY_DETAIL_SECTION    200u
#define UI_KEY_DETAIL_STATE      201u
#define UI_KEY_DETAIL_CLASS      202u
#define UI_KEY_DETAIL_ERROR      204u
#define UI_KEY_DETAIL_ROLLBACK   211u
#define UI_KEY_DETAIL_ENABLE     212u
#define UI_KEY_DETAIL_DISABLE    213u
#define UI_KEY_DETAIL_REMOVE     214u
#define UI_KEY_DETAIL_ACTIVATE   215u
#define UI_KEY_DETAIL_OPEN_UI    216u
#define UI_KEY_CONFIRM_SECTION   300u
#define UI_KEY_CONFIRM_MESSAGE   301u
#define UI_KEY_CONFIRM_ACCEPT    302u
#define UI_KEY_CONFIRM_CANCEL    303u

static uint32_t bounded_len(const char *value, uint32_t cap)
{
    uint32_t len = 0;
    if (value == 0) {
        return 0;
    }
    while (len < cap && value[len] != '\0') {
        len++;
    }
    return len;
}

/* Styling and the message-box component are optional: a target backend that
 * cannot render them declares no capability and the tree stays plain, so the
 * whole page is not rejected for a role the firmware has no API for. */
static int native_supports(const struct canopus_manager_native_v1 *native,
                           uint32_t cap)
{
    if (native == 0 || native->ui.backend == 0) {
        return 0;
    }
    return (native->ui.backend->capabilities & cap) != 0u;
}

static int stage_token_ok(const char *token, uint32_t len)
{
    uint32_t i;
    if (len == 0u || token[0] == '.' || token[0] == '-' ||
        token[len - 1u] == '.' || token[len - 1u] == '-') {
        return 0;
    }
    for (i = 0; i < len; i++) {
        char ch = token[i];
        if (!((ch >= 'a' && ch <= 'z') ||
              (ch >= 'A' && ch <= 'Z') ||
              (ch >= '0' && ch <= '9') || ch == '_' || ch == '-' ||
              ch == '.')) {
            return 0;
        }
    }
    return 1;
}

static uint32_t append_string(char *out, uint32_t used, uint32_t cap,
                              const char *value, uint32_t value_cap)
{
    uint32_t i = 0;
    if (cap == 0u || used >= cap) {
        return used;
    }
    while (i < value_cap && value != 0 && value[i] != '\0' && used + 1u < cap) {
        out[used++] = value[i++];
    }
    out[used] = '\0';
    return used;
}

static uint32_t append_u32(char *out, uint32_t used, uint32_t cap,
                           uint32_t value)
{
    char reverse[10];
    uint32_t digits = 0;
    uint32_t i;
    do {
        reverse[digits++] = (char)('0' + (value % 10u));
        value /= 10u;
    } while (value != 0u);
    for (i = 0; i < digits && used + 1u < cap; i++) {
        out[used++] = reverse[digits - i - 1u];
    }
    if (cap != 0u) {
        out[used < cap ? used : cap - 1u] = '\0';
    }
    return used;
}

static const char *manager_state_name(uint32_t locale, uint32_t state)
{
    switch (state) {
    case CANOPUS_STATE_DISCOVERED: return canopus_tr(locale, CANOPUS_STR_STATE_DISCOVERED);
    case CANOPUS_STATE_VERIFIED: return canopus_tr(locale, CANOPUS_STR_STATE_VERIFIED);
    case CANOPUS_STATE_INSTALLED: return canopus_tr(locale, CANOPUS_STR_STATE_INSTALLED);
    case CANOPUS_STATE_DISABLED: return canopus_tr(locale, CANOPUS_STR_STATE_DISABLED);
    case CANOPUS_STATE_ENABLED: return canopus_tr(locale, CANOPUS_STR_STATE_ENABLED);
    case CANOPUS_STATE_LOADING: return canopus_tr(locale, CANOPUS_STR_STATE_LOADING);
    case CANOPUS_STATE_PREPARING: return canopus_tr(locale, CANOPUS_STR_STATE_PREPARING);
    case CANOPUS_STATE_READY: return canopus_tr(locale, CANOPUS_STR_STATE_READY);
    case CANOPUS_STATE_ACTIVE: return canopus_tr(locale, CANOPUS_STR_STATE_ACTIVE);
    case CANOPUS_STATE_STOPPING: return canopus_tr(locale, CANOPUS_STR_STATE_STOPPING);
    case CANOPUS_STATE_DRAINING: return canopus_tr(locale, CANOPUS_STR_STATE_DRAINING);
    case CANOPUS_STATE_UNLOADED: return canopus_tr(locale, CANOPUS_STR_STATE_UNLOADED);
    case CANOPUS_STATE_BOOT_RESIDENT: return canopus_tr(locale, CANOPUS_STR_STATE_BOOT_RESIDENT);
    case CANOPUS_STATE_DISABLED_NEXT_BOOT: return canopus_tr(locale, CANOPUS_STR_STATE_DISABLED_NEXT_BOOT);
    case CANOPUS_STATE_FAILED: return canopus_tr(locale, CANOPUS_STR_STATE_FAILED);
    case CANOPUS_STATE_FAIL_STOP: return canopus_tr(locale, CANOPUS_STR_STATE_FAIL_STOP);
    case CANOPUS_STATE_QUARANTINED_NEXT_BOOT: return canopus_tr(locale, CANOPUS_STR_STATE_QUARANTINED_NEXT_BOOT);
    case CANOPUS_STATE_UPDATE_STAGED: return canopus_tr(locale, CANOPUS_STR_STATE_UPDATE_STAGED);
    case CANOPUS_STATE_REBOOT_REQUIRED: return canopus_tr(locale, CANOPUS_STR_STATE_REBOOT_REQUIRED);
    case CANOPUS_STATE_REMOVE_PENDING: return canopus_tr(locale, CANOPUS_STR_STATE_REMOVE_PENDING);
    default: return canopus_state_name(state);
    }
}

static const char *lifecycle_name(uint32_t locale, uint32_t lifecycle_class)
{
    switch (lifecycle_class) {
    case CANOPUS_LIFECYCLE_REMOVABLE:
        return canopus_tr(locale, CANOPUS_STR_LIFE_REMOVABLE);
    case CANOPUS_LIFECYCLE_RESIDENT_AFTER_ACTIVATION:
        return canopus_tr(locale, CANOPUS_STR_LIFE_RESIDENT_AFTER_ACT);
    case CANOPUS_LIFECYCLE_ALWAYS_RESIDENT:
        return canopus_tr(locale, CANOPUS_STR_LIFE_ALWAYS_RESIDENT);
    default:
        return canopus_tr(locale, CANOPUS_STR_LIFE_PATCH_REBOOT);
    }
}

static int module_is_active(const struct canopus_manager_module_v1 *module)
{
    return module->state == CANOPUS_STATE_ACTIVE ||
           module->state == CANOPUS_STATE_BOOT_RESIDENT;
}

static void format_overview(const struct canopus_manager_model_v1 *model,
                            char out[48])
{
    uint32_t active = 0;
    uint32_t i;
    uint32_t used = 0;
    for (i = 0; i < model->module_count; i++) {
        if (module_is_active(&model->modules[i])) {
            active++;
        }
    }
    out[0] = '\0';
    used = append_u32(out, used, 48u, model->module_count);
    used = append_string(out, used, 48u,
                         canopus_tr(model->locale, CANOPUS_STR_OVERVIEW_INSTALLED_SEP), 24u);
    used = append_u32(out, used, 48u, active);
    (void)append_string(out, used, 48u,
                        canopus_tr(model->locale, CANOPUS_STR_OVERVIEW_RUNNING_SUFFIX), 24u);
}

static void format_framework(uint32_t locale, uint32_t revision, char out[32])
{
    uint32_t used = 0;
    out[0] = '\0';
    used = append_string(out, used, 32u,
                         canopus_tr(locale, CANOPUS_STR_FRAMEWORK_PREFIX), 24u);
    (void)append_u32(out, used, 32u, revision);
}

static void format_error(uint32_t locale, int32_t code, char out[48])
{
    const char *what = canopus_tr(locale, CANOPUS_STR_ERR_GENERIC);
    uint32_t used = 0;
    if (code == -5) what = canopus_tr(locale, CANOPUS_STR_ERR_STAGE);
    else if (code == -6) what = canopus_tr(locale, CANOPUS_STR_ERR_LOAD);
    else if (code == -11) what = canopus_tr(locale, CANOPUS_STR_ERR_REG_CORRUPT);
    else if (code >= -17 && code <= -12) what = canopus_tr(locale, CANOPUS_STR_ERR_REG);
    else if (code == -18 || code == -19) what = canopus_tr(locale, CANOPUS_STR_ERR_BAD_DESC);
    else if (code == -20) what = canopus_tr(locale, CANOPUS_STR_ERR_ACTIVATE);
    else if (code == -38) what = canopus_tr(locale, CANOPUS_STR_ERR_UNSUPPORTED);
    out[0] = '\0';
    used = append_string(out, used, 48u, what, 32u);
    used = append_string(out, used, 48u, code < 0 ? " (-" : " (+", 3u);
    used = append_u32(out, used, 48u, (uint32_t)(code < 0 ? -code : code));
    (void)append_string(out, used, 48u, ")", 1u);
}

static const char *persistence_stage_name(uint32_t locale, uint32_t flags)
{
    switch (flags & 0xFFu) {
    case 0: return canopus_tr(locale, CANOPUS_STR_PERSIST_READY);
    case 1: return canopus_tr(locale, CANOPUS_STR_PERSIST_OPEN_TMP);
    case 2: return canopus_tr(locale, CANOPUS_STR_PERSIST_WRITE_TMP);
    case 3: return canopus_tr(locale, CANOPUS_STR_PERSIST_CLOSE_TMP);
    case 4: return canopus_tr(locale, CANOPUS_STR_PERSIST_VERIFY_TMP);
    case 5: return canopus_tr(locale, CANOPUS_STR_PERSIST_RENAME);
    case 6: return canopus_tr(locale, CANOPUS_STR_PERSIST_VERIFY_FINAL);
    case 7: return canopus_tr(locale, CANOPUS_STR_PERSIST_RESTORE_OPEN);
    default: return canopus_tr(locale, CANOPUS_STR_PERSIST_RESTORE_READ);
    }
}

static void format_diag_u32(uint32_t value, char out[16])
{
    out[0] = '\0';
    (void)append_u32(out, 0u, 16u, value);
}

static void format_operation_result(const struct canopus_manager_model_v1 *model,
                                    char out[48])
{
    const char *name = canopus_tr(model->locale, CANOPUS_STR_RES_UNKNOWN);
    uint32_t used = 0u;
    switch (model->pending_state) {
    case CANOPUS_RESULT_REJECTED:
        name = canopus_tr(model->locale, CANOPUS_STR_RES_REJECTED);
        break;
    case CANOPUS_RESULT_FAILED:
        name = canopus_tr(model->locale, CANOPUS_STR_RES_FAILED);
        break;
    case CANOPUS_RESULT_DISALLOWED:
        name = canopus_tr(model->locale, CANOPUS_STR_RES_DISALLOWED);
        break;
    default: break;
    }
    out[0] = '\0';
    used = append_string(out, used, 48u, name, 24u);
    used = append_string(out, used, 48u,
                         canopus_tr(model->locale, CANOPUS_STR_RES_CODE_PREFIX), 16u);
    used = append_u32(out, used, 48u, model->pending_state);
    (void)append_string(out, used, 48u, ")", 1u);
}

static const char *safe_mode_reason_name(uint32_t locale, uint32_t reason)
{
    switch (reason) {
    case 1u: return canopus_tr(locale, CANOPUS_STR_SAFE_USER);
    case 2u: return canopus_tr(locale, CANOPUS_STR_SAFE_BOOT_FAIL);
    case 3u: return canopus_tr(locale, CANOPUS_STR_SAFE_INCOMPLETE);
    case 4u: return canopus_tr(locale, CANOPUS_STR_SAFE_REG_CORRUPT);
    case 5u: return canopus_tr(locale, CANOPUS_STR_SAFE_PROTO_MISMATCH);
    default: return canopus_tr(locale, CANOPUS_STR_SAFE_UNKNOWN);
    }
}

static void format_module_detail(const struct canopus_manager_model_v1 *model,
                                 const struct canopus_manager_module_v1 *module,
                                 char out[64])
{
    uint32_t used = 0;
    uint32_t locale = model->locale;
    const char *state = model->safe_mode ? canopus_tr(locale, CANOPUS_STR_MOD_SAFE_SKIP) :
        module->activation_error == -25 ? canopus_tr(locale, CANOPUS_STR_MOD_CRASH_DISABLED) :
        module->state == CANOPUS_STATE_INSTALLED ? canopus_tr(locale, CANOPUS_STR_STATE_DISABLED) :
        manager_state_name(locale, module->state);
    out[0] = '\0';
    if (module->activation_error == -22) {
        used = append_string(out, used, 64u,
                             canopus_tr(locale, CANOPUS_STR_MOD_ROLLBACK_PREFIX), 32u);
    } else {
        used = append_string(out, used, 64u, state, 40u);
        used = append_string(out, used, 64u,
                             canopus_tr(locale, CANOPUS_STR_MOD_VERSION_SEP), 16u);
    }
    (void)append_u32(out, used, 64u, module->version);
}

__attribute__((noinline))
static int32_t append_status(struct canopus_ui_tree_v1 *tree,
                             canopus_ui_node_id key,
                             const char *label, uint32_t label_cap,
                             const char *value, uint32_t value_cap)
{
    struct canopus_ui_status_row_props_v1 props;
    props.struct_size = sizeof(props);
    props.label = label;
    props.label_len = bounded_len(label, label_cap);
    props.value = value;
    props.value_len = bounded_len(value, value_cap);
    return canopus_ui_status_row(tree, key, &props);
}

__attribute__((noinline))
static int32_t append_action(struct canopus_ui_tree_v1 *tree,
                             canopus_ui_node_id key,
                             const char *label, uint32_t label_cap,
                             const char *detail, uint32_t detail_cap,
                             uint32_t event_id, int enabled)
{
    struct canopus_ui_action_row_props_v1 props;
    props.struct_size = sizeof(props);
    props.label = label;
    props.label_len = bounded_len(label, label_cap);
    props.detail = detail;
    props.detail_len = bounded_len(detail, detail_cap);
    props.event_id = event_id;
    props.enabled = enabled ? 1u : 0u;
    return canopus_ui_action_row(tree, key, &props);
}

__attribute__((noinline))
static int32_t append_text(struct canopus_ui_tree_v1 *tree,
                           canopus_ui_node_id key, const char *text,
                           uint32_t text_cap, uint32_t style)
{
    struct canopus_ui_text_props_v1 props;
    props.struct_size = sizeof(props);
    props.text = text;
    props.text_len = bounded_len(text, text_cap);
    props.style = style;
    return canopus_ui_text(tree, key, &props);
}

__attribute__((noinline))
static int32_t append_status_s(struct canopus_ui_tree_v1 *tree,
                               canopus_ui_node_id key,
                               const char *label, const char *value)
{
    return append_status(tree, key, label, 48u, value, 64u);
}

__attribute__((noinline))
static int32_t append_action_s(struct canopus_ui_tree_v1 *tree,
                               canopus_ui_node_id key,
                               const char *label, const char *detail,
                               uint32_t event_id, int enabled)
{
    return append_action(tree, key, label, 48u, detail, 64u, event_id, enabled);
}

static uint16_t module_state_color(const struct canopus_manager_module_v1 *module)
{
    if (module_is_active(module)) {
        return CANOPUS_UI_COLOR_SUCCESS;
    }
    if (module->state == CANOPUS_STATE_FAILED ||
        module->state == CANOPUS_STATE_FAIL_STOP ||
        module->activation_error == -25) {
        return CANOPUS_UI_COLOR_DANGER;
    }
    if (module->state == CANOPUS_STATE_REBOOT_REQUIRED ||
        module->state == CANOPUS_STATE_UPDATE_STAGED ||
        module->state == CANOPUS_STATE_REMOVE_PENDING ||
        module->state == CANOPUS_STATE_DISABLED_NEXT_BOOT ||
        module->state == CANOPUS_STATE_QUARANTINED_NEXT_BOOT) {
        return CANOPUS_UI_COLOR_WARNING;
    }
    return 0u;
}

__attribute__((noinline))
static int32_t style_fg(const struct canopus_manager_native_v1 *native,
                        struct canopus_ui_tree_v1 *tree,
                        canopus_ui_node_id key, uint16_t fg_and_flags)
{
    struct canopus_ui_style_v1 style;
    if (!native_supports(native, CANOPUS_UI_CAP_STYLE) || fg_and_flags == 0u) {
        return CANOPUS_UI_OK;
    }
    canopus_memset(&style, 0, sizeof(style));
    style.corner_radius = -1;
    style.border_width = -1;
    if ((fg_and_flags & 0x8000u) != 0u) {
        style.variant = CANOPUS_UI_VARIANT_DESTRUCTIVE;
    }
    if ((fg_and_flags & 0x4000u) != 0u) {
        style.text_style = CANOPUS_UI_TEXT_WARNING;
    }
    style.foreground = (uint16_t)(fg_and_flags & 0x00FFu);
    return canopus_ui_node_set_style(tree, key, &style);
}

static int32_t render_device(struct canopus_manager_native_v1 *native,
                             struct canopus_ui_tree_v1 *tree)
{
    struct canopus_manager_model_v1 *model = native->model;
    uint32_t locale = model->locale;
    char modules[48];
    int has_pending_error;
    int has_alert;
    int32_t rc;
    format_overview(model, modules);
    has_pending_error = model->pending_op != 0u &&
        (model->pending_state == CANOPUS_RESULT_REJECTED ||
         model->pending_state == CANOPUS_RESULT_FAILED ||
         model->pending_state == CANOPUS_RESULT_DISALLOWED);
    has_alert = model->error_code != 0 || has_pending_error || model->module_query_error != 0;

    if (model->safe_mode) {
        rc = CANOPUS_UI_SECTION(tree, UI_KEY_SAFE_SECTION,
                                canopus_tr(locale, CANOPUS_STR_SEC_SAFE_MODE));
        if (rc != CANOPUS_UI_OK) return rc;
        rc = style_fg(native, tree, UI_KEY_SAFE_SECTION,
                      0x4000u | CANOPUS_UI_COLOR_WARNING);
        if (rc != CANOPUS_UI_OK) return rc;
        rc = append_status_s(tree, UI_KEY_SAFE_MODE,
                             canopus_tr(locale, CANOPUS_STR_LBL_REASON),
                             safe_mode_reason_name(locale, model->safe_mode_reason));
        if (rc != CANOPUS_UI_OK) return rc;
        rc = style_fg(native, tree, UI_KEY_SAFE_MODE, CANOPUS_UI_COLOR_WARNING);
        if (rc != CANOPUS_UI_OK) return rc;
        rc = append_text(tree, UI_KEY_SAFE_EXPLANATION,
                         canopus_tr(locale, CANOPUS_STR_TXT_SAFE_EXPLANATION), 96u, 0u);
        if (rc != CANOPUS_UI_OK) return rc;
        rc = append_action_s(tree, UI_KEY_EXIT_SAFE_KEEP,
                             canopus_tr(locale, CANOPUS_STR_ACT_EXIT_SAFE_KEEP),
                             canopus_tr(locale, CANOPUS_STR_DET_REBOOT_RESUME),
                             CANOPUS_MANAGER_EVENT_EXIT_SAFE_KEEP, 1);
        if (rc != CANOPUS_UI_OK) return rc;
        rc = append_action_s(tree, UI_KEY_EXIT_SAFE_DISABLE,
                             canopus_tr(locale, CANOPUS_STR_ACT_EXIT_SAFE_DISABLE),
                             "", CANOPUS_MANAGER_EVENT_EXIT_SAFE_DISABLE, 1);
        if (rc != CANOPUS_UI_OK) return rc;
        rc = style_fg(native, tree, UI_KEY_EXIT_SAFE_DISABLE,
                      0x8000u | CANOPUS_UI_COLOR_DANGER);
        if (rc != CANOPUS_UI_OK) return rc;
        rc = CANOPUS_UI_END(tree);
        if (rc != CANOPUS_UI_OK) return rc;
    }

    if (has_alert) {
        rc = CANOPUS_UI_SECTION(tree, UI_KEY_ALERT_SECTION,
                                canopus_tr(locale, CANOPUS_STR_SEC_ALERT));
        if (rc != CANOPUS_UI_OK) return rc;
        rc = style_fg(native, tree, UI_KEY_ALERT_SECTION,
                      0x4000u | CANOPUS_UI_COLOR_DANGER);
        if (rc != CANOPUS_UI_OK) return rc;
        if (model->error_code != 0) {
            char errtext[48];
            format_error(locale, model->error_code, errtext);
            rc = append_status_s(tree, UI_KEY_ERROR,
                                 canopus_tr(locale, CANOPUS_STR_LBL_SYS_ERROR), errtext);
            if (rc != CANOPUS_UI_OK) return rc;
            rc = style_fg(native, tree, UI_KEY_ERROR, CANOPUS_UI_COLOR_DANGER);
            if (rc != CANOPUS_UI_OK) return rc;
        }
        if (has_pending_error) {
            char operation[48];
            format_operation_result(model, operation);
            rc = append_status_s(tree, UI_KEY_LAST_OPERATION,
                                 canopus_tr(locale, CANOPUS_STR_LBL_LAST_OP), operation);
            if (rc != CANOPUS_UI_OK) return rc;
            rc = style_fg(native, tree, UI_KEY_LAST_OPERATION, CANOPUS_UI_COLOR_DANGER);
            if (rc != CANOPUS_UI_OK) return rc;
        }
        if (model->module_query_error != 0) {
            char query_error[48];
            uint32_t used = 0u;
            query_error[0] = '\0';
            used = append_string(query_error, used, sizeof(query_error),
                                 canopus_tr(locale, CANOPUS_STR_SLOT_PREFIX), 16u);
            used = append_u32(query_error, used, sizeof(query_error),
                              model->module_query_error_slot);
            used = append_string(query_error, used, sizeof(query_error),
                                 canopus_tr(locale, CANOPUS_STR_SLOT_READ_FAIL_SEP), 24u);
            used = append_u32(query_error, used, sizeof(query_error),
                              (uint32_t)(model->module_query_error < 0
                                             ? -model->module_query_error
                                             : model->module_query_error));
            (void)append_string(query_error, used, sizeof(query_error), ")", 1u);
            rc = append_status_s(tree, UI_KEY_MODULE_QUERY_ERROR,
                                 canopus_tr(locale, CANOPUS_STR_LBL_MOD_QUERY), query_error);
            if (rc != CANOPUS_UI_OK) return rc;
            rc = style_fg(native, tree, UI_KEY_MODULE_QUERY_ERROR, CANOPUS_UI_COLOR_DANGER);
            if (rc != CANOPUS_UI_OK) return rc;
        }
        rc = CANOPUS_UI_END(tree);
        if (rc != CANOPUS_UI_OK) return rc;
    }

    rc = (model->safe_mode || has_alert)
             ? CANOPUS_UI_SECTION(tree, UI_KEY_ACTIONS_SECTION,
                                  canopus_tr(locale, CANOPUS_STR_SEC_MANAGE))
             : CANOPUS_UI_SECTION(tree, UI_KEY_ACTIONS_SECTION, "");
    if (rc != CANOPUS_UI_OK) return rc;
    rc = append_action_s(tree, UI_KEY_MODULES,
                         canopus_tr(locale, CANOPUS_STR_ACT_MODULES), modules,
                         CANOPUS_MANAGER_EVENT_SHOW_MODULES, 1);
    if (rc != CANOPUS_UI_OK) return rc;
    if (native->stage_token[0] != '\0') {
        rc = append_action(tree, UI_KEY_INSTALL,
                           canopus_tr(locale, CANOPUS_STR_ACT_INSTALL_PKG), 48u,
                           native->stage_token, sizeof(native->stage_token),
                           CANOPUS_MANAGER_EVENT_INSTALL, !model->safe_mode);
        if (rc != CANOPUS_UI_OK) return rc;
    }
    rc = append_action(tree, UI_KEY_DEVICE_INFO,
                       canopus_tr(locale, CANOPUS_STR_ACT_DEVICE_INFO), 48u,
                       model->firmware_version, sizeof(model->firmware_version),
                       CANOPUS_MANAGER_EVENT_SHOW_DEVICE_INFO, 1);
    if (rc != CANOPUS_UI_OK) return rc;
    return CANOPUS_UI_END(tree);
}

static int32_t render_device_info(struct canopus_manager_native_v1 *native,
                                  struct canopus_ui_tree_v1 *tree)
{
    struct canopus_manager_model_v1 *model = native->model;
    uint32_t locale = model->locale;
    char framework[32];
    const struct {
        canopus_ui_node_id key;
        const char *label;
        const char *value;
        uint32_t cap;
    } rows[] = {
        { UI_KEY_TARGET,    canopus_tr(locale, CANOPUS_STR_LBL_TARGET),    model->target_id,        sizeof(model->target_id) },
        { UI_KEY_FIRMWARE,  canopus_tr(locale, CANOPUS_STR_LBL_FIRMWARE),  model->firmware_version, sizeof(model->firmware_version) },
        { UI_KEY_BUILD,     canopus_tr(locale, CANOPUS_STR_LBL_BUILD),     model->firmware_build,   sizeof(model->firmware_build) },
        { UI_KEY_FRAMEWORK, canopus_tr(locale, CANOPUS_STR_LBL_FRAMEWORK), framework,               sizeof(framework) },
        { UI_KEY_MANAGER,   canopus_tr(locale, CANOPUS_STR_LBL_MANAGER),
          canopus_tr(locale, CANOPUS_STR_VAL_NATIVE_ABI), 32u },
    };
    uint32_t i;
    int32_t rc;
    format_framework(locale, model->framework_revision, framework);

    rc = CANOPUS_UI_SECTION(tree, UI_KEY_DEVICE_INFO_SECTION, "");
    if (rc != CANOPUS_UI_OK) return rc;
    for (i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        rc = append_status(tree, rows[i].key, rows[i].label, 32u,
                           rows[i].value, rows[i].cap);
        if (rc != CANOPUS_UI_OK) return rc;
    }
    if (model->error_code != 0 || model->supervisor_flags != 0u) {
        char errno_text[16];
        char saves_text[16];
        uint32_t error = (model->supervisor_flags >> 8) & 0xFFFFu;
        uint32_t saves = model->supervisor_flags >> 24;
        rc = append_status_s(tree, UI_KEY_PERSIST_STAGE,
                             canopus_tr(locale, CANOPUS_STR_LBL_REGISTRY),
                             persistence_stage_name(locale, model->supervisor_flags));
        if (rc != CANOPUS_UI_OK) return rc;
        format_diag_u32(error, errno_text);
        rc = append_status_s(tree, UI_KEY_PERSIST_ERRNO,
                             canopus_tr(locale, CANOPUS_STR_LBL_FS_ERRNO), errno_text);
        if (rc != CANOPUS_UI_OK) return rc;
        format_diag_u32(saves, saves_text);
        rc = append_status_s(tree, UI_KEY_PERSIST_SAVES,
                             canopus_tr(locale, CANOPUS_STR_LBL_VERIFIED_SAVES), saves_text);
        if (rc != CANOPUS_UI_OK) return rc;
    }
    return CANOPUS_UI_END(tree);
}

static int32_t render_module_list(struct canopus_manager_native_v1 *native,
                                  struct canopus_ui_tree_v1 *tree)
{
    struct canopus_manager_model_v1 *model = native->model;
    uint32_t locale = model->locale;
    uint32_t i;
    int32_t rc;

    rc = CANOPUS_UI_SECTION(tree, UI_KEY_MODULE_SECTION, "");
    if (rc != CANOPUS_UI_OK) return rc;
    if (model->module_count == 0u) {
        rc = append_text(tree, UI_KEY_MODULE_EMPTY,
                         canopus_tr(locale, CANOPUS_STR_TXT_NO_MODULES), 48u, 0u);
        if (rc != CANOPUS_UI_OK) return rc;
    }
    for (i = 0; i < model->module_count; i++) {
        const struct canopus_manager_module_v1 *module = &model->modules[i];
        const char *label = module->module_id[0]
            ? module->module_id
            : canopus_tr(locale, CANOPUS_STR_TXT_UNNAMED_MODULE);
        uint32_t label_cap = module->module_id[0] ? sizeof(module->module_id) : 32u;
        char detail[64];
        format_module_detail(model, module, detail);
        rc = append_action(tree, UI_KEY_MODULE_BASE + i, label, label_cap,
                           detail, sizeof(detail),
                           CANOPUS_MANAGER_EVENT_OPEN_MODULE_BASE + i, 1);
        if (rc != CANOPUS_UI_OK) return rc;
        rc = style_fg(native, tree, UI_KEY_MODULE_BASE + i, module_state_color(module));
        if (rc != CANOPUS_UI_OK) return rc;
    }
    return CANOPUS_UI_END(tree);
}

static int32_t render_module_detail(struct canopus_manager_native_v1 *native,
                                    struct canopus_ui_tree_v1 *tree)
{
    struct canopus_manager_model_v1 *model = native->model;
    uint32_t locale = model->locale;
    const struct canopus_manager_module_v1 *module;
    char state[64];
    int32_t rc;
    if (model->selected >= model->module_count) {
        return CANOPUS_UI_ERR_STATE;
    }
    module = &model->modules[model->selected];
    format_module_detail(model, module, state);

    rc = CANOPUS_UI_SECTION(tree, UI_KEY_DETAIL_SECTION, "");
    if (rc != CANOPUS_UI_OK) return rc;
    rc = append_status_s(tree, UI_KEY_DETAIL_STATE,
                         canopus_tr(locale, CANOPUS_STR_LBL_STATE), state);
    if (rc != CANOPUS_UI_OK) return rc;
    rc = style_fg(native, tree, UI_KEY_DETAIL_STATE, module_state_color(module));
    if (rc != CANOPUS_UI_OK) return rc;
    rc = append_status_s(tree, UI_KEY_DETAIL_CLASS,
                         canopus_tr(locale, CANOPUS_STR_LBL_LIFECYCLE),
                         lifecycle_name(locale, module->lifecycle_class));
    if (rc != CANOPUS_UI_OK) return rc;
    if (module->activation_error != 0 && module->activation_error != -22 &&
        module->activation_error != -25) {
        char error[48];
        format_error(locale, module->activation_error, error);
        rc = append_status_s(tree, UI_KEY_DETAIL_ERROR,
                             canopus_tr(locale, CANOPUS_STR_LBL_MODULE_ERROR), error);
        if (rc != CANOPUS_UI_OK) return rc;
        rc = style_fg(native, tree, UI_KEY_DETAIL_ERROR, CANOPUS_UI_COLOR_DANGER);
        if (rc != CANOPUS_UI_OK) return rc;
    }

    if (module->has_ui && module_is_active(module)) {
        rc = append_action(tree, UI_KEY_DETAIL_OPEN_UI,
                           canopus_tr(locale, CANOPUS_STR_ACT_OPEN_UI), 32u,
                           module->ui_label, sizeof(module->ui_label),
                           CANOPUS_MANAGER_EVENT_OPEN_UI, 1);
        if (rc != CANOPUS_UI_OK) return rc;
    }
    if (canopus_manager_can_activate(model, model->selected)) {
        rc = append_action_s(tree, UI_KEY_DETAIL_ACTIVATE,
                             canopus_tr(locale, CANOPUS_STR_ACT_ACTIVATE), "",
                             CANOPUS_MANAGER_EVENT_ACTIVATE, 1);
        if (rc != CANOPUS_UI_OK) return rc;
    }
    if (canopus_manager_can_enable(model, model->selected)) {
        rc = append_action_s(tree, UI_KEY_DETAIL_ENABLE,
                             canopus_tr(locale, CANOPUS_STR_ACT_ENABLE),
                             module->lifecycle_class == CANOPUS_LIFECYCLE_PATCH_REBOOT_REQUIRED
                                 ? canopus_tr(locale, CANOPUS_STR_DET_REBOOT_EFFECTIVE)
                                 : canopus_tr(locale, CANOPUS_STR_DET_BOOT_AUTOLOAD),
                             CANOPUS_MANAGER_EVENT_ENABLE, 1);
        if (rc != CANOPUS_UI_OK) return rc;
    }
    if (canopus_manager_can_rollback(model, model->selected)) {
        rc = append_action_s(tree, UI_KEY_DETAIL_ROLLBACK,
                             canopus_tr(locale, CANOPUS_STR_ACT_ROLLBACK),
                             canopus_tr(locale, CANOPUS_STR_DET_REBOOT_ROLLBACK),
                             CANOPUS_MANAGER_EVENT_ROLLBACK, 1);
        if (rc != CANOPUS_UI_OK) return rc;
    }
    /* CAN-P0-005 revision: every lifecycle operation is next-boot. */
    if (canopus_manager_can_disable(model, model->selected)) {
        rc = append_action_s(tree, UI_KEY_DETAIL_DISABLE,
                             canopus_tr(locale, CANOPUS_STR_ACT_DISABLE),
                             module->lifecycle_class == CANOPUS_LIFECYCLE_REMOVABLE
                                 ? "" : canopus_tr(locale, CANOPUS_STR_DET_REBOOT_DISABLE),
                             CANOPUS_MANAGER_EVENT_DISABLE, 1);
        if (rc != CANOPUS_UI_OK) return rc;
    }
    if (canopus_manager_can_remove(model, model->selected)) {
        rc = append_action_s(tree, UI_KEY_DETAIL_REMOVE,
                             canopus_tr(locale, CANOPUS_STR_ACT_REMOVE), "",
                             CANOPUS_MANAGER_EVENT_REMOVE, 1);
        if (rc != CANOPUS_UI_OK) return rc;
        rc = style_fg(native, tree, UI_KEY_DETAIL_REMOVE,
                      0x8000u | CANOPUS_UI_COLOR_DANGER);
        if (rc != CANOPUS_UI_OK) return rc;
    }
    return CANOPUS_UI_END(tree);
}

static const char *confirmation_message(uint32_t locale, uint32_t event_id)
{
    switch (event_id) {
    case CANOPUS_MANAGER_EVENT_ACTIVATE:
        return canopus_tr(locale, CANOPUS_STR_MSG_ACTIVATE);
    case CANOPUS_MANAGER_EVENT_INSTALL:
        return canopus_tr(locale, CANOPUS_STR_MSG_INSTALL);
    case CANOPUS_MANAGER_EVENT_ENABLE:
        return canopus_tr(locale, CANOPUS_STR_MSG_ENABLE);
    case CANOPUS_MANAGER_EVENT_DISABLE:
        return canopus_tr(locale, CANOPUS_STR_MSG_DISABLE);
    case CANOPUS_MANAGER_EVENT_ROLLBACK:
        return canopus_tr(locale, CANOPUS_STR_MSG_ROLLBACK);
    case CANOPUS_MANAGER_EVENT_REMOVE:
        return canopus_tr(locale, CANOPUS_STR_MSG_REMOVE);
    case CANOPUS_MANAGER_EVENT_EXIT_SAFE_KEEP:
        return canopus_tr(locale, CANOPUS_STR_MSG_EXIT_SAFE_KEEP);
    case CANOPUS_MANAGER_EVENT_EXIT_SAFE_DISABLE:
        return canopus_tr(locale, CANOPUS_STR_MSG_EXIT_SAFE_DISABLE);
    default:
        return canopus_tr(locale, CANOPUS_STR_MSG_DEFAULT);
    }
}

static int32_t render_confirmation(struct canopus_manager_native_v1 *native,
                                   struct canopus_ui_tree_v1 *tree)
{
    uint32_t locale = native->model->locale;
    const char *message = confirmation_message(locale, native->confirm_event);
    int destructive = native->confirm_event == CANOPUS_MANAGER_EVENT_REMOVE ||
                      native->confirm_event == CANOPUS_MANAGER_EVENT_EXIT_SAFE_DISABLE;
    int32_t rc;
    /* A dialog: the message, then the buttons in message-box order (cancel,
     * confirm). Where the backend has no message box they are ordinary rows. */
    if (native_supports(native, CANOPUS_UI_CAP_EXTENDED_COMPONENTS)) {
        rc = CANOPUS_UI_COMPONENT(tree, UI_KEY_CONFIRM_SECTION,
                                  CANOPUS_UI_NODE_DIALOG,
                                  canopus_tr(locale, CANOPUS_STR_DLG_CONFIRM_OP),
                                  "", 0u, CANOPUS_UI_NODE_FLAG_VISIBLE);
    } else {
        rc = CANOPUS_UI_SECTION(tree, UI_KEY_CONFIRM_SECTION, "");
    }
    if (rc != CANOPUS_UI_OK) return rc;
    rc = append_text(tree, UI_KEY_CONFIRM_MESSAGE, message, 128u,
                     native_supports(native, CANOPUS_UI_CAP_STYLE)
                         ? CANOPUS_UI_TEXT_DESCRIPTION : CANOPUS_UI_TEXT_BODY);
    if (rc != CANOPUS_UI_OK) return rc;
    rc = append_action_s(tree, UI_KEY_CONFIRM_CANCEL,
                         canopus_tr(locale, CANOPUS_STR_BTN_CANCEL), "",
                         CANOPUS_MANAGER_EVENT_CANCEL, 1);
    if (rc != CANOPUS_UI_OK) return rc;
    rc = append_action_s(tree, UI_KEY_CONFIRM_ACCEPT,
                         canopus_tr(locale, CANOPUS_STR_BTN_CONFIRM), "",
                         CANOPUS_MANAGER_EVENT_CONFIRM, 1);
    if (rc != CANOPUS_UI_OK) return rc;
    if (destructive) {
        rc = style_fg(native, tree, UI_KEY_CONFIRM_ACCEPT,
                      0x8000u | CANOPUS_UI_COLOR_DANGER);
        if (rc != CANOPUS_UI_OK) return rc;
    }
    return CANOPUS_UI_END(tree);
}

int32_t canopus_manager_native_render(struct canopus_manager_native_v1 *native)
{
    struct canopus_ui_navigation_page_props_v1 page;
    struct canopus_ui_style_v1 title_style;
    struct canopus_ui_tree_v1 *tree = 0;
    const char *title = "Canopus";
    uint32_t title_cap = 32u;
    uint32_t locale;
    int32_t rc;
    if (native == 0 || native->model == 0) {
        return CANOPUS_UI_ERR_ARGUMENT;
    }
    locale = native->model->locale;
#ifndef CANOPUS_HOST
    (void)canopus_i18n_load(locale, &canopus_supervisor_get()->catalog_io);
#endif
    if (native->confirm_event != 0u) {
        title = canopus_tr(locale, CANOPUS_STR_TITLE_CONFIRM);
    } else if (native->model->view == CANOPUS_MANAGER_VIEW_MODULE_LIST) {
        title = canopus_tr(locale, CANOPUS_STR_TITLE_MODULES);
    } else if (native->model->view == CANOPUS_MANAGER_VIEW_DEVICE_INFO) {
        title = canopus_tr(locale, CANOPUS_STR_TITLE_DEVICE_INFO);
    } else if (native->model->view == CANOPUS_MANAGER_VIEW_MODULE_DETAIL &&
               native->model->selected < native->model->module_count) {
        title = native->model->modules[native->model->selected].module_id;
        title_cap = sizeof(native->model->modules[0].module_id);
    }
    rc = canopus_ui_tree_begin(&native->ui, &tree);
    if (rc != CANOPUS_UI_OK) {
        return rc;
    }
    page.struct_size = sizeof(page);
    page.title = title;
    page.title_len = bounded_len(title, title_cap);
    rc = canopus_ui_navigation_page(tree, UI_KEY_ROOT, &page);
    if (rc == CANOPUS_UI_OK && native_supports(native, CANOPUS_UI_CAP_STYLE)) {
        canopus_memset(&title_style, 0, sizeof(title_style));
        title_style.text_style = CANOPUS_UI_TEXT_TITLE;
        title_style.corner_radius = -1;
        title_style.border_width = -1;
        rc = canopus_ui_node_set_style(tree, UI_KEY_ROOT, &title_style);
    }
    if (rc == CANOPUS_UI_OK) {
        if (native->confirm_event != 0u) {
            rc = render_confirmation(native, tree);
        } else {
            switch (native->model->view) {
            case CANOPUS_MANAGER_VIEW_DEVICE:
                rc = render_device(native, tree);
                break;
            case CANOPUS_MANAGER_VIEW_MODULE_LIST:
                rc = render_module_list(native, tree);
                break;
            case CANOPUS_MANAGER_VIEW_MODULE_DETAIL:
                rc = render_module_detail(native, tree);
                break;
            case CANOPUS_MANAGER_VIEW_DEVICE_INFO:
                rc = render_device_info(native, tree);
                break;
            default:
                rc = CANOPUS_UI_ERR_STATE;
                break;
            }
        }
    }
    if (rc == CANOPUS_UI_OK) {
        rc = CANOPUS_UI_END(tree);
    }
    if (rc == CANOPUS_UI_OK) {
        return canopus_ui_tree_commit(tree);
    }
    canopus_ui_tree_abort(tree);
    return rc;
}

static uint32_t execute_event(struct canopus_manager_native_v1 *native,
                              uint32_t event_id)
{
    struct canopus_manager_model_v1 *model = native->model;
    switch (event_id) {
    case CANOPUS_MANAGER_EVENT_ACTIVATE:
        return canopus_manager_op_activate(model, model->selected);
    case CANOPUS_MANAGER_EVENT_INSTALL:
        if (native->stage_token[0] == '\0') return CANOPUS_RESULT_DISALLOWED;
        return canopus_manager_op_install(model, native->stage_token);
    case CANOPUS_MANAGER_EVENT_ENABLE:
        return canopus_manager_op_enable(model, model->selected);
    case CANOPUS_MANAGER_EVENT_DISABLE:
        return canopus_manager_op_disable(model, model->selected);
    case CANOPUS_MANAGER_EVENT_ROLLBACK:
        return canopus_manager_op_rollback(model, model->selected);
    case CANOPUS_MANAGER_EVENT_REMOVE:
        return canopus_manager_op_remove(model, model->selected);
    case CANOPUS_MANAGER_EVENT_EXIT_SAFE_KEEP:
        return canopus_manager_op_exit_safe_mode(model, 0u);
    case CANOPUS_MANAGER_EVENT_EXIT_SAFE_DISABLE:
        return canopus_manager_op_exit_safe_mode(model, 1u);
    default:
        return CANOPUS_RESULT_FAILED;
    }
}

static int event_needs_confirmation(uint32_t event_id)
{
    return event_id == CANOPUS_MANAGER_EVENT_ACTIVATE ||
           event_id == CANOPUS_MANAGER_EVENT_INSTALL ||
           event_id == CANOPUS_MANAGER_EVENT_ENABLE ||
           event_id == CANOPUS_MANAGER_EVENT_DISABLE ||
           event_id == CANOPUS_MANAGER_EVENT_ROLLBACK ||
           event_id == CANOPUS_MANAGER_EVENT_REMOVE ||
           event_id == CANOPUS_MANAGER_EVENT_EXIT_SAFE_KEEP ||
           event_id == CANOPUS_MANAGER_EVENT_EXIT_SAFE_DISABLE;
}

static int32_t refresh_model(struct canopus_manager_native_v1 *native)
{
    if (native->refresh == 0) {
        return CANOPUS_UI_OK;
    }
    return native->refresh(native->refresh_cookie);
}

static int32_t route_or_render(struct canopus_manager_native_v1 *native,
                               uint32_t route)
{
    if (native->route != 0) {
        if (route == 0u) {
            return CANOPUS_UI_ERR_STATE;
        }
        return native->route(native->route_cookie, native, route);
    }
    return canopus_manager_native_render(native);
}

static int32_t manager_event(void *cookie,
                             const struct canopus_ui_event_v1 *event)
{
    struct canopus_manager_native_v1 *native =
        (struct canopus_manager_native_v1 *)cookie;
    struct canopus_manager_model_v1 *model;
    uint32_t index;
    uint32_t event_id;
    if (event == 0) return CANOPUS_UI_ERR_ARGUMENT;
    if (event->type != CANOPUS_UI_EVENT_ACTIVATE &&
        event->type != CANOPUS_UI_EVENT_VALUE_CHANGED) return CANOPUS_UI_OK;
    event_id = event->event_id;
    if (native == 0 || native->model == 0) {
        return CANOPUS_UI_ERR_ARGUMENT;
    }
    model = native->model;
    if (event_id >= CANOPUS_MANAGER_EVENT_OPEN_MODULE_BASE &&
        event_id < CANOPUS_MANAGER_EVENT_OPEN_MODULE_BASE +
                   CANOPUS_MANAGER_MAX_MODULES) {
        index = event_id - CANOPUS_MANAGER_EVENT_OPEN_MODULE_BASE;
        if (canopus_manager_goto(model, CANOPUS_MANAGER_VIEW_MODULE_DETAIL,
                                 index) != 0) {
            return CANOPUS_UI_ERR_ARGUMENT;
        }
        return route_or_render(native, CANOPUS_MANAGER_ROUTE_MODULE_DETAIL);
    }
    switch (event_id) {
    case CANOPUS_MANAGER_EVENT_SHOW_DEVICE:
        native->confirm_event = 0u;
        if (canopus_manager_goto(model, CANOPUS_MANAGER_VIEW_DEVICE, 0) != 0)
            return CANOPUS_UI_ERR_STATE;
        return route_or_render(native, CANOPUS_MANAGER_ROUTE_OVERVIEW);
    case CANOPUS_MANAGER_EVENT_SHOW_MODULES:
        native->confirm_event = 0u;
        if (canopus_manager_goto(model, CANOPUS_MANAGER_VIEW_MODULE_LIST, 0) != 0)
            return CANOPUS_UI_ERR_STATE;
        return route_or_render(native, CANOPUS_MANAGER_ROUTE_MODULES);
    case CANOPUS_MANAGER_EVENT_SHOW_DEVICE_INFO:
        native->confirm_event = 0u;
        if (canopus_manager_goto(model, CANOPUS_MANAGER_VIEW_DEVICE_INFO, 0) != 0)
            return CANOPUS_UI_ERR_STATE;
        return route_or_render(native, CANOPUS_MANAGER_ROUTE_DEVICE_INFO);
    case CANOPUS_MANAGER_EVENT_OPEN_UI:
        if (model->selected >= model->module_count ||
            !model->modules[model->selected].has_ui) {
            return CANOPUS_UI_ERR_STATE;
        }
        return route_or_render(native, CANOPUS_MANAGER_ROUTE_MODULE_UI);
    case CANOPUS_MANAGER_EVENT_CANCEL:
        if (native->confirm_event == 0u) return CANOPUS_UI_ERR_STATE;
        native->confirm_event = 0u;
        if (canopus_manager_goto(model, native->confirm_return_view,
                                 model->selected) != 0)
            return CANOPUS_UI_ERR_STATE;
        return canopus_manager_native_render(native);
    case CANOPUS_MANAGER_EVENT_CONFIRM:
        if (native->confirm_event == 0u) return CANOPUS_UI_ERR_STATE;
        event_id = native->confirm_event;
        native->confirm_event = 0u;
        (void)execute_event(native, event_id);
        /* Re-read the device model so the page reflects the committed state
         * (e.g. enabled/disabled-next-boot) instead of the stale snapshot. */
        (void)refresh_model(native);
        if (canopus_manager_goto(model, native->confirm_return_view,
                                 model->selected) != 0)
            return CANOPUS_UI_ERR_STATE;
        return canopus_manager_native_render(native);
    case CANOPUS_MANAGER_EVENT_INSTALL:
        if (native->stage_token[0] == '\0') return CANOPUS_UI_ERR_DISABLED;
        /* fall through */
    case CANOPUS_MANAGER_EVENT_ACTIVATE:
    case CANOPUS_MANAGER_EVENT_ENABLE:
    case CANOPUS_MANAGER_EVENT_DISABLE:
    case CANOPUS_MANAGER_EVENT_ROLLBACK:
    case CANOPUS_MANAGER_EVENT_REMOVE:
    case CANOPUS_MANAGER_EVENT_EXIT_SAFE_KEEP:
    case CANOPUS_MANAGER_EVENT_EXIT_SAFE_DISABLE:
        native->confirm_return_view = model->view;
        native->confirm_event = event_id;
        return canopus_manager_native_render(native);
    default:
        if (!event_needs_confirmation(event_id)) {
            return CANOPUS_UI_ERR_ARGUMENT;
        }
        break;
    }
    return canopus_manager_native_render(native);
}

int32_t canopus_manager_native_init(
    struct canopus_manager_native_v1 *native,
    struct canopus_manager_model_v1 *model,
    const struct canopus_ui_backend_v1 *backend,
    void *backend_cookie)
{
    int32_t rc;
    if (native == 0 || model == 0) {
        return CANOPUS_UI_ERR_ARGUMENT;
    }
    canopus_memset(native, 0, sizeof(*native));
    native->model = model;
    rc = canopus_ui_context_init(&native->ui, backend, backend_cookie,
                                 manager_event, native);
    if (rc != CANOPUS_UI_OK) {
        native->model = 0;
        return rc;
    }
    return canopus_manager_native_render(native);
}

void canopus_manager_native_set_router(
    struct canopus_manager_native_v1 *native,
    canopus_manager_native_route_v1 route,
    void *route_cookie)
{
    if (native == 0) {
        return;
    }
    native->route = route;
    native->route_cookie = route_cookie;
}

void canopus_manager_native_set_refresh(
    struct canopus_manager_native_v1 *native,
    canopus_manager_native_refresh_v1 refresh,
    void *refresh_cookie)
{
    if (native == 0) {
        return;
    }
    native->refresh = refresh;
    native->refresh_cookie = refresh_cookie;
}

int32_t canopus_manager_native_set_stage_token(
    struct canopus_manager_native_v1 *native, const char *token)
{
    uint32_t len;
    if (native == 0) {
        return CANOPUS_UI_ERR_ARGUMENT;
    }
    if (token == 0) {
        native->stage_token[0] = '\0';
        return CANOPUS_UI_OK;
    }
    len = bounded_len(token, sizeof(native->stage_token));
    if (len >= sizeof(native->stage_token) || !stage_token_ok(token, len)) {
        return CANOPUS_UI_ERR_ARGUMENT;
    }
    canopus_memcpy(native->stage_token, token, len);
    native->stage_token[len] = '\0';
    return CANOPUS_UI_OK;
}
