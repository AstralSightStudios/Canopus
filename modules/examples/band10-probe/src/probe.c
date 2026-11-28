/* probe - Canopus service probe module.
 *
 * Reports which Supervisor service groups this target actually provides and
 * exercises the low-risk ones. The report is written to a file the installer
 * diagnostics page prints, so a bring-up test needs no host tooling.
 */
#include "canopus_module_entry.h"

#define PROBE_VERSION "0.1.2"
#define PROBE_REPORT_PATH "probe.log"
#define PROBE_TEST_PATH "probe.tmp"
#define PROBE_REPORT_MAX 384u

static char s_report[PROBE_REPORT_MAX];
static uint32_t s_used;

static void p_char(char c)
{
    if (s_used + 1u < PROBE_REPORT_MAX) s_report[s_used++] = c;
}

static void p_text(const char *text)
{
    while (text != 0 && *text != '\0') p_char(*text++);
}

static void p_int(int32_t value)
{
    char digits[12];
    uint32_t n = 0u;
    uint32_t v;
    if (value < 0) {
        p_char('-');
        v = (uint32_t)(-(value + 1)) + 1u;
    } else {
        v = (uint32_t)value;
    }
    do {
        digits[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    } while (v != 0u);
    while (n > 0u) p_char(digits[--n]);
}

static void p_u32(uint32_t value) { p_int((int32_t)value); }
static void p_kv(const char *key, int32_t value) { p_text(key); p_char('='); p_int(value); }
static void p_nl(void) { p_char('\n'); }

static void p_versions(const struct canopus_context_v1 *ctx)
{
    uint32_t g;
    p_text("v=");
    for (g = 0u; g < CANOPUS_SVC_GROUP_COUNT; g++) {
        uint32_t version = ctx->services != 0 ? ctx->services->group_version[g] : 0u;
        if (g != 0u) p_char(',');
        p_u32(version);
    }
    p_nl();
}

static int32_t on_prepare(const struct canopus_context_v1 *ctx) { (void)ctx; return 0; }

static int32_t on_activate(const struct canopus_context_v1 *ctx)
{
    int32_t rc = CANOPUS_SVC_ERR_UNSUPPORTED;
    char text[CANOPUS_KV_VAL_MAX];
    if (ctx == 0 || ctx->services == 0) return 0;
    s_used = 0u;
    p_text("probe " PROBE_VERSION);
    p_nl();
    p_versions(ctx);

    /* log */
    p_kv("log", ctx->log != 0 && ctx->log->info != 0 ? 1 : 0);
    if (ctx->log != 0 && ctx->log->info != 0) ctx->log->info(ctx, "probe active");
    p_nl();

    /* A private relative path lets the FS service create the module directory. */
    if (ctx->fs != 0 && ctx->fs->write_all != 0) {
        rc = ctx->fs->write_all(ctx, PROBE_TEST_PATH, "x", 1u);
        p_kv("fsw", rc);
        if (rc == 1 && ctx->fs->read_all != 0) {
            text[0] = 0;
            p_kv("fsr", ctx->fs->read_all(ctx, PROBE_TEST_PATH, text, 8u));
        }
        if (ctx->fs->remove != 0) (void)ctx->fs->remove(ctx, PROBE_TEST_PATH);
    } else {
        p_kv("fsw", rc);
    }
    p_nl();

    /* kv */
    p_kv("kvs", ctx->kv != 0 && ctx->kv->set_int != 0
        ? ctx->kv->set_int(ctx, "probe", 42) : (int32_t)CANOPUS_SVC_ERR_UNSUPPORTED);
    p_kv("kvg", ctx->kv != 0 && ctx->kv->get_int != 0
        ? ctx->kv->get_int(ctx, "probe", 0) : (int32_t)CANOPUS_SVC_ERR_UNSUPPORTED);
    p_kv("kvss", ctx->kv != 0 && ctx->kv->set_string != 0
        ? ctx->kv->set_string(ctx, "probe_s", "1") : (int32_t)CANOPUS_SVC_ERR_UNSUPPORTED);
    p_nl();

    /* mem */
    if (ctx->mem != 0 && ctx->mem->alloc != 0 && ctx->mem->free != 0) {
        void *block = ctx->mem->alloc(ctx, 16u);
        p_kv("mem", block != 0 ? 0 : (int32_t)CANOPUS_SVC_ERR_NOMEM);
        if (block != 0) ctx->mem->free(ctx, block);
    } else {
        p_kv("mem", CANOPUS_SVC_ERR_UNSUPPORTED);
    }
    p_nl();

    /* connect: Supervisor-internal state only (no firmware call) */
    p_kv("conn", ctx->connect != 0 && ctx->connect->remote_listening != 0
        ? ctx->connect->remote_listening(ctx) : (int32_t)CANOPUS_SVC_ERR_UNSUPPORTED);
    p_nl();

    /* write the report where the installer diagnostics page reads it */
    rc = CANOPUS_SVC_ERR_UNSUPPORTED;
    if (ctx->fs != 0 && ctx->fs->write_all != 0) {
        rc = ctx->fs->write_all(ctx, PROBE_REPORT_PATH, s_report, s_used);
        if (rc != (int32_t)s_used && ctx->fs->remove != 0)
            (void)ctx->fs->remove(ctx, PROBE_REPORT_PATH);
    }
    if (ctx->log != 0 && ctx->log->info != 0) {
        ctx->log->info(ctx, rc == (int32_t)s_used ? "probe report written" : "probe report write failed");
    }
    return 0;
}

static int32_t on_deactivate(const struct canopus_context_v1 *ctx) { (void)ctx; return 0; }
static int32_t on_stop(const struct canopus_context_v1 *ctx) { (void)ctx; return 0; }
static int32_t on_query(struct canopus_status_writer_v1 *writer) { (void)writer; return 0; }

static const struct canopus_module_descriptor_v1 s_descriptor = {
    sizeof(struct canopus_module_descriptor_v1), CANOPUS_ABI_MAJOR, CANOPUS_ABI_MINOR, 0u,
    "probe", PROBE_VERSION, "", CANOPUS_TARGET_ID,
    on_prepare, on_activate, on_deactivate, on_stop, on_query, 0, 0,
};

CANOPUS_MODULE_ENTRY(s_descriptor)
