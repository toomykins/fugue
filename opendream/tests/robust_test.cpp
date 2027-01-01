// opendream_robust: robust/ and the command line of opendream.cpp, against what this machine plays for them (peers.h).
// library/ holds a server's library in small, and what the engine's own serializer writes for it.
#include <fcntl.h>
#include <zlib.h>
#include <zstd.h>

#include <QTemporaryDir>
#include <QtTest>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "opendream/opendream.h"
#include "opendream/robust/engines.h"
#include "opendream/robust/https.h"
#include "opendream/robust/json.h"
#include "opendream/robust/lidgren.h"
#include "opendream/robust/server.h"
#include "opendream/robust/session.h"
#include "opendream/robust/world.h"
#include "peers.h"
#include "sodium.h"
#include "tests/testmain.h"

using namespace robust;
using peers::Web;
using Packet = peers::Lidgren::Packet;

namespace {

const std::string kFolder = FUGUE_OD_LIBRARY;
constexpr const char* kEngine = "299.2.2";

std::string fileAt(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("cannot read " + path);
    return {std::istreambuf_iterator<char>(f), {}};
}

// What the function throws, "" if nothing
template <class F>
std::string error(F f) {
    try {
        f();
    } catch (const std::exception& e) { return e.what(); }
    return "";
}
#define REFUSED(call, text)                                                              \
    do {                                                                                 \
        const std::string why = error([&] { (void)(call); });                            \
        QVERIFY2(why.find(text) != why.npos, why.empty() ? "not refused" : why.c_str()); \
    } while (0)

std::string unhex(const std::string& s) {
    std::string out;
    for (size_t i = 0; i + 1 < s.size(); i += 2) out += char(std::stoi(s.substr(i, 2), nullptr, 16));
    return out;
}

// JSON written with ' for "
std::string quoted(std::string s) {
    std::ranges::replace(s, '\'', '"');
    return s;
}

std::string blake(const std::string& data) {
    uint8_t h[32];
    crypto_generichash(h, sizeof h, reinterpret_cast<const uint8_t*>(data.data()), data.size(), nullptr, 0);
    std::ostringstream out;
    for (uint8_t b : h) out << std::hex << std::uppercase << (b >> 4) << (b & 15);
    return out.str();
}

std::string answer(const std::string& body, const std::string& status = "200 OK") {
    return "HTTP/1.1 " + status + "\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
}

BitReader reader(const BitWriter& w) { return {w.data.data(), w.bits}; }

std::string deflated(const BitWriter& w) {
    z_stream z{};
    deflateInit2(&z, 6, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY);
    std::string out(deflateBound(&z, uLong(w.data.size())), 0);
    z.next_in = const_cast<uint8_t*>(w.data.data()), z.avail_in = uInt(w.data.size());
    z.next_out = reinterpret_cast<uint8_t*>(out.data()), z.avail_out = uInt(out.size());
    deflate(&z, Z_FINISH);
    out.resize(z.total_out);
    deflateEnd(&z);
    return out;
}

// The types of an OpenDream server that runs library/OpenDreamShared.dll, and samples.txt
struct Types {
    Universe u;
    std::unique_ptr<Schema> schema;
    std::map<std::string, std::string> samples;

    Types() {
        loadEngine(u, kEngine);
        u.load(kFolder + "/OpenDreamShared.dll");
        schema = std::make_unique<Schema>(u);
        schema->strings = {"mapped"};
        std::istringstream lines(fileAt(kFolder + "/samples.txt"));
        for (std::string name, value; lines >> name >> value;) samples[name] = value;
    }
    Value read(const std::string& bytes) {
        Reader r{{reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()}};
        Value v = schema->readObject(r);
        if (r.at != bytes.size()) throw std::runtime_error("bytes left over");
        return v;
    }
    Value sample(const std::string& name) { return read(unhex(samples.at(name))); }
    std::string written(const Value& v) {
        std::string out;
        schema->writeObject(out, v);
        return out;
    }
    Value about(const std::string& type, const std::string& field, int64_t entity) {
        Value v = schema->make(type);
        v.at(field).at("Id").i = entity;
        return v;
    }
    // Appearances as a server sends them: the number of each property is the library's
    struct Property {
        std::string name;
        std::function<void(BitWriter&)> value;
    };
    std::string looks(const std::vector<std::vector<Property>>& all) {
        const auto numbers = u.enumValues("OpenDreamShared.Dream.IconAppearanceProperty");
        BitWriter w;
        w.u32(uint32_t(all.size()));
        for (const auto& look : all) {
            for (const auto& p : look) p.value(w.u8(uint8_t(numbers.at(p.name))));
            w.u8(uint8_t(numbers.at("End")));
        }
        return deflated(w);
    }
};

constexpr const char* kMob = "OpenDreamShared.Rendering.ClientMobEvent";

// A client and the server's end that talks to it
struct Pair {
    peers::Lidgren server;
    Connection client{"127.0.0.1", server.port()};
    std::vector<std::string> got;
    std::vector<Packet> seen;  // from the client, but its connecting and its pings

    Pair() {
        client.onMessage = [this](BitReader r, bool) { got.push_back(r.bytes(r.left() / 8)); };
    }
    void turn(int n = 1) {
        for (int i = 0; i < n; i++) {
            client.poll(2);
            for (Packet& p : server.receive())
                if (p.type < 128 || p.type == server.Acknowledge) seen.push_back(std::move(p));
        }
    }
    bool join() {
        client.poll(0);
        for (int i = 0; i < 200; i++) {
            for (const Packet& p : server.receive())
                if (p.type == server.Connect)
                    return server.send({server.ConnectResponse, 0, false, server.text("RobustToolbox")}), turn(3),
                           client.state() == Connection::State::Connected;
            usleep(5000);
        }
        return false;
    }
    // How often the client has acknowledged that one
    long acknowledged(uint8_t type, int sequence) const {
        long n = 0;
        for (const Packet& p : seen)
            for (size_t i = 0; p.type == server.Acknowledge && i + 3 <= p.data.size(); i += 3)
                n += uint8_t(p.data[i]) == type && (uint8_t(p.data[i + 1]) | uint8_t(p.data[i + 2]) << 8) == sequence;
        return n;
    }
};

}  // namespace

class RobustTest : public QObject {
    Q_OBJECT
    std::unique_ptr<Types> t_;
    QTemporaryDir dir_;
    std::string here(const std::string& name) const { return dir_.filePath(name.c_str()).toStdString(); }

private slots:
    void initTestCase() {
        QVERIFY(dir_.isValid());
        QVERIFY(sodium_init() >= 0);
        QCOMPARE(error([&] { t_ = std::make_unique<Types>(); }), std::string());
        QCOMPARE(t_->samples.size(), size_t(5));
    }

    void bits() {
        BitWriter w;
        w.boolean(true).u8(0xA5).boolean(false).u16(0xBEEF).u32(0x12345678).u64(0x0102030405060708).f32(-1.5f);
        w.varU32(300).varI32(-300).varU32(0xffffffff).varI32(INT32_MIN).string("caf\xc3\xa9").bytes("xy");
        // By hand: 1, then 10100101 from its lowest bit, then 0
        QCOMPARE(int(w.data[0]), 0x4B);
        QCOMPARE(int(w.data[1]) & 3, 1);
        BitReader r = reader(w);
        QVERIFY(r.boolean());
        QCOMPARE(int(r.u8()), 0xA5);
        QVERIFY(!r.boolean());
        QCOMPARE(int(r.u16()), 0xBEEF);
        QCOMPARE(r.u32(), 0x12345678u);
        QCOMPARE(r.u64(), uint64_t(0x0102030405060708));
        QCOMPARE(r.f32(), -1.5f);
        QCOMPARE(r.varU32(), 300u);
        QCOMPARE(r.varI32(), -300);
        QCOMPARE(r.varU32(), 0xffffffffu);
        QCOMPARE(r.varI32(), INT32_MIN);
        QCOMPARE(r.string(), std::string("caf\xc3\xa9"));
        QCOMPARE(r.bytes(2), std::string("xy"));
        QCOMPARE(r.left(), size_t(0));
        REFUSED(r.boolean(), "too short");
        REFUSED(reader(w).bytes(1000), "too short");
        BitWriter endless;
        endless.u32(0xffffffff).u32(0xffffffff);
        REFUSED(reader(endless).varU32(), "bad number");
        BitWriter liar;
        liar.varU32(1u << 31).u8('x');
        REFUSED(reader(liar).string(), "too short");
        QCOMPARE(withoutMacros("\xEF\xBC\x80the crate \xEF\xBD\xA1"), std::string("the crate \xEF\xBD\xA1"));
    }

    // ---- Lidgren ----

    void joins() {
        Pair p;
        QVERIFY(p.join());
        p.server.send({p.server.Disconnect, 0, false, p.server.text(quoted("{'reason':'Bye.','redial':false}"))});
        p.turn(5);
        QVERIFY(p.client.state() == Connection::State::Closed);
        QCOMPARE(p.client.reason(), std::string("Bye."));

        Pair other;
        other.client.poll(0);
        for (int i = 0; i < 200 && other.server.receive().empty(); i++) usleep(5000);
        other.server.send({other.server.ConnectResponse, 0, false, other.server.text("AnotherGame")});
        other.turn(5);
        QVERIFY(other.client.state() == Connection::State::Closed);
    }

    void takesMessagesInOrderAndOnce() {
        Pair p;
        QVERIFY(p.join());
        const auto message = [&](int n) { return Packet{p.server.kOrdered, n, false, "m" + std::to_string(n)}; };
        p.server.send(message(2)), p.server.send(message(1)), p.server.send(message(1));
        p.turn(5);
        QVERIFY(p.got.empty());
        p.server.send(message(0));
        p.turn(5);
        QCOMPARE(p.got, (std::vector<std::string>{"m0", "m1", "m2"}));
        p.server.send(message(1)), p.server.send(message(0));
        p.turn(5);
        QCOMPARE(p.got.size(), size_t(3));
        // The server repeats what it hears nothing of, so each copy is answered
        QCOMPARE(p.acknowledged(p.server.kOrdered, 0), 2L);
        QCOMPARE(p.acknowledged(p.server.kOrdered, 1), 3L);

        // Again while the one before it is missing, and once it is not
        for (int n : {1, 1, 0, 1}) p.server.send({p.server.kUnordered, n, false, n ? "second" : "first"});
        p.turn(5);
        QCOMPARE(p.got, (std::vector<std::string>{"m0", "m1", "m2", "second", "first"}));

        // 64 ahead has the place of the next one, and the server sends none so early
        p.server.send(message(3 + 64));
        p.turn(5);
        QCOMPARE(p.got.size(), size_t(5));

        // Past the end of the sequence numbers, 1024
        p.got.clear();
        for (int n = 3; n < 2100; n++) {
            p.server.send(message(n % 1024));
            if (n % 16 == 0) p.turn();
        }
        p.turn(10);
        QCOMPARE(p.got.size(), size_t(2097));
        QCOMPARE(p.got.back(), std::string("m51"));
        QCOMPARE(int(p.client.state()), int(Connection::State::Connected));
    }

    void putsFragmentsTogether() {
        Pair p;
        QVERIFY(p.join());
        std::string whole;
        for (int i = 0; i < 2500; i++) whole += char(i * 7);
        const auto part = [&](int sequence, size_t n) { return p.server.part(sequence, 9, whole, 1000, n); };
        p.server.send(part(2, 0)), p.server.send(part(0, 2));
        p.turn(5);
        QVERIFY(p.got.empty());
        p.server.send(part(1, 1));
        p.turn(5);
        QCOMPARE(p.got, std::vector<std::string>{whole});

        // One that does not fit its message is as if it never came, though the others are there
        int sequence = 3, group = 10;
        for (size_t bad : {1, 2})  // in the middle, and at the end of the buffer
            for (int more : {-1, 1, 40}) {
                p.got.clear();
                group++;
                for (size_t n : {0, 1, 2}) {
                    Packet one = p.server.part(sequence++, group, whole, 1000, n);
                    if (n == bad) one.data.resize(one.data.size() + size_t(more), 'x');
                    p.server.send(one);
                }
                p.turn(5);
                QVERIFY(p.got.empty());
                p.server.send(p.server.part(sequence++, group, whole, 1000, bad));
                p.turn(5);
                QCOMPARE(p.got, std::vector<std::string>{whole});
            }

        // One that comes twice counts once
        p.got.clear();
        group++;
        for (size_t n : {0, 1, 1}) p.server.send(p.server.part(sequence++, group, whole, 1000, n));
        p.turn(5);
        QVERIFY(p.got.empty());
        p.server.send(p.server.part(sequence++, group, whole, 1000, 2));
        p.turn(5);
        QCOMPARE(p.got, std::vector<std::string>{whole});

        // One whose number is past the last part, and parts of no length
        p.got.clear();
        group++;
        const auto numbered = [&](size_t size, size_t n) {
            Packet one = p.server.part(sequence++, group, whole, size, 0);
            const size_t head = one.data.size() - std::min(size, whole.size());
            one.data[head - 1] = char(n);
            return one;
        };
        for (size_t n : {0, 3, 4, 100}) p.server.send(numbered(1000, n));
        p.server.send(numbered(0, 0));
        p.turn(5);
        QVERIFY(p.got.empty());
        for (size_t n : {1, 2}) p.server.send(p.server.part(sequence++, group, whole, 1000, n));
        p.turn(5);
        QCOMPARE(p.got, std::vector<std::string>{whole});

        // One with no end, and what is no packet
        p.got.clear();
        p.server.send(p.server.part(sequence++, group + 1, whole, 1000, 0));
        p.server.send({p.server.kOrdered, sequence++, true, "\xff\xff\xff\xff\xff\xff\xff"});
        std::string cut = p.server.packed({p.server.kOrdered, sequence, false, "cut off"});
        p.server.send(cut.substr(0, 8));
        p.server.send(std::string("\x81"));
        p.server.send({p.server.kOrdered, sequence, false, "after"});
        p.turn(5);
        QCOMPARE(p.got, std::vector<std::string>{"after"});
        QCOMPARE(int(p.client.state()), int(Connection::State::Connected));
    }

    void repeatsWhatIsLost() {
        Pair p;
        QVERIFY(p.join());
        constexpr int kCount = 150;
        for (int n = 0; n < kCount; n++)
            p.client.send(BitWriter().bytes("m" + std::to_string(n)), Delivery::ReliableOrdered);
        p.turn();
        const auto messages = [&] { return std::ranges::count(p.seen, p.server.kOrdered, &Packet::type); };
        // No more at once than the server's window holds
        QCOMPARE(messages(), 64L);

        // The server hears each third of them only when it comes again
        std::map<int, std::string> heard;
        std::map<int, int> copies;
        for (int i = 0; i < 3000 && heard.size() < kCount; i++) {
            for (const Packet& m : std::exchange(p.seen, {})) {
                if (m.type != p.server.kOrdered || (!copies[m.sequence]++ && m.sequence % 3 == 0)) continue;
                heard[m.sequence] = m.data;
                p.server.acknowledge(m);
            }
            p.turn();
        }
        QCOMPARE(heard.size(), size_t(kCount));
        for (int n = 0; n < kCount; n++) {
            QCOMPARE(heard[n], "m" + std::to_string(n));
            if (n % 3 == 0) QVERIFY(copies[n] >= 2);
        }
        for (const Packet& m : std::exchange(p.seen, {}))
            if (m.type == p.server.kOrdered) p.server.acknowledge(m);
        p.turn(5);
        p.seen.clear();
        QTest::qWait(400);
        p.turn(5);
        QCOMPARE(messages(), 0L);

        // A long one goes in parts, which the server can put together again
        std::string whole;
        for (int i = 0; i < 3000; i++) whole += char('a' + i % 26);
        p.client.send(BitWriter().bytes(whole), Delivery::ReliableOrdered);
        p.turn();
        std::string joined;
        for (const Packet& m : p.seen) {
            if (m.type != p.server.kOrdered) continue;
            QVERIFY(m.fragment);
            BitReader r(reinterpret_cast<const uint8_t*>(m.data.data()), m.data.size() * 8);
            r.varU32();
            QCOMPARE(r.varU32(), 24000u);
            const size_t size = r.varU32();
            QCOMPARE(r.varU32() * size, joined.size());
            joined += r.bytes(r.left() / 8);
        }
        QCOMPARE(joined, whole);
    }

    // ---- the web ----

    void json() {
        const std::string text = quoted(
            "{'build':{'engine_version':'299.2.2','acz':true,'none':null,'n':-1.5e3},"
            "'list':[{'a':'one'},{'a':'two'}],'q\\'':'\\u00e9\\u20ac\\n\\\\','engine_version':'no'}");
        QCOMPARE(jsonField(text, "build/engine_version"), std::string("299.2.2"));
        QCOMPARE(jsonField(text, "build/acz"), std::string("true"));
        QCOMPARE(jsonField(text, "build/none"), std::string());
        QCOMPARE(jsonField(text, "build/n"), std::string("-1.5e3"));
        QCOMPARE(jsonField(text, "list/a"), std::string("one"));
        QCOMPARE(jsonField(text, "q\""), std::string("\xc3\xa9\xe2\x82\xac\n\\"));
        QCOMPARE(jsonField(text, "acz"), std::string());
        QCOMPARE(jsonField("{\"a\":" + jsonQuoted("x\"\\\n\x01y") + "}", "a"), std::string("x\"\\\n\x01y"));
        for (size_t n = 0; n < text.size(); n++) jsonField(text.substr(0, n), "nowhere");
        QCOMPARE(jsonField(std::string(100000, '['), "a"), std::string());
        QCOMPARE(jsonField("}]\"\\", "a"), std::string());
    }

    void answers_data() {
        QTest::addColumn<QByteArray>("sent");
        QTest::addColumn<int>("status");  // 0: refused
        QTest::addColumn<QByteArray>("body");
        const QByteArray ok = "HTTP/1.1 200 OK\r\n", chunked = ok + "transfer-encoding: Chunked\r\n\r\n";
        QTest::newRow("a length") << ok + "content-length: 5\r\n\r\nhello" << 200 << QByteArray("hello");
        QTest::newRow("more than the length")
            << ok + "Content-Length: 5\r\n\r\nhello there" << 200 << QByteArray("hello");
        QTest::newRow("cut off") << ok + "Content-Length: 50\r\n\r\nhello" << 0 << QByteArray();
        QTest::newRow("chunks") << chunked + "5\r\nhello\r\nA;x=y\r\n, my\r\nyou!\r\n0\r\n\r\n"
                                << 200 << QByteArray("hello, my\r\nyou!");
        QTest::newRow("chunks, cut off") << chunked + "5\r\nhello\r\n5\r\nyo" << 0 << QByteArray();
        QTest::newRow("chunks without their end") << chunked + "5\r\nhello\r\n" << 0 << QByteArray();
        QTest::newRow("chunks of no size") << chunked + "z\r\nhello\r\n0\r\n\r\n" << 0 << QByteArray();
        QTest::newRow("a chunk over the limit") << chunked + "fffffff\r\nhello\r\n0\r\n\r\n" << 0 << QByteArray();
        QTest::newRow("a chunk over the limit, whole") << chunked + "7d0\r\n" + QByteArray(2000, 'x') + "\r\n0\r\n\r\n"
                                                       << 0 << QByteArray();
        QTest::newRow("until the end") << ok + "\r\nhello" << 200 << QByteArray("hello");
        QTest::newRow("too long") << ok + "\r\n" + QByteArray(200000, 'x') << 0 << QByteArray();
        QTest::newRow("too long a head") << ok + "X: " + QByteArray(200000, 'x') << 0 << QByteArray();
        QTest::newRow("an error") << QByteArray("HTTP/1.1 404 Not Found\r\nContent-Length: 2\r\n\r\nno") << 404
                                  << QByteArray("no");
        QTest::newRow("no body") << QByteArray("HTTP/1.1 204 No Content\r\n\r\n") << 204 << QByteArray();
        QTest::newRow("elsewhere")
            << QByteArray("HTTP/1.1 302 Found\r\nLocation: http://127.0.0.1:1/\r\nContent-Length: 0\r\n\r\n") << 302
            << QByteArray();
        QTest::newRow("another protocol") << QByteArray("SSH-2.0-x\r\n\r\n") << 0 << QByteArray();
        QTest::newRow("nothing") << QByteArray() << 0 << QByteArray();
    }
    void answers() {
        QFETCH(QByteArray, sent);
        QFETCH(int, status);
        QFETCH(QByteArray, body);
        Web web([&](const std::string&) { return sent.toStdString(); });
        const Request ask{.url = web.address("http") + "/a?b", .headers = "X-One: 1\r\n", .limit = 1000};
        if (status) {
            const Answer a = fetch(ask);
            QCOMPARE(a.status, status);
            QCOMPARE(QByteArray::fromStdString(a.body), body);
            const auto asked = web.requests();
            QCOMPARE(asked.size(), size_t(1));
            QVERIFY(asked[0].starts_with("GET /a?b HTTP/1.1\r\n"));
            QVERIFY(asked[0].find("\r\nX-One: 1\r\n") != std::string::npos);
        } else {
            REFUSED(fetch(ask), "makes no sense");
        }
    }

    void asksOnlyWhereItMay() {
        Web web([](const std::string&) { return answer("ok"); });
        QCOMPARE(post(web.address("http") + "/sign", "{}", "SS14Auth x").status, 200);
        const std::string sent = web.requests().at(0);
        QVERIFY(sent.starts_with("POST /sign HTTP/1.1\r\n") && sent.ends_with("\r\n\r\n{}"));
        QVERIFY(sent.find("\r\nAuthorization: SS14Auth x\r\n") != sent.npos);
        REFUSED(post("http://192.0.2.1/", "{}"), "over https");
        REFUSED(fetch({.url = "http://localhost.example/"}), "over https");
        REFUSED(fetch({.url = "ftp://127.0.0.1/"}), "not a web address");
        REFUSED(fetch({.url = web.address("http") + "/a\r\nX: y"}), "not a web address");
        REFUSED(fetch({.url = "http://127.0.0.1:1/"}), "cannot reach 127.0.0.1");
        QCOMPARE(web.connections(), 1);
    }

    void certificates() {
        const peers::Certificate good("localhost"), ended("localhost", -1);
        const auto ok = [](const std::string&) { return answer("ok"); };
        Web web(ok, &good), late(ok, &ended);
        qunsetenv("SSL_CERT_DIR");
        good.save(here("good.pem")), ended.save(here("ended.pem"));
        qputenv("SSL_CERT_FILE", "/dev/null");
        REFUSED(post(web.address("https", "localhost"), "secret"), "certificate is not good of localhost");
        qputenv("SSL_CERT_FILE", here("good.pem").c_str());
        REFUSED(post(web.address("https"), "secret"), "certificate is not good of 127.0.0.1");
        qputenv("SSL_CERT_FILE", here("ended.pem").c_str());
        REFUSED(post(late.address("https", "localhost"), "secret"), "certificate is not good of localhost");
        QCOMPARE(web.connections() + late.connections(), 3);
        QVERIFY(web.requests().empty() && late.requests().empty());
        qputenv("SSL_CERT_FILE", here("good.pem").c_str());
        const Answer a = post(web.address("https", "localhost"), "secret");
        QCOMPARE(a.body, std::string("ok"));
        QVERIFY(web.requests().at(0).ends_with("secret"));
        qunsetenv("SSL_CERT_FILE");
        // One that speaks no TLS
        Web plain(ok);
        REFUSED(fetch({.url = plain.address("https", "localhost")}), "secure connection to localhost failed");
    }

    // ---- what a server says of itself ----

    void asksAServer() {
        const std::string library = fileAt(kFolder + "/OpenDreamShared.dll");
        const auto line = [](const std::string& data, const char* path) { return blake(data) + " " + path + "\n"; };
        std::string manifest = "Robust Content Manifest 1\n" + line("a", "Assemblies/Other.dll") +
                               line(library, "Assemblies/OpenDreamShared.dll") + line("b", "z.txt");
        std::string info, sent = library, engine = kEngine, more;
        bool compressed = true;
        const auto number = [](size_t v) { return std::string{char(v), char(v >> 8), char(v >> 16), char(v >> 24)}; };
        Web web([&](const std::string& request) {
            if (request.starts_with("GET /info ")) return answer(info);
            if (request.starts_with("GET /manifest.txt ")) return answer(manifest);
            if (!request.starts_with("POST /download ")) return answer("", "404 Not Found");
            if (!compressed) return answer(number(0) + number(sent.size()) + sent);
            std::string z(ZSTD_compressBound(sent.size()), 0);
            z.resize(ZSTD_compress(z.data(), z.size(), sent.data(), sent.size(), 3));
            return answer(number(1) + number(sent.size()) + number(z.size()) + z);
        });
        const auto ask = [&](const std::string& folder) {
            info = quoted("{'name':'x'," + more + "'auth':{'mode':'Required'},'build':{'acz':true,'engine_version':'" +
                          engine + "','manifest_hash':'" + blake(manifest) + "'}}");
            return askServer(web.address("ss14"), here(folder));
        };
        ServerInfo s = ask("one");
        QCOMPARE(s.host, std::string("127.0.0.1"));
        QCOMPARE(s.port, web.port());
        QCOMPARE(s.engine, std::string(kEngine));
        QVERIFY(!s.needsAccount);  // from this machine
        QCOMPARE(fileAt(s.library), library);
        QVERIFY(web.requests().at(2).ends_with(number(1)));  // the second file of the list
        // What is here already is not asked for again
        QCOMPARE(ask("one").library, s.library);
        QCOMPARE(web.requests().size(), size_t(1));
        compressed = false;
        QCOMPARE(fileAt(ask("two").library), library);

        more = quoted("'connect_address':'udp://192.0.2.7:99',");
        s = ask("one");
        QCOMPARE(s.host, std::string("192.0.2.7"));
        QCOMPARE(s.port, 99);
        QVERIFY(s.needsAccount);
        more.clear();

        for (bool z : {false, true}) {
            compressed = z, sent = library, sent[sent.size() / 2] ^= 1;
            REFUSED(ask("three"), "library is not the one it promised");
        }
        sent = library.substr(0, 100);
        REFUSED(ask("three"), "library is not the one it promised");
        QVERIFY(!std::filesystem::exists(here("three")));
        engine = "1.2.3";
        REFUSED(ask("three"),
                "This server runs version 1.2.3 of its engine, which this Fugue does not know. A newer Fugue may.");
        engine.clear();
        REFUSED(ask("three"), "does not say what it runs");
        engine = kEngine;
        manifest = "Robust Content Manifest 1\n" + line("a", "Assemblies/Other.dll");
        REFUSED(ask("three"), "This is not an OpenDream server.");
        manifest = "Something else\n";
        REFUSED(ask("three"), "list of files makes no sense");
        info.replace(info.find("manifest_hash\":\"") + 16, 64, std::string(64, 'A'));
        REFUSED(askServer(web.address("ss14"), here("three")), "not the one it promised");
        info = "<html>";
        REFUSED(askServer(web.address("ss14"), here("three")), "does not say what it runs");
        REFUSED(askServer(web.address("ss14") + "/elsewhere", here("three")), "error 404");
        for (const char* wrong : {"http://127.0.0.1", "ss14://", "ss14://127.0.0.1:0", "ss14://127.0.0.1:70000"})
            REFUSED(askServer(wrong, here("three")), "not the address of a server");
    }

    // ---- types ----

    void engineTables() {
        const auto known = knownEngines();
        QVERIFY(std::ranges::count(known, kEngine) == 1);
        for (const std::string& version : known) {
            Universe u;
            loadEngine(u, version);
            size_t n = 0;
            for (const Type* type : u.withAttribute("Robust.Shared.Serialization.NetSerializableAttribute")) {
                if (!type->args.empty()) continue;
                QVERIFY2(u.find(type->name) == type, type->name.c_str());
                if (type->isEnum)
                    QVERIFY2(u.enumBase(type) && !u.enumValues(type->name).empty(), type->name.c_str());
                else
                    for (const Field& f : u.fields(type)) QVERIFY2(f.type, (type->name + "." + f.name).c_str());
                n++;
            }
            QVERIFY2(n > 100, std::to_string(n).c_str());
            for (const char* name :
                 {"Robust.Shared.GameStates.GameState", "Robust.Shared.GameObjects.TransformComponentState",
                  "Robust.Shared.GameObjects.TransformComponentDeltaState", "Robust.Shared.Maths.Vector2i",
                  "Robust.Shared.Map.Components.MapComponentState",
                  "Robust.Shared.Map.Components.MapGridComponentState",
                  "Robust.Shared.Map.Components.MapGridComponentDeltaState"})
                QVERIFY2(u.find(name), name);
        }
        Universe u;
        REFUSED(loadEngine(u, "1.2.3"), "engine 1.2.3 is not known here");
        const std::vector<std::string> parts{"one", "", std::string(5000, 'x')};
        const std::string packed = packEngine(parts);
        QCOMPARE(unpackEngine(packed), parts);
        REFUSED(unpackEngine(packed.substr(0, packed.size() - 3)), "damaged engine table");
        REFUSED(unpackEngine("nonsense"), "damaged engine table");
    }

    // The number and the layout of every type, as the engine itself has them
    void schemaIsTheEngines() {
        QCOMPARE(t_->schema->hash(), t_->samples["hash"]);
        QCOMPARE(QByteArray::fromStdString(t_->written(t_->sample("mob"))).toHex().toUpper(),
                 QByteArray::fromStdString(t_->samples["mob"]));
        const Value verb = t_->sample("verb");
        QCOMPARE(verb["VerbId"].i, int64_t(300));
        QCOMPARE(verb["VerbInfo"]["Name"].s, std::string("mapped"));
        QCOMPARE(verb["VerbInfo"]["Category"].s, std::string("h\xc3\xa9llo"));
        QCOMPARE(verb["VerbInfo"]["Range"].i, int64_t(-1));
        QVERIFY(!verb["VerbInfo"]["Nothing"]);
        // Ours names no string of the table, so it is compared once read again
        const std::string once = t_->written(verb);
        const Value again = t_->read(once);
        QCOMPARE(t_->written(again), once);
        QCOMPARE(again["VerbInfo"]["Name"].s, std::string("mapped"));
        QCOMPARE(again["VerbInfo"]["Arguments"].items.size(), size_t(1));
        REFUSED(t_->written(t_->sample("delta")), "cannot write");  // Fugue has no need to
    }

    void damagedValuesAreRefused() {
        const std::string whole = unhex(t_->samples["full"]);
        for (size_t n = 0; n < whole.size(); n++) QVERIFY(!error([&] { t_->read(whole.substr(0, n)); }).empty());
        REFUSED(t_->read("\xff\xff\x03"), "unknown type number");
        const auto nested = [&](int levels) {
            const std::string one = "OpenDreamShared.Dream.ScreenLocation";
            Value v = t_->schema->make(one);
            for (int n = 1; n < levels; n++) {
                Value around = t_->schema->make(one);
                around.at("Range") = std::move(v);
                v = std::move(around);
            }
            return t_->written(v);
        };
        QCOMPARE(error([&] { t_->read(nested(100)); }), std::string());
        REFUSED(t_->read(nested(300)), "nested too deeply");
        int refused = 0;
        for (size_t i = 0; i < whole.size(); i++)
            for (int bit = 0; bit < 8; bit++) {
                std::string bad = whole;
                bad[i] = char(bad[i] ^ 1 << bit);
                refused += !error([&] { t_->read(bad); }).empty();
            }
        QVERIFY(refused > 0 && refused < int(whole.size()) * 8);
        Universe u;
        REFUSED(u.add("not a library"), "");
        REFUSED(u.load(here("nowhere.dll")), "nowhere.dll");
        QVERIFY(!t_->schema->make("OpenDreamShared.NoSuchType"));
    }

    void looks() {
        LookReader reader(t_->u, *t_->schema);
        Value outline = t_->schema->make("OpenDreamShared.Dream.DreamFilterOutline");
        outline.at("Size").f = 2;
        const std::string filter = t_->written(outline);
        const auto text = [](const char* s) { return [s](BitWriter& w) { w.string(s); }; };
        const auto number = [](int n) { return [n](BitWriter& w) { w.varI32(n); }; };
        const auto all = reader.read(
            t_->looks({{{"Id", [](BitWriter& w) { w.varU32(21); }},
                        {"Name", text("\xEF\xBC\x80the crate")},
                        {"Icon", number(-7)},
                        {"IconState", text("open")},
                        {"PixelOffset", [](BitWriter& w) { w.varI32(-3).varI32(40); }},
                        {"DoesntInheritDirection", [](BitWriter&) {}},
                        {"Overlays", [](BitWriter& w) { w.varI32(2).varU32(300).varU32(4); }},
                        {"Filters", [&](BitWriter& w) { w.u32(1).varI32(int(filter.size())).bytes(filter); }},
                        {"Layer", [](BitWriter& w) { w.f32(3.5f); }}},
                       {{"Id", [](BitWriter& w) { w.varU32(22); }}}}));
        QCOMPARE(all.size(), size_t(2));
        QCOMPARE(all[0].id, 21u);
        QCOMPARE(all[0].name, std::string("the crate"));
        QVERIFY(all[0].icon == -7 && !all[1].icon);
        QVERIFY(all[1].layer == -1 && all[1].plane == -32767);  // as its wearer's
        QCOMPARE(all[0].iconState, std::string("open"));
        QCOMPARE(all[0].pixelX, -3);
        QCOMPARE(all[0].pixelY, 40);
        QVERIFY(!all[0].inheritsDir && all[1].inheritsDir);
        QCOMPARE(all[0].overlays, (std::vector<uint32_t>{300, 4}));
        QCOMPARE(all[0].filters.size(), size_t(1));
        QCOMPARE(all[0].filters[0]["Size"].f, 2.0);
        QCOMPARE(all[0].layer, 3.5f);
        QCOMPARE(all[1].id, 22u);
        REFUSED(reader.read(t_->looks({{{"Unheard", [](BitWriter&) {}}}})), "unknown appearance property Unheard");
        BitWriter w;
        w.u32(1).u8(199);
        REFUSED(reader.read(deflated(w)), "property 199 is not in the server's library");
        w = {};
        w.u32(0).u32(0);
        REFUSED(reader.read(deflated(w)), "left over");
        REFUSED(reader.read("nonsense"), "");
    }

    // ---- the world ----

    void aState() {
        World w(t_->u, *t_->schema);
        QVERIFY(w.state(t_->sample("full"), 0, 7, "mapped", true));
        QCOMPARE(w.tick(), 7u);
        QCOMPARE(w.entities.size(), size_t(5));
        QCOMPARE(w.level(1), (std::vector<std::pair<Spot, uint32_t>>{
                                 {{0, 0, 1}, 11}, {{0, 1, 1}, 12}, {{1, 0, 1}, 13}, {{1, 1, 1}, 14}}));
        QVERIFY(w.level(2).empty());
        QCOMPARE(w.changedTurfs.size(), size_t(4));
        const auto obj = w.place(3), in = w.place(4), body = w.place(5);
        QVERIFY(obj && obj->x == 1 && obj->y == 1 && obj->z == 1 && !obj->inside);
        QVERIFY(in && in->x == 1 && in->y == 1 && in->on == 3 && in->inside);
        QVERIFY(body && body->x == 0 && body->y == 1 && !body->inside);
        QVERIFY(!w.place(99));
        QCOMPARE(w.entities[3].look, int64_t(21));
        QCOMPARE(w.entities[3].screen, std::string("2,CENTER:4"));
        QVERIFY(w.entities[5].mob && !w.entities[3].mob);
        QCOMPARE(w.entities[5].sight, 16);
        QCOMPARE(w.entities[5].seeInvisible, -3);
        QCOMPARE(w.animations.size(), size_t(1));
        const Animation& a = w.animations[0];
        QVERIFY(a.entity == 3 && a.from == 21 && a.to == 22 && a.ms == 300 && a.delayMs == 100 && a.easing == 1 &&
                a.loop == -1);
        // The next state has the obj's step, and one that comes twice changes nothing
        QVERIFY(w.state(t_->sample("delta"), 7, 8, "mapped", false));
        const auto moved = w.place(3);
        QVERIFY(moved && moved->x == 0 && moved->y == 1);
        QVERIFY(!w.entity(4) && !w.place(4));
        QVERIFY(!w.state(t_->sample("full"), 0, 7, "mapped", true));
        QVERIFY(!w.entity(4));

        // One that names all there is: what it leaves out is gone. An animation that it repeats goes on
        Value all = t_->sample("full");
        auto& states = all.at("EntityStates").items;
        const auto is = [](int64_t id) { return [id](const Value& e) { return e["NetEntity"]["Id"].i == id; }; };
        QCOMPARE(std::erase_if(states, is(5)), size_t(1));
        QVERIFY(w.state(all, 0, 9, "mapped", true));
        QVERIFY(w.entity(3) && w.entity(4) && !w.entity(5));
        QCOMPARE(w.animations.size(), size_t(1));
        for (Value& c : std::ranges::find_if(states, is(3))->at("ComponentChanges").items)
            if (Value& state = c.at("State"); state["Animations"]) state.at("Animations").items.at(0).at("Number").i++;
        QVERIFY(w.state(all, 9, 10, "mapped", true));
        QCOMPARE(w.animations.size(), size_t(2));
    }

    void statesOutOfOrder() {
        World w(t_->u, *t_->schema);
        QVERIFY(!w.state(t_->sample("delta"), 7, 8, "mapped", true));
        QVERIFY(w.entities.empty());
        QVERIFY(w.state(t_->sample("full"), 0, 7, "mapped", true));
        QCOMPARE(w.tick(), 8u);
        QVERIFY(!w.entity(4));
        // The server repeats one that is not reliable, so it is not kept
        World other(t_->u, *t_->schema);
        QVERIFY(!other.state(t_->sample("delta"), 7, 8, "mapped", false));
        QVERIFY(other.state(t_->sample("full"), 0, 7, "mapped", true));
        QCOMPARE(other.tick(), 7u);
        QVERIFY(other.entity(4));
    }

    void eyeAndMob() {
        World w(t_->u, *t_->schema);
        w.state(t_->sample("full"), 0, 7, "mapped", true);
        QCOMPARE(w.eye, int64_t(3));
        QCOMPARE(w.mob(), int64_t(3));  // of a server that does not say
        w.event(t_->sample("mob"), 7);
        QCOMPARE(w.mob(), int64_t(5));
        QCOMPARE(w.eye, int64_t(3));
        // The mob goes: the eye passes for it again, until there is another
        Value gone = t_->sample("delta");
        QCOMPARE(gone["EntityDeletions"].items.size(), size_t(1));
        gone.at("EntityDeletions").items[0].at("Id").i = 5;
        QVERIFY(w.state(gone, 7, 8, "mapped", true));
        QCOMPARE(w.mob(), int64_t(3));
        w.event(t_->about(kMob, "Mob", 4), 8);
        QCOMPARE(w.mob(), int64_t(4));
        // Another player's eye is not ours
        World other(t_->u, *t_->schema);
        other.state(t_->sample("full"), 0, 7, "somebody", true);
        QCOMPARE(other.eye, int64_t(0));
    }

    void mobBeforeItsEntity() {
        // Of the state it belongs with, and with a tick that is here though its entity is not
        for (uint32_t tick : {7u, 0u}) {
            World w(t_->u, *t_->schema);
            w.event(t_->sample("mob"), tick);
            QCOMPARE(w.mob(), int64_t(0));
            QVERIFY(w.state(t_->sample("full"), 0, 7, "mapped", true));
            QCOMPARE(w.mob(), int64_t(5));
            QCOMPARE(w.eye, int64_t(3));
        }
    }

    void events() {
        World w(t_->u, *t_->schema);
        w.state(t_->sample("full"), 0, 7, "mapped", true);
        const auto id = [](uint32_t n) { return Types::Property{"Id", [n](BitWriter& b) { b.varU32(n); }}; };
        QVERIFY(!w.find(21));
        w.appearances(t_->looks({{id(21)}, {id(22)}}));
        QVERIFY(w.find(21) && w.find(22) && !w.find(23) && !w.find(-1));
        Value more = t_->schema->make("OpenDreamShared.Rendering.SharedAppearanceSystem+NewAppearancesEvent");
        more.at("Data").s = t_->looks({{id(23)}});
        w.event(more, 8);
        QVERIFY(!w.find(23));  // of a state that has yet to come
        w.state(t_->sample("delta"), 7, 8, "mapped", true);
        QVERIFY(w.find(23));

        w.event(t_->sample("verb"), 8);
        QCOMPARE(w.verbs.count(300), size_t(1));
        const Verb& v = w.verbs[300];
        QVERIFY(v.name == "mapped" && v.category == "h\xc3\xa9llo" && v.access == "View" && v.range == -1 && v.popup &&
                !v.hidden);
        QCOMPARE(v.types, std::vector<int>{3});
        QCOMPARE(v.listed, std::vector<bool>{true});
        Value unlisted = t_->sample("verb");
        unlisted.at("VerbId").i = 301;
        unlisted.at("VerbInfo").at("ShowInPopupAttribute").i = 0;
        w.event(unlisted, 8);
        QVERIFY(!w.verbs.at(301).popup);

        const std::string hud = "OpenDreamShared.Rendering.SharedScreenOverlaySystem+", field = "ScreenObject";
        for (int64_t each : {3, 5, 3}) w.event(t_->about(hud + "AddScreenObjectEvent", field, each), 8);
        QCOMPARE(w.screen, (std::vector<int64_t>{3, 5}));
        w.event(t_->about(hud + "RemoveScreenObjectEvent", field, 3), 8);
        QCOMPARE(w.screen, std::vector<int64_t>{5});

        const std::string images = "OpenDreamShared.Rendering.SharedClientImagesSystem+";
        Value on = t_->about(images + "AddClientImageEvent", "ImageEntity", 900);
        on.at("AttachedEntity").at("Id").i = 3;
        w.event(on, 8);
        QCOMPARE(w.images.at(900).entity, int64_t(3));
        w.event(t_->about(images + "RemoveClientImageEvent", "ImageEntity", 900), 8);
        QVERIFY(w.images.empty());

        Value flick = t_->schema->make("OpenDreamShared.Rendering.SharedAppearanceSystem+FlickEvent");
        flick.at("IconId").i = 12, flick.at("IconState") = t_->schema->text("wave");
        flick.at("ClientRef").at("Type").i = 1, flick.at("ClientRef").at("TurfX").i = 4;
        w.event(flick, 8);
        QCOMPARE(w.flicks.size(), size_t(1));
        QVERIFY(w.flicks[0].onTurf && w.flicks[0].turf.x == 4 && w.flicks[0].icon == 12 && w.flicks[0].state == "wave");

        // Out of sight and back again
        const BitWriter leaves = BitWriter().u32(8).u32(1).u32(3);
        BitReader r = reader(leaves);
        w.leave(r);
        QVERIFY(w.entity(3) && !w.place(3));
        QVERIFY(w.state(t_->sample("delta"), 8, 9, "mapped", true));
        QVERIFY(w.place(3));
    }

    // ---- the command line ----

    void wrongOptions_data() {
        QTest::addColumn<QStringList>("args");
        const auto row = [](const char* name, const QString& args) {
            QTest::newRow(name) << args.split(' ', Qt::SkipEmptyParts);
        };
        const QString sign = "sign-in --account-service {service} --files d ", join = "--join {server} ";
        row("nothing", "");
        row("no user", sign);
        row("no files to sign in with", "sign-in --account-service {service} --user fugue");
        row("a name left out before another option", sign + "--user --code");
        row("a code left out", sign + "--user fugue --code");
        row("an option in the place of a code", sign + "--user fugue --code --loss");
        row("an unknown option", sign + "--user fugue --colour blue");
        row("a word too many", sign + "--user fugue careful");
        row("an equals sign", sign + "--user=fugue");
        row("an unknown command", "sing-in --account-service {service} --files d --user fugue");
        row("a command out of its place", "--account-service {service} --files d --user fugue sign-in x");
        row("sign-out without files", "sign-out --account-service {service}");
        row("sign-out with files left out", "sign-out --account-service {service} --files");
        row("join without files", join);
        row("join with files left out", join + "--files --user");
        row("join and libraries", join + "--libraries l --files d");
        row("neither", "--files d");
        row("an account left out", join + "--files d --account");
        row("join with an unknown option", join + "--files d --verbose yes");
        row("join with a port left out", join + "--files d --port");
        row("a command before join", "join " + join + "--files d");
    }
    void wrongOptions() {
        QFETCH(QStringList, args);
        QCOMPARE(run(args), 2);
        QCOMPARE(contacted_, 0);
    }
    // The same places are asked when nothing is wrong, so that wrongOptions() proves something
    void rightOptions() {
        QCOMPARE(run({"sign-in", "--account-service", "{service}", "--files", "d", "--user", "fugue"}), 1);
        QCOMPARE(contacted_, 1);
        QCOMPARE(run({"--join", "{server}", "--files", "d"}), 1);
        QCOMPARE(contacted_, 1);
        QCOMPARE(run({"sign-out", "--files", "d"}), 0);
        QCOMPARE(contacted_, 0);
    }

private:
    // In a folder of its own, with nothing to read
    int run(QStringList args) {
        for (const char* name : {"ROBUST_AUTH_TOKEN", "ROBUST_AUTH_SERVER", "ROBUST_AUTH_USERID"}) qunsetenv(name);
        Web web([](const std::string&) { return answer("{}", "401 Unauthorized"); });
        args.replaceInStrings("{service}", QString::fromStdString(web.address("http")));
        args.replaceInStrings("{server}", QString::fromStdString(web.address("ss14")));
        std::vector<std::string> words{"fugue"};
        for (const QString& a : args) words.push_back(a.toStdString());
        std::vector<char*> argv;
        for (std::string& a : words) argv.push_back(a.data());
        const auto before = std::filesystem::current_path();
        const int input = dup(STDIN_FILENO), none = open("/dev/null", O_RDONLY);
        dup2(none, STDIN_FILENO), ::close(none);
        std::filesystem::current_path(dir_.path().toStdString());
        argv.push_back(nullptr);
        const int rc = openDreamMain(int(words.size()), argv.data());
        std::filesystem::current_path(before);
        if (input >= 0) dup2(input, STDIN_FILENO), ::close(input);
        contacted_ = web.connections();
        return rc;
    }
    int contacted_ = 0;
};

FUGUE_TEST_GUILESS_MAIN(RobustTest)
#include "robust_test.moc"
