/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../SocratesRmtfs.h"

static uint8_t snapshot[1024], shared[1024], reply[SocratesRmtfsReplyBytes];
static SocratesRmtfs service = {
    .files = {{.snapshot = snapshot, .bytes = sizeof snapshot}},
    .shared = shared, .base = 0xa1000000, .bytes = sizeof shared,
};
enum {Port = 0x61, Node = 3};
static QcomQrtr router = {.remote_node = Node, .hello_received = 1};
static uint32_t session;

static void put32(uint8_t *p, uint32_t v)
{
    for (unsigned i = 0; i < 4; ++i) p[i] = (uint8_t)(v >> (8 * i));
}

static void send(uint32_t port, uint8_t msg, const uint8_t *tlvs, unsigned length, unsigned error)
{
    uint8_t request[80] = {0, 0x34, 0x12, msg, 0, (uint8_t)length, 0};
    assert(length <= sizeof request - 7);
    memcpy(request + 7, tlvs, length);
    const uint32_t bytes = socrates_rmtfs_request(&service, &router, session, Node, port, request, length + 7, reply);
    QcomQmiMessage parsed;
    assert(bytes && !qcom_qmi_parse(reply, bytes, &parsed));
    assert(parsed.type == QCOM_QMI_RESPONSE && parsed.transaction == 0x1234 && parsed.message == msg);
    assert(reply[7] == 2 && reply[8] == 4 && reply[10] == (error != 0) && reply[12] == error);
    assert(bytes == 7 + parsed.length);
}

/* E16Q: two successful OPENs followed by ALLOC_BUFF for file 1 on a
 * different port. The port numbers and allocation size are synthetic. */
static void replay_e16q(void)
{
    uint8_t other[1024] = {0};
    SocratesRmtfs fs = {
        .files = {{.snapshot = snapshot, .bytes = sizeof snapshot},
                  {.snapshot = other, .bytes = sizeof other}},
        .shared = shared, .base = 0xd1000000, .bytes = sizeof shared
    };
    QcomQrtr qrtr = {.remote_node = Node};
    uint8_t op[25] = {0,1,0,1,0,18,0,1,15,0};
    uint8_t alloc[] = {0,3,0,4,0,14,0,1,4,0,1,0,0,0,2,4,0,0,4,0,0};
    memcpy(op + 10, "/boot/modem_fs1", 15);
    assert(!socrates_rmtfs_request(&fs, &qrtr, 0, Node, 41, op, sizeof op, reply));
    assert(!fs.bound);
    qrtr.hello_received = 1;
    assert(socrates_rmtfs_request(&fs, &qrtr, 0, Node, 41, op, sizeof op, reply) == 21);
    assert(!reply[10] && reply[17] == 1);
    op[24] = '2';
    op[1] = 2;
    assert(socrates_rmtfs_request(&fs, &qrtr, 0, Node, 41, op, sizeof op, reply) == 21);
    assert(!reply[10] && reply[17] == 2);
    assert(socrates_rmtfs_request(&fs, &qrtr, 0, Node, 42, alloc, sizeof alloc, reply) == 25);
    assert(!reply[10] && reply[1] == 3 && reply[3] == 4 && reply[15] == 8);
    assert(reply[20] == 0xd1 && !reply[21] && !reply[22] && !reply[23] && !reply[24]);
    assert(fs.trace.switched_port && fs.trace.file == 1 && fs.files[0].window == sizeof shared);
    assert(!fs.files[1].window);
    /* Invalid sources cannot allocate or invalidate an existing grant. */
    alloc[18] = 2;
    assert(!socrates_rmtfs_request(&fs, &qrtr, 1, Node + 1, 42, alloc, sizeof alloc, reply));
    assert(!socrates_rmtfs_request(&fs, &qrtr, 0, Node, QCOM_QRTR_PORT_CTRL, alloc, sizeof alloc, reply));
    assert(!socrates_rmtfs_request(&fs, &qrtr, 0, Node, 0, alloc, sizeof alloc, reply));
    qrtr.remote_node = Node + 1;
    assert(!socrates_rmtfs_request(&fs, &qrtr, 0, Node + 1, 42, alloc, sizeof alloc, reply));
    assert(!strcmp(fs.trace.reason, "peer") && !fs.session && fs.files[0].window == sizeof shared);
    qrtr.remote_node = Node;
    assert(socrates_rmtfs_request(&fs, &qrtr, 1, Node, 42, alloc, sizeof alloc, reply) == 14);
    assert(reply[10] && !strcmp(fs.trace.reason, "handle") && !fs.files[0].window && !fs.files[1].handle);
    assert(socrates_rmtfs_request(&fs, &qrtr, 1, Node, 41, op, sizeof op, reply) == 21);
    assert(reply[17] == 3);
    puts("PASS E16Q OPEN/OPEN/ALLOC across ports, peer validation and reconnect");
}

int main(void)
{
    replay_e16q();
    const uint8_t open[] = {1, 15, 0, '/', 'b', 'o', 'o', 't', '/', 'm', 'o', 'd', 'e', 'm', '_', 'f', 's', '1'};
    uint8_t alloc[] = {1, 4, 0, 1, 0, 0, 0, 2, 4, 0, 0, 4, 0, 0};
    uint8_t request[] = {
        1, 4, 0, 1, 0, 0, 0,   /* handle */
        2, 1, 0, 0,            /* read direction */
        3, 25, 0, 2,           /* two vectors */
        1, 0, 0, 0, 0, 0, 0, 0xa1, 1, 0, 0, 0,
        0, 0, 0, 0, 0, 2, 0, 0xa1, 1, 0, 0, 0,
        4, 1, 0, 0,
    };
    send(Port, 1, open, sizeof open, 0);
    assert(reply[14] == 0x10 && reply[15] == 4 && reply[17] == 1);
    send(Port + 1, 1, open, sizeof open, 0);
    assert(reply[17] == 1 && service.trace.switched_port);
    send(Port + 1, 4, alloc, sizeof alloc, 0);
    assert(service.trace.switched_port && service.trace.window == sizeof shared);
    assert(reply[15] == 8 && reply[20] == 0xa1 && reply[24] == 0);
    memset(snapshot, 0x23, 512);
    memset(snapshot + 512, 0xab, 512);
    send(Port, 3, request, sizeof request, 0);
    assert(!memcmp(snapshot + 512, shared, 512));
    assert(!memcmp(snapshot, shared + 512, 512));

    request[10] = 1;
    memset(shared, 0x78, sizeof shared);
    put32(request + 31, service.base + sizeof shared);
    send(Port, 3, request, sizeof request, 1);
    assert(!strcmp(service.trace.reason, "window-end") && service.trace.index == 1);
    assert(snapshot[0] == 0x23 && snapshot[512] == 0xab);
    put32(request + 31, service.base + 512);
    send(Port + 1, 3, request, sizeof request, 0);
    assert(service.trace.switched_port);
    send(Port, 3, request, sizeof request, 0);
    assert(!service.trace.switched_port);
    assert(!memcmp(snapshot, shared, sizeof shared));

    send(Port, 5, alloc, 7, 0);
    assert(reply[14] == 0x10 && reply[15] == 1 && reply[17] == 0);
    request[12] = 24;
    send(Port, 3, request, sizeof request, 2);
    send(Port, 2, alloc, 7, 0);
    send(Port, 4, alloc, sizeof alloc, 1);
    send(Port + 1, 1, open, sizeof open, 0);
    assert(reply[17] == 2);
    ++session;
    alloc[3] = 2;
    send(Port + 1, 4, alloc, sizeof alloc, 1);
    send(Port + 1, 1, open, sizeof open, 0);
    assert(reply[17] == 3 && snapshot[0] == 0x78);
    /* Handle 3 remains open on Port+1. Handle 4 is a different file. */
    uint8_t open2[sizeof open], other[1024];
    memcpy(open2, open, sizeof open);
    open2[sizeof open - 1] = '2';
    service.files[1] = (SocratesRmtfsFile){.snapshot = other, .bytes = sizeof other};
    memset(other, 0xa9, sizeof other);
    alloc[3] = 3;
    send(Port + 1, 4, alloc, sizeof alloc, 0);
    send(Port, 1, open2, sizeof open2, 0);
    assert(reply[17] == 4);
    request[3] = 4;
    request[10] = 0;
    request[12] = 25;
    send(Port, 3, request, sizeof request, 0);
    assert(service.trace.reused && !service.trace.switched_port);
    send(Port + 1, 3, request, sizeof request, 0);
    assert(service.trace.reused && service.trace.switched_port);
    uint8_t close[] = {1,4,0,4,0,0,0};
    send(Port, 2, close, sizeof close, 0);
    send(Port + 1, 1, open2, sizeof open2, 0);
    assert(reply[17] == 5);
    request[3] = 5;
    request[sizeof request - 1] = 2;
    send(Port + 1, 3, request, sizeof request, 2);
    assert(!strcmp(service.trace.reason, "sync"));
    send(Port + 1, 3, request, sizeof request - 4, 0);
    assert(service.trace.reused && service.trace.implicit_sync && service.trace.file == 2);
    assert(!memcmp(shared, other, sizeof shared));
    request[sizeof request - 1] = 0;
    put32(request + 31, service.base - 512);
    send(Port + 1, 3, request, sizeof request, 1);
    assert(!strcmp(service.trace.reason, "below-base"));
    put32(request + 31, service.base + 512);
    put32(request + 27, 0xffffffff);
    send(Port + 1, 3, request, sizeof request, 1);
    assert(!strcmp(service.trace.reason, "file-bounds"));
    put32(request + 27, 0);
    alloc[3] = 5;
    put32(alloc + 10, 512);
    send(Port + 1, 4, alloc, sizeof alloc, 0);
    send(Port + 1, 3, request, sizeof request, 1);
    assert(!strcmp(service.trace.reason, "budget") && !service.trace.reused);
    alloc[3] = 3;
    send(Port + 1, 2, alloc, 7, 0);
    close[3] = 5;
    send(Port + 1, 2, close, sizeof close, 0);
    send(Port + 1, 1, open2, sizeof open2, 0);
    assert(reply[17] == 6);
    request[3] = 6;
    send(Port + 1, 3, request, sizeof request, 1);
    assert(!strcmp(service.trace.reason, "no-window"));
    alloc[3] = 6;
    send(Port + 1, 4, alloc, sizeof alloc, 0);
    socrates_rmtfs_reset(&service);
    send(Port + 1, 3, request, sizeof request, 1);
    assert(!strcmp(service.trace.reason, "handle"));
    assert(!socrates_rmtfs_request(&service, &router, session, Node, Port, request, 3, reply));
    assert(!strcmp(service.trace.reason, "frame") && !service.trace.message);
    puts("PASS RMTFS optional sync, same-peer window reuse, close, stale handles and bounds");
    puts("PASS Socrates RMTFS QMI 14, bounded IOVEC, volatile writes and session reset");
}
