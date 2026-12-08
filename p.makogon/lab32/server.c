#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/select.h>
#include <sys/asynch.h>
#include <sys/time.h>

#define SOCK_PATH "/tmp/upper_socket_my_path"
#define BUF_SIZE 256
#define MAX_CLIENTS FD_SETSIZE

typedef struct {
    int fd;
    char buf[BUF_SIZE];
    aio_result_t result;
    int active;
    int need_restart;
} Client;

Client clients[MAX_CLIENTS];
int num_clients = 0;

static volatile sig_atomic_t g_stop = 0;

void on_sigio(int sig) {
    (void)sig;
}

void on_stop(int sig) {
    (void)sig;
    g_stop = 1;
}

static void start_aioread(Client *c) {
    memset(c->buf, 0, BUF_SIZE);
    if (aioread(c->fd, c->buf, BUF_SIZE - 1, 0, SEEK_SET, &c->result) == -1
        && errno != EINPROGRESS) {
        perror("aioread");
        close(c->fd);
        c->active = 0;
        c->fd = -1;
    }
}

int main(void) {
    int server_fd;
    int client_fd;
    int log_fd;
    struct sockaddr_un addr;
    struct sigaction sa;
    int client_fds[MAX_CLIENTS];
    int max_fd;

    // обработчик SIGIO
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_sigio;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGIO, &sa, NULL);

    // обработчик SIGINT/SIGTERM для нормального завершения
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_stop;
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

    for (int i = 0; i < MAX_CLIENTS; ++i) {
        client_fds[i] = -1;
        clients[i].fd = -1;
        clients[i].active = 0;
        clients[i].need_restart = 0;
    }

    printf("сервер ждёт подключения на %s...\n", SOCK_PATH);

    max_fd = server_fd;

    while (!g_stop) {
        // ============ обработка нового подключения ============
        fd_set rfds;
        struct timeval tv = {0, 100000};
        FD_ZERO(&rfds);
        FD_SET(server_fd, &rfds);

        if (select(server_fd + 1, &rfds, NULL, NULL, &tv) == -1) {
            if (errno != EINTR) {
                perror("select");
                break;
            }
        }

        if (FD_ISSET(server_fd, &rfds)) {
            do {
                client_fd = accept(server_fd, NULL, NULL);
            } while (client_fd == -1 && errno == EINTR);

            if (client_fd == -1) {
                perror("accept");
            }
            else {
                int added = 0;
                for (int i = 0; i < MAX_CLIENTS; ++i) {
                    if (client_fds[i] == -1) {
                        client_fds[i] = client_fd;
                        if (client_fd > max_fd) max_fd = client_fd;
                        printf("Новый клиент (fd=%d)\n", client_fd);

                        Client *c = &clients[i];
                        c->fd = client_fd;
                        c->active = 1;
                        c->need_restart = 0;
                        start_aioread(c);

                        if (c->active) added = 1;
                        else client_fds[i] = -1;
                        break;
                    }
                }
                if (!added) {
                    fprintf(stderr, "отклонён fd=%d\n", client_fd);
                    close(client_fd);
                }
            }
        }

        // ============= обработка данных ==============
        struct timeval timeout = {0, 100000};
        aio_result_t *res;
        while ((res = aiowait(&timeout)) != NULL && res != (aio_result_t *)-1) {
            Client *c = NULL;
            for (int i = 0; i < MAX_CLIENTS; ++i) {
                if (clients[i].active && &clients[i].result == res) {
                    c = &clients[i];
                    break;
                }
            }
            if (!c) continue;

            ssize_t got = res->aio_return;

            if (got > 0) {
                for (ssize_t j = 0; j < got; ++j)
                    c->buf[j] = (char)toupper((unsigned char)c->buf[j]);
                if (write(log_fd, c->buf, (size_t)got) == -1) perror("write log");

                start_aioread(c);
                if (!c->active) {
                    for (int i = 0; i < MAX_CLIENTS; ++i)
                        if (&clients[i] == c) { client_fds[i] = -1; break; }
                }
            }
            else if (got == 0) {
                printf("\nКлиент (fd=%d) отключился\n", c->fd);
                close(c->fd);
                c->active = 0;
                c->need_restart = 0;
                for (int i = 0; i < MAX_CLIENTS; ++i)
                    if (&clients[i] == c) { client_fds[i] = -1; break; }

                if (c->fd == max_fd) {
                    max_fd = server_fd;
                    for (int k = 0; k < MAX_CLIENTS; ++k)
                        if (client_fds[k] > max_fd) max_fd = client_fds[k];
                }
                c->fd = -1;
            }
            else {
                if (res->aio_errno == EAGAIN || res->aio_errno == EINTR) {
                    start_aioread(c);
                } else {
                    perror("aioread");
                    close(c->fd);
                    c->active = 0;
                    c->need_restart = 0;
                    for (int i = 0; i < MAX_CLIENTS; ++i)
                        if (&clients[i] == c) { client_fds[i] = -1; break; }
                    c->fd = -1;
                }
            }

            timeout.tv_sec = 0;
            timeout.tv_nsec = 0; /* дальше — без ожидания, только готовые */
        }

        if (res == (aio_result_t *)-1
            && errno != EINTR && errno != EAGAIN && errno != EINVAL) {
            perror("aiowait");
            break;
        }
    }

    for (int i = 0; i < MAX_CLIENTS; ++i)
        if (client_fds[i] != -1) close(client_fds[i]);
    close(server_fd);
    close(log_fd);
    unlink(SOCK_PATH);

    return 0;
}