#pragma once

#include "core/Mfj998Protocol.h"
#include "core/Mfj998Station.h"
#include "core/PeripheralSettings.h"

#include <QString>

namespace AetherSDR {

// The MFJ-998's configuration: one object, Peripherals["Mfj998"]. Tune and
// control writes are off until the operator turns them on.
struct Mfj998Settings {
    QString serialPort;
    // ConnectionMode, ManualIp and ManualPort, as the other serial-or-network
    // rows keep them. The station's access code is in PeripheralAuthStore.
    bool network{false};
    QString stationHost;
    quint16 stationPort{Mfj998Station::kDefaultPort};
    bool allowTune{false};
    bool reads{true};
    bool allowControl{false};

    static constexpr const char* kGroup = "Mfj998";
    // Connect-automatically key, as the other peripherals use a lower-case id.
    static constexpr const char* kAutoConnectId = "mfj998";

    static Mfj998Settings load()
    {
        Mfj998Settings s;
        s.serialPort = PeripheralSettings::deviceString(kGroup, QStringLiteral("SerialPort")).trimmed();
        s.network = PeripheralSettings::deviceString(kGroup, QStringLiteral("ConnectionMode")) == QLatin1String("Network");
        s.stationHost = PeripheralSettings::deviceString(kGroup, QStringLiteral("ManualIp")).trimmed();
        const int port = PeripheralSettings::deviceInt(kGroup, QStringLiteral("ManualPort"), Mfj998Station::kDefaultPort);
        s.stationPort = port > 0 && port <= 65535 ? quint16(port) : Mfj998Station::kDefaultPort;
        s.allowTune = PeripheralSettings::deviceInt(kGroup, QStringLiteral("AllowTune"), 0) != 0;
        s.reads = PeripheralSettings::deviceInt(kGroup, QStringLiteral("Reads"), 1) != 0;
        s.allowControl = PeripheralSettings::deviceInt(kGroup, QStringLiteral("AllowControl"), 0) != 0;
        return s;
    }

    void save() const
    {
        PeripheralSettings::setDeviceString(kGroup, QStringLiteral("SerialPort"), serialPort);
        PeripheralSettings::setDeviceInt(kGroup, QStringLiteral("AllowTune"), allowTune ? 1 : 0);
        PeripheralSettings::setDeviceInt(kGroup, QStringLiteral("Reads"), reads ? 1 : 0);
        PeripheralSettings::setDeviceInt(kGroup, QStringLiteral("AllowControl"), allowControl ? 1 : 0);
    }

    // The options only: the setup row saves how to connect.  The serial speed is fixed and
    // the tuner's power-report rate is never written; old BaudRate and
    // TelemetryMs entries are ignored.
    // Mfj998Link in AetherSDR; Mfj998Connection in the harness.
    template <typename Conn>
    void applyTo(Conn& conn) const
    {
        conn.setTuneAllowed(allowTune);
        conn.setReadsEnabled(reads);
        conn.setControlAllowed(allowControl);
    }
};

}  // namespace AetherSDR
