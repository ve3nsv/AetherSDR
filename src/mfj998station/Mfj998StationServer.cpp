#include "Mfj998StationServer.h"

#include <QLoggingCategory>
#include <QTcpSocket>

#include <algorithm>

namespace AetherSDR {

using namespace Mfj998Station;

namespace {
Q_LOGGING_CATEGORY(lcServer, "mfj998.station", QtInfoMsg)
constexpr int kStatusMs = 100;                  // at most ten snapshots a second
constexpr qint64 kBacklogSkip = 32 * 1024;      // a slow client misses snapshots
constexpr qint64 kBacklogDrop = 256 * 1024;
}  // namespace

Mfj998StationServer::Mfj998StationServer(Mfj998Connection* tuner, const QString& code, QObject* parent)
    : QObject(parent)
    , m_tuner(tuner)
    , m_code(code)
{
    m_clock.start();
    m_tick.setInterval(kTickMs);
    connect(&m_tick, &QTimer::timeout, this, &Mfj998StationServer::tick);
    m_statusTimer.setSingleShot(true);
    m_statusTimer.setInterval(kStatusMs);
    connect(&m_statusTimer, &QTimer::timeout, this, &Mfj998StationServer::sendStatus);
    connect(m_tuner, &Mfj998Connection::statusChanged, this, [this]() {
        if (!m_statusTimer.isActive()) {
            m_statusTimer.start();
        }
    });
    connect(&m_server, &QTcpServer::newConnection, this, &Mfj998StationServer::onNewConnection);
    m_tuner->setTransmitting(true);
    m_tuner->setRadioTune(false);
    m_tuner->setTuneAllowed(false);
    m_tuner->setControlAllowed(false);
    m_tick.start();
}

Mfj998StationServer::~Mfj998StationServer()
{
    for (auto& c : m_clients) {
        c->socket->disconnect(this);
    }
}

bool Mfj998StationServer::allowedAddress(const QHostAddress& address)
{
    if (address.isLoopback()) {
        return true;
    }
    for (const char* net : { "10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16", "169.254.0.0/16", "100.64.0.0/10",
             "fc00::/7", "fe80::/10" }) {
        if (address.isInSubnet(QHostAddress::parseSubnet(QString::fromLatin1(net)))) {
            return true;
        }
    }
    return false;
}

bool Mfj998StationServer::listen(const QHostAddress& address, quint16 port)
{
    return allowedAddress(address) && m_server.listen(address, port);
}

void Mfj998StationServer::onNewConnection()
{
    while (QTcpSocket* socket = m_server.nextPendingConnection()) {
        auto owned = std::make_unique<Client>();
        Client* c = owned.get();
        c->socket = socket;
        c->peer = socket->peerAddress().toString();
        c->connectedMs = m_clock.elapsed();
        c->nonce = newNonce();
        socket->setSocketOption(QAbstractSocket::LowDelayOption, 1);
        m_clients.push_back(std::move(owned));
        connect(socket, &QTcpSocket::readyRead, this, [this, c]() { onReadyRead(c); });
        connect(socket, &QTcpSocket::disconnected, this, [this, c]() { remove(c); });
        if (int(m_clients.size()) > kMaxClients) {
            deny(c, "full");
            continue;
        }
        send(c, { { "t", "hello" }, { "proto", kProtocol }, { "app", "mfj998-station" },
                    { "nonce", QString::fromLatin1(c->nonce) } });
    }
}

void Mfj998StationServer::remove(Client* c)
{
    const auto it = std::find_if(m_clients.begin(), m_clients.end(), [c](const auto& p) { return p.get() == c; });
    if (it == m_clients.end()) {
        return;
    }
    if (c->ready) {
        qCInfo(lcServer).noquote() << "AetherSDR at" << c->peer << "left";
    }
    c->socket->disconnect(this);
    c->socket->deleteLater();
    m_clients.erase(it);
    if (m_lastController == c) {
        m_lastController = nullptr;
    }
    applyToTuner();
}

void Mfj998StationServer::deny(Client* c, const char* why)
{
    qCWarning(lcServer).noquote() << "refused a connection from" << c->peer << "-" << why;
    send(c, { { "t", "denied" }, { "why", QString::fromLatin1(why) } });
    c->closing = true;
    c->socket->disconnectFromHost();
}

void Mfj998StationServer::send(Client* c, const QJsonObject& m)
{
    if (!c->closing) {
        c->socket->write(encode(m));
    }
}

void Mfj998StationServer::refuse(Client* c, const QString& why)
{
    qCInfo(lcServer).noquote() << "request from" << c->peer << "refused:" << why;
    send(c, { { "t", "refused" }, { "why", why } });
}

Mfj998StationServer::Client* Mfj998StationServer::controller() const
{
    for (const auto& c : m_clients) {  // in order of arrival
        if (c->ready && !c->closing) {
            return c.get();
        }
    }
    return nullptr;
}

qint64 Mfj998StationServer::echoOf(const QJsonObject& m) const
{
    const double echo = m.value("echo").toDouble(-1);
    return echo >= 0 && echo <= double(m_clock.elapsed()) ? qint64(echo) : -1;
}

void Mfj998StationServer::onReadyRead(Client* c)
{
    // remove() can run from inside (abort); the socket outlives this call.
    QTcpSocket* socket = c->socket;
    if (c->closing) {
        socket->readAll();
        return;
    }
    c->reader.append(socket->readAll());
    while (const auto m = c->reader.next()) {
        handle(c, *m);
        if (socket->state() != QAbstractSocket::ConnectedState) {
            return;
        }
    }
    if (c->reader.bad()) {
        socket->abort();
    }
}

void Mfj998StationServer::handle(Client* c, const QJsonObject& m)
{
    const QString type = m.value("t").toString();
    if (!c->ready) {
        const QByteArray nonce = m.value("nonce").toString().toLatin1();
        if (type != QLatin1String("auth") || nonce.size() < 32
            || !sameBytes(m.value("proof").toString().toLatin1(), proof(m_code, "client", c->nonce, nonce))) {
            deny(c, "code");
            return;
        }
        c->ready = true;
        c->reader.setLimit(kMaxLine);
        send(c, { { "t", "welcome" }, { "clock", double(m_clock.elapsed()) },
                    { "proof", QString::fromLatin1(proof(m_code, "station", c->nonce, nonce)) } });
        qCInfo(lcServer).noquote() << "AetherSDR at" << c->peer << "connected"
                                   << (controller() == c ? "(operating)" : "(view only)");
        applyToTuner();
        send(c, { { "t", "tick" }, { "clock", double(m_clock.elapsed()) }, { "controller", controller() == c } });
        send(c, { { "t", "status" }, { "snap", m_tuner->snapshot() } });
        return;
    }
    if (type == QLatin1String("state")) {
        const qint64 echo = echoOf(m);
        if (echo >= c->stateMs) {
            c->stateMs = echo;
            c->known = m.value("known").toBool();
            c->tx = m.value("tx").toBool();
            c->tune = m.value("tune").toBool();
        }
        applyToTuner();
    } else if (type == QLatin1String("options")) {
        c->allowTune = m.value("tune").toBool();
        c->allowControl = m.value("control").toBool();
        c->reads = m.value("reads").toBool(true);
        applyToTuner();
    } else if (type == QLatin1String("do")) {
        act(c, m);
    }
}

void Mfj998StationServer::act(Client* c, const QJsonObject& m)
{
    if (c != controller()) {
        refuse(c, QStringLiteral("viewonly"));
        return;
    }
    if (!fresh(echoOf(m)) || !fresh(c->stateMs)) {
        refuse(c, QStringLiteral("late"));
        return;
    }
    if (!c->known) {
        refuse(c, QStringLiteral("radiounknown"));
        return;
    }
    applyToTuner();  // this client's radio state first
    const QString what = m.value("what").toString();
    QString why;
    bool ok = false;
    if (what == QLatin1String("tune")) {
        ok = m_tuner->requestTune(&why);
    } else if (what == QLatin1String("bypass")) {
        ok = m_tuner->requestBypass(&why);
    } else if (what == QLatin1String("restore")) {
        ok = m_tuner->requestRestore(&why);
    } else if (what == QLatin1String("control")) {
        const auto control = controlFromName(m.value("control").toString());
        if (control) {
            ok = m_tuner->requestControl(*control, m.value("value").toInt(), &why);
        } else {
            why = QStringLiteral("range");
        }
    } else {
        why = QStringLiteral("range");
    }
    if (!ok) {
        refuse(c, why);
    } else {
        qCInfo(lcServer).noquote() << "request from" << c->peer << ":" << what << m.value("control").toString()
                                   << (what == QLatin1String("control") ? QString::number(m.value("value").toInt()) : QString());
    }
}

void Mfj998StationServer::applyToTuner()
{
    Client* c = controller();
    const bool changed = c != m_lastController;
    if (changed) {
        m_lastController = c;
    }
    const bool held = !c || !c->known || !fresh(c->stateMs);
    bool tx = held;
    for (const auto& other : m_clients) {  // anyone's transmission counts
        tx = tx || (other->ready && other->known && other->tx && fresh(other->stateMs));
    }
    if (tx != m_txSent) {  // on a change only: the engine times the carrier from it
        m_txSent = tx;
        m_tuner->setTransmitting(tx);
    }
    m_tuner->setRadioTune(!held && c->tune);
    m_tuner->setTuneAllowed(c && c->allowTune);
    m_tuner->setControlAllowed(c && c->allowControl);
    const bool reads = c ? c->reads : m_tuner->snapshot().value("readsEnabled").toBool();
    // On when a hold ends as well: that schedules a full read, so a new operator
    // does not look at old values for up to a minute.
    if (reads != m_tuner->snapshot().value("readsEnabled").toBool() || (m_held && !held && reads)) {
        m_tuner->setReadsEnabled(reads);
    }
    if (held != m_held) {
        m_held = held;
        qCInfo(lcServer).noquote() << (held ? "no current radio state: nothing is sent to the tuner"
                                            : "radio state is current: requests are accepted");
    }
}

void Mfj998StationServer::tick()
{
    const qint64 now = m_clock.elapsed();
    std::vector<Client*> gone;
    for (const auto& c : m_clients) {
        const qint64 heard = std::max(c->connectedMs, c->stateMs);
        if (now - heard > (c->ready ? kDropMs : kHandshakeMs) || c->socket->bytesToWrite() > kBacklogDrop) {
            gone.push_back(c.get());
        }
    }
    for (Client* c : gone) {
        c->socket->abort();  // emits disconnected(): remove()
        remove(c);           // when it was not connected any more
    }
    applyToTuner();
    const Client* operating = controller();
    for (const auto& c : m_clients) {
        if (c->ready) {
            send(c.get(), { { "t", "tick" }, { "clock", double(m_clock.elapsed()) }, { "controller", c.get() == operating } });
        }
    }
}

void Mfj998StationServer::sendStatus()
{
    const QByteArray line = encode({ { "t", "status" }, { "snap", m_tuner->snapshot() } });
    for (const auto& c : m_clients) {
        if (c->ready && !c->closing && c->socket->bytesToWrite() < kBacklogSkip) {
            c->socket->write(line);
        }
    }
}

}  // namespace AetherSDR
