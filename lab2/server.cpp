#include <iostream>
#include <cstring>
#include <cstdlib>
#include <cerrno>
#include <csignal>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
using namespace std;
static volatile sig_atomic_t was_sighup = 0;
extern "C" void sighup_handler(int) {
    was_sighup = 1;   
}
int main(int argc, char *argv[]) {
    const int port = (argc > 1) ? atoi(argv[1]) : 8080;

 
    const int server_fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd == -1) { perror("socket"); return EXIT_FAILURE; }
    int opt = 1;
    if (::setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR,
                     &opt, sizeof(opt)) == -1) {
        perror("setsockopt");
        ::close(server_fd);
        return EXIT_FAILURE;
    }
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    address.sin_port = htons(static_cast<uint16_t>(port));
    if (::bind(server_fd, reinterpret_cast<sockaddr *>(&address),
               sizeof(address)) == -1) {
        perror("bind");
        ::close(server_fd);
        return EXIT_FAILURE;
    }
    if (::listen(server_fd, 16) == -1) {
        perror("listen");
        ::close(server_fd);
        return EXIT_FAILURE;
    }
    cout << "Server listening on port " << port
         << " (PID " << ::getpid() << ")\n" << flush;
    struct sigaction action{};
    action.sa_handler = sighup_handler;
    sigemptyset(&action.sa_mask);
    action.sa_flags = 0;  
    if (::sigaction(SIGHUP, &action, nullptr) == -1) {
        perror("sigaction");
        ::close(server_fd);
        return EXIT_FAILURE;
    }
    sigset_t blocked_mask, original_mask;
    sigemptyset(&blocked_mask);
    sigaddset(&blocked_mask, SIGHUP);
    if (::sigprocmask(SIG_BLOCK, &blocked_mask, &original_mask) == -1) {
        perror("sigprocmask");
        ::close(server_fd);
        return EXIT_FAILURE;
    }
    int client_fd = -1;
    char buffer[4096];
    bool running = true;
    while (running) {
        fd_set read_fds;
        FD_ZERO(&read_fds);
        FD_SET(server_fd, &read_fds);

        int max_fd = server_fd;
        if (client_fd != -1) {
            FD_SET(client_fd, &read_fds);
            if (client_fd > max_fd) max_fd = client_fd;
        }
        const int ready = ::pselect(max_fd + 1, &read_fds, nullptr, nullptr,
                                    nullptr, &original_mask);
        if (ready == -1) {
            if (errno == EINTR) {
                if (was_sighup) {
                    was_sighup = 0;
                    cout << "[signal] SIGHUP received\n" << flush;
                }
                continue;
            }
            perror("pselect");
            break;
        }
        if (was_sighup) {
            was_sighup = 0;
            cout << "[signal] SIGHUP received\n" << flush;
        }
        if (FD_ISSET(server_fd, &read_fds)) {
            const int new_fd = ::accept(server_fd, nullptr, nullptr);
            if (new_fd == -1) {
                perror("accept");
            } else {
                cout << "[conn] new connection, fd=" << new_fd << "\n"
                     << flush;
                if (client_fd == -1) {
                    client_fd = new_fd;
                } else {
                    cout << "[conn] extra connection fd=" << new_fd
                         << " closed immediately\n" << flush;
                    ::close(new_fd);
                }
            }
        }
        if (client_fd != -1 && FD_ISSET(client_fd, &read_fds)) {
            const ssize_t n = ::recv(client_fd, buffer, sizeof(buffer), 0);
            if (n > 0) {
                cout << "[data] received " << n << " bytes\n" << flush;
            } else if (n == 0) {
                cout << "[conn] client closed connection\n" << flush;
                ::close(client_fd);
                client_fd = -1;
            } else {
                if (errno != EINTR && errno != EAGAIN) {
                    perror("recv");
                    ::close(client_fd);
                    client_fd = -1;
                }
            }
        }
    }
    if (client_fd != -1) ::close(client_fd);
    ::close(server_fd);
    ::sigprocmask(SIG_SETMASK, &original_mask, nullptr);
    return EXIT_SUCCESS;
}
