#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <ctype.h>
#include <fcntl.h>
#include <signal.h>
#include <errno.h>
#include <time.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/select.h>

#define SOCK_PATH "/tmp/upper_socket_my_path"
#define BUF_SIZE 256
#define MAX_CLIENTS FD_SETSIZE

static volatile sig_atomic_t g_stop = 0;

static void on_signal(int sig) {
    (void)sig;
    g_stop = 1;
}

static struct timespec t0;

static void stamp(char *dst, size_t n) {
    struct timespec now;
    long s, ms;
    clock_gettime(CLOCK_MONOTONIC, &now);
    s  = (long)(now.tv_sec  - t0.tv_sec);
    ms = (long)(now.tv_nsec - t0.tv_nsec) / 1000000L;
    if (ms < 0) { ms += 1000; s--; }
    snprintf(dst, n, "[%5ld.%03ld]", s, ms);
}

static void say(int log_fd, const char *fmt, ...) {
    char buf[512], ts[32];
    va_list ap;
    int n;
    stamp(ts, sizeof ts);
    va_start(ap, fmt);
    n = snprintf(buf, sizeof buf - 2, "%s ", ts);
    n += vsnprintf(buf + n, sizeof buf - 2 - n, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    buf[n++] = '\n';
    if (write(STDOUT_FILENO, buf, (size_t)n) == -1) {}
    if (write(log_fd, buf, (size_t)n) == -1) {}
}

int main(void) {
    int server_fd, client_fd; // дескрипторы
    int log_fd;
    struct sockaddr_un addr;
    fd_set master_set, read_set; 
    int client_fds[MAX_CLIENTS];
    int max_fd;
    char buf[BUF_SIZE];
    ssize_t n;

    clock_gettime(CLOCK_MONOTONIC, &t0);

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

    for (int i = 0; i < MAX_CLIENTS; ++i) client_fds[i] = -1;
    FD_ZERO(&master_set);
    FD_SET(server_fd, &master_set); // добавляем слушающий сокет
    max_fd = server_fd;

    while(!g_stop) {
        read_set = master_set;

        if (select(max_fd + 1, &read_set, NULL, NULL, NULL) == -1) {
            if (errno == EINTR) break;
            perror("select");
            break;
        }

        // ============ обработка нового подключения ============
        if (FD_ISSET(server_fd, &read_set)) {
            client_fd = accept(server_fd, NULL, NULL); // новый сокет для новго клиента
            if (client_fd == -1) {
                perror("accept");
            }
            else {
                // ищем свободный слот
                int added = 0;
                for (int i = 0; i < MAX_CLIENTS; ++i) {
                    if (client_fds[i] == -1) {
                        client_fds[i] = client_fd;
                        FD_SET(client_fd, &master_set); // добавляем в главный набор
                        if (client_fd > max_fd) max_fd = client_fd;
                        say(log_fd, "Новый клиент (fd=%d)", client_fd);
                        added = 1;
                        break;
                    }
                }
                if (!added) {
                    say(log_fd, "отклонён fd=%d", client_fd);
                    close(client_fd);
                }
            }
        }

        // ============= обработка данных ==============
        for (int i = 0; i < MAX_CLIENTS; ++i) {
            int fd = client_fds[i];
            if (fd == -1) continue;

            if (FD_ISSET(fd, &read_set)) {
                n = read(fd, buf, sizeof(buf));
                if (n > 0) {
                    for (ssize_t j = 0; j < n; ++j)
                        buf[j] = (char)toupper((unsigned char)buf[j]);
                    char out[BUF_SIZE + 64], ts[32];
                    stamp(ts, sizeof ts);
                    int m = snprintf(out, sizeof out, "%s fd=%d: ", ts, fd);
                    if (m > 0 && m + n <= (int)sizeof out) {
                        memcpy(out + m, buf, (size_t)n);
                        m += (int)n;
                    }
                    if (m > 0) {
                        if (write(STDOUT_FILENO, out, (size_t)m) == -1) {}
                        if (write(log_fd, out, (size_t)m) == -1) {}
                    }
                } 
                else if (n == 0) {
                    say(log_fd, "Клиент (fd=%d) отключился", fd);
                    close(fd);

                    FD_CLR(fd, &master_set);
                    client_fds[i] = -1;

                    if (fd == max_fd) {
                        max_fd = server_fd;
                        for (int k = 0; k < MAX_CLIENTS; ++k)
                            if (client_fds[k] > max_fd) max_fd = client_fds[k];
                    }
                } 
                else {
                    perror("read");
                    close(fd);
                    FD_CLR(fd, &master_set);
                    client_fds[i] = -1;
                }
            }
        }
    }

    for (int i = 0; i < MAX_CLIENTS; ++i)
        if (client_fds[i] != -1) close(client_fds[i]);
    close(server_fd);
    close(log_fd);
    unlink(SOCK_PATH);

    return 0;
}