// End to end, by hand: AetherSDR's Mfj998Link -> a relay that can stall ->
// the real mfj998-station program -> mock_tuner.py on a pty.
//   mfj998_station_harness <mfj998-station> <mock_tuner.py> <empty directory> <control|tune>
// "control" takes about a minute, "tune" about ten seconds. Exit 0: all passed.

#include "core/Mfj998Link.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QJsonDocument>
#include <QProcess>
#include <QTcpServer>
#include <QTcpSocket>
#include <QThread>
#include <QTimer>

#include <cstdio>
#include <functional>

using namespace AetherSDR;
using C = Mfj998::Control;

namespace {

quint16 kStationPort = 19980;  // "tune" uses the next one, so both can run at once
const QString kCode = QStringLiteral("TEST-CODE-2345");
int g_failed = 0;

void check(const char* what, bool ok, const QString& detail = QString())
{
    std::printf("[%s] %s%s%s\n", ok ? " OK " : "FAIL", what, detail.isEmpty() ? "" : " - ", qPrintable(detail));
    std::fflush(stdout);
    g_failed += !ok;
}

// The condition first, then the detail (function arguments have no order).
#define CHECK(what, cond, ...)              \
    do {                                    \
        const bool ok_ = (cond);            \
        check(what, ok_, ##__VA_ARGS__);    \
    } while (false)

void waitMs(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

bool waitFor(const std::function<bool()>& cond, int ms)
{
    QElapsedTimer t;
    t.start();
    while (!cond()) {
        if (t.elapsed() > ms) {
            return false;
        }
        waitMs(10);
    }
    return true;
}

// Passes bytes both ways; stalled, it holds them, as a bad network does.
class Relay {
public:
    Relay()
    {
        m_server.listen(QHostAddress::LocalHost);
        QObject::connect(&m_server, &QTcpServer::newConnection, [this]() {
            QTcpSocket* a = m_server.nextPendingConnection();
            auto* b = new QTcpSocket(a);
            b->connectToHost(QHostAddress::LocalHost, kStationPort);
            pipe(a, b);
            pipe(b, a);
            QObject::connect(b, &QTcpSocket::disconnected, a, [a, b]() {
                a->write(b->readAll());  // its last words
                a->disconnectFromHost();
            });
            QObject::connect(b, &QTcpSocket::errorOccurred, a, [a](QAbstractSocket::SocketError e) {
                if (e != QAbstractSocket::RemoteHostClosedError) {
                    a->abort();
                }
            });
        });
        m_timer.start(5);
    }
    quint16 port() const { return m_server.serverPort(); }
    bool stalled = false;

private:
    void pipe(QTcpSocket* from, QTcpSocket* to)
    {
        QObject::connect(&m_timer, &QTimer::timeout, from, [this, from, to]() {
            if (!stalled && from->bytesAvailable() && to->state() == QAbstractSocket::ConnectedState) {
                to->write(from->readAll());
            }
        });
    }
    QTcpServer m_server;
    QTimer m_timer;
};

struct Operator {
    Mfj998Link link;
    QJsonObject snap;
    QStringList refusals, failures;
    int ups = 0, downs = 0;
    Operator()
    {
        QObject::connect(&link, &Mfj998Link::statusChanged, [this](const QJsonObject& s) { snap = s; });
        QObject::connect(&link, &Mfj998Link::refused, [this](const QString& r) { refusals << r; });
        QObject::connect(&link, &Mfj998Link::connectionFailed, [this](const QString& r) { failures << r; });
        QObject::connect(&link, &Mfj998Link::connected, [this]() { ++ups; });
        QObject::connect(&link, &Mfj998Link::disconnected, [this]() { ++downs; });
        link.setTuneAllowed(true);
        link.setControlAllowed(true);
    }
    QString hold() const { return snap.value("linkHold").toString(); }
    int lc(const char* key) const { return snap.value("lc").toObject().value(QLatin1String(key)).toInt(-1); }
    bool refusedWith(const char* why, int ms = 1500)
    {
        const bool ok = waitFor([&]() { return refusals.contains(QLatin1String(why)); }, ms);
        return ok;
    }
};

}  // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    if (argc < 5) {
        std::fprintf(stderr, "usage: mfj998_station_harness <mfj998-station> <mock_tuner.py> <empty dir> <control|tune>\n");
        return 2;
    }
    const QDir dir(QString::fromLocal8Bit(argv[3]));
    const bool tuneCase = QByteArray(argv[4]) == "tune";
    kStationPort += tuneCase;
    const QString tty = dir.absoluteFilePath(QStringLiteral("tty0")), rx = dir.absoluteFilePath(QStringLiteral("rx.log"));
    const QString config = dir.absoluteFilePath(QStringLiteral("station.json"));
    QFile f(config);
    if (!f.open(QIODevice::WriteOnly)) {
        return 2;
    }
    f.write(QJsonDocument(QJsonObject{ { "serialPort", tty }, { "listen", "127.0.0.1" }, { "port", kStationPort }, { "code", kCode } }).toJson());
    f.close();

    QProcess mock, station;
    mock.start(QStringLiteral("python3"), { QStringLiteral("-I"), QString::fromLocal8Bit(argv[2]), tty, rx,
                                              tuneCase ? QStringLiteral("rflater") : QStringLiteral("idle"), QStringLiteral("200") });
    waitFor([&]() { return QFile::exists(tty); }, 3000);
    auto startStation = [&]() {
        station.setProcessChannelMode(QProcess::MergedChannels);
        station.start(QString::fromLocal8Bit(argv[1]), { QStringLiteral("--config"), config });
        station.waitForStarted();
    };
    QByteArray log;
    QObject::connect(&station, &QProcess::readyRead, [&]() { log += station.readAll(); });
    startStation();
    waitFor([&]() { return log.contains("Access code"); }, 4000);
    auto sent = [&]() {  // what reached the tuner
        QFile r(rx);
        return r.open(QIODevice::ReadOnly) ? r.readAll().toUpper() : QByteArray();
    };

    Relay relay;
    auto op = std::make_unique<Operator>();

    if (tuneCase) {
        // Receive first (RF comes later), so the relay setting is read.
        op->link.setRadioConnected(true);
        op->link.openStation(QStringLiteral("127.0.0.1"), relay.port(), kCode);
        CHECK("connected", waitFor([&]() { return op->link.isOpen(); }, 4000));
        CHECK("the settings are read", waitFor([&]() { return op->snap.value("lc").toObject().contains("ampRelay"); }, 6000));
        op->link.setTransmitting(true);
        CHECK("live power crosses", waitFor([&]() { return op->snap.value("live").toObject().value("watts").toDouble() > 5; }, 9000));
        waitMs(800);
        op->link.requestTune();
        CHECK("TUNE without the radio's TUNE carrier is refused", op->refusedWith("tuneradio"), op->refusals.join(' '));
        op->link.requestControl(C::Antenna, 2);
        CHECK("ANT 2 on the air is refused", op->refusedWith("transmitting"));
        op->link.setRadioTune(true);
        CHECK("the TUNE carrier reaches the station", waitFor([&]() { return op->snap.value("radioTune").toBool(); }, 1500));
        const int l0 = op->lc("lSteps");
        op->link.requestControl(C::LUp, 0);
        CHECK("an L step under 20 W on the TUNE carrier moves", waitFor([&]() { return op->lc("lSteps") == l0 + 1; }, 3000),
            QStringLiteral("%1 -> %2").arg(l0).arg(op->lc("lSteps")));
        waitFor([&]() { return op->snap.value("tuneReady").toString().isEmpty(); }, 3000);
        waitMs(1000);
        op->refusals.clear();
        op->link.requestTune();
        waitMs(1500);
        const QByteArray all = sent();
        CHECK("TUNE reaches the tuner, once", all.count("FRAME FE FE 06 01") == 1, op->refusals.join(' '));
        CHECK("and nothing else that writes", all.count("FRAME FE FE 03") == 1 && !all.contains("FRAME FE FE 21")
            && !all.contains("FRAME FE FE 02") && !all.contains("FRAME FE FE 05"));
    } else {
        // Access code
        op->link.openStation(QStringLiteral("127.0.0.1"), relay.port(), QStringLiteral("WRONG-CODE-1"));
        CHECK("a wrong code is refused", waitFor([&]() { return !op->failures.isEmpty(); }, 3000), op->failures.join(' '));
        waitMs(2500);
        CHECK("and not tried again", !op->link.isConnecting() && op->failures.size() == 1 && op->ups == 0);
        Operator direct;
        direct.link.openStation(QStringLiteral("127.0.0.1"), kStationPort, QStringLiteral("WRONG-CODE-1"));
        CHECK("nor straight to the station", waitFor([&]() { return !direct.failures.isEmpty(); }, 3000) && !direct.link.isConnecting(),
            direct.failures.join(' '));

        // Other programs on the port
        QTcpSocket junk;
        junk.connectToHost(QHostAddress::LocalHost, kStationPort);
        junk.waitForConnected();
        junk.write("GET / HTTP/1.1\r\n\r\n");
        CHECK("a web request is cut off", waitFor([&]() { return junk.state() == QAbstractSocket::UnconnectedState; }, 2000));
        QTcpSocket silent;
        silent.connectToHost(QHostAddress::LocalHost, kStationPort);

        // Radio unknown: nothing at all goes to the tuner
        op->link.openStation(QStringLiteral("127.0.0.1"), relay.port(), kCode);
        CHECK("the right code connects", waitFor([&]() { return op->link.isOpen(); }, 4000), op->link.description());
        waitMs(3500);
        CHECK("no radio yet: the keys are held", op->hold() == QLatin1String("radiounknown"), op->hold());
        op->link.requestControl(C::CUp, 0);
        CHECK("and a request is refused", op->refusedWith("radiounknown"));
        CHECK("nothing was sent to the tuner", sent().isEmpty(), QString::fromLatin1(sent().left(80)));

        // Normal use
        op->link.setRadioConnected(true);
        CHECK("L and C are read once the radio is known", waitFor([&]() { return op->lc("cSteps") > 0 && op->lc("lSteps") > 0; }, 9000));
        CHECK("the keys are free", op->hold().isEmpty(), op->hold());
        waitMs(2500);
        const int c0 = op->lc("cSteps");
        op->link.requestControl(C::CUp, 0);
        CHECK("C up moves one step", waitFor([&]() { return op->lc("cSteps") == c0 + 1; }, 4000), QStringLiteral("%1 -> %2").arg(c0).arg(op->lc("cSteps")));
        waitMs(1500);
        op->link.requestBypass();
        CHECK("BYPASS", waitFor([&]() { return op->snap.value("network").toString().startsWith(QLatin1String("byp")); }, 6000), op->snap.value("network").toString());
        waitFor([&]() { return op->snap.value("lastCommand").toObject().value("result").toString() != QLatin1String("sending"); }, 4000);
        waitMs(1500);
        op->link.requestRestore();
        CHECK("RESTORE puts the match back", waitFor([&]() { return !op->snap.value("network").toString().startsWith(QLatin1String("byp")) && op->lc("cSteps") == c0 + 1; }, 6000));
        waitMs(1500);
        op->refusals.clear();
        op->link.setTransmitting(true);
        op->link.requestControl(C::Antenna, 2);
        CHECK("ANT 2 while transmitting is refused", op->refusedWith("transmitting"), op->refusals.join(' '));
        op->link.setTransmitting(false);

        // Two operators
        Operator second;
        second.link.setRadioConnected(true);
        second.link.openStation(QStringLiteral("127.0.0.1"), kStationPort, kCode);
        CHECK("a second AetherSDR sees the tuner", waitFor([&]() { return second.link.isOpen(); }, 4000));
        waitMs(700);
        CHECK("view only", second.hold() == QLatin1String("viewonly"), second.hold());
        second.link.requestControl(C::CDown, 0);
        CHECK("its request is refused", second.refusedWith("viewonly"));
        CHECK("the first still operates", op->hold().isEmpty());

        // The program hangs: it cannot vouch for the radio's state
        log.clear();
        QThread::msleep(2600);
        waitMs(300);
        CHECK("a hung AetherSDR stops all requests", log.contains("no current radio state"));
        CHECK("and they come back", waitFor([&]() { return log.contains("radio state is current"); }, 3000));

        // A press caught in a stalled network
        waitMs(3500);
        waitFor([&]() { return op->link.isOpen() && op->hold().isEmpty(); }, 5000);
        CHECK("the first operator is still in charge", op->hold().isEmpty(), op->hold());
        op->refusals.clear();
        const int c1 = op->lc("cSteps");
        relay.stalled = true;
        op->link.requestControl(C::CUp, 0);
        waitMs(1800);
        op->link.requestControl(C::CUp, 0);
        CHECK("a press on a stalled link is not sent", op->refusals.contains(QLatin1String("linkslow")), op->refusals.join(' '));
        waitMs(1000);
        relay.stalled = false;
        CHECK("the one that arrives late is refused", op->refusedWith("late", 3000), op->refusals.join(' '));
        waitMs(5000);
        CHECK("and C did not move", op->lc("cSteps") == c1, QStringLiteral("%1 -> %2").arg(c1).arg(op->lc("cSteps")));

        // A longer outage: the second takes over, the first comes back
        const int ups = op->ups;
        relay.stalled = true;
        CHECK("5 s of silence ends the link", waitFor([&]() { return !op->link.isOpen(); }, 8000));
        CHECK("no old readings are left", !op->snap.contains("lc") && !op->snap.value("connected").toBool());
        CHECK("the next AetherSDR takes over", waitFor([&]() { return second.hold().isEmpty() && second.link.isOpen(); }, 5000), second.hold());
        relay.stalled = false;
        CHECK("the first reconnects by itself", waitFor([&]() { return op->link.isOpen() && op->ups == ups + 1; }, 12000));
        waitMs(700);
        CHECK("as view only", op->hold() == QLatin1String("viewonly"), op->hold());
        second.link.close();
        CHECK("until the other leaves", waitFor([&]() { return op->hold().isEmpty(); }, 3000));

        // The station program restarted
        station.kill();
        station.waitForFinished();
        CHECK("the station stopping is noticed", waitFor([&]() { return !op->link.isOpen(); }, 7000));
        startStation();
        CHECK("and it reconnects when the station is back", waitFor([&]() { return op->link.isOpen() && op->lc("cSteps") > 0; }, 15000));
        silent.abort();

        // Every step the tuner was sent, counted on its own side
        const QByteArray all = sent();
        CHECK("one C step reached the tuner, of the four asked for", all.count("FRAME FE FE 02") == 1);
        CHECK("one BYPASS and one RESTORE", all.count("FRAME FE FE 05 01") == 2);
        CHECK("and no other write", !all.contains("FRAME FE FE 03") && !all.contains("FRAME FE FE 04")
            && !all.contains("FRAME FE FE 21") && !all.contains("FRAME FE FE 06 01") && !all.contains("FRAME FE FE 30"));
    }
    op->link.close();
    station.kill();
    station.waitForFinished();
    mock.kill();
    mock.waitForFinished();
    std::printf("%s\n", g_failed ? qPrintable(QStringLiteral("%1 FAILED").arg(g_failed)) : "ALL PASSED");
    return g_failed ? 1 : 0;
}
