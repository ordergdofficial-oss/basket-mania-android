// Локальная сеть: автопоиск по UDP, соединение по TCP, синхронизация часов для общего старта.
#pragma once
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace bm {

inline int64_t monoNs() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

class Lan {
    std::atomic<int> listen_{-1}, udp_{-1}, sock_{-1};
    std::atomic<bool> hosting_{false};
    std::thread responder_;
    std::mutex send_, life_;
    std::string rx_;  // только поток чтения
    std::atomic<int64_t> offset_{0}, bestRtt_{INT64_MAX};  // время хоста = локальное + offset

    static void closeFd(std::atomic<int>& fd) {
        int f = fd.exchange(-1);
        if (f >= 0) { shutdown(f, SHUT_RDWR); ::close(f); }
    }
    static sockaddr_in addr(uint32_t ip, int port) {
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = ip;
        a.sin_port = htons((uint16_t)port);
        return a;
    }
    bool sendAll(const char* p, size_t n) {
        while (n) {
            ssize_t w = ::send(sock_, p, n, MSG_NOSIGNAL);
            if (w <= 0) return false;
            p += w;
            n -= (size_t)w;
        }
        return true;
    }
    bool fill() {
        char b[16384];
        ssize_t n = ::recv(sock_, b, sizeof b, 0);
        if (n <= 0) return false;
        rx_.append(b, (size_t)n);
        return true;
    }

public:
    static constexpr int kPort = 47624;
    ~Lan() { close(); }

    // Хост: слушает TCP и отвечает на поисковые запросы. code виден на обоих телефонах.
    bool host(const std::string& name, const std::string& code, int udpPort = kPort) {
        close();
        std::lock_guard<std::mutex> g(life_);
        int one = 1;
        int l = socket(AF_INET, SOCK_STREAM, 0), u = socket(AF_INET, SOCK_DGRAM, 0);
        sockaddr_in a = addr(htonl(INADDR_ANY), udpPort + 1), ua = addr(htonl(INADDR_ANY), udpPort);
        setsockopt(u, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        setsockopt(l, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        socklen_t len = sizeof a;
        bool bound = bind(l, (sockaddr*)&a, sizeof a) == 0;  // порт 47625 удобен для ввода IP вручную
        if (!bound) { a.sin_port = 0; bound = bind(l, (sockaddr*)&a, sizeof a) == 0; }
        if (l < 0 || u < 0 || !bound || listen(l, 1) ||
            getsockname(l, (sockaddr*)&a, &len) || bind(u, (sockaddr*)&ua, sizeof ua)) {
            if (l >= 0) ::close(l);
            if (u >= 0) ::close(u);
            return false;
        }
        listen_ = l;
        udp_ = u;
        hosting_ = true;
        std::string reply = "BM1!|" + std::to_string(ntohs(a.sin_port)) + "|" + code + "|" + name;
        responder_ = std::thread([this, reply] {
            while (hosting_) {
                pollfd p{udp_, POLLIN, 0};
                if (poll(&p, 1, 200) <= 0) continue;
                char b[64];
                sockaddr_in from{};
                socklen_t fl = sizeof from;
                ssize_t n = recvfrom(udp_, b, sizeof b, 0, (sockaddr*)&from, &fl);
                if (n >= 4 && std::string(b, 4) == "BM1?")
                    sendto(udp_, reply.data(), reply.size(), 0, (sockaddr*)&from, fl);
            }
        });
        return true;
    }
    int hostPort() {
        sockaddr_in a{};
        socklen_t len = sizeof a;
        return getsockname(listen_, (sockaddr*)&a, &len) ? 0 : ntohs(a.sin_port);
    }

    // Блокирует, пока кто-то не подключится или не вызовут close().
    bool accept() {
        while (hosting_) {
            pollfd p{listen_, POLLIN, 0};
            if (poll(&p, 1, 200) <= 0) continue;
            int s = ::accept(listen_, nullptr, nullptr);
            if (s < 0) return false;
            int one = 1;
            setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
            sock_ = s;
            rx_.clear();
            // Пара найдена: больше не объявляемся. Поток ответчика завершится сам,
            // здесь его не ждём: задержка исказила бы первую синхронизацию часов.
            hosting_ = false;
            closeFd(listen_);
            return true;
        }
        return false;
    }

    // Строки "ip|port|code|name". Шлёт запрос на широковещательный адрес каждого интерфейса.
    static std::vector<std::string> discover(int ms, int udpPort = kPort, const char* extra = nullptr) {
        std::vector<std::string> found;
        std::set<std::string> seen;
        int u = socket(AF_INET, SOCK_DGRAM, 0), one = 1;
        if (u < 0) return found;
        setsockopt(u, SOL_SOCKET, SO_BROADCAST, &one, sizeof one);
        std::set<uint32_t> targets{htonl(INADDR_BROADCAST)};
        if (extra) targets.insert(inet_addr(extra));
        ifaddrs* list = nullptr;
        if (getifaddrs(&list) == 0) {
            for (ifaddrs* i = list; i; i = i->ifa_next)
                if (i->ifa_addr && i->ifa_addr->sa_family == AF_INET && (i->ifa_flags & IFF_BROADCAST) && i->ifa_broadaddr)
                    targets.insert(((sockaddr_in*)i->ifa_broadaddr)->sin_addr.s_addr);
            freeifaddrs(list);
        }
        int64_t end = monoNs() + ms * 1000000LL, next = 0;
        while (monoNs() < end) {
            if (monoNs() >= next) {
                next = monoNs() + 400000000;
                for (uint32_t ip : targets) {
                    sockaddr_in a = addr(ip, udpPort);
                    sendto(u, "BM1?", 4, 0, (sockaddr*)&a, sizeof a);
                }
            }
            pollfd p{u, POLLIN, 0};
            if (poll(&p, 1, 100) <= 0) continue;
            char b[256];
            sockaddr_in from{};
            socklen_t fl = sizeof from;
            ssize_t n = recvfrom(u, b, sizeof b, 0, (sockaddr*)&from, &fl);
            if (n < 5 || std::string(b, 5) != "BM1!|") continue;
            char ip[INET_ADDRSTRLEN];
            inet_ntop(AF_INET, &from.sin_addr, ip, sizeof ip);
            std::string rest(b + 5, (size_t)n - 5);
            if (seen.insert(ip + rest.substr(0, rest.find('|'))).second) found.push_back(std::string(ip) + "|" + rest);
        }
        ::close(u);
        return found;
    }

    bool connect(const std::string& ip, int port) {
        close();
        int s = socket(AF_INET, SOCK_STREAM, 0), one = 1;
        sockaddr_in a = addr(inet_addr(ip.c_str()), port);
        timeval tv{4, 0};
        setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
        if (s < 0 || ::connect(s, (sockaddr*)&a, sizeof a)) { if (s >= 0) ::close(s); return false; }
        setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
        sock_ = s;
        rx_.clear();
        return true;
    }

    bool send(const std::string& line) {
        std::lock_guard<std::mutex> g(send_);
        std::string out = line + "\n";
        return sock_ >= 0 && sendAll(out.data(), out.size());
    }

    // Следующее сообщение. ping/pong обрабатываются здесь же. false = соединение закрыто.
    bool recv(std::string& line) {
        for (;;) {
            size_t at = rx_.find('\n');
            if (at == std::string::npos) {
                if (rx_.size() > (8u << 20) || !fill()) return false;
                continue;
            }
            line = rx_.substr(0, at);
            rx_.erase(0, at + 1);
            if (line.compare(0, 5, "ping ") == 0) {
                send("pong " + line.substr(5) + " " + std::to_string(monoNs()));
                continue;
            }
            if (line.compare(0, 5, "pong ") == 0) {
                char* rest;
                int64_t t0 = strtoll(line.c_str() + 5, &rest, 10), th = strtoll(rest, nullptr, 10), t1 = monoNs();
                if (t1 - t0 < bestRtt_) { bestRtt_ = t1 - t0; offset_ = th - (t0 + t1) / 2; }
                continue;
            }
            return true;
        }
    }

    void resetSync() { bestRtt_ = INT64_MAX; }
    void ping() { send("ping " + std::to_string(monoNs())); }
    int64_t offset() const { return offset_; }
    int rttMs() const { return bestRtt_ == INT64_MAX ? -1 : (int)(bestRtt_ / 1000000); }

    // Разблокирует recv/accept. Нельзя вызывать одновременно с host/connect из другого потока.
    void close() {
        std::lock_guard<std::mutex> g(life_);
        hosting_ = false;
        if (responder_.joinable()) responder_.join();
        closeFd(listen_);
        closeFd(udp_);
        closeFd(sock_);
    }
};

}  // namespace bm
