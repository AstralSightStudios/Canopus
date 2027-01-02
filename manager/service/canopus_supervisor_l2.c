#include "canopus_supervisor.h"
#include "canopus_supervisor_platform.h"
#include "canopus_memory.h"
#include "canopus_services.h"

#include "canopus_l2_probe_config.h"

#ifndef CANOPUS_SUP_HAS_OWNER_PUMP
#define CANOPUS_SUP_HAS_OWNER_PUMP CANOPUS_SUP_HAS_L2
#endif

/* Two layers. The owner pump -- a resident libuv timer on the UI owner's loop, bootstrapped once
 * from LVGL -- keeps ticking with the screen off and drives the background timers; it needs only
 * that loop and the uv_timer entry points. The encrypted L2 transport is served from the same
 * timer and needs the SAR, session and crypto entry points as well, which not every target has. */
#if CANOPUS_SUP_HAS_OWNER_PUMP

static void *s_timer;
static uint64_t s_owner_timer[L2_PROBE_OWNER_TIMER_SIZE / sizeof(uint64_t)];
static int s_owner_initialized, s_owner_running;
static uint32_t s_owner_period;
static void (*s_background_poll)(void *);
static void *s_background_data;

/* Some targets do not keep the UI loop in a fixed global; resolve it on the
 * UI owner task with uv_get_default_loop() and keep it in a local slot, because
 * l2_native_timer_start() expects the address of a pointer-sized loop slot. */
#if defined(L2_PROBE_OWNER_LOOP_FN)
static void *s_owner_loop_value;
#define L2_OWNER_LOOP_ADDR()                                                  \
    (s_owner_loop_value = ((void *(*)(void))(uintptr_t)L2_PROBE_OWNER_LOOP_FN)(), \
     (uintptr_t)&s_owner_loop_value)
#else
#define L2_OWNER_LOOP_ADDR() ((uintptr_t)L2_PROBE_OWNER_LOOP)
#endif

static int l2_native_timer_start(uintptr_t loop_addr, void *timer,
                                  int *initialized, void (*tick)(void *), uint32_t period)
{
    typedef int (*init_fn)(void *, void *);
    typedef int (*start_fn)(void *, void (*)(void *), uint64_t, uint64_t);
    void *loop = *(void *volatile *)loop_addr;
    int err;
    if (loop == 0) return -1;
    if (!*initialized) {
        err = ((init_fn)(uintptr_t)L2_PROBE_OWNER_TIMER_INIT)(loop, timer);
        if (err != 0) return err;
        *initialized = 1;
    }
    return ((start_fn)(uintptr_t)L2_PROBE_OWNER_TIMER_START)(timer, tick, period, period);
}

#if CANOPUS_SUP_HAS_L2

#define L2_FRAME_MAX (CANOPUS_TRANSPORT_V2_HEADER_SIZE + CANOPUS_PROTO_MAX_PAYLOAD)
#define L2_RX_LARGE_FRAME_MAX (CANOPUS_TRANSPORT_V2_HEADER_SIZE + CANOPUS_L2_MAX_PAYLOAD)
/* Requests the phone may have outstanding. Every one of them waits a round trip of the
 * Bluetooth link for its answer, so this and the per-frame payload size set the import speed.
 * On the owner's first poll, we allocate a single heap pool (large 2048B-payload ring first,
 * falling back to 512B 16-slot pool, then static 4-slot rings). QUERY_DEVICE reports the slot
 * depth (+84) and max payload (+88) in use. */
#define L2_RX_SLOTS 16u
#define L2_RX_FALLBACK_SLOTS 4u
#define L2_TX_SLOTS 8u
#define L2_TX_FALLBACK_SLOTS 4u
#define L2_EV_SLOTS 4u
#define L2_EV_FALLBACK_SLOTS 2u
/* Keep 2 ms UI-owner polling briefly (~50 ms) after serving a request so consecutive bursts
 * avoid the 10 ms idle polling penalty, then return to 10 ms automatically. */
#define L2_OWNER_FAST_TAIL_TICKS 25u

#ifdef L2_PROBE_RX_PACKET_DATA_OFFSET
typedef void (*l2_rx_fn)(uint16_t, uint8_t, uint8_t, void *, uint16_t, uint16_t);
#else
typedef void (*l2_rx_fn)(uint16_t, uint8_t, uint8_t, void *, uint16_t);
#endif
typedef void *(*session_fn)(uint16_t);
typedef int (*crypto_fn)(void *, int, uint16_t, const void *, void *);

struct l2_packet {
    uint8_t channel, opcode;
    uint16_t reserved;
    void *payload;
    uint16_t len, padding;
    void *complete, *complete_cookie, *sent, *sent_cookie;
};
_Static_assert(sizeof(struct l2_packet) == 28u, "MiWear packet ABI");

struct l2_request_hdr {
    volatile uint32_t state;
    uint16_t handle, len;
    uint8_t channel;
    void *session;
    uint8_t data[];
};
struct l2_request {
    volatile uint32_t state;
    uint16_t handle, len;
    uint8_t channel;
    void *session;
    uint8_t data[L2_FRAME_MAX];
};
struct l2_request_large {
    volatile uint32_t state;
    uint16_t handle, len;
    uint8_t channel;
    void *session;
    uint8_t data[L2_RX_LARGE_FRAME_MAX];
};
_Static_assert(sizeof(struct l2_request) % 4u == 0u, "l2_request alignment");
_Static_assert(sizeof(struct l2_request_large) % 4u == 0u, "l2_request_large alignment");
struct l2_tx {
    volatile uint32_t state;
    uint16_t handle, len;
    void *session;
    uint32_t channel;
    uint8_t data[L2_FRAME_MAX];
};
/* Single heap pool allocated on the owner's first poll (before RX is hooked):
 * Tier 1: 16 large (2084B) RX slots + 8 TX + 4 EV + 548B TX crypto scratch (~41 KiB).
 * Tier 2 fallback: 16 standard (548B) RX slots + 8 TX + 4 EV + 548B scratch (~16 KiB).
 * Tier 3 fallback: compact static rings (4 RX / 4 TX / 2 EV). */
struct l2_heap_pool_large {
    struct l2_request_large requests[L2_RX_SLOTS];
    struct l2_tx responses[L2_TX_SLOTS];
    struct l2_tx events[L2_EV_SLOTS];
    uint8_t tx_scratch[L2_FRAME_MAX];
};
struct l2_heap_pool_std {
    struct l2_request requests[L2_RX_SLOTS];
    struct l2_tx responses[L2_TX_SLOTS];
    struct l2_tx events[L2_EV_SLOTS];
    uint8_t tx_scratch[L2_FRAME_MAX];
};
static struct l2_request s_request_fallback[L2_RX_FALLBACK_SLOTS];
/* The rings in use and their geometry; all change once, under l2_lock, before RX is hooked. */
static uint8_t *s_requests_base;
static uint32_t s_request_stride;
static uint32_t s_request_slots;
static uint32_t s_rx_frame_max = L2_FRAME_MAX;
static uint32_t s_max_payload = CANOPUS_PROTO_MAX_PAYLOAD;
static uint32_t s_read, s_write;
static uint32_t s_owner_fast_ticks;
/* Manager responses and CanopusConnect events never share a queue, so a chatty module cannot
 * fill the response queue; the Bluetooth owner gives each queue its turn. */
static struct l2_tx s_response_fallback[L2_TX_FALLBACK_SLOTS];
static struct l2_tx *s_responses = s_response_fallback;
static uint32_t s_response_slots = L2_TX_FALLBACK_SLOTS;
static uint32_t s_tx_read, s_tx_write;
static struct l2_tx s_event_fallback[L2_EV_FALLBACK_SLOTS];
static struct l2_tx *s_events = s_event_fallback;
static uint32_t s_event_slots = L2_EV_FALLBACK_SLOTS;
static uint32_t s_ev_read, s_ev_write;
static uint8_t *s_tx_scratch;

static struct l2_request_hdr *l2_req_at(uint32_t slot)
{
    return (struct l2_request_hdr *)(s_requests_base + slot * s_request_stride);
}
/* A response just left while an event waited: the event goes next (see l2_bt_tick). */
static int s_event_turn;
static uint32_t s_peer_epoch;
static uint64_t s_bt_timer[L2_PROBE_OWNER_TIMER_SIZE / sizeof(uint64_t)];
static int s_bt_initialized;
static uint32_t s_bt_period;
static uint16_t s_last_handle;
static void *s_last_session;
static int s_connected;

static int l2_bt_start(uint32_t period);

static uint32_t l2_lock(void)
{
    uint32_t mask;
    __asm__ volatile("mrs %0, primask\n\tcpsid i" : "=r"(mask) :: "memory");
    return mask;
}

static void l2_unlock(uint32_t mask)
{
    __asm__ volatile("msr primask, %0" :: "r"(mask) : "memory");
}

#ifdef L2_PROBE_RX_PACKET_DATA_OFFSET
static void l2_rx(uint16_t handle, uint8_t channel, uint8_t opcode,
                  void *packet_owner, uint16_t offset, uint16_t len)
#else
static void l2_rx(uint16_t handle, uint8_t channel, uint8_t opcode,
                  void *payload, uint16_t len)
#endif
{
    uint32_t slot, mask;
    void *session;
    /* A channel a module registered through ctx->bt->l2_register_rx is
     * consumed here, decrypted the same way as the control channel; every
     * other channel keeps going to the stock handler. */
    if (channel != CANOPUS_L2_CHANNEL && !canopus_supervisor_l2_rx_registered(channel)) {
        #ifdef L2_PROBE_RX_PACKET_DATA_OFFSET
        ((l2_rx_fn)(uintptr_t)L2_PROBE_RX)(handle, channel, opcode, packet_owner, offset, len);
#else
        ((l2_rx_fn)(uintptr_t)L2_PROBE_RX)(handle, channel, opcode, payload, len);
#endif
        return;
    }
#ifdef L2_PROBE_RX_PACKET_DATA_OFFSET
    /* .188 SAR lends its packet owner and a payload-relative offset. */
    const void *payload = (const uint8_t *)packet_owner + L2_PROBE_RX_PACKET_DATA_OFFSET + offset;
#endif
    /* Control mutations require the paired session's encrypted transport. */
    if (opcode != CANOPUS_L2_OPCODE_WRITE_ENC || len > s_rx_frame_max || len == 0u ||
        (channel == CANOPUS_L2_CHANNEL && len < CANOPUS_TRANSPORT_V2_HEADER_SIZE)) return;
    session = ((session_fn)(uintptr_t)L2_PROBE_SESSION)(handle);
    if (session == 0 || l2_bt_start(2u) != 0) return;
    mask = l2_lock();
    slot = s_write;
    if (s_requests_base == 0) { l2_unlock(mask); return; }
    {
        struct l2_request_hdr *req = l2_req_at(slot);
        if (req->state != 0u) { l2_unlock(mask); return; }
        req->state = 1u;
        s_write = (slot + 1u) % s_request_slots;
        l2_unlock(mask);
        /* Decode into owned storage; failed decryption must never dispatch a command. */
        if (((crypto_fn)(uintptr_t)L2_PROBE_CRYPTO)(session, 0, len, payload,
                                                   req->data) != 0) {
            req->len = 0u;
        } else {
            req->len = len;
        }
        req->session = session;
        req->handle = handle;
        req->channel = channel;
        __asm__ volatile("dmb" ::: "memory");
        req->state = 2u;
    }
}

/* Sets up the request/response/event rings and TX scratch buffer on the heap when the platform
 * can spare them. Runs on the owner before the first l2_attach, so no RX is hooked yet and every
 * ring is still empty. */
static void l2_ring_init(void)
{
    struct canopus_supervisor_v1 *sup;
    uint8_t *req_base = (uint8_t *)s_request_fallback;
    uint32_t req_stride = (uint32_t)sizeof(struct l2_request);
    struct l2_tx *tx_ring = s_response_fallback;
    struct l2_tx *ev_ring = s_event_fallback;
    uint8_t *scratch = 0;
    uint32_t req_slots = L2_RX_FALLBACK_SLOTS;
    uint32_t tx_slots = L2_TX_FALLBACK_SLOTS;
    uint32_t ev_slots = L2_EV_FALLBACK_SLOTS;
    uint32_t rx_max = L2_FRAME_MAX;
    uint32_t max_payload = CANOPUS_PROTO_MAX_PAYLOAD;
    uint32_t mask;
    if (s_requests_base != 0) return;
    sup = canopus_supervisor_get();
    if (sup != 0 && sup->platform != 0 && sup->platform->heap_alloc != 0) {
        struct l2_heap_pool_large *large = (struct l2_heap_pool_large *)sup->platform->heap_alloc(
            sup->platform_cookie, (uint32_t)sizeof(struct l2_heap_pool_large));
        if (large != 0) {
            canopus_memset(large, 0, sizeof(*large));
            req_base = (uint8_t *)large->requests;
            req_stride = (uint32_t)sizeof(struct l2_request_large);
            tx_ring = large->responses;
            ev_ring = large->events;
            scratch = large->tx_scratch;
            req_slots = L2_RX_SLOTS;
            tx_slots = L2_TX_SLOTS;
            ev_slots = L2_EV_SLOTS;
            rx_max = L2_RX_LARGE_FRAME_MAX;
            max_payload = CANOPUS_L2_MAX_PAYLOAD;
        } else {
            struct l2_heap_pool_std *std = (struct l2_heap_pool_std *)sup->platform->heap_alloc(
                sup->platform_cookie, (uint32_t)sizeof(struct l2_heap_pool_std));
            if (std != 0) {
                canopus_memset(std, 0, sizeof(*std));
                req_base = (uint8_t *)std->requests;
                req_stride = (uint32_t)sizeof(struct l2_request);
                tx_ring = std->responses;
                ev_ring = std->events;
                scratch = std->tx_scratch;
                req_slots = L2_RX_SLOTS;
                tx_slots = L2_TX_SLOTS;
                ev_slots = L2_EV_SLOTS;
            }
        }
    }
    mask = l2_lock();
    s_read = s_write = 0u;
    s_tx_read = s_tx_write = 0u;
    s_ev_read = s_ev_write = 0u;
    s_request_slots = req_slots;
    s_request_stride = req_stride;
    s_requests_base = req_base;
    s_rx_frame_max = rx_max;
    s_max_payload = max_payload;
    s_response_slots = tx_slots;
    s_responses = tx_ring;
    s_event_slots = ev_slots;
    s_events = ev_ring;
    s_tx_scratch = scratch;
    l2_unlock(mask);
}

static void l2_attach(void)
{
    volatile uint32_t *head = (volatile uint32_t *)(uintptr_t)L2_PROBE_CONNECTIONS;
    volatile uint32_t *node;
    uint32_t mask = l2_lock();
    /* SAR owns both the list nodes and connection objects; never retain them. */
    for (node = (volatile uint32_t *)(uintptr_t)head[1];
         node != 0 && node != head;
         node = (volatile uint32_t *)(uintptr_t)node[1]) {
        volatile uint32_t *conn = (volatile uint32_t *)(uintptr_t)node[3];
        if (conn[3] == L2_PROBE_RX) conn[3] = (uint32_t)(uintptr_t)l2_rx;
    }
    l2_unlock(mask);
}

/* Out-of-line stack fallback used only if heap_alloc failed in l2_ring_init, keeping
 * the 548-byte scratch frame off l2_send's stack on the normal heap-backed path. */
static int __attribute__((noinline)) l2_send_with_stack_scratch(
    void *session, uint8_t channel, const void *payload, uint16_t len)
{
    typedef int (*send_fn)(void *, const struct l2_packet *);
    struct l2_packet packet;
    uint8_t scratch[L2_FRAME_MAX];
    canopus_memset(&packet, 0, sizeof(packet));
    packet.channel = channel;
    packet.opcode = CANOPUS_L2_OPCODE_WRITE_ENC;
    canopus_memcpy(scratch, payload, len);
    packet.payload = scratch;
    packet.len = len;
    return ((send_fn)(uintptr_t)L2_PROBE_SEND)(session, &packet);
}

static int l2_send(uint16_t handle, uint8_t channel, const void *payload, uint16_t len)
{
    typedef int (*send_fn)(void *, const struct l2_packet *);
    struct l2_packet packet;
    void *session = ((session_fn)(uintptr_t)L2_PROBE_SESSION)(handle);
    if (session == 0) return CANOPUS_SVC_ERR_STATE;
    if (s_tx_scratch == 0) {
        return l2_send_with_stack_scratch(session, channel, payload, len);
    }
    canopus_memset(&packet, 0, sizeof(packet));
    packet.channel = channel;
    packet.opcode = CANOPUS_L2_OPCODE_WRITE_ENC;
    /* Native send overwrites its payload with ciphertext before SAR submit
     * can reject it. Keep the queued plaintext intact for a later attempt. */
    canopus_memcpy(s_tx_scratch, payload, len);
    packet.payload = s_tx_scratch;
    packet.len = len;
    /* SAR submit synchronously copies accepted bytes; 0 means consumed,
     * nonzero means not accepted (see ADR-CAN-008, send/retry contract). */
    return ((send_fn)(uintptr_t)L2_PROBE_SEND)(session, &packet);
}

static int l2_enqueue(struct l2_tx *queue, uint32_t size, uint32_t *write, uint16_t handle,
                      void *session, uint8_t channel, const void *payload, uint16_t len)
{
    uint32_t mask = l2_lock(), slot = *write;
    if (queue[slot].state != 0u) {
        l2_unlock(mask);
        return -1;
    }
    queue[slot].state = 1u;
    *write = (slot + 1u) % size;
    l2_unlock(mask);
    queue[slot].handle = handle;
    queue[slot].session = session;
    queue[slot].channel = channel;
    queue[slot].len = len;
    canopus_memcpy(queue[slot].data, payload, len);
    __asm__ volatile("dmb" ::: "memory");
    queue[slot].state = 2u;
    return 0;
}

static int l2_queue_send(uint16_t handle, void *session, uint8_t channel,
                         const void *payload, uint16_t len)
{
    return l2_enqueue(s_responses, s_response_slots, &s_tx_write, handle, session, channel,
                      payload, len) == 0 ? 0 : CANOPUS_SVC_ERR_NOMEM;
}

/* Attempts the oldest frame. Returns 0 when empty, 1 when consumed/discarded,
 * or -1 when native send refused the frame (keep head and plaintext for retry). */
static int l2_drain(struct l2_tx *queue, uint32_t size, uint32_t *read)
{
    uint32_t slot = *read;
    if (queue[slot].state != 2u) return 0;
    __asm__ volatile("dmb" ::: "memory");
    if (((session_fn)(uintptr_t)L2_PROBE_SESSION)(queue[slot].handle) == queue[slot].session) {
        if (l2_send(queue[slot].handle, (uint8_t)queue[slot].channel, queue[slot].data,
                    queue[slot].len) != 0) return -1;
    }
    __asm__ volatile("dmb" ::: "memory");
    queue[slot].state = 0u;
    *read = (slot + 1u) % size;
    return 1;
}

static void l2_bt_tick(void *timer)
{
    uint32_t period, budget, i;
    int rc;
    (void)timer;
    /* Responses go first, but an event that waited behind one gets the next turn.
     * Drain as many frames per 2 ms tick as native SAR accepts so bursts do not dribble
     * out at 1 frame/tick; stop immediately on backpressure (-1) to avoid busy-retrying
     * within the same tick while still giving the other queue its turn next tick. */
    budget = s_response_slots + s_event_slots;
    for (i = 0u; i < budget; i++) {
        if (s_event_turn && (rc = l2_drain(s_events, s_event_slots, &s_ev_read)) != 0) {
            s_event_turn = 0;
            if (rc < 0) break;
        } else if ((rc = l2_drain(s_responses, s_response_slots, &s_tx_read)) != 0) {
            s_event_turn = s_events[s_ev_read].state == 2u;
            if (rc < 0) break;
        } else {
            rc = l2_drain(s_events, s_event_slots, &s_ev_read);
            s_event_turn = 0;
            if (rc <= 0) break;
        }
    }
    period = (s_requests_base != 0 && l2_req_at(s_read)->state != 0u) ||
             s_responses[s_tx_read].state != 0u ||
             s_events[s_ev_read].state != 0u ? 2u : 10u;
    (void)l2_bt_start(period);
}

static int l2_bt_start(uint32_t period)
{
    int err;
    if (s_bt_period == period) return 0;
    /* RX already runs on the transport owner. Its SPP pipe fd and libuv
     * queues belong to this task, not the UI task that dispatches commands. */
    err = l2_native_timer_start(L2_PROBE_BT_LOOP, s_bt_timer,
                                &s_bt_initialized, l2_bt_tick, period);
    if (err == 0) s_bt_period = period;
    return err;
}

static int l2_req_is_no_reply(const struct l2_request_hdr *req)
{
    uint32_t cmd, flags;
    if (req->channel != CANOPUS_L2_CHANNEL || req->len < CANOPUS_TRANSPORT_V2_HEADER_SIZE) {
        return 0;
    }
    cmd = (uint32_t)req->data[16] | ((uint32_t)req->data[17] << 8) |
          ((uint32_t)req->data[18] << 16) | ((uint32_t)req->data[19] << 24);
    flags = (uint32_t)req->data[24] | ((uint32_t)req->data[25] << 8) |
            ((uint32_t)req->data[26] << 16) | ((uint32_t)req->data[27] << 24);
    return cmd == CANOPUS_CMD_CONNECT_SEND &&
           (flags & CANOPUS_TRANSPORT_V2_FLAG_NO_REPLY) != 0u;
}

/* Serves the oldest queued request. Returns 0 when there is nothing to serve, or when a
 * replied request finds the response queue full: the request then stays queued for a later
 * tick instead of losing its answer, and the Bluetooth timer's draining makes room. */
static int l2_serve_one(void)
{
    uint32_t slot = s_read;
    struct l2_request_hdr *req;
    int32_t len;
    if (s_requests_base == 0) return 0;
    req = l2_req_at(slot);
    if (req->state != 2u) return 0;
    if (!l2_req_is_no_reply(req) && s_responses[s_tx_write].state != 0u) return 0;
    __asm__ volatile("dmb" ::: "memory");
    if (req->len != 0u &&
        ((session_fn)(uintptr_t)L2_PROBE_SESSION)(req->handle) == req->session) {
        if (!s_connected || req->handle != s_last_handle ||
            req->session != s_last_session) {
            s_peer_epoch++;
        }
        s_last_handle = req->handle;
        s_last_session = req->session;
        s_connected = 1;
        if (req->channel != CANOPUS_L2_CHANNEL) {
            (void)canopus_supervisor_l2_rx_dispatch(canopus_supervisor_get(),
                req->channel, req->data, req->len);
        } else {
            len = canopus_supervisor_handle_l2_packet(canopus_supervisor_get(),
                req->data, req->len, req->data, L2_FRAME_MAX);
            if (len > 0) (void)l2_queue_send(s_last_handle, s_last_session,
                CANOPUS_L2_CHANNEL, req->data, (uint16_t)len);
        }
    }
    __asm__ volatile("dmb" ::: "memory");
    req->state = 0u;
    s_read = (slot + 1u) % s_request_slots;
    return 1;
}

static int l2_peer_live(void)
{
    if (s_connected &&
        ((session_fn)(uintptr_t)L2_PROBE_SESSION)(s_last_handle) != s_last_session) {
        s_connected = 0;
    }
    return s_connected;
}

static uint32_t l2_poll_requests(void)
{
    uint32_t served;
    (void)l2_peer_live();
    l2_ring_init();
    l2_attach();
    for (served = 0u; served < s_request_slots; served++) {
        if (!l2_serve_one()) break;
    }
    return served;
}

void canopus_sup_l2_poll(void)
{
    (void)l2_poll_requests();
}

#else
void canopus_sup_l2_poll(void) {}
#endif /* CANOPUS_SUP_HAS_L2 */

static void l2_owner_tick(void *timer)
{
    (void)timer;
#if CANOPUS_SUP_HAS_L2
    {
        uint32_t served = l2_poll_requests();
        uint32_t pending = s_requests_base != 0 && l2_req_at(s_read)->state != 0u;
        uint32_t period;
        if (served != 0u || pending) {
            s_owner_fast_ticks = L2_OWNER_FAST_TAIL_TICKS;
        } else if (s_owner_fast_ticks != 0u) {
            s_owner_fast_ticks--;
        }
        period = (s_owner_fast_ticks != 0u || pending) ? 2u : 10u;
        if (s_owner_period != period &&
            l2_native_timer_start(L2_OWNER_LOOP_ADDR(), s_owner_timer,
                                  &s_owner_initialized, l2_owner_tick, period) == 0) {
            s_owner_period = period;
        }
    }
#else
    canopus_sup_l2_poll();
#endif
    if (s_background_poll != 0) s_background_poll(s_background_data);
}

int canopus_sup_l2_background(void (*poll)(void *), void *data)
{
    s_background_data = data;
    s_background_poll = poll;
    return canopus_sup_l2_start();
}

static void l2_tick(void *timer)
{
    typedef void (*delete_fn)(void *);

    /* Bootstrap on the UI owner, never mutate its libuv heap from NSH/BT.
     * The vendor stops miwear-refresh (and thus LVGL) on screen-off; this
     * separate resident libuv timer stays on the same owner loop. */
    if (l2_native_timer_start(L2_OWNER_LOOP_ADDR(), s_owner_timer,
                              &s_owner_initialized, l2_owner_tick, 10u) != 0) return;
    s_owner_period = 10u;
    s_owner_running = 1;
    ((delete_fn)(uintptr_t)L2_PROBE_TIMER_DELETE)(timer);
    s_timer = 0;
    canopus_sup_l2_poll();
}

int canopus_sup_l2_start(void)
{
    typedef void *(*timer_fn)(void (*)(void *), uint32_t, void *);
    if (s_owner_running) return 0;
    if (s_timer == 0)
        s_timer = ((timer_fn)(uintptr_t)L2_PROBE_TIMER)(l2_tick, 10u, 0);
    return s_timer != 0 ? 0 : CANOPUS_SVC_ERR_NOMEM;
}

#if CANOPUS_SUP_HAS_L2
int sup_l2_send(void *cookie, uint8_t channel, const void *payload, uint16_t len)
{
    (void)cookie;
    if (!l2_peer_live()) return CANOPUS_SVC_ERR_STATE;
    if (payload == 0 || len == 0u || len > L2_FRAME_MAX) return CANOPUS_SVC_ERR_IO;
    return l2_queue_send(s_last_handle, s_last_session, channel, payload, len);
}

int sup_l2_event(void *cookie, const void *frame, uint16_t len)
{
    (void)cookie;
    if (!l2_peer_live()) return CANOPUS_SVC_ERR_STATE;
    if (frame == 0 || len == 0u || len > L2_FRAME_MAX) return CANOPUS_SVC_ERR_IO;
    /* The bluetooth timer is started by the first encrypted request, which also
     * makes s_connected true, so it is already running here. */
    return l2_enqueue(s_events, s_event_slots, &s_ev_write, s_last_handle, s_last_session,
                      CANOPUS_L2_CHANNEL, frame, len) == 0 ? 0 : CANOPUS_SVC_ERR_BUSY;
}

uint32_t sup_l2_peer(void *cookie)
{
    (void)cookie;
    return l2_peer_live() ? s_peer_epoch : 0u;
}

uint32_t sup_l2_request_slots(void *cookie)
{
    (void)cookie;
    return s_requests_base != 0 ? s_request_slots : 0u;
}

uint32_t sup_l2_max_payload(void *cookie)
{
    (void)cookie;
    return s_requests_base != 0 ? s_max_payload : 0u;
}
#else
int sup_l2_send(void *cookie, uint8_t channel, const void *payload, uint16_t len)
{
    (void)cookie; (void)channel; (void)payload; (void)len;
    return CANOPUS_SVC_ERR_UNSUPPORTED;
}
uint32_t sup_l2_request_slots(void *cookie)
{
    (void)cookie;
    return 0u;
}
uint32_t sup_l2_max_payload(void *cookie)
{
    (void)cookie;
    return 0u;
}
#endif /* CANOPUS_SUP_HAS_L2 */

#else
int canopus_sup_l2_start(void) { return CANOPUS_SVC_ERR_UNSUPPORTED; }
void canopus_sup_l2_poll(void) {}
int canopus_sup_l2_background(void (*poll)(void *), void *data)
{
    (void)poll; (void)data;
    return CANOPUS_SVC_ERR_UNSUPPORTED;
}
int sup_l2_send(void *cookie, uint8_t channel, const void *payload, uint16_t len)
{
    (void)cookie; (void)channel; (void)payload; (void)len;
    return CANOPUS_SVC_ERR_UNSUPPORTED;
}
uint32_t sup_l2_request_slots(void *cookie)
{
    (void)cookie;
    return 0u;
}
uint32_t sup_l2_max_payload(void *cookie)
{
    (void)cookie;
    return 0u;
}
#endif
