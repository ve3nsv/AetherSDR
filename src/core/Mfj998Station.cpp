#include "Mfj998Station.h"

#include "PeripheralAuthCodeValidation.h"

#include <QCryptographicHash>
#include <QJsonDocument>
#include <QMessageAuthenticationCode>
#include <QRandomGenerator>

namespace AetherSDR::Mfj998Station {

QByteArray encode(const QJsonObject& message)
{
    return QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n';
}

std::optional<QJsonObject> LineReader::next()
{
    if (m_bad) {
        return std::nullopt;
    }
    const qsizetype end = m_buffer.indexOf('\n');
    if ((end < 0 ? m_buffer.size() : end) > m_limit) {
        m_bad = true;
        return std::nullopt;
    }
    if (end < 0) {
        return std::nullopt;
    }
    const QByteArray line = m_buffer.left(end);
    m_buffer.remove(0, end + 1);
    const QJsonDocument doc = QJsonDocument::fromJson(line);
    if (!doc.isObject()) {
        m_bad = true;
        return std::nullopt;
    }
    return doc.object();
}

QByteArray newNonce()
{
    quint32 words[8];
    QRandomGenerator::system()->fillRange(words);
    return QByteArray(reinterpret_cast<const char*>(words), sizeof(words)).toHex();
}

QByteArray proof(const QString& code, const char* role, const QByteArray& stationNonce, const QByteArray& clientNonce)
{
    const QByteArray text = QByteArray("mfj998-station-1|") + role + '|' + stationNonce + '|' + clientNonce;
    return QMessageAuthenticationCode::hash(text, code.toUtf8(), QCryptographicHash::Sha256).toHex();
}

bool sameBytes(const QByteArray& a, const QByteArray& b)
{
    if (a.size() != b.size()) {
        return false;
    }
    quint8 diff = 0;
    for (qsizetype i = 0; i < a.size(); ++i) {
        diff |= quint8(a[i]) ^ quint8(b[i]);
    }
    return diff == 0;
}

bool validCode(const QString& code)
{
    return code.size() >= kMinCodeLength && validPeripheralAuthCode(code);
}

namespace {
struct Name {
    Mfj998::Control control;
    const char* name;
};
// BypassToggle is not here: BYPASS and RESTORE are requests of their own.
constexpr Name kNames[] = {
    { Mfj998::Control::CUp, "cUp" },
    { Mfj998::Control::CDown, "cDown" },
    { Mfj998::Control::LUp, "lUp" },
    { Mfj998::Control::LDown, "lDown" },
    { Mfj998::Control::CSideToggle, "cSide" },
    { Mfj998::Control::Antenna, "antenna" },
    { Mfj998::Control::AmpRelay, "ampRelay" },
    { Mfj998::Control::TuningMode, "mode" },
    { Mfj998::Control::StickyTune, "sticky" },
    { Mfj998::Control::StoreMemory, "store" },
};
}  // namespace

QString controlName(Mfj998::Control c)
{
    for (const Name& n : kNames) {
        if (n.control == c) {
            return QString::fromLatin1(n.name);
        }
    }
    return {};
}

std::optional<Mfj998::Control> controlFromName(const QString& name)
{
    for (const Name& n : kNames) {
        if (name == QLatin1String(n.name)) {
            return n.control;
        }
    }
    return std::nullopt;
}

}  // namespace AetherSDR::Mfj998Station
