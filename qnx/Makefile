# Build from the repository root with:  make -C qnx
#
#   make                       QNX 8.0 x86_64 (QEMU / x86 boards), needs the SDP env (qnxsdp-env)
#   make VARIANT=aarch64le     QNX 8.0 aarch64 (Raspberry Pi 5)
#   make host-test             host gcc build of the portable core (used by CI)

VARIANT ?= x86_64
ifeq ($(VARIANT),aarch64le)
QCC_TARGET := gcc_ntoaarch64le
else
QCC_TARGET := gcc_ntox86_64
endif

QCC ?= qcc
QCFLAGS ?= -V$(QCC_TARGET) -Wall -O2
HOSTCC ?= cc
HOSTCFLAGS ?= -std=c99 -Wall -Wextra -Werror -pedantic -O2

CORE_DEPS := vs_core.c vs_core.h policy_table.h
TARGETS := vehicle_gate vx_bridge alert_pulse

.PHONY: all clean host-test header

all: $(TARGETS)

vehicle_gate: vehicle_gate.c vs_qnx.h $(CORE_DEPS)
	$(QCC) $(QCFLAGS) -o $@ vehicle_gate.c vs_core.c

# io-sock exposes the BSD socket API through libsocket.
vx_bridge: vx_bridge.c vs_qnx.h vs_core.h
	$(QCC) $(QCFLAGS) -o $@ vx_bridge.c -lsocket

alert_pulse: alert_pulse.c vs_qnx.h policy_table.h
	$(QCC) $(QCFLAGS) -o $@ alert_pulse.c

# Regenerate the decision table from the single policy file.
header:
	python3 ../tools/gen_policy_header.py ../policy/policy.json policy_table.h

host-test: vs_cli

vs_cli: vs_cli.c $(CORE_DEPS)
	$(HOSTCC) $(HOSTCFLAGS) -o $@ vs_cli.c vs_core.c

clean:
	rm -f $(TARGETS) vs_cli vs_cli.exe
