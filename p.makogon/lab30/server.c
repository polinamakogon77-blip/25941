#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <ctype.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <signal.h>

#define SOCK_PATH "/tmp/upper_socket"
#define BUF_SIZE 256

static int server_fd_global = -1;

static void on_sigint(int sig) {
    (void)sig;
    if (server_fd_global != -1) close(server_fd_global);
    unlink(SOCK_PATH);
    _exit(0);
}


int main(void) {
    int server_fd, client_fd; // дескрипторы
    struct sockaddr_un addr;
    char buf[BUF_SIZE];
    ssize_t n;

    struct sigaction sa;
    sa.sa_handler = on_sigint;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    // создаем сокет
    server_fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (server_fd == -1) {
        perror("socket");
        return 1;
    }

    server_fd_global = server_fd;  

    // удаляем старый файл сокета (чтобы не упал bind)
    unlink(SOCK_PATH);

    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, SOCK_PATH, sizeof(addr.sun_path) - 1);

    // привязываем к адресу
    if (bind(server_fd, (struct sockaddr *)&addr, sizeof(addr)) == -1) {
        perror("bind");
        close(server_fd);
        return 1;
    }

    // слушаем
    if (listen(server_fd, 1) == -1) {
        perror("listen");
        close(server_fd);
        unlink(SOCK_PATH);
        return 1;
    }

    printf("сервер ждёт подключения на %s...\n", SOCK_PATH);

    // принимаем соединение
    client_fd = accept(server_fd, NULL, NULL);
    if (client_fd == -1) {
        perror("accept");
        close(server_fd);
        unlink(SOCK_PATH);
        return 1;
    }

    printf("клиент подключился. Читаем текст:\n");

    // читаем данные 
    while ((n = read(client_fd, buf, sizeof(buf))) > 0) {
        for (ssize_t i = 0; i < n; i++) {
            buf[i] = (char)toupper((unsigned char)buf[i]);
        }
        if (write(STDOUT_FILENO, buf, (size_t)n) == -1) {
            perror("write stdout");
            break;
        }
    }

    if (n == -1) perror("read");

    printf("\nсоединение закрыто\n");
    close(client_fd);
    close(server_fd);
    unlink(SOCK_PATH);

    return 0;
}