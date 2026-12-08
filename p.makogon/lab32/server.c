#define _POSIX_C_SOURCE 200809L
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <time.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/select.h>
#include <sys/ioctl.h>
#include <sys/stream.h>     
#include <sys/stropts.h>   
#include <sys/filio.h>      

#define SOCK_PATH "/tmp/upper_socket_my_path"
#define BUF_SIZE 256
#define MAX_CLIENTS FD_SETSIZE

#ifndef SIGIO
#define SIGIO SIGPOLL
#endif

typedef struct {
    int fd;
    char buf[BUF_SIZE];
    int active;
} Client;

Client clients[MAX_CLIENTS];
int num_clients = 0;

static volatile sig_atomic_t g_stop = 0;
static volatile sig_atomic_t g_pend = 0;
static sigset_t sleep_mask;

static struct timespec t0;

void on_sigio(int sig) {
    (void)sig;
    g_pend = 1;
}

void on_stop(int sig) {
    (void)sig;
    g_stop = 1;
}

static void stamp(char *dst, size_t n) {
    struct timespec now;
    long s, ms;
    clock_gettime(CLOCK_MONOTONIC, &now);
    s  = (long)(now.tv_sec  - t0.tv_sec);
    ms = (long)(now.tv_nsec - t0.tv_nsec) / 1000000L;
    if (ms < 0) { ms += 1000; s--; }
    snprintf(dst, n, "[%5ld.%03ld]", s, ms);
}


static void say(const char *fmt, ...) {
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
}

static void arm_sig(int f) {
    int on = 1;
    int fl = fcntl(f, F_GETFL, 0);
    fcntl(f, F_SETOWN, getpid());
    fcntl(f, F_SETFL, (fl < 0 ? 0 : fl) | O_NONBLOCK);
    (void) ioctl(f, FIOASYNC, &on);
    if (ioctl(f, I_SETSIG, S_INPUT | S_MSG | S_HANGUP | S_ERROR) < 0)
        perror("I_SETSIG");
}

int main(void) {
    int server_fd;
    int client_fd;
    int log_fd;
    struct sockaddr_un addr;
    struct sigaction sa;
    int client_fds[MAX_CLIENTS];
    int max_fd;
    int i;
    char buf[8192];
    ssize_t n;

    clock_gettime(CLOCK_MONOTONIC, &t0);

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
    signal(SIGPIPE, SIG_IGN);

    // создаем сокет
    server_fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (server_fd == -1) {
        perror("socket");
        return 1;
    }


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

    for (i = 0; i < MAX_CLIENTS; ++i) {
        client_fds[i] = -1;
        clients[i].fd = -1;
        clients[i].active = 0;
    }

    printf("сервер ждёт подключения на %s...\n", SOCK_PATH);

    max_fd = server_fd;

    {
        sigset_t blk;
        sigemptyset(&blk); sigaddset(&blk, SIGIO);
        sigemptyset(&sleep_mask);
        sigprocmask(SIG_BLOCK, &blk, &sleep_mask);
    }

    arm_sig(server_fd);

    while (!g_stop) {
        while (!g_pend && !g_stop)
            sigsuspend(&sleep_mask);
        if (g_stop) break;
        g_pend = 0;

        // ============ обработка нового подключения ============
        while ((client_fd = accept(server_fd, NULL, NULL)) >= 0) {
            int added = 0;
            for (i = 0; i < MAX_CLIENTS; ++i) {
                if (client_fds[i] == -1) {
                    client_fds[i] = client_fd;
                    if (client_fd > max_fd) max_fd = client_fd;
                    say("Новый клиент (fd=%d)", client_fd);

                    Client *c = &clients[i];
                    c->fd = client_fd;
                    c->active = 1;
                    memset(c->buf, 0, BUF_SIZE);
                    arm_sig(client_fd);
                    added = 1;
                    break;
                }
            }
            if (!added) {
                say("отклонён fd=%d", client_fd);
                close(client_fd);
            }
        }
        if (client_fd == -1 && errno != EAGAIN && errno != EWOULDBLOCK
            && errno != EINTR)
            perror("accept");

        // ============= обработка данных ==============
        for (i = 0; i < MAX_CLIENTS; ++i) {
            Client *c = &clients[i];
            if (!c->active || c->fd <= 0) continue;

            for (;;) {
                n = read(c->fd, buf, sizeof(buf));
                if (n > 0) {
                    for (ssize_t j = 0; j < n; ++j)
                        buf[j] = (char)toupper((unsigned char)buf[j]);
                    /* данные — ТОЛЬКО в файл, без таймстампа и без вывода в консоль */
                    if (write(log_fd, buf, (size_t)n) == -1)
                        perror("write log");
                    continue;
                }
                if (n < 0 && errno == EINTR) continue;
                if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
                if (n == 0) {
                    say("Клиент (fd=%d) отключился", c->fd);
                    close(c->fd);
                    c->active = 0;
                    client_fds[i] = -1;

                    if (c->fd == max_fd) {
                        max_fd = server_fd;
                        for (int k = 0; k < MAX_CLIENTS; ++k)
                            if (client_fds[k] > max_fd) max_fd = client_fds[k];
                    }
                    c->fd = -1;
                }
                else {
                    perror("read");
                    close(c->fd);
                    c->active = 0;
                    client_fds[i] = -1;
                    c->fd = -1;
                }
                break;
            }
        }
    }

    for (i = 0; i < MAX_CLIENTS; ++i)
        if (client_fds[i] != -1) close(client_fds[i]);
    close(server_fd);
    close(log_fd);
    unlink(SOCK_PATH);

    return 0;
}