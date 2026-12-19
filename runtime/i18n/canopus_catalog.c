#include "canopus_catalog.h"
#include "canopus_services.h"

static uint32_t le32(const uint8_t *b)
{
    return b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}

static int read_exact(const struct canopus_catalog_io *io, int fd, void *dst, uint32_t size)
{
    uint8_t *p = dst;
    while (size) {
        int32_t n = io->read(io->cookie, fd, p, size);
        if (n <= 0) return -1;
        p += n;
        size -= (uint32_t)n;
    }
    return 0;
}

static int position_pool(const struct canopus_catalog_io *io, int fd, uint32_t pos, uint32_t offset)
{
    uint8_t discard[64];
    if (offset == pos) return 0;
    if (io->seek) {
        int64_t rc = io->seek(io->cookie, fd, offset, CANOPUS_FS_SEEK_SET);
        if (rc >= 0) return rc == offset ? 0 : -1;
    }
    /* Some platforms expose a seek stub. Stream past preceding pools there. */
    while (pos < offset) {
        uint32_t n = offset - pos;
        if (n > sizeof(discard)) n = sizeof(discard);
        if (read_exact(io, fd, discard, n) != 0) return -1;
        pos += n;
    }
    return 0;
}

static int32_t read_catalog(struct canopus_catalog *catalog, const struct canopus_catalog_io *io,
                            int fd, uint32_t locale, uint32_t expected_count)
{
    uint8_t record[12];
    uint32_t offset = 0, length = 0;
    if (read_exact(io, fd, record, sizeof(record)) || le32(record) != CANOPUS_I18N_PACK_MAGIC)
        return CANOPUS_SVC_ERR_IO;
    uint32_t count = le32(record + 4), languages = le32(record + 8);
    if (!count || count > 4096 || (expected_count && count != expected_count) ||
        !languages || languages > 16) return CANOPUS_SVC_ERR_IO;
    uint32_t pos = sizeof(record) * (1u + languages);
    for (uint32_t i = 0; i < languages; ++i) {
        if (read_exact(io, fd, record, sizeof(record))) return CANOPUS_SVC_ERR_IO;
        uint32_t tag = le32(record);
        if (tag == locale || (!offset && tag == CANOPUS_LOCALE_EN_US)) {
            offset = le32(record + 4);
            length = le32(record + 8);
        }
    }
    if (offset < pos || offset - pos > (languages - 1u) * UINT16_MAX ||
        length < count || length > UINT16_MAX || position_pool(io, fd, pos, offset))
        return CANOPUS_SVC_ERR_IO;

    uint16_t *offsets = io->alloc(io->cookie, count * sizeof(uint16_t) + length);
    if (!offsets) return CANOPUS_SVC_ERR_NOMEM;
    char *pool = (char *)(offsets + count);
    if (read_exact(io, fd, pool, length)) goto invalid;
    pos = 0;
    for (uint32_t i = 0; i < count; ++i) {
        offsets[i] = (uint16_t)pos;
        while (pos < length && pool[pos]) ++pos;
        if (pos == length) goto invalid;
        ++pos;
    }
    if (pos != length) goto invalid;
    catalog->offsets = offsets;
    catalog->count = (uint16_t)count;
    catalog->requested = (uint16_t)locale;
    return 0;
invalid:
    io->release(io->cookie, offsets);
    return CANOPUS_SVC_ERR_IO;
}

int32_t canopus_catalog_load(struct canopus_catalog *catalog, const struct canopus_catalog_io *io,
                             const char *path, uint32_t locale, uint32_t expected_count)
{
    if (!locale) locale = CANOPUS_LOCALE_EN_US;
    if (catalog->offsets && catalog->requested == locale) return 0;
    /* Never keep both languages resident, even while switching. */
    canopus_catalog_release(catalog, io);
    if (!io->open || !io->read || !io->close || !io->alloc || !io->release)
        return CANOPUS_SVC_ERR_UNSUPPORTED;
    int fd = io->open(io->cookie, path, CANOPUS_FS_READ);
    if (fd < 0) return fd;
    int32_t rc = read_catalog(catalog, io, fd, locale, expected_count);
    io->close(io->cookie, fd);
    return rc;
}

const char *canopus_catalog_get(const struct canopus_catalog *catalog, uint32_t id)
{
    if (id >= catalog->count) return "";
    return (const char *)(catalog->offsets + catalog->count) + catalog->offsets[id];
}

void canopus_catalog_release(struct canopus_catalog *catalog, const struct canopus_catalog_io *io)
{
    if (catalog->offsets) io->release(io->cookie, catalog->offsets);
    *catalog = (struct canopus_catalog){0};
}
