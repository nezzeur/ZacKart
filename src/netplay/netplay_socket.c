#ifdef _WIN32
#define _CRT_RAND_S // rand_s()
#endif

#include "netplay_socket.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mstcpip.h>
typedef int SockLen;
#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int SOCKET;
typedef socklen_t SockLen;
#define INVALID_SOCKET (-1)
#define closesocket close
#endif

static struct sockaddr_in to_sockaddr(NetplayAddress address) {
    struct sockaddr_in result;
    memset(&result, 0, sizeof(result));
    result.sin_family = AF_INET;
    result.sin_addr.s_addr = htonl(address.ip);
    result.sin_port = htons(address.port);
    return result;
}

static bool make_non_blocking(SOCKET s) {
#ifdef _WIN32
    u_long enabled = 1;
    BOOL report_reset = FALSE;
    DWORD returned = 0;
    // Sans cela, envoyer vers un port fermé fait échouer les lectures suivantes sous Windows.
    WSAIoctl(s, SIO_UDP_CONNRESET, &report_reset, sizeof(report_reset), NULL, 0, &returned, NULL, NULL);
    return ioctlsocket(s, FIONBIO, &enabled) == 0;
#else
    int flags = fcntl(s, F_GETFL, 0);
    return flags != -1 && fcntl(s, F_SETFL, flags | O_NONBLOCK) == 0;
#endif
}

bool netplay_socket_open(NetplaySocket* sock, uint16_t port) {
    NetplayAddress any = { INADDR_ANY, port };
    struct sockaddr_in address = to_sockaddr(any);
    SOCKET s;

#ifdef _WIN32
    WSADATA data;
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0) {
        return false;
    }
#endif
    s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s != INVALID_SOCKET) {
        if (make_non_blocking(s) && bind(s, (struct sockaddr*) &address, sizeof(address)) == 0) {
            sock->handle = (uintptr_t) s;
            return true;
        }
        closesocket(s);
    }
#ifdef _WIN32
    WSACleanup();
#endif
    return false;
}

void netplay_socket_close(NetplaySocket* sock) {
    closesocket((SOCKET) sock->handle);
#ifdef _WIN32
    WSACleanup();
#endif
}

uint16_t netplay_socket_port(const NetplaySocket* sock) {
    struct sockaddr_in address;
    SockLen length = sizeof(address);
    if (getsockname((SOCKET) sock->handle, (struct sockaddr*) &address, &length) != 0) {
        return 0;
    }
    return ntohs(address.sin_port);
}

void netplay_socket_send(const NetplaySocket* sock, NetplayAddress to, const uint8_t* data, size_t size) {
    struct sockaddr_in address = to_sockaddr(to);
    // Les conversions servent à Windows, où ces paramètres sont des `const char*` et des `int`.
    (void) !sendto((SOCKET) sock->handle, (const char*) data, (int) size, 0, (struct sockaddr*) &address,
                   (SockLen) sizeof(address));
}

bool netplay_socket_receive(const NetplaySocket* sock, NetplayAddress* from, uint8_t* buffer, size_t capacity,
                            size_t* size) {
    struct sockaddr_in address;
    SockLen length = sizeof(address);
    int received;

    memset(&address, 0, sizeof(address));
#ifdef _WIN32
    received = recvfrom((SOCKET) sock->handle, (char*) buffer, (int) capacity, 0, (struct sockaddr*) &address, &length);
    if (received < 0) {
        int error = WSAGetLastError();
        if (error != WSAEMSGSIZE && error != WSAECONNRESET) {
            return false;
        }
        received = 0; // paquet trop grand ou erreur isolée : traité comme un paquet vide, donc ignoré
    }
#else
    do {
        received = (int) recvfrom((SOCKET) sock->handle, buffer, capacity, 0, (struct sockaddr*) &address, &length);
    } while (received < 0 && errno == EINTR);
    if (received < 0) {
        return false;
    }
#endif
    from->ip = ntohl(address.sin_addr.s_addr);
    from->port = ntohs(address.sin_port);
    *size = (size_t) received;
    return true;
}

bool netplay_address_parse(NetplayAddress* address, const char* ip, uint16_t port) {
    struct in_addr parsed;
    if (port == 0 || inet_pton(AF_INET, ip, &parsed) != 1) {
        return false;
    }
    address->ip = ntohl(parsed.s_addr);
    address->port = port;
    return true;
}

bool netplay_system_random(uint32_t* value) {
#ifdef _WIN32
    unsigned int random;
    if (rand_s(&random) != 0) {
        return false;
    }
    *value = random;
    return true;
#else
    FILE* file = fopen("/dev/urandom", "rb");
    size_t count;
    if (file == NULL) {
        return false;
    }
    count = fread(value, sizeof(*value), 1, file);
    fclose(file);
    return count == 1;
#endif
}
