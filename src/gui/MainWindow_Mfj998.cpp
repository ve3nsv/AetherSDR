// MainWindow_Mfj998.cpp: the MFJ-998 IntelliTuner, wired to its applet.
//
// The tuner is independent of every amplifier: it gets only the rig's
// transmit state. Its power readings are its own.

#include "MainWindow.h"

#include "AppletPanel.h"
#include "Mfj998Applet.h"
#include "core/Mfj998Settings.h"
#include "models/RadioModel.h"
#include "models/TransmitModel.h"
#include "models/UsbCableModel.h"

#include <QDateTime>
#include <QTimer>

namespace AetherSDR {

void MainWindow::wireMfj998()
{
    Mfj998Applet* applet = m_appletPanel->mfj998Applet();

    // The serial engine runs on the ExtControllers thread with the other
    // serial controllers (#502): the wake-to-frame window (30-80 ms) must
    // not wait for painting on the main thread. wireExternalControllers()
    // has started that thread.
    m_mfj998Conn.moveEngineTo(m_extCtrlThread);

    connect(&m_mfj998Conn, &Mfj998Link::statusChanged, applet, &Mfj998Applet::setSnapshot);
    connect(&m_mfj998Conn, &Mfj998Link::connected, this, [this]() {
        m_appletPanel->setMfj998Visible(true);
    });
    connect(&m_mfj998Conn, &Mfj998Link::disconnected, this, [this]() {
        m_appletPanel->setMfj998Visible(false);
    });

    // Reads and writes wait for receive. The rig's TX state and its own TUNE
    // carrier (on-air L / C steps, RFC #8030 condition 1) are the only inputs
    // from the rig. TUNE counts only once the radio reports it: pressed during
    // an SSB over, the local state is on before the carrier is.
    connect(&m_radioModel.transmitModel(), &TransmitModel::transmittingChanged,
            &m_mfj998Conn, &Mfj998Link::setTransmitting);
    m_mfj998Conn.setTransmitting(m_radioModel.transmitModel().isTransmitting());
    connect(&m_radioModel.transmitModel(), &TransmitModel::tuneConfirmedChanged,
            &m_mfj998Conn, &Mfj998Link::setRadioTune);
    m_mfj998Conn.setRadioTune(m_radioModel.transmitModel().isTuneConfirmed());

    // Requests go to the tuner's thread; a refusal comes back as a signal.
    connect(&m_mfj998Conn, &Mfj998Link::refused, applet, &Mfj998Applet::showRefusal);
    connect(applet, &Mfj998Applet::tuneRequested, this, [this]() { m_mfj998Conn.requestTune(); });
    connect(applet, &Mfj998Applet::controlRequested, this,
            [this, applet](const QString& action, double value) {
        using C = Mfj998::Control;
        C c = C::CUp;
        int v = 0;
        // L / C keys are one step each (02 / 03 0d 00 01). BYPASS and
        // RESTORE are sequences of their own in the connection (one 05 01
        // toggle each, verified by reads).
        if (action == QLatin1String("bypass")) {
            m_mfj998Conn.requestBypass();
            return;
        }
        if (action == QLatin1String("restore")) {
            m_mfj998Conn.requestRestore();
            return;
        }
        if (action == QLatin1String("lUp")) {
            c = C::LUp;
        } else if (action == QLatin1String("lDown")) {
            c = C::LDown;
        } else if (action == QLatin1String("cUp")) {
            c = C::CUp;
        } else if (action == QLatin1String("cDown")) {
            c = C::CDown;
        } else if (action == QLatin1String("cSide")) {
            c = C::CSideToggle;  // 04 00: receive only, checked in the connection
        } else if (action == QLatin1String("antenna")) {
            c = C::Antenna;
            v = int(value);
        } else if (action == QLatin1String("ampRelay")) {
            c = C::AmpRelay;
            v = value != 0 ? 1 : 0;
        } else if (action == QLatin1String("mode")) {
            c = C::TuningMode;
            v = value != 0 ? 1 : 0;
        } else if (action == QLatin1String("sticky")) {
            c = C::StickyTune;
            v = value != 0 ? 1 : 0;
        } else if (action == QLatin1String("store")) {
            c = C::StoreMemory;
        } else {
            applet->showRefusal(QStringLiteral("range"));
            return;
        }
        m_mfj998Conn.requestControl(c, v);
    });

    // Prototype: the tuner on the radio's passthrough USB cable. The link's
    // bytes go out as cable writes and come back as passthrough data.
    connect(&m_mfj998Conn, &Mfj998Link::radioCableWrite, this,
            [this](const QString& serial, const QByteArray& bytes) {
        m_radioModel.requestUsbCableWrite(serial, bytes);
    });
    auto& cables = m_radioModel.usbCableModel();
    connect(&cables, &UsbCableModel::passthroughDataReceived, this,
            [this](const QString& serial, const QByteArray& bytes) {
        if (serial == m_mfj998Conn.radioCable()) {
            m_mfj998Conn.radioCableData(bytes);
        }
    });
    const auto check = [this](const QString& serial) { mfj998CheckRadioCable(serial); };
    connect(&cables, &UsbCableModel::cableAdded, this, check);
    connect(&cables, &UsbCableModel::cableChanged, this, check);
    // A type change removes and re-adds the cable in one call: read it a turn later.
    connect(&cables, &UsbCableModel::cableRemoved, this, [this, check](const QString& serial) {
        QTimer::singleShot(0, this, [check, serial] { check(serial); });
    });

    const Mfj998Settings settings = Mfj998Settings::load();
    settings.applyTo(m_mfj998Conn);
    applet->setSnapshot(m_mfj998Conn.snapshot());
    if (!PeripheralSettings::autoConnect(QString::fromLatin1(Mfj998Settings::kAutoConnectId))) {
        return;
    }
    const QString group = QString::fromLatin1(Mfj998Settings::kGroup);
    if (PeripheralSettings::deviceString(group, "ConnectionMode", "Serial") == QLatin1String("Radio")) {
        // Saved: opened once the radio reports the cable ready, never configured here.
        m_mfj998RadioCable = PeripheralSettings::deviceString(group, "RadioCable");
        m_mfj998CableConfigure = false;
        mfj998CheckRadioCable(m_mfj998RadioCable);
    } else if (!settings.serialPort.isEmpty()) {
        m_mfj998Conn.open(settings.serialPort);
    }
}

// The operator pressed Connect for this cable (and agreed to its settings).
void MainWindow::mfj998ConnectRadioCable(const QString& serial)
{
    m_mfj998Conn.close();
    m_mfj998RadioCable = serial;
    m_mfj998CableConfigure = true;
    m_mfj998CableSteps = 0;
    m_mfj998CableField = -1;
    mfj998CheckRadioCable(serial);
}

void MainWindow::mfj998ForgetRadioCable()
{
    m_mfj998RadioCable.clear();
    m_mfj998CableConfigure = false;
}

// Opens the link when the wanted cable is plugged in as passthrough 4800 8N1;
// closes it when it no longer is. Settings are changed one at a time, only
// after the operator's Connect, and never changed back.
void MainWindow::mfj998CheckRadioCable(const QString& serial)
{
    if (serial.isEmpty() || serial != m_mfj998RadioCable) {
        return;
    }
    const auto& cables = m_radioModel.usbCableModel().cables();
    const auto it = cables.constFind(serial);
    const bool linked = m_mfj998Conn.radioCable() == serial;
    if (it == cables.constEnd() || !it->present) {
        if (linked) {
            m_mfj998Conn.close();
        }
        return;
    }
    using Field = UsbCableRequest::Field;
    UsbCableRequest request{serial, -1, Field::Type, QStringLiteral("passthrough")};
    bool ready = false;
    if (it->type != QLatin1String("passthrough")) {
        // Type first: changing it resets the speed.
    } else if (it->speed != Mfj998::kBaud) {
        request.field = Field::SerialSpeed;
        request.value = Mfj998::kBaud;
    } else if (it->dataBits != 8) {
        request.field = Field::DataBits;
        request.value = 8;
    } else if (it->parity != QLatin1String("none")) {
        request.field = Field::Parity;
        request.value = QStringLiteral("none");
    } else if (it->stopBits != 1) {
        request.field = Field::StopBits;
        request.value = 1;
    } else if (it->flowControl != QLatin1String("none")) {
        request.field = Field::FlowControl;
        request.value = QStringLiteral("none");
    } else {
        ready = true;
    }
    if (ready) {
        m_mfj998CableConfigure = false;
        if (!linked) {
            m_mfj998Conn.openRadioCable(serial);
        }
        return;
    }
    if (linked) {
        m_mfj998Conn.close();  // another program changed the cable
        return;
    }
    // A setting the radio does not take is not asked for without end.
    // Nor asked for again while the radio's status for it is on its way.
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    if (!m_mfj998CableConfigure || (int(request.field) == m_mfj998CableField && nowMs - m_mfj998CableAskedMs < 1500)
        || ++m_mfj998CableSteps > 12) {
        return;
    }
    m_mfj998CableField = int(request.field);
    m_mfj998CableAskedMs = nowMs;
    if (m_radioModel.requestUsbCable(request) == ReceiveDispatch::Dispatched && request.field != Field::Type) {
        m_radioModel.requestUsbCableStatus();  // the radio pushes no status for serial settings
    }
}

}  // namespace AetherSDR
