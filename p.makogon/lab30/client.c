#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/un.h>

#define SOCK_PATH "/tmp/upper_socket"
#define BUF_SIZE 256


int main(int argc, char *argv[]) {
    int sock_fd; 
    struct sockaddr_un addr;
    char buf[BUF_SIZE];
    ssize_t n;

    if (argc < 2) {
        fprintf(stderr, "нужен текст для отправки\n", argv[0]);
        return 1;
    }

    // создаем сокет
    sock_fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (sock_fd == -1) {
        perror("socket");
        return 1;
    }

    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, SOCK_PATH, sizeof(addr.sun_path) - 1);

    // подключаемся к серверу по адресу
    if (connect(sock_fd, (struct sockaddr *)&addr, sizeof(addr)) == -1) {
        perror("connect");
        close(sock_fd);
        return 1;
    }

    // отправляем текст
    size_t total = strlen(argv[1]);
    size_t sent = 0;
    while (sent < total) {
        ssize_t w = write(sock_fd, argv[1] + sent, total - sent);
        if (w == -1) {
            perror("write");
            close(sock_fd);
            return 1;
        }
        sent += (size_t)w;
    }

    close(sock_fd);

    return 0;
}