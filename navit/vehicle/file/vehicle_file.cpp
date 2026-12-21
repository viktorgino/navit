#include "vehicle_file.h"

#include <algorithm>

#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QSocketNotifier>
#include <QTcpSocket>
#include <QUrl>

#include "config_loader_navit.h"
#include "core/logging.h"
#include "core/track_file.h"
#include "runtime_paths.h"

#ifdef Q_OS_UNIX
#include <cerrno>
#include <fcntl.h>
#include <termios.h>
#include <unistd.h>
#endif

std::unique_ptr<NavitVehiclePlugin> VehicleFileFactory::instantiate(
    NavitInterface *, const NavitVehicleConfig &config) {
    return std::make_unique<VehicleFile>(config);
}

namespace {
constexpr int kMaxLine = 4096;         /**< If a line is longer it isn't NMEA, or the baud rate is wrong */
constexpr int kMaxInterval = 5000;     /**< Don't wait longer than this for the next position of a track */
constexpr int kDefaultBaudrate = 4800; /**< Is defined by NMEA */

/** Get the path from "file:/path", "file:///path", "file:relative path" or "file:C:/path" */
QString path_of(const QString &source) {
    const QUrl url(source);
    const QString path =
        source.startsWith("file:///") && url.isLocalFile() ? url.toLocalFile() : source.section(':', 1);
    return NavitPaths::expand(path).value(0, path);
}

#ifdef Q_OS_UNIX
speed_t to_speed(int baudrate) {
    switch (baudrate) {
        case 9600:
            return B9600;
        case 19200:
            return B19200;
        case 38400:
            return B38400;
        case 57600:
            return B57600;
        case 115200:
            return B115200;
        default:
            if (baudrate != kDefaultBaudrate) qCWarning(lcVehicle) << "The baud rate" << baudrate << "isn't supported";
            return B4800;
    }
}
#endif
}  // namespace

VehicleFile::VehicleFile(const NavitVehicleConfig &config)
    : PositionVehicle(config.retry_interval),
      m_source(config.source),
      m_ignoreChecksum(config.checksum_ignore),
      m_baudrate(config.baudrate > 0 ? config.baudrate : kDefaultBaudrate),
      m_interval(std::max(0, config.interval)),
      m_stopAtEnd(config.on_eof.compare("stop", Qt::CaseInsensitive) == 0) {
    m_timer.setSingleShot(true);
    connect(&m_timer, &QTimer::timeout, this, &VehicleFile::showNext);
    m_publish.setSingleShot(true);
    m_publish.setInterval(100);
    connect(&m_publish, &QTimer::timeout, this, [this] { setPosition(m_parser->take()); });
}

VehicleFile::~VehicleFile() { close(); }

void VehicleFile::open() {
    close();
    const QString type = m_source.section(':', 0, 0).toLower();
    if (type == "socket") {
        openSocket(m_source.section(':', 1));
    }
    else if (type == "pipe") {
        openPipe(m_source.section(':', 1));
    }
    else if (const QString path = path_of(m_source); type == "file" && QFileInfo(path).isFile()) {
        openTrack(path);
    }
    else {
        openDevice(path);
    }
}

void VehicleFile::openTrack(const QString &path) {
    QFile file(path);
    QString error;
    if (file.open(QIODevice::ReadOnly))
        m_track = read_track(file, m_ignoreChecksum, &error);
    else
        error = file.errorString();
    if (!error.isEmpty()) qCWarning(lcVehicle) << "Can't read the track" << path << ":" << error;
    m_next = 0;
    if (!m_track.empty()) showNext();
}

void VehicleFile::showNext() {
    const PositionRecord &record = m_track[m_next++];
    int interval = m_interval;
    if (m_next == m_track.size()) {
        m_next = 0;
        if (m_stopAtEnd) interval = -1;
    }
    if (interval == 0) {
        const qint64 seconds = m_track[m_next].fix.timestampSecs - record.fix.timestampSecs;
        interval = seconds > 0 ? int(std::min<qint64>(seconds * 1000, kMaxInterval)) : 1000;
    }
    if (interval > 0) m_timer.start(interval);
    setPosition(record);
}

void VehicleFile::openDevice(const QString &path) {
#ifdef Q_OS_UNIX
    const int fd = ::open(QFile::encodeName(path).constData(), O_RDONLY | O_NONBLOCK | O_NOCTTY | O_CLOEXEC);
    if (fd < 0) {
        lost(qt_error_string());
        return;
    }
    if (termios settings; tcgetattr(fd, &settings) == 0) {
        cfmakeraw(&settings);
        cfsetispeed(&settings, to_speed(m_baudrate));
        cfsetospeed(&settings, to_speed(m_baudrate));
        settings.c_cflag |= CLOCAL | CREAD;
        settings.c_cc[VMIN] = 0;
        settings.c_cc[VTIME] = 0;
        tcsetattr(fd, TCSANOW, &settings);
    }
    auto file = std::make_unique<QFile>();
    if (!file->open(fd, QIODevice::ReadOnly | QIODevice::Unbuffered, QFile::AutoCloseHandle)) {
        ::close(fd);
        lost(file->errorString());
        return;
    }
    m_device = std::move(file);
    m_parser = std::make_unique<NmeaParser>(m_ignoreChecksum);
    m_notifier = std::make_unique<QSocketNotifier>(fd, QSocketNotifier::Read);
    connect(m_notifier.get(), &QSocketNotifier::activated, this, &VehicleFile::read);
    qCInfo(lcVehicle) << "Using the GPS receiver" << path;
#else
    qCWarning(lcVehicle) << "There is no file" << path
                         << ". Serial ports can't be used directly on Windows, use a source like"
                         << "\"qt:nmea?nmea.source=serial:COM3\"";
    retry();
#endif
}

void VehicleFile::openSocket(const QString &address) {
    /* the host can be an IPv6 address like [::1] */
    const qsizetype host_end = address.startsWith('[') ? address.indexOf(']') + 1 : address.indexOf(':');
    QString host = address.left(host_end);
    if (host.startsWith('[')) host = host.sliced(1, host.size() - 2);
    const QString rest = address.sliced(std::max<qsizetype>(host_end, 0));
    const int port = rest.section(':', 1, 1).toInt();
    if (host.isEmpty() || port <= 0 || port > 65535) {
        qCWarning(lcVehicle) << "The source has to be socket:<host>:<port>, not" << m_source;
        return;
    }
    auto socket = std::make_unique<QTcpSocket>();
    QTcpSocket *const s = socket.get();
    connect(s, &QTcpSocket::connected, this, [s, text = rest.section(':', 2)] {
        qCInfo(lcVehicle) << "Connected to" << s->peerName() << s->peerPort();
        if (!text.isEmpty()) s->write(text.toUtf8() + '\n');
    });
    connect(s, &QTcpSocket::readyRead, this, &VehicleFile::read);
    connect(s, &QTcpSocket::errorOccurred, this, [this, s] { lost(s->errorString()); });
    m_device = std::move(socket);
    m_parser = std::make_unique<NmeaParser>(m_ignoreChecksum);
    s->connectToHost(host, quint16(port));
}

void VehicleFile::openPipe(const QString &command) {
    auto process = std::make_unique<QProcess>();
    QProcess *const p = process.get();
    p->setProcessChannelMode(QProcess::ForwardedErrorChannel);
    connect(p, &QProcess::readyReadStandardOutput, this, &VehicleFile::read);
    connect(p, &QProcess::errorOccurred, this, [this, p](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) lost(p->errorString());
    });
    connect(p, &QProcess::finished, this, [this](int code) { lost(QString("finished with %1").arg(code)); });
    m_device = std::move(process);
    m_parser = std::make_unique<NmeaParser>(m_ignoreChecksum);
    p->startCommand(command, QIODevice::ReadOnly);
}

void VehicleFile::read() {
    if (!m_device) return;
#ifdef Q_OS_UNIX
    if (m_notifier) {
        char data[4096];
        const ssize_t size = ::read(int(m_notifier->socket()), data, sizeof(data));
        if (size == 0 || (size < 0 && errno != EAGAIN && errno != EINTR)) {
            lost(size == 0 ? "the device was removed" : qt_error_string());
            return;
        }
        if (size > 0) m_buffer.append(data, size);
    }
#endif
    if (!m_notifier) m_buffer += m_device->readAll();

    bool changed = false;
    qsizetype start = 0;
    for (qsizetype end; (end = m_buffer.indexOf('\n', start)) >= 0; start = end + 1) {
        if (m_parser->parse(QByteArrayView(m_buffer).sliced(start, end - start))) changed = true;
    }
    m_buffer.remove(0, start);
    if (m_buffer.size() > kMaxLine) {
        qCWarning(lcVehicle) << m_source << "doesn't send NMEA, or the baud rate is wrong";
        m_buffer.clear();
    }
    if (changed && !m_publish.isActive()) m_publish.start();
}

void VehicleFile::lost(const QString &reason) {
    qCWarning(lcVehicle) << "No connection to" << m_source << ":" << reason;
    /* the last position could have arrived just before */
    if (m_publish.isActive()) setPosition(m_parser->take());
    close();
    setInvalid();
    retry();
}

void VehicleFile::close() {
    m_timer.stop();
    m_publish.stop();
    m_notifier.reset();
    m_buffer.clear();
    if (!m_device) return;
    m_device->disconnect(this);
    if (auto *process = qobject_cast<QProcess *>(m_device.get()); process && process->state() != QProcess::NotRunning) {
        process->kill();
        process->waitForFinished(1000);
    }
    /* this could be called by one of its signals */
    m_device.release()->deleteLater();
}
