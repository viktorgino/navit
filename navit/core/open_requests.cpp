#include "core/open_requests.h"

#include <QDir>
#include <QFileInfo>
#include <QUrl>

#include "core/coordinate_text.h"
#include "core/logging.h"

namespace {

constexpr QLatin1String file_scheme{"file:"};

/** Like "\\server\folder" on Windows, and the same with slashes */
bool isSharedFolder(const QString &path) {
    const auto isSlash = [](QChar c) { return c == u'/' || c == u'\\'; };
    return path.size() > 1 && isSlash(path[0]) && isSlash(path[1]);
}

}  // namespace

QString OpenRequests::fromArgument(const QString &argument) {
    if (argument.startsWith(file_scheme, Qt::CaseInsensitive) || isOnAnotherComputer(argument)) return argument;
    /* the other Navit has another current folder */
    if (!pathOfFile(argument).isEmpty() || QFileInfo(argument).isFile())
        return QDir::cleanPath(QFileInfo(argument).absoluteFilePath());
    return argument;
}

QString OpenRequests::pathOfFile(const QString &text) {
    QString path = text.trimmed();
    if (isOnAnotherComputer(path)) return {};
    if (path.startsWith(file_scheme, Qt::CaseInsensitive)) {
        path = QUrl(path).toLocalFile();
    }
    else if (!QDir::isAbsolutePath(path) && (path.contains(QLatin1String("://")) || read_map_link(path))) {
        /* "geo:0,0?q=Conwy.gpx" is a link, whatever its end looks like */
        return {};
    }
    for (const QLatin1String suffix : {QLatin1String(".gpx"), QLatin1String(".kml"), QLatin1String(".kmz")}) {
        if (path.endsWith(suffix, Qt::CaseInsensitive)) return path;
    }
    return {};
}

bool OpenRequests::isOnAnotherComputer(const QString &text) {
    const QString path = text.trimmed();
    if (!path.startsWith(file_scheme, Qt::CaseInsensitive)) return isSharedFolder(path);
    const QUrl url(path);
    /* "file:////server/folder" has no host, but its path is the one of a shared folder */
    return !url.isLocalFile() || !url.host().isEmpty() || isSharedFolder(url.toLocalFile());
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
