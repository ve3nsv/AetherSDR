#include "Mfj998StationClient.h"

#include <QLoggingCategory>

namespace AetherSDR {

using namespace Mfj998Station;

namespace {
Q_LOGGING_CATEGORY(lcStation, "aether.mfj998.station", QtInfoMsg)
}

Mfj998StationClient::Mfj998StationClient(QObject* parent)
    : QObject(parent)
{
    m_reconnect.setSingleShot(true);
    m_reconnect.setInterval(kReconnectMs);
    connect(&m_reconnect, &QTimer::timeout, this, &Mfj998StationClient::connectNow);
    m_watchdog.setSingleShot(true);
    connect(&m_watchdog, &QTimer::timeout, this, [this]() {
        drop(m_welcomed ? tr("The MFJ-998 station stopped answering.") : tr("No answer from the MFJ-998 station."), true);
    });
    connect(&m_socket, &QTcpSocket::connected, this, [this]() {
        m_socket.setSocketOption(QAbstractSocket::LowDelayOption, 1);
    });
    connect(&m_socket, &QTcpSocket::readyRead, this, &Mfj998StationClient::onReadyRead);
    connect(&m_socket, &QTcpSocket::errorOccurred, this, [this](QAbstractSocket::SocketError) {
        // The station says why before it closes ("denied"): read that first.
        const QString why = m_socket.errorString();
        if (m_socket.bytesAvailable() > 0) {
            onReadyRead();
        }
        drop(tr("MFJ-998 station: %1").arg(why), true);
    });
}

Mfj998StationClient::~Mfj998StationClient()
{
    m_active = false;
    m_socket.disconnect(this);
}

void Mfj998StationClient::open(const QString& host, quint16 port, const QString& code)
{
    close();
    m_host = host.trimmed();
    m_port = port;
    m_code = code.trimmed();
    m_lastError.clear();
    m_active = true;
    if (!validCode(m_code)) {
        drop(tr("Enter the station's access code (shown by the station program)."), false);
        return;
    }
    connectNow();
}

void Mfj998StationClient::close()
{
    m_active = false;
    m_reconnect.stop();
    m_watchdog.stop();
    m_welcomed = false;
    m_controller = false;
    m_socket.abort();
    m_snapshot = {};
    setTunerUp(false);
}

void Mfj998StationClient::connectNow()
{
    if (!m_active) {
        return;
    }
    m_reader.reset();
    m_reader.setLimit(kMaxLine);
    m_nonce.clear();
    m_welcomed = false;
    m_controller = false;
    m_watchdog.start(kHandshakeMs);
    m_socket.abort();
    m_socket.connectToHost(m_host, m_port);
}

void Mfj998StationClient::drop(const QString& why, bool retry)
{
    if (!m_active) {
        return;
    }
    m_watchdog.stop();
    m_welcomed = false;
    m_controller = false;
    m_snapshot = {};
    {
        const QSignalBlocker block(&m_socket);
        m_socket.abort();
    }
    if (retry) {
        m_reconnect.start();
    } else {
        m_active = false;
    }
    setTunerUp(false);
    if (why != m_lastError) {
        m_lastError = why;
        qCWarning(lcStation).noquote() << "MFJ-998 station:" << why;
        emit failed(why);
    }
}

void Mfj998StationClient::setTunerUp(bool up)
{
    if (m_tunerUp == up) {
        return;
    }
    m_tunerUp = up;
    if (up) {
        m_lastError.clear();
        emit tunerUp();
    } else {
        emit tunerDown();
    }
}

void Mfj998StationClient::onReadyRead()
{
    m_reader.append(m_socket.readAll());
    while (const auto message = m_reader.next()) {
        handle(*message);
        if (!m_active || m_reconnect.isActive()) {
            return;  // dropped or closed from inside
        }
    }
    if (m_reader.bad()) {
        drop(tr("That address did not answer as an MFJ-998 station."), true);
    }
}

void Mfj998StationClient::handle(const QJsonObject& message)
{
    const QString type = message.value("t").toString();
    if (!m_welcomed) {
        if (type == QLatin1String("hello") && m_nonce.isEmpty()) {
            if (message.value("proto").toInt() != kProtocol) {
                drop(tr("The MFJ-998 station program is a different version. Use the one made with this AetherSDR."), false);
                return;
            }
            m_nonce = newNonce();
            m_stationNonce = message.value("nonce").toString().toLatin1();
            send({ { "t", "auth" }, { "nonce", QString::fromLatin1(m_nonce) },
                { "proof", QString::fromLatin1(proof(m_code, "client", m_stationNonce, m_nonce)) } });
        } else if (type == QLatin1String("welcome") && !m_nonce.isEmpty()) {
            // The station proves it knows the code too: not some other program.
            if (!sameBytes(message.value("proof").toString().toLatin1(),
                    proof(m_code, "station", m_stationNonce, m_nonce))) {
                drop(tr("The MFJ-998 station did not prove the access code. Not connected."), false);
                return;
            }
            m_welcomed = true;
            m_stationClock = message.value("clock").toDouble();
            m_sinceTick.start();
            m_watchdog.start(kDropMs);
            qCInfo(lcStation).noquote() << "MFJ-998 station: connected to" << m_host << m_port;
            emit codeAccepted(m_host, m_port, m_code);
            sendOptions();
            sendState();
        } else if (type == QLatin1String("denied")) {
            const QString why = message.value("why").toString();
            if (why == QLatin1String("full")) {
                drop(tr("The MFJ-998 station has no free connection."), true);
            } else {
                drop(tr("The MFJ-998 station did not accept the access code."), false);
            }
        } else {
            drop(tr("That address did not answer as an MFJ-998 station."), true);
        }
        return;
    }
    if (type == QLatin1String("tick")) {
        m_stationClock = message.value("clock").toDouble();
        m_sinceTick.start();
        m_watchdog.start(kDropMs);
        sendState();
        const bool controller = message.value("controller").toBool();
        if (controller != m_controller) {
            m_controller = controller;
            publish();
        }
    } else if (type == QLatin1String("status")) {
        m_snapshot = message.value("snap").toObject();
        const bool up = m_snapshot.value("connected").toBool();
        if (!up) {
            const QString why = tr("The station is reached, but its tuner port is not open: %1")
                                    .arg(m_snapshot.value("error").toString(m_snapshot.value("description").toString()));
            setTunerUp(false);
            if (why != m_lastError) {
                m_lastError = why;
                emit failed(why);
            }
        }
        publish();
        if (up) {
            setTunerUp(true);
        }
    } else if (type == QLatin1String("refused")) {
        emit refused(message.value("why").toString());
    }
}

void Mfj998StationClient::publish()
{
    if (!m_welcomed || m_snapshot.isEmpty()) {
        return;
    }
    QJsonObject s = m_snapshot;
    s["description"] = QStringLiteral("%1:%2 \u2192 %3").arg(m_host).arg(m_port).arg(m_snapshot.value("description").toString());
    // Why no key works, whatever the tuner says ("" = nothing in the way).
    s["linkHold"] = !m_controller ? QStringLiteral("viewonly") : !m_known ? QStringLiteral("radiounknown") : QString();
    emit snapshotReceived(s);
}

void Mfj998StationClient::setRadioState(bool known, bool transmitting, bool radioTune)
{
    if (known == m_known && transmitting == m_transmitting && radioTune == m_radioTune) {
        return;
    }
    const bool knownChanged = known != m_known;
    m_known = known;
    m_transmitting = transmitting;
    m_radioTune = radioTune;
    if (m_welcomed) {
        sendState();
        if (knownChanged) {
            publish();
        }
    }
}

void Mfj998StationClient::setOptions(bool tune, bool control, bool reads)
{
    if (tune == m_tune && control == m_control && reads == m_reads) {
        return;
    }
    m_tune = tune;
    m_control = control;
    m_reads = reads;
    if (m_welcomed) {
        sendOptions();
    }
}

void Mfj998StationClient::sendOptions()
{
    send({ { "t", "options" }, { "tune", m_tune }, { "control", m_control }, { "reads", m_reads } });
}

void Mfj998StationClient::sendState()
{
    send({ { "t", "state" }, { "echo", m_stationClock }, { "known", m_known }, { "tx", m_transmitting },
        { "tune", m_radioTune } });
}

void Mfj998StationClient::request(const QString& what, const QString& control, int value)
{
    if (!m_welcomed || !m_tunerUp) {
        emit refused(QStringLiteral("offline"));
        return;
    }
    if (m_sinceTick.elapsed() > kMaxAgeMs) {
        emit refused(QStringLiteral("linkslow"));  // not sent: it would arrive late
        return;
    }
    send({ { "t", "do" }, { "echo", m_stationClock }, { "what", what }, { "control", control }, { "value", value } });
}

void Mfj998StationClient::send(const QJsonObject& message)
{
    m_socket.write(encode(message));
}

}  // namespace AetherSDR
