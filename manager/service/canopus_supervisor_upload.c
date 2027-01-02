#include "canopus_supervisor.h"
#include "canopus_supervisor_platform.h"
#include "canopus_installer_bundle.h"
#include "canopus_memory.h"
#include "canopus_services.h"
#include "sha256.h"

static uint32_t upload_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void upload_path(char *out, const char *id, const char *suffix)
{
    const char *root = "/data/canopus/inbox/";
    while (*root) *out++ = *root++;
    while (*id) *out++ = *id++;
    while ((*out++ = *suffix++) != '\0') {}
}

static int upload_directory(struct canopus_supervisor_v1 *sup, const char *path)
{
    const struct canopus_sup_platform_v1 *pf = sup->platform;
    struct canopus_fs_stat st;
    int rc;

    /* Platforms without directory hooks keep their existing pre-created inbox. */
    if (pf->dir_mkdir == 0 || pf->file_stat == 0) return 0;
    rc = pf->dir_mkdir(sup->platform_cookie, path);
    if (rc == 0) return 0;
    if (rc != CANOPUS_SVC_ERR_EXIST) return -1;
    return pf->file_stat(sup->platform_cookie, path, &st) == 0 && st.is_dir ? 0 : -1;
}

static int upload_write(struct canopus_supervisor_v1 *sup, int fd,
                        const uint8_t *data, uint32_t len)
{
    while (len != 0u) {
        int32_t n = sup->platform->file_write(sup->platform_cookie, fd, data, len);
        if (n <= 0 || (uint32_t)n > len) return -1;
        data += n;
        len -= (uint32_t)n;
    }
    return 0;
}

uint32_t canopus_supervisor_resource_dir(char *out, const char *id, uint32_t gen)
{
    const char *root = "/data/canopus/r0.";
    char *p = out;
    while (*root) *p++ = *root++;
    p[-2] = (char)('0' + gen);
    while (*id) *p++ = *id++;
    *p = '\0';
    return (uint32_t)(p - out);
}

static void resource_path(char *out, const char *id, const char *name)
{
    out += canopus_supervisor_resource_dir(out, id, CANOPUS_SUP_GENERATIONS);
    if (name) {
        *out++ = '/';
        while ((*out++ = *name++) != '\0') {}
    }
}

int canopus_supervisor_clear_resources(struct canopus_supervisor_v1 *sup,
                                      const char *id, uint32_t gen)
{
    const struct canopus_sup_platform_v1 *pf = sup->platform;
    void *cookie = sup->platform_cookie;
    struct canopus_fs_dirent entry;
    struct canopus_fs_stat st;
    char path[CANOPUS_FS_PATH_MAX];
    uint32_t len;
    void *dir;
    int rc;
    if (!pf->dir_remove || !pf->dir_open || !pf->dir_read || !pf->dir_close) return 0;
    len = canopus_supervisor_resource_dir(path, id, gen);
    dir = pf->dir_open(cookie, path);
    if (!dir) return pf->file_stat(cookie, path, &st) == -2 ? 0 : -1;
    path[len] = '/';
    while ((rc = pf->dir_read(cookie, dir, &entry)) == 0) {
        if (entry.is_dir) continue;
        canopus_memcpy(path + len + 1u, entry.name, sizeof(entry.name));
        rc = pf->file_remove(cookie, path);
        if (rc != 0) break;
    }
    path[len] = '\0';
    if (pf->dir_close(cookie, dir) != 0 || rc != 1) return -1;
    return pf->dir_remove(cookie, path);
}

int canopus_supervisor_publish_resources(struct canopus_supervisor_v1 *sup,
                                        const char *id, uint32_t gen, int uploaded)
{
    const struct canopus_sup_platform_v1 *pf = sup->platform;
    char from[64], to[64];
    struct canopus_fs_stat st;
    int rc;
    if (canopus_supervisor_clear_resources(sup, id, gen) != 0) return -1;
    if (!uploaded || !pf->file_stat) return 0;
    resource_path(from, id, 0);
    rc = pf->file_stat(sup->platform_cookie, from, &st);
    if (rc == -2) return 0;
    if (rc != 0 || !st.is_dir) return -1;
    canopus_supervisor_resource_dir(to, id, gen);
    return pf->file_rename(sup->platform_cookie, from, to);
}

int canopus_supervisor_upload_matches(const struct canopus_supervisor_v1 *sup,
                                    const char *id)
{
    const char *upload_id = sup->upload.id;
    if (!sup->upload.resources_ready) return 0;
    while (*id && *id == *upload_id) { id++; upload_id++; }
    return *id == *upload_id;
}

static void resource_abort(struct canopus_supervisor_v1 *sup)
{
    char path[CANOPUS_FS_PATH_MAX];
    if (!sup->resource_upload.active) return;
    if (sup->resource_upload.fd >= 0)
        (void)sup->platform->file_close(sup->platform_cookie, sup->resource_upload.fd);
    resource_path(path, sup->upload.id, ".upload");
    (void)sup->platform->file_remove(sup->platform_cookie, path);
    sup->resource_upload.active = 0u;
}

static int resource_name_ok(const uint8_t *name, uint32_t len)
{
    uint32_t i;
    if (len == 0u || len > CANOPUS_FS_NAME_MAX || name[0] == '.') return 0;
    for (i = 0u; i < len; i++) {
        uint8_t c = name[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.'))
            return 0;
    }
    return 1;
}

/* Verify the staged bytes, including exact EOF, before publishing the file.
 * The block buffer is static rather than stack-local: the resource stage runs
 * on the owner loop, which is already several frames deep (CPC2 response
 * buffer, the two path buffers in resource_upload), and a 1 KiB frame here is
 * what a resource-only module adds over the artifact stage. Installs are
 * serialized by the supervisor, so one buffer is enough. */
static int resource_verify(struct canopus_supervisor_v1 *sup, const char *path)
{
    const struct canopus_sup_platform_v1 *pf = sup->platform;
    static uint8_t chunk[1024];
    SHA256_CTX sha;
    uint8_t digest[32];
    uint32_t left = sup->resource_upload.size, i;
    int fd = pf->file_open(sup->platform_cookie, path, CANOPUS_FS_READ);
    int rc = -1;
    if (fd < 0) return -1;
    sha256_init(&sha);
    while (left != 0u) {
        uint32_t want = left < sizeof(chunk) ? left : (uint32_t)sizeof(chunk);
        int32_t n = pf->file_read(sup->platform_cookie, fd, chunk, want);
        if (n <= 0 || (uint32_t)n > want) goto done;
        sha256_update(&sha, chunk, (uint32_t)n);
        left -= (uint32_t)n;
    }
    if (pf->file_read(sup->platform_cookie, fd, chunk, 1u) != 0) goto done;
    sha256_final(&sha, digest);
    for (i = 0u; i < sizeof(digest); i++) {
        if (digest[i] != sup->resource_upload.sha256[i]) goto done;
    }
    rc = 0;
done:
    if (pf->file_close(sup->platform_cookie, fd) != 0) rc = -1;
    return rc;
}

static uint32_t resource_upload(struct canopus_supervisor_v1 *sup,
                                uint32_t command, const uint8_t *payload,
                                uint32_t len)
{
    const struct canopus_sup_platform_v1 *pf = sup->platform;
    char path[CANOPUS_FS_PATH_MAX], next[CANOPUS_FS_PATH_MAX];
    struct canopus_fs_stat st;
    int fd, rc;
    uint32_t name_len;

    if (!sup->upload.resources_ready || !pf->dir_remove || !pf->dir_open ||
        !pf->dir_read || !pf->dir_close) goto disallowed;
    if (pf->file_read == 0 || pf->file_stat == 0 || pf->dir_mkdir == 0)
        goto disallowed;
    if (command == CANOPUS_CMD_STAGE_RES_BEGIN) {
        if (sup->resource_upload.active || len < 37u) goto disallowed;
        name_len = payload[0];
        if (len != 37u + name_len || !resource_name_ok(payload + 1u, name_len))
            goto disallowed;
        canopus_memcpy(sup->resource_upload.name, payload + 1u, name_len);
        sup->resource_upload.name[name_len] = '\0';
        sup->resource_upload.size = upload_u32(payload + 1u + name_len);
        canopus_memcpy(sup->resource_upload.sha256, payload + 5u + name_len, 32u);
        resource_path(path, sup->upload.id, 0);
        rc = pf->dir_mkdir(sup->platform_cookie, path);
        if (rc != 0 && (rc != CANOPUS_SVC_ERR_EXIST ||
            pf->file_stat(sup->platform_cookie, path, &st) != 0 || !st.is_dir))
            goto failed;
        resource_path(path, sup->upload.id, ".upload");
        fd = pf->file_open(sup->platform_cookie, path, CANOPUS_FS_WRITE);
        if (fd < 0) goto failed;
        sup->resource_upload.fd = fd;
        sup->resource_upload.written = 0u;
        sup->resource_upload.active = 1u;
        return CANOPUS_RESULT_COMPLETED;
    }
    if (!sup->resource_upload.active) goto disallowed;
    if (command == CANOPUS_CMD_STAGE_RES_WRITE) {
        /* A rejected chunk leaves the stream as it was, as for the ELF: the sender keeps several
         * in flight and resumes from the position the answer carries (ADR-CAN-008). */
        if (len <= 4u || len > CANOPUS_L2_MAX_PAYLOAD ||
            upload_u32(payload) != sup->resource_upload.written ||
            len - 4u > sup->resource_upload.size - sup->resource_upload.written)
            return CANOPUS_RESULT_DISALLOWED;
        if (upload_write(sup, sup->resource_upload.fd, payload + 4u, len - 4u) != 0)
            goto failed;
        sup->resource_upload.written += len - 4u;
        return CANOPUS_RESULT_COMPLETED;
    }
    if (command != CANOPUS_CMD_STAGE_RES_FINISH || len != 0u ||
        sup->resource_upload.written != sup->resource_upload.size)
        goto disallowed;
    fd = sup->resource_upload.fd;
    sup->resource_upload.fd = -1;
    if (pf->file_close(sup->platform_cookie, fd) != 0) goto failed;
    resource_path(path, sup->upload.id, ".upload");
    if (resource_verify(sup, path) != 0) goto failed;
    resource_path(next, sup->upload.id, sup->resource_upload.name);
    if (pf->file_rename(sup->platform_cookie, path, next) != 0) goto failed;
    sup->resource_upload.active = 0u;
    return CANOPUS_RESULT_COMPLETED;

disallowed:
    resource_abort(sup);
    return CANOPUS_RESULT_DISALLOWED;
failed:
    resource_abort(sup);
    return CANOPUS_RESULT_FAILED;
}

void canopus_supervisor_discard_upload(struct canopus_supervisor_v1 *sup)
{
    const struct canopus_sup_platform_v1 *pf = sup->platform;
    void *cookie = sup->platform_cookie;
    char path[64];
    resource_abort(sup);
    if (sup->upload.active) (void)pf->file_close(cookie, sup->upload.fd);
    if (sup->upload.id[0]) {
        upload_path(path, sup->upload.id, ".ko.upload");
        (void)pf->file_remove(cookie, path);
        upload_path(path, sup->upload.id, ".cmi.upload");
        (void)pf->file_remove(cookie, path);
        (void)canopus_supervisor_clear_resources(sup, sup->upload.id, CANOPUS_SUP_GENERATIONS);
        sup->upload.id[0] = '\0';
    }
    sup->upload.active = 0u;
    sup->upload.resources_ready = 0u;
}

uint32_t canopus_supervisor_upload(struct canopus_supervisor_v1 *sup,
                                  uint32_t command, const uint8_t *payload,
                                  uint32_t len)
{
    const struct canopus_sup_platform_v1 *pf = sup->platform;
    char path[64];
    int fd;

    if (pf == 0 || pf->file_open == 0 || pf->file_write == 0 ||
        pf->file_close == 0 || pf->file_remove == 0 || pf->file_rename == 0 ||
        pf->validate_receipt == 0 || pf->stage_verify == 0) {
        return CANOPUS_RESULT_DISALLOWED;
    }
    if (command == CANOPUS_CMD_STAGE_ABORT) {
        if (len != 0u) return CANOPUS_RESULT_DISALLOWED;
        canopus_supervisor_discard_upload(sup);
        return CANOPUS_RESULT_COMPLETED;
    }
    if (command >= CANOPUS_CMD_STAGE_RES_BEGIN &&
        command <= CANOPUS_CMD_STAGE_RES_FINISH)
        return resource_upload(sup, command, payload, len);
    if (command == CANOPUS_CMD_STAGE_BEGIN) {
        struct canopus_install_receipt_v1 receipt;
        if (len != sizeof(receipt)) return CANOPUS_RESULT_DISALLOWED;
        canopus_memcpy(&receipt, payload, sizeof(receipt));
        if (pf->validate_receipt(sup->platform_cookie, &receipt) != 0)
            return CANOPUS_RESULT_DISALLOWED;
        if (upload_directory(sup, "/data/canopus") != 0 ||
            upload_directory(sup, "/data/canopus/inbox") != 0)
            return CANOPUS_RESULT_FAILED;
        canopus_supervisor_discard_upload(sup);
        if (canopus_supervisor_clear_resources(sup, (const char *)receipt.module_id,
                                               CANOPUS_SUP_GENERATIONS) != 0)
            return CANOPUS_RESULT_FAILED;
        canopus_memcpy(sup->upload.id, receipt.module_id, sizeof(sup->upload.id));
        canopus_memcpy(sup->upload.receipt, payload, sizeof(receipt));
        sup->upload.size = receipt.artifact_size;
        sup->upload.written = 0u;
        upload_path(path, sup->upload.id, ".ko.upload");
        fd = pf->file_open(sup->platform_cookie, path, CANOPUS_FS_WRITE);
        if (fd < 0) return CANOPUS_RESULT_FAILED;
        sup->upload.fd = fd;
        sup->upload.active = 1u;
        return CANOPUS_RESULT_COMPLETED;
    }
    if (!sup->upload.active) return CANOPUS_RESULT_DISALLOWED;
    if (command == CANOPUS_CMD_STAGE_WRITE) {
        if (len <= 4u || upload_u32(payload) != sup->upload.written ||
            len - 4u > sup->upload.size - sup->upload.written)
            return CANOPUS_RESULT_DISALLOWED;
        if (upload_write(sup, sup->upload.fd, payload + 4u, len - 4u) != 0) {
            canopus_supervisor_discard_upload(sup);
            return CANOPUS_RESULT_FAILED;
        }
        sup->upload.written += len - 4u;
        return CANOPUS_RESULT_COMPLETED;
    }
    if (command != CANOPUS_CMD_STAGE_FINISH || len != 0u ||
        sup->upload.written != sup->upload.size) return CANOPUS_RESULT_DISALLOWED;
    fd = sup->upload.fd;
    sup->upload.active = 0u;
    if (pf->file_close(sup->platform_cookie, fd) != 0) goto failed;
    upload_path(path, sup->upload.id, ".cmi.upload");
    fd = pf->file_open(sup->platform_cookie, path, CANOPUS_FS_WRITE);
    if (fd < 0) goto failed;
    {
        int rc = upload_write(sup, fd, sup->upload.receipt, sizeof(sup->upload.receipt));
        if (pf->file_close(sup->platform_cookie, fd) != 0 || rc != 0) goto failed;
    }
    /* INSTALL verifies the ELF once. The scan sees only external .next pairs,
     * so it cannot activate an upload while its resources are still arriving. */
    sup->upload.resources_ready = 1u;
    return CANOPUS_RESULT_COMPLETED;

failed:
    canopus_supervisor_discard_upload(sup);
    return CANOPUS_RESULT_FAILED;
}
