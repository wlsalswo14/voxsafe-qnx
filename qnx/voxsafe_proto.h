#ifndef VOXSAFE_PROTO_H
#define VOXSAFE_PROTO_H

/*
 * Shared line protocol for the /dev/vehicle gatekeeper.
 *
 * A request line is one of:
 *   STATE parked|driving|emergency
 *   CMD <command> [arg...]
 *   ALERT <kind>
 *
 * Replies are newline terminated and are intentionally small so they fit a
 * fixed-size resource-manager message buffer. Alert replies carry the static
 * priority from the voice policy.
 */

#define VS_VEHICLE_LINE_MAX 128
#define VS_ALERT_PRESENT 1
#define VS_ALERT_NONE 0

/*
 * The packet is filled by vs_parse_request() and consumed by vs_decide().
 * Keeping it stack-resident means the hot path never allocates.
 */
typedef struct {
    int is_command;
    int state_changed;
    int alert;
    int text_valid;
    int celsius;
    int state;
    int cmd;
    char arg[32];
} vs_request;

/* Decode one NUL-terminated line in place. Returns 1 for a known request,
 * 0 for an empty or malformed line, and -1 for a request that must be denied. */
int vs_parse_request(char *line, vs_request *req);

/*
 * Evaluate a request against the current vehicle state and policy table.
 * Writes the complete newline-terminated verdict into verdict.
 * Returns 0 on success, -1 if the verdict buffer is too small or the request
 * cannot be represented. Alert requests use VS_PRIO_ALERT directly.
 */
int vs_decide(const vs_request *req, int vehicle_state, char *verdict, size_t verdict_size);

#endif
