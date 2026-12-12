#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/iofunc.h>
#include <sys/neutrino.h>
#include <sys/stat.h>
#include <unistd.h>

#include "policy_table.h"

#define VS_DEVICE_PATH "/dev/vehicle"
#define VS_CHANNEL_NAME "voxsafe_gate"
#define VS_PULSE_ALERT 1
#define VS_LINE_MAX 128
#define VS_VERDICT_MAX 192

static dispatch_t *g_dpp;
static int g_state = VS_PARKED;
static int g_alert_pending;
static char g_last_verdict[VS_VERDICT_MAX];

/*
 * QNX-specific API: attach the collision pulse to the dispatch so an external
 * sender can preempt a pending vehicle request.
 */
static int alert_pulse_callback(void *arg, int code, int *id)
{
    (void)arg;
    (void)id;

    if (code == VS_PULSE_ALERT) {
        g_alert_pending = 1;
        slogf(_SLOG_DEFAULT, _SLOG_DEBUG, "voxsafe: collision alert pulse received");
    }
    return 0;
}

static const char *state_name(int state)
{
    switch (state) {
    case VS_PARKED:
        return "parked";
    case VS_DRIVING:
        return "driving";
    case VS_EMERGENCY:
        return "emergency";
    default:
        return "unknown";
    }
}

static int state_from_name(const char *name)
{
    if (strcmp(name, "parked") == 0) {
        return VS_PARKED;
    }
    if (strcmp(name, "driving") == 0) {
        return VS_DRIVING;
    }
    if (strcmp(name, "emergency") == 0) {
        return VS_EMERGENCY;
    }
    return -1;
}

static int command_from_name(const char *name, int *cmd)
{
    int index;
    for (index = 0; index < VS_CMD_COUNT; ++index) {
        if (strcmp(name, vs_cmd_names[index]) == 0) {
            *cmd = index;
            return 1;
        }
    }
    return 0;
}

static int parse_int(const char *text, int *value)
{
    char *end = NULL;
    long parsed;

    if (text == NULL || *text == '\0') {
        return 0;
    }
    parsed = strtol(text, &end, 10);
    if (end == text || *end != '\0') {
        return 0;
    }
    *value = (int)parsed;
    return 1;
}

/*
 * Decode one text line. Return 1 for a valid request, 0 for an empty line,
 * and -1 for a malformed request. The request is stack-resident so the hot
 * path performs no allocation.
 */
static int parse_request(char *line, int *state_changed, int *state, int *is_cmd,
                        int *cmd, int *celsius, char *arg, size_t arg_size)
{
    char *cursor;
    char *end;
    char keyword[16];
    size_t keyword_length;

    if (line == NULL || state_changed == NULL || state == NULL || is_cmd == NULL ||
        cmd == NULL || celsius == NULL || arg == NULL || arg_size == 0) {
        return -1;
    }

    *state_changed = 0;
    *state = g_state;
    *is_cmd = 0;
    *cmd = -1;
    *celsius = 0;
    arg[0] = '\0';

    end = line + strlen(line);
    while (end > line && (end[-1] == '\n' || end[-1] == '\r')) {
        --end;
    }
    *end = '\0';

    cursor = line;
    while (*cursor == ' ' || *cursor == '\t') {
        ++cursor;
    }
    if (*cursor == '\0') {
        return 0;
    }

    keyword_length = 0;
    while (keyword_length < sizeof(keyword) - 1 &&
           cursor[keyword_length] != '\0' && cursor[keyword_length] != ' ' &&
           cursor[keyword_length] != '\t') {
        ++keyword_length;
    }
    keyword[keyword_length] = '\0';
    if (keyword_length == 0) {
        return 0;
    }

    if (strcmp(keyword, "STATE") == 0) {
        char *value = cursor + keyword_length;
        int next_state;
        while (*value == ' ' || *value == '\t') {
            ++value;
        }
        if (*value == '\0') {
            return -1;
        }
        next_state = state_from_name(value);
        if (next_state < 0) {
            return -1;
        }
        *state_changed = 1;
        *state = next_state;
        return 1;
    }

    if (strcmp(keyword, "CMD") == 0) {
        char *name = cursor + keyword_length;
        char *arg_start;
        while (*name == ' ' || *name == '\t') {
            ++name;
        }
        arg_start = name;
        while (*arg_start != '\0' && *arg_start != ' ' && *arg_start != '\t') {
            ++arg_start;
        }
        if (*arg_start == ' ' || *arg_start == '\t') {
            *arg_start = '\0';
            ++arg_start;
            while (*arg_start == ' ' || *arg_start == '\t') {
                ++arg_start;
            }
        }
        if (strlen(arg_start) >= arg_size) {
            return -1;
        }
        strcpy(arg, arg_start);
        if (!command_from_name(name, cmd)) {
            *cmd = -1;
            return 1;
        }
        *is_cmd = 1;
        if (*cmd == VS_CMD_SET_TEMPERATURE && !parse_int(arg, celsius)) {
            *celsius = -1;
        }
        return 1;
    }

    if (strcmp(keyword, "ALERT") == 0) {
        char *kind = cursor + keyword_length;
        while (*kind == ' ' || *kind == '\t') {
            ++kind;
        }
        if (strcmp(kind, "collision") != 0) {
            return -1;
        }
        *is_cmd = 0;
        return 1;
    }

    *cmd = -1;
    return 1;
}

static void make_verdict(const char *request, int vehicle_state, char *verdict,
                         size_t verdict_size)
{
    int state_changed;
    int state;
    int is_cmd;
    int cmd;
    int celsius;
    char arg[64];
    int parsed;

    parsed = parse_request((char *)request, &state_changed, &state, &is_cmd,
                          &cmd, &celsius, arg, sizeof(arg));
    if (parsed <= 0) {
        snprintf(verdict, verdict_size, "DENY malformed reason=bad_request\n");
        return;
    }

    if (!is_cmd) {
        if (strncmp(request, "ALERT", 5) == 0) {
            snprintf(verdict, verdict_size, "ALERT collision prio=%d\n", VS_PRIO_ALERT);
            return;
        }
        snprintf(verdict, verdict_size, "STATE %s ok\n", state_name(state));
        return;
    }

    if (cmd < 0 || cmd >= VS_CMD_COUNT || vehicle_state < 0 ||
        vehicle_state >= VS_STATE_COUNT) {
        snprintf(verdict, verdict_size, "DENY malformed reason=bad_request\n");
        return;
    }

    if (!vs_allowed[vehicle_state][cmd]) {
        snprintf(verdict, verdict_size, "DENY %s %s not_allowed\n",
                 vs_cmd_names[cmd], state_name(vehicle_state));
        return;
    }

    if (cmd == VS_CMD_SET_TEMPERATURE) {
        if (celsius < VS_TEMP_MIN || celsius > VS_TEMP_MAX) {
            snprintf(verdict, verdict_size,
                     "DENY set_temperature %s temp_out_of_range\n",
                     state_name(vehicle_state));
            return;
        }
    }

    snprintf(verdict, verdict_size, "ALLOW %s %s ok\n",
             vs_cmd_names[cmd], state_name(vehicle_state));
}

static int gate_open(resmgr_call_t *ctp, iofunc_ocb_t *ocb)
{
    (void)ctp;
    (void)ocb;
    return EOK;
}

static int gate_close(resmgr_call_t *ctp, iofunc_ocb_t *ocb)
{
    (void)ctp;
    (void)ocb;
    return EOK;
}

static int gate_unblock(resmgr_call_t *ctp, iofunc_ocb_t *ocb)
{
    (void)ctp;
    (void)ocb;
    return EOK;
}

/*
 * QNX-specific API: handle a read from /dev/vehicle and return the pending
 * alert (if any) or the most recent decision line.
 */
static int gate_read(resmgr_call_t *ctp, iofunc_ocb_t *ocb, void *reserved,
                    int *xfer)
{
    char verdict[VS_VERDICT_MAX];
    size_t length;
    (void)ocb;
    (void)reserved;

    if (g_alert_pending) {
        snprintf(verdict, sizeof(verdict), "ALERT collision prio=%d\n", VS_PRIO_ALERT);
        g_alert_pending = 0;
    } else {
        snprintf(verdict, sizeof(verdict), "%s", g_last_verdict);
    }

    length = strlen(verdict);
    if ((size_t)*xfer < length) {
        length = (size_t)*xfer;
    }
    if (length > 0) {
        if (MsgWrite(ctp->rpid, verdict, length) != (ssize_t)length) {
            ctp->status = EIO;
            return -1;
        }
    }
    ctp->status = EOK;
    *xfer = (int)length;
    return 0;
}

/*
 * QNX-specific API: handle a write from the host, parse one text line, apply
 * the policy, remember the verdict, and log it with slogf.
 */
static int gate_write(resmgr_call_t *ctp, iofunc_ocb_t *ocb, void *reserved,
                     int *xfer)
{
    char request[VS_LINE_MAX];
    ssize_t received;
    char verdict[VS_VERDICT_MAX];
    int state_changed;
    int state;
    int is_cmd;
    int cmd;
    int celsius;
    char arg[64];
    size_t length;
    (void)ocb;
    (void)reserved;

    received = MsgReceive(ctp->rpid, request, sizeof(request), NULL);
    if (received == -1) {
        ctp->status = errno;
        return -1;
    }
    if (received == 0) {
        ctp->status = EOK;
        *xfer = 0;
        return 0;
    }

    request[received] = '\0';
    make_verdict(request, g_state, verdict, sizeof(verdict));
    length = strlen(verdict);
    if (length >= sizeof(g_last_verdict)) {
        length = sizeof(g_last_verdict) - 1;
    }
    memcpy(g_last_verdict, verdict, length + 1);

    if (parse_request(request, &state_changed, &state, &is_cmd, &cmd,
                      &celsius, arg, sizeof(arg)) == 1 && state_changed) {
        g_state = state;
    }

    slogf(_SLOG_DEFAULT, _SLOG_DEBUG, "voxsafe: request=[%s] verdict=[%s]",
          request, verdict);

    (void)ctp;
    *xfer = (int)length;
    ctp->status = EOK;
    return 0;
}

static int gate_control(resmgr_call_t *ctp, iofunc_ocb_t *ocb, unsigned int cmd,
                       void *reserved)
{
    (void)ocb;
    (void)reserved;
    if (cmd == _IO_CTRL) {
        return EOK;
    }
    return ENOSYS;
}

int main(void)
{
    iofunc_attr_t attr;
    iofunc_func_t func_table;
    dispatch_context_t *ctp;
    int chid;

    /* QNX-specific API: create the dispatch object used by the manager loop. */
    g_dpp = dispatch_create();
    if (g_dpp == NULL) {
        slogf(_SLOG_ERROR, _SLOG_ERROR, "voxsafe: dispatch_create failed");
        return 1;
    }

    /* QNX-specific API: initialize default POSIX resource-manager callbacks. */
    iofunc_func_init(&func_table, gate_open, gate_close, gate_unblock,
                     gate_read, gate_write, gate_control);

    /* QNX-specific API: initialize the attribute for /dev/vehicle. */
    iofunc_attr_init(&attr, S_IFIFO, -1, NULL);

    /*
     * QNX-specific API: attach the resource manager at /dev/vehicle with the
     * parsed protocol callbacks.
     */
    if (resmgr_attach(g_dpp, &attr, VS_DEVICE_PATH, _FTYPE_ANY, 0,
                      &func_table, NULL) == -1) {
        slogf(_SLOG_ERROR, _SLOG_ERROR, "voxsafe: resmgr_attach failed: %s",
              strerror(errno));
        dispatch_context_free(ctp);
        dispatch_destroy(g_dpp);
        return 1;
    }

    /*
     * QNX-specific API: attach the collision pulse to the dispatch so the
     * alert preempts normal vehicle commands.
     */
    if (pulse_attach(g_dpp, VS_PULSE_ALERT, PADTYPE_OTHER,
                     alert_pulse_callback, NULL) == -1) {
        slogf(_SLOG_ERROR, _SLOG_ERROR, "voxsafe: pulse_attach failed: %s",
              strerror(errno));
        dispatch_context_free(ctp);
        dispatch_destroy(g_dpp);
        return 1;
    }

    /*
     * QNX-specific API: publish a named channel so alert_pulse.c can find the
     * gate without knowing its numeric channel ID.
     */
    chid = name_attach(NULL, VS_CHANNEL_NAME, 0, 0, 0);
    if (chid == -1) {
        slogf(_SLOG_ERROR, _SLOG_ERROR, "voxsafe: name_attach failed: %s",
              strerror(errno));
        dispatch_context_free(ctp);
        dispatch_destroy(g_dpp);
        return 1;
    }
    (void)chid;

    /* QNX-specific API: allocate a dispatch context for each incoming request. */
    ctp = dispatch_context_alloc(g_dpp);
    if (ctp == NULL) {
        slogf(_SLOG_ERROR, _SLOG_ERROR, "voxsafe: dispatch_context_alloc failed");
        name_unlink(VS_CHANNEL_NAME);
        dispatch_destroy(g_dpp);
        return 1;
    }

    /* QNX-specific API: block until a request or pulse arrives. */
    for (;;) {
        ctp = dispatch_block(ctp);
        if (ctp == NULL) {
            break;
        }
        /* QNX-specific API: dispatch the prepared message or pulse. */
        if (dispatch_handler(ctp) == -1) {
            break;
        }
    }

    dispatch_context_free(ctp);
    name_unlink(VS_CHANNEL_NAME);
    dispatch_destroy(g_dpp);
    return 0;
}
