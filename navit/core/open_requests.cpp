#include "core/open_requests.h"

#include <QDir>
#include <QFileInfo>
#include <QUrl>

#include "core/logging.h"

QString OpenRequests::fromArgument(const QString &argument) {
    if (argument.startsWith(QLatin1String("file:"), Qt::CaseInsensitive)) return argument;
    /* the other Navit has another current folder */
    if (!pathOfFile(argument).isEmpty() || QFileInfo(argument).isFile())
        return QDir::cleanPath(QFileInfo(argument).absoluteFilePath());
    return argument;
}

QString OpenRequests::pathOfFile(const QString &text) {
    QString path = text.trimmed();
    if (path.startsWith(QLatin1String("file:"), Qt::CaseInsensitive)) {
        const QUrl url(path);
        /* the file of another computer would be asked with the name of the user */
        path = url.isLocalFile() && url.host().isEmpty() ? url.toLocalFile() : QString();
    }
    for (const QLatin1String suffix : {QLatin1String(".gpx"), QLatin1String(".kml"), QLatin1String(".kmz")}) {
        if (path.endsWith(suffix, Qt::CaseInsensitive) && !path.contains(QLatin1String("://"))) return path;
    }
    return {};
}

bool OpenRequests::add(const QString &text) {
    if (text.trimmed().isEmpty() || text.size() > max_length || m_waiting.size() >= max_waiting) {
        /* not what it was, it can be where somebody lives */
        qCWarning(lcCore) << "Something that should be opened is ignored, with" << text.size() << "characters";
        return false;
    }
    m_waiting.push_back(text);
    emit added();
    return true;
}

std::optional<QString> OpenRequests::take() {
    if (m_waiting.empty()) return {};
    QString ret = std::move(m_waiting.front());
    m_waiting.pop_front();
    return ret;
}
