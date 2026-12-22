#pragma once

// The GUI's side of the MFJ-998. Mfj998Connection runs on the ExtControllers
// thread, so the 30-80 ms between wake byte and frame does not wait for the main
// thread. Calls and signals are queued; isOpen(), description() and snapshot()
// answer from the last snapshot. A refusal arrives as refused(reason).
// The tuner is on this computer's serial port (open()) or behind a station
// program on the network (openStation()); everything else is the same for both.

#include "Mfj998Protocol.h"

#include <QJsonObject>
#include <QObject>
#include <QString>

class QThread;

namespace AetherSDR {

class Mfj998Connection;
class Mfj998StationClient;

class Mfj998Link : public QObject {
    Q_OBJECT
public:
    explicit Mfj998Link(QObject* parent = nullptr);
    ~Mfj998Link() override;

    // Moves the engine to the thread (call once, before open()).
    void moveEngineTo(QThread* thread);
    // Closes the port and deletes the engine on its own thread (blocking).
    // Call before that thread stops; the destructor does it otherwise.
    void shutdown();

    void open(const QString& portName);
    void openStation(const QString& host, quint16 port, const QString& code);
    void close();
    // Trying to reach the station, or the tuner behind it.
    bool isConnecting() const;
    bool isOpen() const { return m_open; }
    QString description() const;
    QString portName() const { return m_portName; }

    void setTuneAllowed(bool on);
    void setReadsEnabled(bool on);
    void setControlAllowed(bool on);
    void setTransmitting(bool on);
    void setRadioTune(bool on);
    // A station takes no request until it is known what the radio does.
    void setRadioConnected(bool on);

    void requestTune();
    void requestBypass();
    void requestRestore();
    void requestControl(Mfj998::Control c, int value);

    QJsonObject snapshot() const { return m_snapshot; }

signals:
    void connected();
    void disconnected();
    void statusChanged(const QJsonObject& snapshot);
    void connectionFailed(const QString& errorString);
    void refused(const QString& reason);
    // The station took this access code: worth keeping.
    void stationCodeAccepted(const QString& host, quint16 port, const QString& code);

private:
    void sendRadioState();
    void sendOptions();
    template <typename F>
    void call(F&& f);

    Mfj998Connection* m_engine = nullptr;
    Mfj998StationClient* m_station = nullptr;  // on this thread, see its header
    bool m_radioConnected = false;
    bool m_transmitting = false;
    bool m_radioTune = false;
    bool m_tuneAllowed = false;
    bool m_controlAllowed = false;
    bool m_readsEnabled = true;
    QJsonObject m_snapshot;
    QString m_portName;
    bool m_open = false;
};

}  // namespace AetherSDR
