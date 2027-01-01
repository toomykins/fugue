// A fake hub for signing in: it answers one download-key request with a block encoded under the password, or with a refusal.
#pragma once
#include <atomic>
#include <string>
#include <thread>
#include "account/desc.h"
#include "account/keyblock.h"
#include "account/records.h"
#include "platform/socket.h"

namespace fugue {
enum class Mode { Ok, Refuse, HubReply, CloseAfterRequest };

struct FakeHub {
    socket::Handle lfd = -1;
    int port = 0;
    std::thread th;
    Mode mode = Mode::Ok;
    std::string canonical = "Synthetic Tester";  // the hub's casing
    std::string password;
    Bytes identity;  // empty: one made from the name's length
    uint32_t nonce = 0x5a17c0de;
    Bytes gotHello, gotRequest;
    std::atomic<bool> done{false};

    void start() {
        lfd = socket::create(AF_INET, SOCK_STREAM, 0);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        ::bind(lfd, (sockaddr*)&a, sizeof a);
        ::listen(lfd, 1);
        socket::Length l = sizeof a;
        ::getsockname(lfd, (sockaddr*)&a, &l);
        port = ntohs(a.sin_port);
        th = std::thread([this] { serve(); });
    }
    std::string addr() const { return "127.0.0.1:" + std::to_string(port); }
    static bool readN(socket::Handle fd, uint8_t* b, size_t n) {
        size_t o = 0;
        while (o < n) {
            auto r = socket::recv(fd, b + o, n - o, 0);
            if (r <= 0) return false;
            o += size_t(r);
        }
        return true;
    }
    static bool readFrame(socket::Handle fd, uint16_t* t, Bytes* p) {
        uint8_t h[4];
        if (!readN(fd, h, 4)) return false;
        *t = uint16_t(h[0] << 8 | h[1]);
        p->assign(size_t(h[2] << 8 | h[3]), 0);
        return p->empty() || readN(fd, p->data(), p->size());
    }
    static void writeFrame(socket::Handle fd, uint16_t t, const Bytes& p) {
        Bytes w{uint8_t(t >> 8), uint8_t(t), uint8_t(p.size() >> 8), uint8_t(p.size())};
        w.insert(w.end(), p.begin(), p.end());
        socket::send(fd, w.data(), w.size());
    }
    void serve() {
        auto c = socket::Handle(::accept(lfd, nullptr, nullptr));
        if (c < 0) return;
        Bytes ch(20, 0);
        for (int i = 0; i < 12; i++) ch[size_t(i)] = uint8_t(0x30 + i);
        ch[12] = uint8_t(nonce);
        ch[13] = uint8_t(nonce >> 8);
        ch[14] = uint8_t(nonce >> 16);
        ch[15] = uint8_t(nonce >> 24);
        writeFrame(c, 0x0042, ch);
        uint16_t t;
        Bytes p;
        if (readFrame(c, &t, &p) && t == 0x00db) gotHello = p;
        if (readFrame(c, &t, &p) && t == 0x0088) gotRequest = p;
        if (mode == Mode::CloseAfterRequest) {
            socket::close(c);
            done = true;
            return;
        }
        if (mode == Mode::HubReply) {
            Bytes body{7};
            for (char ch2 : std::string("try later")) body.push_back(uint8_t(ch2));
            body.push_back(0);
            uint8_t sum = account::hubScramble(body, nonce);
            body.push_back(sum);
            writeFrame(c, 0x0043, body);
        } else {
            Bytes plain{uint8_t(mode == Mode::Ok ? 1 : 0)};
            if (mode == Mode::Ok) {
                ByteSpan pw(reinterpret_cast<const uint8_t*>(password.data()), password.size());
                Bytes ident = identity.empty() ? Bytes(canonical.size() + 13) : identity;
                for (size_t i = 0; identity.empty() && i < ident.size(); i++) ident[i] = uint8_t(1 + (i * 37) % 250);
                Bytes blob = account::buildKeyBlob(ident, 0x00262781, 0x1badb002, Bytes{9, 8, 7});
                std::string block = "BEGIN KEY " + canonical + "\n" +
                                    account::encodeKeyLine1(blob, account::pwordCryptLevel2(pw)) + "\n`\nEND KEY\n";
                plain.insert(plain.end(), block.begin(), block.end());
            }
            plain.push_back(0);
            uint8_t sum = account::hubScramble(plain, nonce);
            plain.push_back(sum);
            writeFrame(c, 0x0088, plain);
        }
        Bytes rest;
        readFrame(c, &t, &rest);  // wait for the client to hang up
        socket::close(c);
        done = true;
    }
    ~FakeHub() {
        if (th.joinable()) th.join();
        if (lfd >= 0) socket::close(lfd);
    }
};
}  // namespace fugue
