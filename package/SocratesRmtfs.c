/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "SocratesRmtfs.h"

enum {Open = 1, Close = 2, Transfer = 3, Allocate = 4, GetError = 5};
enum {Ok = 0, Internal = 1, Malformed = 2};
enum {SectorBytes = 512, VectorBytes = 12};

const char *const socrates_rmtfs_partitions[] = {"modemst1", "modemst2", "fsg", "fsc"};
static const char *const paths[] = {"/boot/modem_fs1", "/boot/modem_fs2", "/boot/modem_fsg", "/boot/modem_fsc"};

static uint16_t read16(const uint8_t *p) {return (uint16_t)(p[0] | (uint16_t)p[1] << 8);}
static uint32_t read32(const uint8_t *p) {return read16(p) | (uint32_t)read16(p + 2) << 16;}
static void write16(uint8_t *p, uint32_t v) {p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);}

typedef struct {
    const uint8_t *data;
    uint32_t size;
} Field;

static int fields(const QcomQmiMessage *msg, Field f[5])
{
    for (uint32_t i = 0; i < msg->length;) {
        if (msg->length - i < 3) return 0;
        const uint8_t type = msg->tlvs[i];
        const uint32_t bytes = read16(msg->tlvs + i + 1);
        i += 3;
        if (!type || type > 4 || f[type].data || !bytes || bytes > msg->length - i) return 0;
        f[type] = (Field){msg->tlvs + i, bytes};
        i += bytes;
    }
    return 1;
}

void socrates_rmtfs_reset(SocratesRmtfs *s)
{
    s->trace = (SocratesRmtfsTrace){0};
    s->bound = 0;
    /* Keep next_handle monotonic across reconnects. */
    for (unsigned i = 0; i < SocratesRmtfsFiles; ++i) {
        s->files[i].handle = 0;
        s->files[i].window = 0;
        s->files[i].open_port = 0;
    }
}

static int accept_peer(SocratesRmtfs *s, const QcomQrtr *router, uint32_t session,
                       uint32_t node, uint32_t port)
{
    if (!s || !router || !router->hello_received || node != router->remote_node ||
        node == QCOM_QRTR_NODE_BROADCAST || !port || port >= QCOM_QRTR_PORT_CTRL) return 0;
    if (s->bound && s->session == session) return s->peer_node == node;
    socrates_rmtfs_reset(s);
    s->session = session;
    s->peer_node = node;
    s->bound = 1;
    return 1;
}

static SocratesRmtfsFile *find_path(SocratesRmtfs *s, const Field *path)
{
    for (unsigned i = 0; i < SocratesRmtfsFiles; ++i) {
        uint32_t n = 0;
        while (n < path->size && paths[i][n] && (uint8_t)paths[i][n] == path->data[n]) ++n;
        if (n == path->size && !paths[i][n] && s->files[i].snapshot) return &s->files[i];
    }
    return 0;
}

static int reject(SocratesRmtfsTrace *t, int error, const char *reason)
{
    t->reason = reason;
    return error;
}

static int transfer(SocratesRmtfs *s, const SocratesRmtfsFile *file, const Field f[5])
{
    SocratesRmtfsTrace *t = &s->trace;
    if (f[2].size != 1 || f[2].data[0] > 1) return reject(t, Malformed, "direction");
    t->direction = f[2].data[0];
    /* Completed synchronously into RAM. An absent sync flag means no force. */
    if (f[4].size && (f[4].size != 1 || f[4].data[0] > 1)) return reject(t, Malformed, "sync");
    t->implicit_sync = !f[4].size;
    if (!f[3].size) return reject(t, Malformed, "no-vector");
    const unsigned count = f[3].data[0];
    t->count = count;
    if (!count || f[3].size != 1 + VectorBytes * count) return reject(t, Malformed, "vector-length");

    /* All ALLOC_BUFF replies describe the same physical base. A second open
     * handle may use an existing allocation from this same peer and session.
     * Never enlarge a handle's own allocation or retain a closed grant. */
    t->window = file->window;
    if (!t->window) {
        for (unsigned i = 0; i < SocratesRmtfsFiles; ++i) {
            const SocratesRmtfsFile *other = &s->files[i];
            if (other->handle && other->window > t->window)
                t->window = other->window;
        }
        if (!t->window) return reject(t, Internal, "no-window");
        t->reused = 1;
    }
    if (t->window > s->bytes) return reject(t, Internal, "window-size");
    /* Validate the whole vector before copying the first byte. */
    uint32_t budget = t->window;
    for (unsigned i = 0; i < count; ++i) {
        const uint8_t *v = f[3].data + 1 + VectorBytes * i;
        const uint64_t offset = (uint64_t)read32(v) * SectorBytes;
        t->index = i;
        t->address = read32(v + 4);
        t->sectors = read32(v + 8);
        const uint64_t bytes = (uint64_t)t->sectors * SectorBytes;
        if (!bytes || bytes > budget) return reject(t, Internal, "budget");
        if (offset + bytes > file->bytes) return reject(t, Internal, "file-bounds");
        if (t->address < s->base) return reject(t, Internal, "below-base");
        if ((uint64_t)(t->address - s->base) + bytes > t->window)
            return reject(t, Internal, "window-end");
        budget -= (uint32_t)bytes;
    }

    for (unsigned i = 0; i < count; ++i) {
        const uint8_t *v = f[3].data + 1 + VectorBytes * i;
        uint8_t *snapshot = file->snapshot + read32(v) * SectorBytes;
        volatile uint8_t *shared = s->shared + (read32(v + 4) - s->base);
        const uint32_t bytes = read32(v + 8) * SectorBytes;
        if (f[2].data[0]) {
            for (uint32_t j = 0; j < bytes; ++j) snapshot[j] = shared[j];
        } else {
            for (uint32_t j = 0; j < bytes; ++j) shared[j] = snapshot[j];
        }
    }
    return Ok;
}

static int dispatch(SocratesRmtfs *s, const QcomQmiMessage *msg, uint32_t port, uint32_t *value, unsigned *extra)
{
    Field f[5] = {{0}};
    SocratesRmtfsTrace *t = &s->trace;
    const int parsed = fields(msg, f);
    for (unsigned i = 0; i < 4; ++i) t->fields[i] = f[i + 1].size;
    if (!parsed || !f[1].size) return reject(t, Malformed, "tlv");
    if (msg->message != Transfer && (f[3].size || f[4].size)) return reject(t, Malformed, "extra-vector");
    if (msg->message != Transfer && msg->message != Allocate && f[2].size) return reject(t, Malformed, "extra-arg");
    if (msg->message == Open) {
        SocratesRmtfsFile *file = find_path(s, &f[1]);
        if (!file) return reject(t, Internal, "path");
        t->file = (uint32_t)(file - s->files) + 1;
        t->switched_port = file->handle && file->open_port != port;
        if (!file->handle) {
            if (s->next_handle == UINT32_MAX) return reject(t, Internal, "handle-limit");
            file->handle = ++s->next_handle;
            file->open_port = port;
        }
        *value = file->handle;
        *extra = 4;
        return Ok;
    }

    if (f[1].size != 4 || !read32(f[1].data)) return reject(t, Malformed, "handle-size");
    SocratesRmtfsFile *file = 0;
    for (unsigned i = 0; i < SocratesRmtfsFiles; ++i) {
        if (s->files[i].handle == read32(f[1].data)) {
            t->file = i + 1;
            t->switched_port = s->files[i].open_port != port;
            file = &s->files[i];
            break;
        }
    }
    if (!file) return reject(t, Internal, "handle");
    switch (msg->message) {
    case Close:
        file->handle = file->window = file->open_port = 0;
        return Ok;
    case Transfer:
        return transfer(s, file, f);
    case Allocate:
        if (f[2].size != 4) return reject(t, Malformed, "alloc-field");
        t->window = read32(f[2].data);
        if (!t->window || t->window > s->bytes) return reject(t, Internal, "alloc-size");
        file->window = t->window;
        *value = s->base;
        *extra = 8;
        return Ok;
    case GetError:
        *extra = 1;
        return Ok;
    default:
        return reject(t, Malformed, "command");
    }
}

uint32_t socrates_rmtfs_request(SocratesRmtfs *s, const QcomQrtr *router, uint32_t session,
                              uint32_t node, uint32_t port, const uint8_t *request, uint32_t length,
                              uint8_t reply[SocratesRmtfsReplyBytes])
{
    QcomQmiMessage msg;
    if (!s) return 0;
    if (!accept_peer(s, router, session, node, port)) {
        s->trace = (SocratesRmtfsTrace){.reason = "peer", .length = length};
        return 0;
    }
    s->trace = (SocratesRmtfsTrace){.reason = "frame", .length = length};
    if (!request || !reply || !s->shared || !s->base || !s->bytes || (uint64_t)s->base + s->bytes > (UINT64_C(1) << 32) ||
        qcom_qmi_parse(request, length, &msg) || msg.type != QCOM_QMI_REQUEST ||
        msg.length != length - QCOM_QMI_HEADER) return 0;
    s->trace.message = msg.message;
    s->trace.reason = "ok";
    unsigned extra = 0;
    uint32_t value = 0;
    const int error = dispatch(s, &msg, port, &value, &extra);
    reply[0] = QCOM_QMI_RESPONSE;
    write16(reply + 1, msg.transaction);
    write16(reply + 3, msg.message);
    const unsigned payload = 7 + (extra ? 3 + extra : 0);
    write16(reply + 5, payload);
    reply[7] = 2;
    write16(reply + 8, 4);
    write16(reply + 10, error != Ok);
    write16(reply + 12, (uint32_t)error);
    if (extra) {
        reply[14] = 0x10;
        write16(reply + 15, extra);
        for (unsigned i = 0; i < extra; ++i) reply[17 + i] = i < 4 ? (uint8_t)(value >> (8 * i)) : 0;
    }
    return QCOM_QMI_HEADER + payload;
}
