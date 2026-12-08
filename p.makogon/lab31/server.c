#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <ctype.h>
#include <fcntl.h>
#include <signal.h>
#include <errno.h>
#include <sys/socket.h>
#include <sys/un.h>

#define SOCK_PATH "/tmp/upper_socket_my_path"
#define BUF_SIZE 256

static volatile sig_atomic_t g_stop = 0;

static void on_signal(int sig) {
    (void)sig;
    g_stop = 1;
}

int main(void) {
    int server_fd, client_fd; // дескрипторы
    int log_fd;
    struct sockaddr_un addr;
    char buf[BUF_SIZE];
    ssize_t n;

    // создаем сокет
    server_fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (server_fd == -1) {
        perror("socket");
        return 1;
    }

    // открываем файл для записи (очищается при каждом запуске)
    log_fd = open("/tmp/server_output.txt", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (log_fd == -1) {
        perror("open");
        close(server_fd);
        return 1;
    }

    // удаляем старый файл сокета (чтобы не упал bind)
    unlink(SOCK_PATH);

    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, SOCK_PATH, sizeof(addr.sun_path) - 1);

    // привязываем к адресу
    if (bind(server_fd, (struct sockaddr *)&addr, sizeof(addr)) == -1) {
        perror("bind");
        close(server_fd);
        close(log_fd);
        return 1;
    }

    // слушаем
    if (listen(server_fd, 5) == -1) {
        perror("listen");
        close(server_fd);
        close(log_fd);
        unlink(SOCK_PATH);
        return 1;
    }

    printf("сервер ждёт подключения на %s...\n", SOCK_PATH);

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    while (!g_stop) {
        // ============ обработка нового подключения ============
        client_fd = accept(server_fd, NULL, NULL); // блокируется: следующий не принят
        if (client_fd == -1) {
            if (errno == EINTR && g_stop) break;
            if (errno == EINTR) continue;
            perror("accept");
            continue;
        }

        printf("Новый клиент (fd=%d)\n", client_fd);

        // ============= обработка данных ==============
        for (;;) { // обслуживаем ОДНОГО до EOF
            n = read(client_fd, buf, sizeof(buf)); // блокируется до данных
            if (n > 0) {
                for (ssize_t j = 0; j < n; ++j)
                    buf[j] = (char)toupper((unsigned char)buf[j]);
                if (write(log_fd, buf, (size_t)n) == -1) perror("write log");
                continue;
            }
            if (n == 0) {
                printf("\nКлиент (fd=%d) отключился\n", client_fd);
                close(client_fd);
                break;
            }
            if (errno == EINTR) {
                if (g_stop) { close(client_fd); break; }
                continue;
            }
            perror("read");
            close(client_fd);
            break;
        }
    }

    close(server_fd);
    close(log_fd);
    unlink(SOCK_PATH);

    return 0;
}