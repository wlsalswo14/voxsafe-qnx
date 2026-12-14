#ifndef VOXSAFE_VS_QNX_H
#define VOXSAFE_VS_QNX_H

/* Names shared by vehicle_gate, vx_bridge and alert_pulse (QNX only). */

#include <devctl.h>
#include <sys/neutrino.h>

#include "vs_core.h"

/* LLM-facing node: commands only. Mode 0666. */
#define VS_PATH_CMD "/dev/vehicle/cmd"
/* Vehicle-bus node: state changes only. Mode 0600, so the LLM side cannot write it. */
#define VS_PATH_STATE "/dev/vehicle/state"

/* User pulse codes must start at _PULSE_CODE_MINAVAIL; lower codes are kernel-reserved. */
#define VS_PULSE_CODE_ALERT (_PULSE_CODE_MINAVAIL + 1)

/* One devctl() round trip: the request line goes in, the verdict line comes back. */
struct vs_devctl_msg {
    char text[VS_VERDICT_MAX];
};

/* __DIOTF = data travels to and from the resource manager in the same message. */
#define VS_DCMD_DECIDE __DIOTF(_DCMD_MISC, 0x56, struct vs_devctl_msg)

#endif
