#pragma once

// The station's end of the link (core/Mfj998Station.h): serves one MFJ-998
// (Mfj998Connection) to AetherSDR over TCP.
//  - Every client proves the access code first.
//  - The longest-connected client operates; the others only watch. When it
//    leaves, the next one operates.
//  - The tuner gets nothing while the operator's radio state is unknown or
//    older than kMaxAgeMs: the engine is then told "transmitting".
//  - A request older than kMaxAgeMs is refused, never held or repeated.

#include "core/Mfj998Connection.h"
#include "core/Mfj998Station.h"

#include <QElapsedTimer>
#include <QHostAddress>
#include <QObject>
#include <QTcpServer>
#include <QTimer>

#include <memory>
#include <vector>

class QTcpSocket;

namespace AetherSDR {

class Mfj998StationServer : public QObject {
    Q_OBJECT
public:
    Mfj998StationServer(Mfj998Connection* tuner, const QString& code, QObject* parent = nullptr);
    ~Mfj998StationServer() override;

    bool listen(const QHostAddress& address, quint16 port);
    bool isListening() const { return m_server.isListening(); }
    quint16 port() const { return m_server.serverPort(); }
    QString errorString() const { return m_server.errorString(); }

    // This computer, a private network, or a VPN (Tailscale's 100.64.0.0/10).
    // Not "every address" and not a public one: the link is not encrypted.
    static bool allowedAddress(const QHostAddress& address);

    static constexpr int kMaxClients = 8;

private:
    struct Client {
        QTcpSocket* socket = nullptr;
        Mfj998Station::LineReader reader;
        QByteArray nonce;
        QString peer;
        qint64 connectedMs = 0;
        bool ready = false;  // access code proven
        bool closing = false;
        // The radio, as this client last said; stateMs is this station's own
        // clock when the client's information was current.
        qint64 stateMs = -1;
        bool known = false, tx = false, tune = false;
        bool allowTune = false, allowControl = false, reads = true;
    };

    void onNewConnection();
    void onReadyRead(Client* c);
    void handle(Client* c, const QJsonObject& m);
    void act(Client* c, const QJsonObject& m);
    void remove(Client* c);
    void deny(Client* c, const char* why);
    void send(Client* c, const QJsonObject& m);
    void refuse(Client* c, const QString& why);
    Client* controller() const;
    // The echoed station clock; -1 when it is not a time this station sent.
    qint64 echoOf(const QJsonObject& m) const;
    bool fresh(qint64 ms) const { return ms >= 0 && m_clock.elapsed() - ms <= Mfj998Station::kMaxAgeMs; }
    void applyToTuner();
    void tick();
    void sendStatus();

    Mfj998Connection* m_tuner;
    QString m_code;
    QTcpServer m_server;
    QElapsedTimer m_clock;
    QTimer m_tick;
    QTimer m_statusTimer;
    std::vector<std::unique_ptr<Client>> m_clients;
    bool m_txSent = true;  // what the engine was last told
    bool m_held = true;  // no usable radio state: the tuner gets nothing
    const Client* m_lastController = nullptr;
};

}  // namespace AetherSDR
