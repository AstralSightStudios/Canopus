/* CI18 catalogs use one allocation for the offsets and selected UTF-8 pool. */
#ifndef CANOPUS_CATALOG_H
#define CANOPUS_CATALOG_H

#include <stdint.h>

#define CANOPUS_I18N_PACK_MAGIC 0x38314943u /* "CI18" */

struct canopus_catalog {
    uint16_t *offsets;
    uint16_t count;
    uint16_t requested;
};

struct canopus_catalog_io {
    void *cookie;
    int (*open)(void *, const char *, uint32_t);
    int32_t (*read)(void *, int, void *, uint32_t);
    int64_t (*seek)(void *, int, int64_t, int32_t);
    int (*close)(void *, int);
    void *(*alloc)(void *, uint32_t);
    void (*release)(void *, void *);
};

/* expected_count is zero for catalogs whose IDs are defined by the module. */
int32_t canopus_catalog_load(struct canopus_catalog *catalog, const struct canopus_catalog_io *io,
                             const char *path, uint32_t locale, uint32_t expected_count);
const char *canopus_catalog_get(const struct canopus_catalog *catalog, uint32_t id);
void canopus_catalog_release(struct canopus_catalog *catalog, const struct canopus_catalog_io *io);

#endif
