#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>

#define VS_BRIDGE_PORT 5555
#define VS_DEVICE_PATH "/dev/vehicle"
#define VS_BUFFER_SIZE 512

static int handle_client(int client_fd)
{
    char buffer[VS_BUFFER_SIZE];
    size_t used = 0;
    char request[VS_BUFFER_SIZE];
    char verdict[VS_BUFFER_SIZE];
    int vehicle_fd;
    ssize_t n;

    vehicle_fd = open(VS_DEVICE_PATH, O_RDWR);
    if (vehicle_fd == -1) {
        perror("voxsafe: open /dev/vehicle");
        return -1;
    }

    for (;;) {
        n = read(client_fd, buffer + used, sizeof(buffer) - used - 1);
        if (n == -1) {
            if (errno == EINTR) {
                continue;
            }
            perror("voxsafe: read client");
            close(vehicle_fd);
            return -1;
        }
        if (n == 0) {
            break;
        }
        used += (size_t)n;
        buffer[used] = '\0';

        char *newline = strchr(buffer, '\n');
        while (newline != NULL) {
            size_t request_length = (size_t)(newline - buffer);
            if (request_length > 0 && buffer[request_length - 1] == '\r') {
                --request_length;
            }
            if (request_length > 0) {
                memcpy(request, buffer, request_length);
                request[request_length] = '\0';

                if (write(vehicle_fd, request, request_length) != (ssize_t)request_length) {
                    perror("voxsafe: write /dev/vehicle");
                    close(vehicle_fd);
                    return -1;
                }
                if (lseek(vehicle_fd, 0, SEEK_SET) == -1) {
                    perror("voxsafe: lseek /dev/vehicle");
                    close(vehicle_fd);
                    return -1;
                }

                n = read(vehicle_fd, verdict, sizeof(verdict) - 1);
                if (n == -1) {
                    if (errno == EINTR) {
                        continue;
                    }
                    perror("voxsafe: read /dev/vehicle");
                    close(vehicle_fd);
                    return -1;
                }
                verdict[n] = '\0';
                if (write(client_fd, verdict, (size_t)n) != n) {
                    perror("voxsafe: write client");
                    close(vehicle_fd);
                    return -1;
                }
            }

            memmove(buffer, newline + 1, used - (size_t)(newline + 1 - buffer));
            used -= (size_t)(newline + 1 - buffer);
            buffer[used] = '\0';
            newline = strchr(buffer, '\n');
        }
    }

    close(vehicle_fd);
    return 0;
}

int main(void)
{
    int server_fd;
    int client_fd;
    struct sockaddr_in address;
    int yes = 1;

    server_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd == -1) {
        perror("voxsafe: socket");
        return 1;
    }
    if (setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes)) == -1) {
        perror("voxsafe: setsockopt");
        close(server_fd);
        return 1;
    }

    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    address.sin_port = htons(VS_BRIDGE_PORT);

    if (bind(server_fd, (struct sockaddr *)&address, sizeof(address)) == -1) {
        perror("voxsafe: bind");
        close(server_fd);
        return 1;
    }
    if (listen(server_fd, 1) == -1) {
        perror("voxsafe: listen");
        close(server_fd);
        return 1;
    }

    for (;;) {
        client_fd = accept(server_fd, NULL, NULL);
        if (client_fd == -1) {
            if (errno == EINTR) {
                continue;
            }
            perror("voxsafe: accept");
            close(server_fd);
            return 1;
        }
        if (handle_client(client_fd) == -1) {
            close(client_fd);
            continue;
        }
        close(client_fd);
    }
}
