#include "core/running_instance.h"

#include <memory>
#include <utility>

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QDir>
#include <QFileInfo>
#include <QLocalSocket>
#include <QStandardPaths>
#include <QTimer>

#include "core/logging.h"
#include "core/open_requests.h"

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
/* needs the one above */
#include <aclapi.h>
#endif

namespace {

constexpr char greeting[] = "navit ";
constexpr char confirmation[] = "opened\n";
/** In UTF-8 a character needs up to three bytes for one of QString, and the end of the line one more */
constexpr qint64 max_bytes = OpenRequests::max_length * 3 + 1;
constexpr int max_connections = 4;

/** Windows only lets a program come to the front if the one that the user has just started allows it */
void letComeToFront([[maybe_unused]] qint64 process) {
#ifdef Q_OS_WIN
    AllowSetForegroundWindow(static_cast<DWORD>(process));
#endif
}

/**
 * @brief Whether the server belongs to the user of this program
 *
 * On Windows all users share the names of the servers, and somebody else could have taken this one to get the links. On
 * other systems it is in a folder of the user.
 */
bool isOfThisUser([[maybe_unused]] const QLocalSocket &socket) {
#ifdef Q_OS_WIN
    PSID owner = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (GetSecurityInfo(
            reinterpret_cast<HANDLE>(socket.socketDescriptor()), SE_KERNEL_OBJECT, OWNER_SECURITY_INFORMATION, &owner,
            nullptr, nullptr, nullptr, &descriptor) != ERROR_SUCCESS)
        return false;
    HANDLE token = nullptr;
    alignas(TOKEN_USER) char user[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    DWORD size = 0;
    const bool ret = OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token) &&
                     GetTokenInformation(token, TokenUser, user, sizeof user, &size) &&
                     EqualSid(reinterpret_cast<const TOKEN_USER *>(user)->User.Sid, owner);
    if (token) CloseHandle(token);
    LocalFree(descriptor);
    return ret;
#else
    return true;
#endif
}

/** Read a line, without waiting longer than the deadline. Empty if there is none. */
QByteArray readLine(QLocalSocket &socket, const QDeadlineTimer &deadline) {
    while (!socket.canReadLine()) {
        if (socket.bytesAvailable() > 100 || !socket.waitForReadyRead(static_cast<int>(deadline.remainingTime())))
            return {};
    }
    return socket.readLine();
}

}  // namespace

QString RunningInstance::nameFor(const QString &config_file, const QString &user_folder) {
    QCryptographicHash hash(QCryptographicHash::Sha256);
    for (const QString &path : {config_file, user_folder}) {
        const QFileInfo info(path);
        /* the same file through a link or with a relative path */
        const QString real = info.canonicalFilePath();
        hash.addData((real.isEmpty() ? info.absoluteFilePath() : real).toUtf8());
        hash.addData(QByteArray(1, '\0'));
    }
    const QString name = QStringLiteral("navit-") + QString::fromLatin1(hash.result().toHex().left(24));
#ifdef Q_OS_UNIX
    /* only the user can create something there, unlike in the folder for temporary files */
    const QString folder = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (!folder.isEmpty()) return QDir(folder).filePath(name);
#endif
    return name;
}

bool RunningInstance::send(const QString &name, const QString &text) {
    const QDeadlineTimer deadline(longest_time);
    QLocalSocket socket;
    socket.connectToServer(name);
    if (!socket.waitForConnected(static_cast<int>(deadline.remainingTime()))) return false;
    if (!isOfThisUser(socket)) {
        qCWarning(lcCore) << "Another user has taken the place of the running Navit, it doesn't get the link";
        return false;
    }
    const QByteArray hello = readLine(socket, deadline);
    if (!hello.startsWith(greeting)) return false;
    letComeToFront(hello.mid(static_cast<qsizetype>(qstrlen(greeting))).trimmed().toLongLong());
    QString line = text;
    /* the end of the line is the end of the text, and none of the others has a meaning in a link or a path */
    for (QChar &character : line) {
        if (character.category() == QChar::Other_Control) character = u' ';
    }
    socket.write(line.toUtf8() + '\n');
    return readLine(socket, deadline) == confirmation;
}

RunningInstance::RunningInstance(QString name, QObject *parent) : QObject(parent), m_name(std::move(name)) {
    m_server.setSocketOptions(QLocalServer::UserAccessOption);
    connect(&m_server, &QLocalServer::newConnection, this, [this] {
        while (QLocalSocket *socket = m_server.nextPendingConnection()) serve(socket);
    });
}

bool RunningInstance::listen() {
    {
        /* on Windows two of them can have the same name */
        QLocalSocket other;
        other.connectToServer(m_name);
        if (other.waitForConnected(static_cast<int>(longest_time.count()))) return false;
    }
#ifdef Q_OS_UNIX
    /* of one that has crashed, nobody listens there */
    QLocalServer::removeServer(m_name);
#endif
    if (m_server.listen(m_name)) return true;
    qCWarning(lcCore) << "Links can't be opened by another start of Navit:" << m_server.errorString();
    return false;
}

void RunningInstance::serve(QLocalSocket *socket) {
    connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
    connect(socket, &QObject::destroyed, this, [this] { m_connections--; });
    if (++m_connections > max_connections) return socket->abort();
    socket->setReadBufferSize(max_bytes);
    auto *patience = new QTimer(socket);
    patience->setSingleShot(true);
    connect(patience, &QTimer::timeout, socket, &QLocalSocket::abort);
    patience->start(longest_time);
    const auto read = [this, socket] {
        if (!socket->canReadLine()) {
            if (socket->bytesAvailable() >= max_bytes) socket->abort();
            return;
        }
        const QByteArray line = socket->readLine().chopped(1);
        socket->disconnect(this);
        connect(socket, &QObject::destroyed, this, [this] { m_connections--; });
        socket->write(confirmation);
        socket->disconnectFromServer(); /* after everything is written */
        emit opened(QString::fromUtf8(line));
    };
    connect(socket, &QLocalSocket::readyRead, this, read);
    socket->write(greeting + QByteArray::number(QCoreApplication::applicationPid()) + '\n');
    if (socket->bytesAvailable() > 0) read();
}
