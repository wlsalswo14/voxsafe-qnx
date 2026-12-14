#include "vs_core.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "policy_table.h"

static int is_space(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

/* Copy line into buf without leading/trailing blanks. Returns length or -1. */
static int copy_trimmed(const char *line, char *buf, size_t size)
{
    const char *start;
    const char *end;
    size_t length;

    if (line == NULL || buf == NULL || size == 0) {
        return -1;
    }
    start = line;
    while (*start != '\0' && is_space(*start)) {
        ++start;
    }
    end = start + strlen(start);
    while (end > start && is_space(end[-1])) {
        --end;
    }
    length = (size_t)(end - start);
    if (length >= size) {
        return -1;
    }
    memcpy(buf, start, length);
    buf[length] = '\0';
    return (int)length;
}

/* Terminate the first token in place and return the rest of the line. */
static char *split_token(char *text)
{
    while (*text != '\0' && !is_space(*text)) {
        ++text;
    }
    if (*text == '\0') {
        return text;
    }
    *text++ = '\0';
    while (*text != '\0' && is_space(*text)) {
        ++text;
    }
    return text;
}

static int state_from_name(const char *name)
{
    int index;
    for (index = 0; index < VS_STATE_COUNT; ++index) {
        if (strcmp(name, vs_state_names[index]) == 0) {
            return index;
        }
    }
    return -1;
}

static int command_from_name(const char *name)
{
    int index;
    for (index = 0; index < VS_CMD_COUNT; ++index) {
        if (strcmp(name, vs_cmd_names[index]) == 0) {
            return index;
        }
    }
    return -1;
}

static int parse_long(const char *text, long *value)
{
    char *end = NULL;
    long parsed;

    if (*text == '\0') {
        return 0;
    }
    errno = 0;
    parsed = strtol(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0') {
        return 0;
    }
    *value = parsed;
    return 1;
}

static int optional_one_of(const char *value, const char *const *choices, size_t count)
{
    size_t index;
    if (value[0] == '\0') {
        return 1;
    }
    for (index = 0; index < count; ++index) {
        if (strcmp(value, choices[index]) == 0) {
            return 1;
        }
    }
    return 0;
}

/* Safety-relevant argument checks. Free-text args only get a length bound. */
static int params_valid(int cmd, const char *arg)
{
    static const char *const door_sides[] = { "left", "right" };
    static const char *const unlock_scopes[] = { "all", "driver", "passenger" };
    long celsius;

    if (strlen(arg) >= VS_ARG_MAX) {
        return 0;
    }
    switch (cmd) {
    case VS_CMD_SET_TEMPERATURE:
        if (!parse_long(arg, &celsius)) {
            return 0;
        }
        return celsius >= VS_TEMP_MIN && celsius <= VS_TEMP_MAX;
    case VS_CMD_OPEN_DOOR:
        return optional_one_of(arg, door_sides, sizeof(door_sides) / sizeof(door_sides[0]));
    case VS_CMD_UNLOCK_DOORS:
        return optional_one_of(arg, unlock_scopes,
                               sizeof(unlock_scopes) / sizeof(unlock_scopes[0]));
    default:
        return 1;
    }
}

const char *vs_state_name(int state)
{
    if (state < 0 || state >= VS_STATE_COUNT) {
        return "unknown";
    }
    return vs_state_names[state];
}

void vs_gate_init(vs_gate_t *gate)
{
    memset(gate, 0, sizeof(*gate));
    gate->state = VS_PARKED;
}

static int verdict(vs_gate_t *gate, int allow, const char *command, const char *reason,
                   char *out, size_t out_size)
{
    if (allow) {
        ++gate->allows;
    } else {
        ++gate->denies;
    }
    if (out != NULL && out_size > 0) {
        (void)snprintf(out, out_size, "%s %s state=%s reason=%s\n", allow ? "ALLOW" : "DENY",
                       command, vs_state_name(gate->state), reason);
    }
    return allow;
}

int vs_gate_command(vs_gate_t *gate, const char *line, char *out, size_t out_size)
{
    char buf[VS_LINE_MAX];
    char *name;
    char *arg;
    int cmd;

    if (copy_trimmed(line, buf, sizeof(buf)) <= 0) {
        return verdict(gate, 0, "?", "malformed", out, out_size);
    }
    name = buf;
    arg = split_token(name);
    if (strcmp(name, "CMD") == 0) {
        name = arg;
        arg = split_token(name);
    }
    if (*name == '\0') {
        return verdict(gate, 0, "?", "malformed", out, out_size);
    }
    cmd = command_from_name(name);
    if (cmd < 0) {
        /* Never echo unknown caller text back into logs or replies. */
        return verdict(gate, 0, "?", "unknown_command", out, out_size);
    }
    if (!vs_allowed[gate->state][cmd]) {
        return verdict(gate, 0, vs_cmd_names[cmd], "command_not_allowed", out, out_size);
    }
    if (!params_valid(cmd, arg)) {
        return verdict(gate, 0, vs_cmd_names[cmd], "invalid_params", out, out_size);
    }
    return verdict(gate, 1, vs_cmd_names[cmd], "allowed", out, out_size);
}

int vs_gate_set_state(vs_gate_t *gate, const char *line, char *out, size_t out_size)
{
    char buf[VS_LINE_MAX];
    char *name;
    int next;

    if (copy_trimmed(line, buf, sizeof(buf)) <= 0) {
        (void)snprintf(out, out_size, "ERR state reason=malformed\n");
        return -1;
    }
    name = buf;
    if (strncmp(name, "STATE", 5) == 0 && (name[5] == '\0' || is_space(name[5]))) {
        name = split_token(name);
    }
    next = state_from_name(name);
    if (next < 0) {
        (void)snprintf(out, out_size, "ERR state reason=unknown_state\n");
        return -1;
    }
    gate->state = next;
    (void)snprintf(out, out_size, "STATE %s ok\n", vs_state_name(next));
    return 0;
}

void vs_gate_alert(vs_gate_t *gate, unsigned long latency_us, char *out, size_t out_size)
{
    gate->state = VS_EMERGENCY;
    ++gate->alerts;
    gate->last_alert_latency_us = latency_us;
    if (out != NULL && out_size > 0) {
        (void)snprintf(out, out_size, "ALERT collision prio=%d state=%s latency_us=%lu\n",
                       VS_PRIO_ALERT, vs_state_name(gate->state), latency_us);
    }
}

void vs_gate_status(const vs_gate_t *gate, char *out, size_t out_size)
{
    (void)snprintf(out, out_size,
                   "state=%s allows=%lu denies=%lu alerts=%lu last_alert_latency_us=%lu\n",
                   vs_state_name(gate->state), gate->allows, gate->denies, gate->alerts,
                   gate->last_alert_latency_us);
}
