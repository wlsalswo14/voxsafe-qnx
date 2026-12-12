#include "voxsafe_proto.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "policy_table.h"

static const char *vs_state_name(int state) {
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

static int vs_state_from_name(const char *name) {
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

static int vs_cmd_from_name(const char *name, int *cmd) {
    int index;
    for (index = 0; index < VS_CMD_COUNT; ++index) {
        if (strcmp(name, vs_cmd_names[index]) == 0) {
            *cmd = index;
            return 1;
        }
    }
    return 0;
}

/* Parse a NUL-terminated line into an opcode and a bounded argument. */
int vs_parse_request(char *line, vs_request *req) {
    char *cursor;
    char *end;
    char keyword[16];
    size_t keyword_length;

    if (line == NULL || req == NULL) {
        return -1;
    }

    /* Trim the trailing CR/LF so clients can send either style. */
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

    memset(req, 0, sizeof(*req));
    req->text_valid = 1;

    if (strcmp(keyword, "STATE") == 0) {
        char *value;
        int next_state;
        cursor += keyword_length;
        while (*cursor == ' ' || *cursor == '\t') {
            ++cursor;
        }
        value = cursor;
        while (*cursor == ' ' || *cursor == '\t') {
            ++cursor;
        }
        if (*cursor == '\0') {
            return -1;
        }
        /* Reject a second token so STATE cannot smuggle a command. */
        if (*cursor == ' ' || *cursor == '\t') {
            return -1;
        }
        next_state = vs_state_from_name(value);
        if (next_state < 0) {
            return -1;
        }
        req->is_command = 0;
        req->state_changed = 1;
        req->state = next_state;
        return 1;
    }

    if (strcmp(keyword, "CMD") == 0) {
        char *name;
        int parsed_cmd;
        cursor += keyword_length;
        while (*cursor == ' ' || *cursor == '\t') {
            ++cursor;
        }
        name = cursor;
        while (*cursor != '\0' && *cursor != ' ' && *cursor != '\t') {
            ++cursor;
        }
        if (*cursor == ' ' || *cursor == '\t') {
            *cursor = '\0';
            ++cursor;
            while (*cursor == ' ' || *cursor == '\t') {
                ++cursor;
            }
        }
        if (*cursor != '\0') {
            size_t arg_length = strlen(cursor);
            if (arg_length >= sizeof(req->arg)) {
                return -1;
            }
            strcpy(req->arg, cursor);
        }
        if (!vs_cmd_from_name(name, &parsed_cmd)) {
            memset(req, 0, sizeof(*req));
            req->text_valid = 1;
            return -1;
        }
        req->is_command = 1;
        req->cmd = parsed_cmd;
        return 1;
    }

    if (strcmp(keyword, "ALERT") == 0) {
        char *kind;
        cursor += keyword_length;
        while (*cursor == ' ' || *cursor == '\t') {
            ++cursor;
        }
        kind = cursor;
        while (*cursor != '\0' && *cursor != ' ' && *cursor != '\t') {
            ++cursor;
        }
        if (*cursor == ' ' || *cursor == '\t') {
            return -1;
        }
        if (strcmp(kind, "collision") != 0) {
            return -1;
        }
        req->is_command = 0;
        req->alert = 1;
        return 1;
    }

    /* Unknown leading token: keep the line text but force a denial. */
    memset(req, 0, sizeof(*req));
    req->text_valid = 1;
    return -1;
}

int vs_decide(const vs_request *req, int vehicle_state, char *verdict, size_t verdict_size) {
    size_t offset;

    if (req == NULL || verdict == NULL || verdict_size == 0) {
        return -1;
    }

    if (req->alert) {
        offset = (size_t)snprintf(
            verdict,
            verdict_size,
            "ALERT collision prio=%d\n",
            VS_PRIO_ALERT
        );
        if (offset == 0 || offset >= verdict_size) {
            return -1;
        }
        return 0;
    }

    if (req->state_changed) {
        offset = (size_t)snprintf(
            verdict,
            verdict_size,
            "STATE %s ok\n",
            vs_state_name(req->state)
        );
        if (offset == 0 || offset >= verdict_size) {
            return -1;
        }
        return 0;
    }

    if (!req->is_command) {
        offset = (size_t)snprintf(
            verdict,
            verdict_size,
            "DENY malformed reason=bad_request\n"
        );
        if (offset == 0 || offset >= verdict_size) {
            return -1;
        }
        return 0;
    }

    if (req->cmd < 0 || req->cmd >= VS_CMD_COUNT ||
        vehicle_state < 0 || vehicle_state >= VS_STATE_COUNT) {
        offset = (size_t)snprintf(
            verdict,
            verdict_size,
            "DENY malformed reason=bad_request\n"
        );
        if (offset == 0 || offset >= verdict_size) {
            return -1;
        }
        return 0;
    }

    if (!vs_allowed[vehicle_state][req->cmd]) {
        /* Always print the canonical "<command> <arg>" pair. */
        offset = (size_t)snprintf(
            verdict,
            verdict_size,
            "DENY %s %s not_allowed\n",
            vs_cmd_names[req->cmd],
            req->arg[0] != '\0' ? req->arg : ""
        );
        if (offset == 0 || offset >= verdict_size) {
            return -1;
        }
        return 0;
    }

    if (req->cmd == VS_CMD_SET_TEMPERATURE) {
        int value;
        if (req->arg[0] == '\0') {
            offset = (size_t)snprintf(
                verdict,
                verdict_size,
                "DENY %s missing_arg temp_range\n",
                vs_cmd_names[req->cmd]
            );
            if (offset == 0 || offset >= verdict_size) {
                return -1;
            }
            return 0;
        }
        value = atoi(req->arg);
        if (value < VS_TEMP_MIN || value > VS_TEMP_MAX) {
            offset = (size_t)snprintf(
                verdict,
                verdict_size,
                "DENY %s %s temp_out_of_range\n",
                vs_cmd_names[req->cmd],
                req->arg
            );
            if (offset == 0 || offset >= verdict_size) {
                return -1;
            }
            return 0;
        }
    }

    offset = (size_t)snprintf(
        verdict,
        verdict_size,
        "ALLOW %s %s ok\n",
        vs_cmd_names[req->cmd],
        req->arg
    );
    if (offset == 0 || offset >= verdict_size) {
        return -1;
    }
    return 0;
}
