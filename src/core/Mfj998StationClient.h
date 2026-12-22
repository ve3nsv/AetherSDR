#pragma once

// AetherSDR's end of the MFJ-998 station link (Mfj998Station.h). Lives on the
// main thread on purpose: its answers to the station prove that the radio state
// it sends is current, so if the application hangs the station must see silence.
// Nothing is queued while the link is down and no request is ever sent twice.

#include "Mfj998Station.h"

#include <QElapsedTimer>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QTcpSocket>
#include <QTimer>

namespace AetherSDR {

class Mfj998StationClient : public QObject {
    Q_OBJECT
public:
    explicit Mfj998StationClient(QObject* parent = nullptr);
    ~Mfj998StationClient() override;

    void open(const QString& host, quint16 port, const QString& code);
    void close();
    // open() was called and close() was not; it may still be trying.
    bool isActive() const { return m_active; }
    // The station answered, took the access code, and has the tuner's port open.
    bool isTunerUp() const { return m_tunerUp; }

    // known: AetherSDR is connected to a radio, so tx and tune mean something.
    void setRadioState(bool known, bool transmitting, bool radioTune);
    void setOptions(bool tune, bool control, bool reads);

    // what: "tune", "bypass", "restore" or "control".
    void request(const QString& what, const QString& control = QString(), int value = 0);

signals:
    void tunerUp();
    void tunerDown();
    void snapshotReceived(const QJsonObject& snapshot);
    void failed(const QString& error);
    void refused(const QString& reason);
    // The station accepted this access code.
    void codeAccepted(const QString& host, quint16 port, const QString& code);

private:
    void connectNow();
    void onReadyRead();
    void handle(const QJsonObject& message);
    void drop(const QString& why, bool retry);
    void setTunerUp(bool up);
    void sendState();
    void sendOptions();
    void send(const QJsonObject& message);
    void publish();

    QTcpSocket m_socket;
    QTimer m_reconnect;
    QTimer m_watchdog;  // handshake, then silence
    Mfj998Station::LineReader m_reader;
    QString m_host;
    quint16 m_port = 0;
    QString m_code;
    QByteArray m_nonce;
    QByteArray m_stationNonce;
    QJsonObject m_snapshot;  // as the station sent it
    QString m_lastError;     // reported once until something changes
    QElapsedTimer m_sinceTick;
    double m_stationClock = 0;
    bool m_active = false;
    bool m_welcomed = false;
    bool m_tunerUp = false;
    bool m_controller = false;
    bool m_known = false;
    bool m_transmitting = false;
    bool m_radioTune = false;
    bool m_tune = false;
    bool m_control = false;
    bool m_reads = true;
};

}  // namespace AetherSDR
