#pragma once

#include <functional>
#include <memory>

#include <QByteArray>
#include <QCryptographicHash>
#include <QHostAddress>
#include <QList>
#include <QMap>
#include <QPointer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUrl>

/**
 * @brief A server with one file or several ones, which can do everything wrong
 *
 * It is used by the thread of the test, so that needs an event loop.
 */
class FileServer {
   public:
    struct Request {
        QByteArray path;
        QMap<QByteArray, QByteArray> headers; /**< The names are in lower case */
        qint64 first = 0;                     /**< Where the range begins that was asked for */
        qint64 sent = 0;                      /**< Bytes of the file that were given to the system for it */
    };
    /** How a request is answered */
    struct Answer {
        int status = 0;                 /**< 0 for the file, or the rest of it */
        QList<QByteArray> headers = {}; /**< "Name: value", instead of the usual one if the name is the same */
        qint64 break_after = -1;        /**< Closes the connection after so many bytes of the content */
        qint64 silent_after = -1;       /**< Sends nothing more after so many bytes, but stays connected */
        bool ignores_range = false;
        bool has_length = true; /**< Without it the content ends with the connection */
        QByteArray more = {};   /**< Behind the content */
    };

    QByteArray data;
    QByteArray tag = "\"first\"";
    /** By path. If there are any, #data and #tag are the ones of the path, and all others don't exist. */
    QMap<QByteArray, QByteArray> files;
    /** For the next requests, one after the other */
    QList<Answer> answers;
    Answer usual; /**< When there are no more #answers */
    QList<Request> requests;
    /** Called before a request is answered, with its number from 0 */
    std::function<void(qsizetype)> before_answer;

    FileServer() { start(); }

    /** @param port The same one as before, after stop() */
    bool start(quint16 port = 0) {
        m_server = std::make_unique<QTcpServer>();
        QObject::connect(m_server.get(), &QTcpServer::newConnection, m_server.get(), [this] {
            while (QTcpSocket *socket = m_server->nextPendingConnection()) serve(socket);
        });
        return m_server->listen(QHostAddress::LocalHost, port);
    }
    /** Nobody can connect any more, and all connections end */
    void stop() { m_server.reset(); }
    quint16 port() const { return m_server->serverPort(); }
    QUrl url(const QString &path = "/file") const {
        return QUrl(QString("http://127.0.0.1:%1%2").arg(m_server->serverPort()).arg(path));
    }

   private:
    std::unique_ptr<QTcpServer> m_server; /**< Owns the connections */

    void serve(QTcpSocket *socket) {
        auto received = std::make_shared<QByteArray>();
        QObject::connect(socket, &QTcpSocket::readyRead, socket, [this, socket, received] {
            *received += socket->readAll();
            const qsizetype end = received->indexOf("\r\n\r\n");
            if (end < 0) return;
            const QByteArray head = received->left(end);
            received->remove(0, end + 4);
            answer(socket, head);
        });
        QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
    }

    void answer(QTcpSocket *socket, const QByteArray &head) {
        Request request;
        const QList<QByteArray> lines = head.split('\n');
        request.path = lines.first().split(' ').value(1);
        for (const QByteArray &line : lines.mid(1)) {
            const qsizetype colon = line.indexOf(':');
            request.headers[line.left(colon).trimmed().toLower()] = line.mid(colon + 1).trimmed();
        }
        if (before_answer) before_answer(requests.size());
        Answer answer = answers.isEmpty() ? usual : answers.takeFirst();
        QByteArray data = this->data, tag = this->tag;
        if (!files.isEmpty()) {
            data = files.value(request.path);
            tag = '"' + QCryptographicHash::hash(data, QCryptographicHash::Sha1).toHex() + '"';
            if (!files.contains(request.path) && answer.status == 0) answer.status = 404;
        }

        QByteArray content;
        int status = answer.status;
        QMap<QByteArray, QByteArray> headers;
        if (status == 0) {
            const QByteArray range = request.headers.value("range");
            if (range.startsWith("bytes=")) request.first = range.mid(6).chopped(1).toLongLong();
            /* as a real server does it: only if it still has the same file */
            const bool is_same = request.headers.value("if-range") == tag || !tag.startsWith('"');
            const bool is_rest = !range.isEmpty() && is_same && !answer.ignores_range;
            status = is_rest ? 206 : 200;
            content = is_rest ? data.mid(request.first) : data;
            if (is_rest)
                headers["Content-Range"] = "bytes " + QByteArray::number(request.first) + "-" +
                                           QByteArray::number(data.size() - 1) + "/" + QByteArray::number(data.size());
            if (!tag.isEmpty()) headers["ETag"] = tag;
        }
        if (answer.has_length) headers["Content-Length"] = QByteArray::number(content.size() + answer.more.size());
        if (!answer.has_length) headers["Connection"] = "close";
        for (const QByteArray &header : answer.headers) {
            const qsizetype colon = header.indexOf(':');
            headers[header.left(colon)] = header.mid(colon + 1).trimmed();
        }
        QByteArray text = "HTTP/1.1 " + QByteArray::number(status) + " Text\r\n";
        for (auto header = headers.cbegin(); header != headers.cend(); ++header) {
            if (!header.value().isEmpty()) text += header.key() + ": " + header.value() + "\r\n";
        }
        socket->write(text + "\r\n");

        content += answer.more;
        const qint64 end = answer.break_after >= 0 ? answer.break_after : answer.silent_after;
        if (end >= 0) content.truncate(end);
        const bool closes = answer.break_after >= 0 || !answer.has_length;
        requests << request;
        send(socket, content, closes, requests.size() - 1);
    }

    /** In parts, only as fast as they are taken */
    void send(QTcpSocket *socket, const QByteArray &content, bool closes, qsizetype number) {
        auto position = std::make_shared<qint64>(0);
        const auto next = [this, socket, content, closes, number, position] {
            constexpr qint64 part = 256 * 1024;
            while (socket->bytesToWrite() < part && *position < content.size()) {
                const qint64 count = std::min<qint64>(part, content.size() - *position);
                socket->write(content.constData() + *position, count);
                *position += count;
                if (number < requests.size()) requests[number].sent = *position;
            }
            if (*position == content.size() && closes) socket->disconnectFromHost();
        };
        /* the next request on the same connection has its own */
        socket->disconnect(SIGNAL(bytesWritten(qint64)));
        QObject::connect(socket, &QTcpSocket::bytesWritten, socket, next);
        next();
    }
};
