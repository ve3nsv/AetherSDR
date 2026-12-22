// mfj998-station: runs at the station beside the MFJ-998 and lets AetherSDR use
// the tuner over a private network or VPN. It owns the tuner's serial port; the
// station's own AetherSDR connects through it as well.
// Design: docs/mfj998-station-design.md.

#include "Mfj998StationServer.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QNetworkInterface>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QSerialPortInfo>
#include <QTextStream>
#include <QTimer>

#include <cstdio>

#ifdef Q_OS_WIN
#include <io.h>
#include <qt_windows.h>
#else
#include <unistd.h>
#endif

using namespace AetherSDR;

namespace {

constexpr qint64 kMaxLogBytes = 5 * 1024 * 1024;
QFile g_log;
QMutex g_logMutex;

void say(const QString& line)
{
    std::fputs(qPrintable(line + '\n'), stdout);
    std::fflush(stdout);
}

void logLine(QtMsgType, const QMessageLogContext&, const QString& text)
{
    const QMutexLocker lock(&g_logMutex);
    const QString line = QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz  ")) + text;
    say(line);
    if (g_log.isOpen()) {
        if (g_log.size() > kMaxLogBytes) {  // one older file is kept
            const QString name = g_log.fileName();
            g_log.close();
            QFile::remove(name + QStringLiteral(".old"));
            QFile::rename(name, name + QStringLiteral(".old"));
            if (!g_log.open(QIODevice::Append | QIODevice::Text)) {
                return;
            }
        }
        g_log.write(line.toUtf8() + '\n');
        g_log.flush();
    }
}

bool interactive()
{
#ifdef Q_OS_WIN
    return _isatty(_fileno(stdin));
#else
    return isatty(STDIN_FILENO);
#endif
}

// A click in a Windows console starts a text selection and stops the program at
// its next output. This one must keep answering, so that is turned off.
void keepConsoleRunning()
{
#ifdef Q_OS_WIN
    const HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode = 0;
    if (GetConsoleMode(in, &mode)) {
        SetConsoleMode(in, (mode & ~DWORD(ENABLE_QUICK_EDIT_MODE)) | ENABLE_EXTENDED_FLAGS);
    }
    SetConsoleTitleW(L"MFJ-998 station");
#endif
}

int fail(const QString& why)
{
    say(QStringLiteral("\nERROR: ") + why);
    if (interactive()) {
        say(QStringLiteral("Press Enter to close."));
        QTextStream(stdin).readLine();
    }
    return 1;
}

QString ask(const QString& question)
{
    std::fputs(qPrintable(question), stdout);
    std::fflush(stdout);
    static QTextStream in(stdin);
    return in.readLine().trimmed();
}

QString newCode()
{
    // No 0/O, 1/I/L: it is read off one screen and typed on another.
    static const QString letters = QStringLiteral("ABCDEFGHJKMNPQRSTUVWXYZ23456789");
    QString code;
    for (int i = 0; i < 16; ++i) {
        if (i && i % 4 == 0) {
            code += '-';
        }
        code += letters.at(QRandomGenerator::system()->bounded(int(letters.size())));
    }
    return code;
}

bool isTailscale(const QHostAddress& a)
{
    return a.isInSubnet(QHostAddress::parseSubnet(QStringLiteral("100.64.0.0/10")));
}

QList<QHostAddress> usableAddresses()
{
    QList<QHostAddress> out;
    for (const QHostAddress& a : QNetworkInterface::allAddresses()) {
        if (a.protocol() == QAbstractSocket::IPv4Protocol && Mfj998StationServer::allowedAddress(a)) {
            isTailscale(a) ? out.prepend(a) : out.append(a);
        }
    }
    return out;
}

// "tailscale" is looked up each time: the VPN may start after this program.
QHostAddress resolveListen(const QString& listen)
{
    if (listen.compare(QLatin1String("tailscale"), Qt::CaseInsensitive) == 0) {
        for (const QHostAddress& a : usableAddresses()) {
            if (isTailscale(a)) {
                return a;
            }
        }
        return {};
    }
    return QHostAddress(listen);
}

QString askSerialPort()
{
    const auto ports = QSerialPortInfo::availablePorts();
    say(QStringLiteral("\nWhich serial port is the MFJ-998 on?"));
    for (int i = 0; i < ports.size(); ++i) {
        say(QStringLiteral("  %1. %2  %3").arg(i + 1).arg(ports[i].portName(), ports[i].description()));
    }
    const QString answer = ask(QStringLiteral("Number, or the port's name: "));
    bool ok = false;
    const int n = answer.toInt(&ok);
    return ok && n >= 1 && n <= ports.size() ? ports[n - 1].portName() : ok ? QString() : answer;
}

QString askListen()
{
    const auto list = usableAddresses();
    say(QStringLiteral("\nWhich address should AetherSDR use to reach this computer?"));
    for (int i = 0; i < list.size(); ++i) {
        say(QStringLiteral("  %1. %2  %3").arg(i + 1).arg(list[i].toString(),
            isTailscale(list[i]) ? QStringLiteral("Tailscale - from anywhere (recommended)")
                : list[i].isLoopback() ? QStringLiteral("this computer only")
                                       : QStringLiteral("home network only")));
    }
    bool ok = false;
    const int n = ask(QStringLiteral("Number: ")).toInt(&ok);
    if (!ok || n < 1 || n > list.size()) {
        return {};
    }
    return isTailscale(list[n - 1]) ? QStringLiteral("tailscale") : list[n - 1].toString();
}

}  // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("mfj998-station"));
    keepConsoleRunning();

    // On Windows the parser shows a message box when there is no console window (a
    // service, a scheduled task, CI), and nobody is there to close it.
    qputenv("QT_COMMAND_LINE_PARSER_NO_GUI_MESSAGE_BOXES", "1");
    QCommandLineParser args;
    args.setApplicationDescription(QStringLiteral("Lets AetherSDR use an MFJ-998 at this computer over a private network."));
    args.addHelpOption();
    const QCommandLineOption configOpt(QStringLiteral("config"), QStringLiteral("Settings file (default: mfj998-station.json beside the program)."), QStringLiteral("file"));
    const QCommandLineOption serialOpt(QStringLiteral("serial"), QStringLiteral("The tuner's serial port, e.g. COM12."), QStringLiteral("port"));
    const QCommandLineOption listenOpt(QStringLiteral("listen"), QStringLiteral("\"tailscale\" or one address of this computer."), QStringLiteral("address"));
    const QCommandLineOption portOpt(QStringLiteral("port"), QStringLiteral("TCP port (default %1).").arg(Mfj998Station::kDefaultPort), QStringLiteral("number"));
    const QCommandLineOption setupOpt(QStringLiteral("setup"), QStringLiteral("Ask for the serial port and address again."));
    args.addOptions({ configOpt, serialOpt, listenOpt, portOpt, setupOpt });
    args.process(app);

    const QString configPath = args.isSet(configOpt) ? args.value(configOpt)
                                                     : QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("mfj998-station.json"));
    QJsonObject config;
    QFile file(configPath);
    if (file.exists()) {
        if (!file.open(QIODevice::ReadOnly)) {
            return fail(QStringLiteral("cannot read %1: %2").arg(configPath, file.errorString()));
        }
        QJsonParseError error;
        const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &error);
        if (!doc.isObject()) {
            return fail(QStringLiteral("%1 is not valid: %2. Correct it, or delete it to set up again.").arg(configPath, error.errorString()));
        }
        config = doc.object();
        file.close();
    }
    const QJsonObject before = config;
    if (args.isSet(setupOpt)) {
        config.remove(QStringLiteral("serialPort"));
        config.remove(QStringLiteral("listen"));
    }
    if (args.isSet(serialOpt)) {
        config["serialPort"] = args.value(serialOpt);
    }
    if (args.isSet(listenOpt)) {
        config["listen"] = args.value(listenOpt);
    }
    if (args.isSet(portOpt)) {
        config["port"] = args.value(portOpt).toInt();
    }
    say(QStringLiteral("MFJ-998 station"));
    if (config.value("serialPort").toString().isEmpty() && interactive()) {
        config["serialPort"] = askSerialPort();
    }
    if (config.value("listen").toString().isEmpty() && interactive()) {
        config["listen"] = askListen();
    }
    if (!config.contains("port")) {
        config["port"] = Mfj998Station::kDefaultPort;
    }
    if (config.value("code").toString().isEmpty()) {
        config["code"] = newCode();
    }

    const QString serial = config.value("serialPort").toString().trimmed();
    const QString listen = config.value("listen").toString().trimmed();
    const QString code = config.value("code").toString().trimmed();
    const int port = config.value("port").toInt();
    if (serial.isEmpty()) {
        return fail(QStringLiteral("no serial port chosen (use --serial, e.g. --serial COM12)."));
    }
    if (listen.isEmpty()) {
        return fail(QStringLiteral("no address chosen (use --listen tailscale, or --listen with this computer's address)."));
    }
    const bool tailscale = listen.compare(QLatin1String("tailscale"), Qt::CaseInsensitive) == 0;
    if (!tailscale && !Mfj998StationServer::allowedAddress(QHostAddress(listen))) {
        return fail(QStringLiteral("\"%1\" is not an address to listen on. Use \"tailscale\" or a private address of this computer: "
                                   "the link is not encrypted, so it must not face the internet.").arg(listen));
    }
    if (port < 1 || port > 65535) {
        return fail(QStringLiteral("the TCP port must be 1 to 65535."));
    }
    if (!Mfj998Station::validCode(code)) {
        return fail(QStringLiteral("the access code must be at least %1 letters or digits, without spaces.").arg(Mfj998Station::kMinCodeLength));
    }
    if (config != before) {
        QSaveFile out(configPath);
        if (!out.open(QIODevice::WriteOnly)) {
            return fail(QStringLiteral("cannot write %1: %2. Put the program in a folder you can write to.").arg(configPath, out.errorString()));
        }
        out.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);  // it holds the access code
        out.write(QJsonDocument(config).toJson());
        if (!out.commit()) {
            return fail(QStringLiteral("cannot write %1: %2").arg(configPath, out.errorString()));
        }
    }

    g_log.setFileName(QFileInfo(configPath).absoluteDir().filePath(QStringLiteral("mfj998-station.log")));
    if (!g_log.open(QIODevice::Append | QIODevice::Text)) {
        say(QStringLiteral("(No log file: %1)").arg(g_log.errorString()));
    }
    qInstallMessageHandler(logLine);

    Mfj998Connection tuner;
    Mfj998StationServer server(&tuner, code);

    // The address may not be there yet (Tailscale still starting): tried again.
    QTimer retry;
    retry.setInterval(5000);
    QString lastWhy;
    auto start = [&]() {
        const QHostAddress address = resolveListen(listen);
        if (!address.isNull() && server.listen(address, quint16(port))) {
            retry.stop();
            qInfo().noquote() << "ready for AetherSDR";
            say(QStringLiteral("\n  In AetherSDR: Radio Setup, Peripherals, MFJ-998 IntelliTuner\n"
                               "    Connection Type  Network\n"
                               "    Address          %1\n"
                               "    TCP Port         %2\n"
                               "    Access code      %3\n\n"
                               "  Leave this window open. Ctrl+C stops the program.\n")
                    .arg(address.toString()).arg(port).arg(code));
            return;
        }
        const QString why = address.isNull() ? QStringLiteral("Tailscale is not running on this computer")
                                             : server.errorString();
        if (why != lastWhy) {
            lastWhy = why;
            qWarning().noquote() << "cannot listen yet:" << why << "- trying every 5 s";
        }
        if (!retry.isActive()) {
            retry.start();
        }
    };
    QObject::connect(&retry, &QTimer::timeout, &app, start);
    tuner.open(serial);
    start();
    return app.exec();
}
