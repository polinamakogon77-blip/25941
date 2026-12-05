#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <sys/socket.h>
#include <sys/un.h>

#define SOCK_PATH "/tmp/upper_socket"

int main(int argc, char *argv[]) {
    if (argc < 2) {
        fprintf(stderr, "Usage: %s <file>\n", argv[0]);
        return 1;
    }

    FILE *f = fopen(argv[1], "r");
    if (!f) { perror(argv[1]); return 1; }

    int sock_fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (sock_fd == -1) { perror("socket"); fclose(f); return 1; }

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, SOCK_PATH, sizeof(addr.sun_path) - 1);

    if (connect(sock_fd, (struct sockaddr *)&addr, sizeof(addr)) == -1) {
        perror("connect"); close(sock_fd); fclose(f); return 1;
    }

    int c;
    while ((c = fgetc(f)) != EOF) {
        char ch = (char)c;
        if (write(sock_fd, &ch, 1) == -1) { perror("write"); break; }
        fprintf(stderr, "[%s] отправил '%c'\n", argv[1], (c == '\n') ? ' ' : ch);

        struct timespec ts = { .tv_sec = 0, .tv_nsec = 300000000 }; 
        while (nanosleep(&ts, &ts) == -1 && errno == EINTR) { }
    }

    close(sock_fd);
    fclose(f);
    return 0;
}