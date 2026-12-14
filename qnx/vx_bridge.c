/*
 * vx_bridge - TCP front door for the host-side LLM assistant.
 *
 * Each newline-terminated line from TCP port 5555 becomes one devctl() on
 * /dev/vehicle/cmd, and the verdict line goes back to the client. The bridge
 * never opens /dev/vehicle/state, so nothing the LLM says can change the
 * vehicle state. If the gate is unreachable the bridge fails closed (DENY).
 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "vs_qnx.h"

#define VS_BRIDGE_PORT 5555
#define VS_BUFFER_SIZE 512

static const char k_fail_closed[] = "DENY ? state=unknown reason=gate_unavailable\n";

static int write_all(int fd, const char *data, size_t length)
{
    while (length > 0) {
        ssize_t n = write(fd, data, length);
        if (n == -1) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        data += n;
        length -= (size_t)n;
    }
    return 0;
}

static int decide(int gate_fd, const char *request, char *verdict, size_t verdict_size)
{
    struct vs_devctl_msg msg;
    int allow = 0;
    int rc;

    (void)memset(&msg, 0, sizeof(msg));
    (void)strncpy(msg.text, request, sizeof(msg.text) - 1);

    /* QNX: devctl is one synchronous MsgSend - the verdict returns in the same buffer. */
    rc = devctl(gate_fd, VS_DCMD_DECIDE, &msg, sizeof(msg), &allow);
    if (rc != EOK) {
        fprintf(stderr, "vx_bridge: devctl failed: %s\n", strerror(rc));
        (void)snprintf(verdict, verdict_size, "%s", k_fail_closed);
        return -1;
    }
    msg.text[sizeof(msg.text) - 1] = '\0';
    (void)snprintf(verdict, verdict_size, "%s", msg.text);
    return 0;
}

static void handle_client(int client_fd, int gate_fd)
{
    char buffer[VS_BUFFER_SIZE];
    char verdict[VS_VERDICT_MAX];
    size_t used = 0;

    for (;;) {
        char *newline;
        ssize_t n = read(client_fd, buffer + used, sizeof(buffer) - used - 1);
        if (n == -1) {
            if (errno == EINTR) {
                continue;
            }
            perror("vx_bridge: read");
            return;
        }
        if (n == 0) {
            return;
        }
        used += (size_t)n;
        buffer[used] = '\0';

        while ((newline = strchr(buffer, '\n')) != NULL) {
            size_t consumed = (size_t)(newline - buffer) + 1;
            *newline = '\0';
            if (newline > buffer && newline[-1] == '\r') {
                newline[-1] = '\0';
            }
            (void)decide(gate_fd, buffer, verdict, sizeof(verdict));
            if (write_all(client_fd, verdict, strlen(verdict)) == -1) {
                perror("vx_bridge: write");
                return;
            }
            (void)memmove(buffer, buffer + consumed, used - consumed + 1);
            used -= consumed;
        }

        if (used >= sizeof(buffer) - 1) {
            /* Overlong line without newline: reject it and resynchronise. */
            if (write_all(client_fd, "DENY ? state=unknown reason=malformed\n", 38) == -1) {
                return;
            }
            used = 0;
            buffer[0] = '\0';
        }
    }
}

int main(void)
{
    struct sockaddr_in address;
    int server_fd;
    int gate_fd;
    int yes = 1;

    /* QNX: an fd from open() on a resmgr path is a message-passing connection. */
    gate_fd = open(VS_PATH_CMD, O_RDWR);
    if (gate_fd == -1) {
        perror("vx_bridge: open " VS_PATH_CMD " (is vehicle_gate running?)");
        return EXIT_FAILURE;
    }

    server_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd == -1) {
        perror("vx_bridge: socket");
        return EXIT_FAILURE;
    }
    if (setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes)) == -1) {
        perror("vx_bridge: setsockopt");
        return EXIT_FAILURE;
    }

    (void)memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    address.sin_port = htons(VS_BRIDGE_PORT);
    if (bind(server_fd, (struct sockaddr *)&address, sizeof(address)) == -1) {
        perror("vx_bridge: bind");
        return EXIT_FAILURE;
    }
    if (listen(server_fd, 4) == -1) {
        perror("vx_bridge: listen");
        return EXIT_FAILURE;
    }
    printf("vx_bridge: listening on tcp/%d -> %s\n", VS_BRIDGE_PORT, VS_PATH_CMD);
    (void)fflush(stdout);

    for (;;) {
        int client_fd = accept(server_fd, NULL, NULL);
        if (client_fd == -1) {
            if (errno == EINTR) {
                continue;
            }
            perror("vx_bridge: accept");
            return EXIT_FAILURE;
        }
        handle_client(client_fd, gate_fd);
        if (close(client_fd) == -1) {
            perror("vx_bridge: close");
        }
    }
}
