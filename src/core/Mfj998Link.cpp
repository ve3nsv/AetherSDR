#include "Mfj998Link.h"

#include "Mfj998Connection.h"
#include "Mfj998StationClient.h"

#include <QMetaObject>
#include <QThread>

namespace AetherSDR {

Mfj998Link::Mfj998Link(QObject* parent)
    : QObject(parent)
    , m_engine(new Mfj998Connection)  // no parent: it may move to another thread
    , m_station(new Mfj998StationClient(this))
{
    // Queued: the engine's signals come from its own thread.
    connect(m_engine, &Mfj998Connection::connected, this, [this]() {
        if (m_station->isActive()) {
            return;  // from the serial port, queued before openStation()
        }
        m_open = true;
        emit connected();
    }, Qt::QueuedConnection);
    connect(m_engine, &Mfj998Connection::disconnected, this, [this]() {
        if (m_station->isActive()) {
            return;
        }
        m_open = false;
        emit disconnected();
    }, Qt::QueuedConnection);
    connect(m_engine, &Mfj998Connection::statusChanged, this, [this](const QJsonObject& s) {
        if (m_station->isActive()) {
            return;
        }
        m_snapshot = s;
        m_open = s.value("connected").toBool();
        emit statusChanged(s);
    }, Qt::QueuedConnection);
    connect(m_engine, &Mfj998Connection::connectionFailed, this, &Mfj998Link::connectionFailed, Qt::QueuedConnection);
    connect(m_engine, &Mfj998Connection::refused, this, &Mfj998Link::refused, Qt::QueuedConnection);
    connect(m_station, &Mfj998StationClient::tunerUp, this, [this]() {
        m_open = true;
        emit connected();
    });
    connect(m_station, &Mfj998StationClient::tunerDown, this, [this]() {
        // The last readings are not the tuner's state any more.
        m_open = false;
        m_snapshot = QJsonObject{ { "connected", false } };
        emit statusChanged(m_snapshot);
        emit disconnected();
    });
    connect(m_station, &Mfj998StationClient::snapshotReceived, this, [this](const QJsonObject& s) {
        m_snapshot = s;
        emit statusChanged(s);
    });
    connect(m_station, &Mfj998StationClient::failed, this, &Mfj998Link::connectionFailed);
    connect(m_station, &Mfj998StationClient::refused, this, &Mfj998Link::refused);
    connect(m_station, &Mfj998StationClient::codeAccepted, this, &Mfj998Link::stationCodeAccepted);
    m_snapshot = m_engine->snapshot();
}

Mfj998Link::~Mfj998Link()
{
    shutdown();
}

void Mfj998Link::moveEngineTo(QThread* thread)
{
    if (m_engine && thread && m_engine->thread() != thread) {
        m_engine->moveToThread(thread);
    }
}

void Mfj998Link::shutdown()
{
    if (!m_engine) {
        return;
    }
    Mfj998Connection* engine = m_engine;
    m_engine = nullptr;
    m_station->close();
    QThread* t = engine->thread();
    if (t && t != QThread::currentThread() && t->isRunning()) {
        // The serial port belongs to that thread: closed and deleted there.
        QMetaObject::invokeMethod(engine, [engine]() { delete engine; }, Qt::BlockingQueuedConnection);
    } else {
        delete engine;  // same thread, or its thread has stopped
    }
    m_open = false;
}

template <typename F>
void Mfj998Link::call(F&& f)
{
    if (m_engine) {
        // Direct when the engine shares this thread (tests), else queued.
        QMetaObject::invokeMethod(m_engine, [e = m_engine, f = std::forward<F>(f)]() { f(e); });
    }
}

QString Mfj998Link::description() const
{
    const QString d = m_snapshot.value("description").toString();
    return d.isEmpty() ? (m_portName.isEmpty() ? QStringLiteral("no serial port set") : m_portName) : d;
}

void Mfj998Link::open(const QString& portName)
{
    m_station->close();
    m_portName = portName;
    call([portName](Mfj998Connection* e) { e->open(portName); });
}

void Mfj998Link::openStation(const QString& host, quint16 port, const QString& code)
{
    m_station->close();
    call([](Mfj998Connection* e) { e->close(); });  // never both
    if (m_open) {
        m_open = false;
        emit disconnected();
    }
    m_portName = QStringLiteral("%1:%2").arg(host.trimmed()).arg(port);
    m_snapshot = QJsonObject{ { "connected", false } };
    sendOptions();
    sendRadioState();
    m_station->open(host, port, code);
}

bool Mfj998Link::isConnecting() const
{
    return m_station->isActive() && !m_open;
}

void Mfj998Link::setRadioConnected(bool on)
{
    m_radioConnected = on;
    sendRadioState();
}

void Mfj998Link::sendRadioState()
{
    m_station->setRadioState(m_radioConnected, m_transmitting, m_radioTune);
}

void Mfj998Link::sendOptions()
{
    m_station->setOptions(m_tuneAllowed, m_controlAllowed, m_readsEnabled);
}

void Mfj998Link::close()
{
    if (m_station->isActive()) {
        const bool wasOpen = m_open;
        m_station->close();
        if (!wasOpen) {
            emit disconnected();  // an attempt given up: Setup shows it
        }
        return;
    }
    call([](Mfj998Connection* e) { e->close(); });
}

void Mfj998Link::setTuneAllowed(bool on)
{
    m_tuneAllowed = on;
    sendOptions();
    call([on](Mfj998Connection* e) { e->setTuneAllowed(on); });
}

void Mfj998Link::setReadsEnabled(bool on)
{
    m_readsEnabled = on;
    sendOptions();
    call([on](Mfj998Connection* e) { e->setReadsEnabled(on); });
}

void Mfj998Link::setControlAllowed(bool on)
{
    m_controlAllowed = on;
    sendOptions();
    call([on](Mfj998Connection* e) { e->setControlAllowed(on); });
}

void Mfj998Link::setTransmitting(bool on)
{
    m_transmitting = on;
    sendRadioState();
    call([on](Mfj998Connection* e) { e->setTransmitting(on); });
}

void Mfj998Link::setRadioTune(bool on)
{
    m_radioTune = on;
    sendRadioState();
    call([on](Mfj998Connection* e) { e->setRadioTune(on); });
}

void Mfj998Link::requestTune()
{
    if (m_station->isActive()) {
        m_station->request(QStringLiteral("tune"));
        return;
    }
    call([](Mfj998Connection* e) {
        QString why;
        if (!e->requestTune(&why)) {
            e->reportRefusal(QStringLiteral("tune"), why);
        }
    });
}

void Mfj998Link::requestBypass()
{
    if (m_station->isActive()) {
        m_station->request(QStringLiteral("bypass"));
        return;
    }
    call([](Mfj998Connection* e) {
        QString why;
        if (!e->requestBypass(&why)) {
            e->reportRefusal(QStringLiteral("bypass"), why);
        }
    });
}

void Mfj998Link::requestRestore()
{
    if (m_station->isActive()) {
        m_station->request(QStringLiteral("restore"));
        return;
    }
    call([](Mfj998Connection* e) {
        QString why;
        if (!e->requestRestore(&why)) {
            e->reportRefusal(QStringLiteral("restore"), why);
        }
    });
}

void Mfj998Link::requestControl(Mfj998::Control c, int value)
{
    if (m_station->isActive()) {
        m_station->request(QStringLiteral("control"), Mfj998Station::controlName(c), value);
        return;
    }
    call([c, value](Mfj998Connection* e) {
        QString why;
        if (!e->requestControl(c, value, &why)) {
            e->reportRefusal(Mfj998Connection::controlLabel(c, value), why);
        }
    });
}

}  // namespace AetherSDR
