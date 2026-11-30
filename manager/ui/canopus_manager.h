/*
 * canopus_manager.h — Manager UI model, pages and operations (CAN-UI-001..004).
 *
 * Host-testable view/controller layer for the device Manager:
 *   - device page   (identity / target / framework / firmware metadata)
 *   - module list   (id + lifecycle state, one line each)
 *   - module detail (lifecycle, class, capability, risk, the
 *                    operations that are ACTUALLY available for that class)
 *
 * Operations go through the versioned supervisor protocol (canopus_protocol)
 * over a caller-supplied transport. Operation availability is lifecycle-
 * aware: a resident/always/patch module has NO unload path, so the UI never
 * offers a fake disable/remove for it — only next-boot/reboot semantics
 * (CAN-UI-004).
 */
#ifndef CANOPUS_MANAGER_H
#define CANOPUS_MANAGER_H

#include <stdint.h>
#include "canopus_abi.h"
#include "canopus_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CANOPUS_MANAGER_MAX_MODULES 16u
#define CANOPUS_MANAGER_MODULE_ID_MAX 32u
#define CANOPUS_MANAGER_UI_LABEL_MAX 24u

/* Views. */
enum canopus_manager_view {
    CANOPUS_MANAGER_VIEW_DEVICE = 1,
    CANOPUS_MANAGER_VIEW_MODULE_LIST,
    CANOPUS_MANAGER_VIEW_MODULE_DETAIL,
    CANOPUS_MANAGER_VIEW_DEVICE_INFO,
};

/* Risk labels for the module detail page. */
enum canopus_manager_risk {
    CANOPUS_MANAGER_RISK_HARMLESS = 0,
    CANOPUS_MANAGER_RISK_MODERATE,
    CANOPUS_MANAGER_RISK_RESIDENT_CRITICAL,
};

struct canopus_manager_module_v1 {
    char module_id[CANOPUS_MANAGER_MODULE_ID_MAX];
    uint32_t lifecycle_class; /* CANOPUS_LIFECYCLE_* */
    uint32_t state;           /* CANOPUS_STATE_* */
    uint32_t flags;           /* CANOPUS_FLAG_* */
    uint32_t version;
    uint32_t risk;
    uint32_t has_previous;    /* rollback target exists */
    int32_t activation_error;
    uint32_t slot;            /* Supervisor slot, for the module's own UI page */
    uint32_t has_ui;          /* the module registered a UI page entry */
    char ui_label[CANOPUS_MANAGER_UI_LABEL_MAX];
};

struct canopus_manager_model_v1 {
    /* device identity (from QUERY_DEVICE) */
    char target_id[CANOPUS_MANAGER_MODULE_ID_MAX];
    char firmware_version[16];
    char firmware_build[48];
    uint32_t framework_revision;

    struct canopus_manager_module_v1 modules[CANOPUS_MANAGER_MAX_MODULES];
    uint32_t module_count;
    uint32_t selected;        /* index into modules */
    uint32_t view;            /* canopus_manager_view */
    uint32_t safe_mode;       /* 1 = safe mode requested/active */
    uint32_t safe_mode_reason;
    /* Last supervisor error_code (CANOPUS_SUP_ERR_*), negative on failure.
     * A non-zero value is surfaced on the overview so a silently-failed
     * registry save/restore or package stage is visible, not just a returned
     * REBOOT_REQUIRED with no durable state change. */
    int32_t  error_code;
    uint32_t supervisor_flags; /* persistence stage/errno/save-count diagnostics */
    int32_t module_query_error;
    uint32_t module_query_error_slot;
    uint32_t reported_module_count;

    uint32_t pending_op;      /* last canopus_command issued, 0 = none */
    uint32_t pending_state;   /* CANOPUS_RESULT_* of pending_op */
    /* CAN-P1-002: the client's monotonic request-id source. Starts at 1,
     * increments on every command, never 0, wraps without reusing 0. */
    uint32_t next_request_id;

    /* transport: send a request envelope plus an opaque payload (may be
     * NULL when payload_size == 0) and await a response. Return 0 on
     * success, -1 on transport failure. */
    int (*transport)(const struct canopus_proto_request_v1 *req,
                     const void *payload,
                     struct canopus_proto_response_v1 *resp, void *cookie);
    void *transport_cookie;
};

/* ---- model ------------------------------------------------------ */

/* Zeroes the model; caller supplies transport. */
void canopus_manager_init(struct canopus_manager_model_v1 *m,
                          int (*transport)(const struct canopus_proto_request_v1 *,
                                           const void *,
                                           struct canopus_proto_response_v1 *,
                                           void *),
                          void *cookie);
/* Sets device identity fields. */
void canopus_manager_set_identity(struct canopus_manager_model_v1 *m,
                                  const char *target_id,
                                  const char *fw_version,
                                  const char *fw_build,
                                  uint32_t framework_revision);
/* Adds/replaces a module record by id. Returns index or -1 when full. */
int canopus_manager_upsert_module(struct canopus_manager_model_v1 *m,
                                  const struct canopus_manager_module_v1 *mod);
/* Navigation. Returns 0 on success. */
int canopus_manager_goto(struct canopus_manager_model_v1 *m, uint32_t view,
                         uint32_t selected);

/* ---- pages (render into a caller buffer; return 0 on success) ---- */

int canopus_manager_render_device(const struct canopus_manager_model_v1 *m,
                                  char *out, uint32_t cap);
int canopus_manager_render_module_list(const struct canopus_manager_model_v1 *m,
                                       char *out, uint32_t cap);
int canopus_manager_render_module_detail(const struct canopus_manager_model_v1 *m,
                                         char *out, uint32_t cap);

/* ---- operations ------------------------------------------------- */
/* Each op returns a CANOPUS_RESULT_* state. DISALLOWED means the module's
 * lifecycle class forbids the operation for this module. The operation is
 * only sent over the transport when it is allowed. */

uint32_t canopus_manager_op_install(struct canopus_manager_model_v1 *m,
                                    const char *package_ref);
/* Discover completed native staging pairs in the Canopus inbox. */
uint32_t canopus_manager_op_scan(struct canopus_manager_model_v1 *m);
uint32_t canopus_manager_op_activate(struct canopus_manager_model_v1 *m,
                                     uint32_t index);
uint32_t canopus_manager_op_enable(struct canopus_manager_model_v1 *m,
                                   uint32_t index);
uint32_t canopus_manager_op_disable(struct canopus_manager_model_v1 *m,
                                    uint32_t index);
uint32_t canopus_manager_op_remove(struct canopus_manager_model_v1 *m,
                                   uint32_t index);
uint32_t canopus_manager_op_rollback(struct canopus_manager_model_v1 *m,
                                     uint32_t index);
uint32_t canopus_manager_op_safe_mode(struct canopus_manager_model_v1 *m);
/* Leaves safe mode at the next boot. `action` is a canopus_safe_exit_action
 * (0 keep the modules, 1 disable them all, 2 roll them all back). The model
 * stays in safe mode: nothing changes until the device restarts. */
uint32_t canopus_manager_op_exit_safe_mode(struct canopus_manager_model_v1 *m,
                                           uint32_t action);

/* ---- availability helpers (for the detail page) ------------------ */
/* Returns non-zero when the operation is available for the module. */
int canopus_manager_can_activate(const struct canopus_manager_model_v1 *m,
                                 uint32_t index);
int canopus_manager_can_enable(const struct canopus_manager_model_v1 *m,
                               uint32_t index);
int canopus_manager_can_disable(const struct canopus_manager_model_v1 *m,
                                uint32_t index);
int canopus_manager_can_remove(const struct canopus_manager_model_v1 *m,
                               uint32_t index);
int canopus_manager_can_rollback(const struct canopus_manager_model_v1 *m,
                                 uint32_t index);

#ifdef __cplusplus
}
#endif

#endif /* CANOPUS_MANAGER_H */
