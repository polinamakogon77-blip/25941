#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <ctype.h>
#include <sys/socket.h>
#include <sys/un.h>

#define SOCK_PATH "/tmp/upper_socket"
#define BUF_SIZE 256
#define MAX_CLIENTS FD_SETSIZE


int main(void) {
    int server_fd, client_fd; // дескрипторы
    struct sockaddr_un addr;
    fd_set master_set, read_set; // главный набор дескрипторов, копия
    int client_fds[MAX_CLIENTS];
    int max_fd;
    char buf[BUF_SIZE];
    ssize_t n;


    // создаем сокет
    server_fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (server_fd == -1) {
        perror("socket");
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

    for (int i = 0; i < MAX_CLIENTS; ++i) client_fds[i] = -1;
    FD_ZERO(&master_set);
    FD_SET(server_fd, &master_set); // добавляем слушающий сокет
    max_fd = server_fd;

    while(1) {
        read_set = master_set;

        if (select(max_fd + 1, &read_set, NULL, NULL, NULL) == -1) {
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
                        printf("Новый клиент (fd=%d)\n", client_fd);
                        added = 1;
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
        for (int i = 0; i < MAX_CLIENTS; ++i) {
            int fd = client_fds[i];
            if (fd == -1) continue;

            if (FD_ISSET(fd, &read_set)) {
                n = read(fd, buf, sizeof(buf));
                if (n > 0) {
                    for (ssize_t j = 0; j < n; ++j)
                        buf[j] = (char)toupper((unsigned char)buf[j]);
                    if (write(STDOUT_FILENO, buf, (size_t)n) == -1) perror("write stdout");
                } 
                else if (n == 0) {
                    printf("\nКлиент (fd=%d) отключился\n", fd);
                    close(fd);

                    FD_CLR(fd, &master_set);
                    client_fds[i] = -1;

                    if (fd == max_fd) {
                        while (max_fd > server_fd && client_fds[max_fd] == -1) max_fd -= 1;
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
    unlink(SOCK_PATH);

    return 0;
}