/*
 * vehicle_gate - VoxSafe safety gate as a QNX 8.0 resource manager.
 *
 *   /dev/vehicle/cmd    write/read or devctl(VS_DCMD_DECIDE): command verdicts
 *   /dev/vehicle/state  write a state (parked|driving|emergency), read counters
 *   pulse VS_PULSE_CODE_ALERT (priority 30): collision -> emergency state
 *
 * Single-threaded dispatch loop: every request is serialized, so the policy
 * state needs no locks. No heap allocation after start-up.
 */
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/iofunc.h>
#include <sys/neutrino.h>
#include <sys/stat.h>
#include <sys/syspage.h>
#include <unistd.h>

#include "vs_core.h"
#include "vs_qnx.h"

static vs_gate_t g_gate;
static char g_last_verdict[VS_VERDICT_MAX];
static struct vs_devctl_msg g_devctl_reply;

static resmgr_connect_funcs_t g_connect_funcs;
static resmgr_io_funcs_t g_io_funcs;
static iofunc_attr_t g_cmd_attr;
static iofunc_attr_t g_state_attr;

/* QNX: sched_curpriority shows the priority this thread inherited from the sender. */
static int current_priority(void)
{
    struct sched_param param;
    int policy;

    if (pthread_getschedparam(pthread_self(), &policy, &param) != EOK) {
        return -1;
    }
    return param.sched_curpriority;
}

static void log_line(const char *source, const char *reply)
{
    printf("[gate prio=%2d] %-6s %s", current_priority(), source, reply);
    (void)fflush(stdout);
}

/* Run every newline-separated line of one write through the policy core. */
static void handle_text(int is_state_node, char *text)
{
    char *line = text;
    char reply[VS_VERDICT_MAX];

    while (line != NULL && *line != '\0') {
        char *next = strchr(line, '\n');
        if (next != NULL) {
            *next++ = '\0';
        }
        if (line[0] != '\0' && line[0] != '\r') {
            if (is_state_node) {
                (void)vs_gate_set_state(&g_gate, line, reply, sizeof(reply));
                log_line("state", reply);
            } else {
                (void)vs_gate_command(&g_gate, line, reply, sizeof(reply));
                log_line("cmd", reply);
            }
            (void)memcpy(g_last_verdict, reply, sizeof(g_last_verdict));
        }
        line = next;
    }
}

/* QNX resmgr read handler: cat /dev/vehicle/cmd prints the last verdict. */
static int io_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb)
{
    char status[VS_VERDICT_MAX];
    const char *source;
    size_t length;
    size_t nbytes = 0;
    int rc;

    /* QNX: iofunc_read_verify checks the open mode and permissions for us. */
    rc = iofunc_read_verify(ctp, msg, ocb, NULL);
    if (rc != EOK) {
        return rc;
    }
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) {
        return ENOSYS;
    }

    if (ocb->attr == &g_state_attr) {
        vs_gate_status(&g_gate, status, sizeof(status));
        source = status;
    } else {
        source = g_last_verdict;
    }
    length = strlen(source);
    if (ocb->offset < (off_t)length) {
        nbytes = length - (size_t)ocb->offset;
        if (nbytes > _IO_READ_GET_NBYTES(msg)) {
            nbytes = _IO_READ_GET_NBYTES(msg);
        }
    }

    /* QNX: reply directly because the buffer lives on this stack frame. */
    if (MsgReply(ctp->rcvid, (long)nbytes, source + (nbytes > 0 ? ocb->offset : 0), nbytes) == -1) {
        perror("vehicle_gate: MsgReply(read)");
        return _RESMGR_NOREPLY;
    }
    ocb->offset += (off_t)nbytes;
    if (nbytes > 0) {
        ocb->attr->flags |= IOFUNC_ATTR_ATIME;
    }
    return _RESMGR_NOREPLY;
}

/* QNX resmgr write handler: echo "CMD open_trunk" > /dev/vehicle/cmd */
static int io_write(resmgr_context_t *ctp, io_write_t *msg, RESMGR_OCB_T *ocb)
{
    char text[VS_LINE_MAX * 2];
    size_t nbytes;
    size_t take;
    ssize_t got;
    int rc;

    /* QNX: iofunc_write_verify rejects handles that were not opened for writing. */
    rc = iofunc_write_verify(ctp, msg, ocb, NULL);
    if (rc != EOK) {
        return rc;
    }
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) {
        return ENOSYS;
    }

    nbytes = _IO_WRITE_GET_NBYTES(msg);
    take = nbytes < sizeof(text) - 1 ? nbytes : sizeof(text) - 1;
    /* QNX: resmgr_msgget copies the payload that follows the io_write header. */
    got = resmgr_msgget(ctp, text, take, sizeof(msg->i));
    if (got == -1) {
        return errno;
    }
    text[got] = '\0';

    handle_text(ocb->attr == &g_state_attr, text);
    ocb->offset = 0; /* a read on the same handle now returns the new verdict */

    _IO_SET_WRITE_NBYTES(ctp, nbytes);
    if (nbytes > 0) {
        ocb->attr->flags |= IOFUNC_ATTR_MTIME | IOFUNC_ATTR_CTIME;
    }
    return _RESMGR_NPARTS(0);
}

/* QNX resmgr devctl handler: one synchronous MsgSend carries request and verdict. */
static int io_devctl(resmgr_context_t *ctp, io_devctl_t *msg, RESMGR_OCB_T *ocb)
{
    char line[VS_LINE_MAX];
    size_t take;
    ssize_t got;
    int allow;
    int rc;

    /* QNX: let the library answer the standard DCMD_ALL_* commands first. */
    rc = iofunc_devctl_default(ctp, msg, ocb);
    if (rc != (int)_RESMGR_DEFAULT) {
        return rc;
    }
    if (msg->i.dcmd != VS_DCMD_DECIDE) {
        return ENOSYS;
    }
    if (ocb->attr != &g_cmd_attr) {
        return EPERM;
    }

    take = msg->i.nbytes < sizeof(line) - 1 ? msg->i.nbytes : sizeof(line) - 1;
    /* QNX: copy the request out before the reply overwrites the shared buffer. */
    got = resmgr_msgget(ctp, line, take, sizeof(msg->i));
    if (got == -1) {
        return errno;
    }
    line[got] = '\0';

    (void)memset(&g_devctl_reply, 0, sizeof(g_devctl_reply));
    allow = vs_gate_command(&g_gate, line, g_devctl_reply.text, sizeof(g_devctl_reply.text));
    log_line("devctl", g_devctl_reply.text);
    (void)memcpy(g_last_verdict, g_devctl_reply.text, sizeof(g_last_verdict));

    (void)memset(&msg->o, 0, sizeof(msg->o));
    msg->o.ret_val = allow;
    msg->o.nbytes = sizeof(g_devctl_reply);
    /* QNX: reply with two parts, the devctl header and the static verdict buffer. */
    SETIOV(&ctp->iov[0], &msg->o, sizeof(msg->o));
    SETIOV(&ctp->iov[1], &g_devctl_reply, sizeof(g_devctl_reply));
    return _RESMGR_NPARTS(2);
}

/* QNX pulse handler: the collision pulse preempts queued commands at priority 30. */
static int alert_pulse_handler(message_context_t *ctp, int code, unsigned flags, void *handle)
{
    char reply[VS_VERDICT_MAX];
    uint32_t sent;
    uint32_t delta;
    uint64_t cycles_per_sec;
    unsigned long latency_us = 0;

    (void)code;
    (void)flags;
    (void)handle;

    /* QNX: ClockCycles() is the free-running cycle counter; the pulse carries the
     * sender's low 32 bits, so unsigned subtraction handles wrap-around. */
    sent = (uint32_t)ctp->msg->pulse.value.sival_int;
    delta = (uint32_t)ClockCycles() - sent;
    /* QNX: the system page publishes the cycle counter frequency. */
    cycles_per_sec = SYSPAGE_ENTRY(qtime)->cycles_per_sec;
    if (cycles_per_sec > 0) {
        latency_us = (unsigned long)(((uint64_t)delta * 1000000ULL) / cycles_per_sec);
    }

    vs_gate_alert(&g_gate, latency_us, reply, sizeof(reply));
    log_line("pulse", reply);
    (void)memcpy(g_last_verdict, reply, sizeof(g_last_verdict));
    return 0;
}

int main(void)
{
    dispatch_t *dpp;
    dispatch_context_t *ctp;
    resmgr_attr_t resmgr_attr;

    vs_gate_init(&g_gate);
    (void)snprintf(g_last_verdict, sizeof(g_last_verdict), "READY state=%s\n",
                   vs_state_name(g_gate.state));

    /* QNX: dispatch_create makes the channel that receives messages and pulses. */
    dpp = dispatch_create();
    if (dpp == NULL) {
        perror("vehicle_gate: dispatch_create");
        return EXIT_FAILURE;
    }

    (void)memset(&resmgr_attr, 0, sizeof(resmgr_attr));
    resmgr_attr.nparts_max = 2;
    resmgr_attr.msg_max_size = 2048;

    /* QNX: start from the default POSIX handlers, then override read/write/devctl. */
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &g_connect_funcs, _RESMGR_IO_NFUNCS, &g_io_funcs);
    g_io_funcs.read = io_read;
    g_io_funcs.write = io_write;
    g_io_funcs.devctl = io_devctl;

    /* QNX: the attribute's mode is enforced by iofunc_open_default on every open(). */
    iofunc_attr_init(&g_cmd_attr, S_IFCHR | 0666, NULL, NULL);
    iofunc_attr_init(&g_state_attr, S_IFCHR | 0600, NULL, NULL);

    /* QNX: resmgr_attach registers a pathname with the process manager. */
    if (resmgr_attach(dpp, &resmgr_attr, VS_PATH_CMD, _FTYPE_ANY, 0, &g_connect_funcs,
                      &g_io_funcs, &g_cmd_attr) == -1) {
        perror("vehicle_gate: resmgr_attach " VS_PATH_CMD);
        return EXIT_FAILURE;
    }
    if (resmgr_attach(dpp, &resmgr_attr, VS_PATH_STATE, _FTYPE_ANY, 0, &g_connect_funcs,
                      &g_io_funcs, &g_state_attr) == -1) {
        perror("vehicle_gate: resmgr_attach " VS_PATH_STATE);
        return EXIT_FAILURE;
    }

    /* QNX: route our pulse code on the same channel to alert_pulse_handler. */
    if (pulse_attach(dpp, 0, VS_PULSE_CODE_ALERT, alert_pulse_handler, NULL) == -1) {
        perror("vehicle_gate: pulse_attach");
        return EXIT_FAILURE;
    }

    /* QNX: one context holds the receive buffer for the single dispatch thread. */
    ctp = dispatch_context_alloc(dpp);
    if (ctp == NULL) {
        perror("vehicle_gate: dispatch_context_alloc");
        return EXIT_FAILURE;
    }

    printf("vehicle_gate: ready on %s and %s (state=%s)\n", VS_PATH_CMD, VS_PATH_STATE,
           vs_state_name(g_gate.state));
    (void)fflush(stdout);

    for (;;) {
        /* QNX: dispatch_block waits in MsgReceive for a message or pulse. */
        ctp = dispatch_block(ctp);
        if (ctp == NULL) {
            perror("vehicle_gate: dispatch_block");
            return EXIT_FAILURE;
        }
        /* QNX: dispatch_handler calls the matching resmgr or pulse handler. */
        (void)dispatch_handler(ctp);
    }
}
