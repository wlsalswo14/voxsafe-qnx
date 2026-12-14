#ifndef VOXSAFE_VS_CORE_H
#define VOXSAFE_VS_CORE_H

/*
 * Portable decision core of the VoxSafe gate.
 *
 * This file has no QNX dependency on purpose: the same object file is linked
 * into the QNX resource manager (vehicle_gate) and into a host test harness
 * (vs_cli) so the exact C decision logic can be checked in CI against the
 * Python policy mirror. No function here allocates memory.
 *
 * Wire format (one line in, one line out):
 *   in : CMD <command> [arg]            e.g. "CMD set_temperature 22"
 *   out: ALLOW <command> state=<s> reason=allowed
 *        DENY <command|?> state=<s> reason=<code>
 * reason codes match host/policy.py: allowed, command_not_allowed,
 * unknown_command, invalid_params, malformed.
 */

#include <stddef.h>

#define VS_LINE_MAX 128
#define VS_VERDICT_MAX 160
#define VS_ARG_MAX 64

typedef struct {
    int state;                       /* enum vs_state from policy_table.h */
    unsigned long allows;
    unsigned long denies;
    unsigned long alerts;
    unsigned long last_alert_latency_us;
} vs_gate_t;

void vs_gate_init(vs_gate_t *gate);

/* Decide one command line. Returns 1 for ALLOW, 0 for DENY. */
int vs_gate_command(vs_gate_t *gate, const char *line, char *out, size_t out_size);

/* Apply a state line ("driving" or "STATE driving"). Returns 0 or -1. */
int vs_gate_set_state(vs_gate_t *gate, const char *line, char *out, size_t out_size);

/* Collision alert: force the emergency state and record pulse latency. */
void vs_gate_alert(vs_gate_t *gate, unsigned long latency_us, char *out, size_t out_size);

/* One-line status report for reads of the state node. */
void vs_gate_status(const vs_gate_t *gate, char *out, size_t out_size);

const char *vs_state_name(int state);

#endif
