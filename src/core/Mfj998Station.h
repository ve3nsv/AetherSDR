#pragma once

// The link between AetherSDR and the MFJ-998 station program (mfj998-station):
// one TCP connection, one JSON object a line. The station runs the serial
// engine (Mfj998Connection), because the tuner's 30-80 ms wake-to-frame window
// does not survive a network; only requests and snapshots cross.
// Design: docs/mfj998-station-design.md.

#include "Mfj998Protocol.h"

#include <QByteArray>
#include <QJsonObject>
#include <QString>

#include <optional>

namespace AetherSDR::Mfj998Station {

constexpr int kProtocol = 1;
constexpr quint16 kDefaultPort = 9980;
constexpr int kMinCodeLength = 8;

// The station sends its clock every kTickMs; AetherSDR answers at once with the
// radio's state and that clock ("echo"). So the station knows the age of all it
// is told without the two computers' clocks agreeing. Anything older than
// kMaxAgeMs - a press held up in the network, a radio state gone stale - is not
// acted on.
constexpr int kTickMs = 500;
constexpr int kMaxAgeMs = 1500;
constexpr int kDropMs = 5000;       // silence that ends the connection, either side
constexpr int kHandshakeMs = 5000;  // connect to welcome
constexpr int kReconnectMs = 2000;

constexpr int kMaxLoginLine = 1024;     // before the access code is proven
constexpr int kMaxLine = 64 * 1024;

QByteArray encode(const QJsonObject& message);

// Splits a byte stream into messages. False once a line is over the limit or
// not a JSON object: the connection is then closed.
class LineReader {
public:
    void setLimit(int bytes) { m_limit = bytes; }
    void append(const QByteArray& bytes) { m_buffer += bytes; }
    // The next whole message; nullopt when there is none (or on a bad line).
    std::optional<QJsonObject> next();
    bool bad() const { return m_bad; }
    void reset() { m_buffer.clear(); m_bad = false; }

private:
    QByteArray m_buffer;
    int m_limit = kMaxLoginLine;
    bool m_bad = false;
};

// The access code never crosses the network: each side proves it knows it by an
// HMAC-SHA256 over both sides' random numbers. role: "client" or "station".
QByteArray newNonce();
QByteArray proof(const QString& code, const char* role, const QByteArray& stationNonce, const QByteArray& clientNonce);
bool sameBytes(const QByteArray& a, const QByteArray& b);  // in constant time
bool validCode(const QString& code);

QString controlName(Mfj998::Control c);
std::optional<Mfj998::Control> controlFromName(const QString& name);

}  // namespace AetherSDR::Mfj998Station
