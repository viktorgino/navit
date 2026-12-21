#include "runtime_paths.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QLibrary>
#include <QRegularExpression>
#include <QStandardPaths>

namespace {

void appendUniqueExistingDir(QStringList &out, const QString &path) {
    if (path.isEmpty()) return;
    QFileInfo info(path);
    if (!info.exists() || !info.isDir()) return;
    const QString canonical = QDir::cleanPath(info.absoluteFilePath());
    if (!out.contains(canonical)) out.append(canonical);
}

const QStringList &libraryPrefixes() {
    static const QStringList prefixes = {QString(), QStringLiteral("lib")};
    return prefixes;
}

const QStringList &librarySuffixes() {
#if defined(Q_OS_WIN)
    static const QStringList suffixes = {QStringLiteral(".dll")};
#elif defined(Q_OS_DARWIN)
    static const QStringList suffixes = {QStringLiteral(".dylib"), QStringLiteral(".so")};
#else
    static const QStringList suffixes = {QStringLiteral(".so")};
#endif
    return suffixes;
}

/** Replace a leading "~" and variables. @return Empty if a variable isn't set */
QString expandVariables(QString path) {
    static const QRegularExpression variable(QStringLiteral("\\$(?:\\{(\\w+)\\}|(\\w+))"));
    if (path == QLatin1String("~") || path.startsWith(QLatin1String("~/"))) path.replace(0, 1, QDir::homePath());
    for (QRegularExpressionMatch match = variable.match(path); match.hasMatch(); match = variable.match(path)) {
        const QString value = qEnvironmentVariable((match.captured(1) + match.captured(2)).toLatin1().constData());
        if (value.isEmpty()) return QString();
        path.replace(match.capturedStart(), match.capturedLength(), value);
    }
    return path;
}

/** Get the libraries in a folder that match a relative path, each part of it can contain wildcards */
void appendMatchingLibraries(QStringList &out, const QDir &dir, const QStringList &path) {
    if (path.size() > 1) {
        const QString &part = path.first();
        const QStringList rest = path.mid(1);
        if (part.isEmpty()) {
            appendMatchingLibraries(out, dir, rest);
        }
        else if (dir.exists(part)) {
            appendMatchingLibraries(out, QDir(dir.filePath(part)), rest);
        }
        else {
            for (const QString &name : dir.entryList({part}, QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name))
                appendMatchingLibraries(out, QDir(dir.filePath(name)), rest);
        }
        return;
    }
    QStringList names = {path.first()};
    for (const QString &suffix : librarySuffixes()) names.append(path.first() + suffix);
    for (const QString &name : dir.entryList(names, QDir::Files, QDir::Name)) {
        const QString file = QDir::cleanPath(dir.absoluteFilePath(name));
        if (QLibrary::isLibrary(name) && !out.contains(file)) out.append(file);
    }
}

}  // namespace

namespace NavitPaths {

QString resolveConfigFile(const QString &fileName) {
    if (fileName.isEmpty()) return fileName;

    // 1. Direct path / CWD
    if (QFileInfo::exists(fileName)) {
        return QFileInfo(fileName).absoluteFilePath();
    }

    // 2. Environment variables
    const QString userDataDir = qEnvironmentVariable("NAVIT_USER_DATADIR");
    if (!userDataDir.isEmpty()) {
        const QString candidate = QDir(userDataDir).filePath(fileName);
        if (QFileInfo::exists(candidate)) return QFileInfo(candidate).absoluteFilePath();
    }
    const QString shareDir = qEnvironmentVariable("NAVIT_SHAREDIR");
    if (!shareDir.isEmpty()) {
        const QString candidate = QDir(shareDir).filePath(fileName);
        if (QFileInfo::exists(candidate)) return QFileInfo(candidate).absoluteFilePath();
    }

    // 3. Relative to executable directory
    if (QCoreApplication::instance()) {
        const QString appDir = QCoreApplication::applicationDirPath();
        const QStringList candidates = {
            appDir + QStringLiteral("/") + fileName,
            appDir + QStringLiteral("/../") + fileName,
            appDir + QStringLiteral("/../share/navit/") + fileName,
            appDir + QStringLiteral("/share/navit/") + fileName,
        };
        for (const QString &candidate : candidates) {
            if (QFileInfo::exists(candidate)) return QFileInfo(candidate).absoluteFilePath();
        }
    }

    // 4. Platform standard config/data locations
    const QString stdConfig = QStandardPaths::locate(QStandardPaths::AppConfigLocation, fileName);
    if (!stdConfig.isEmpty()) return stdConfig;
    const QString stdData = QStandardPaths::locate(QStandardPaths::AppDataLocation, fileName);
    if (!stdData.isEmpty()) return stdData;

    // 5. Fallback to original name
    return fileName;
}

QStringList pluginSearchRoots() {
    QStringList roots;
    appendUniqueExistingDir(roots, QDir::currentPath());
    appendUniqueExistingDir(roots, qEnvironmentVariable("NAVIT_LIBDIR"));
    if (QCoreApplication::instance()) {
        const QString appDir = QCoreApplication::applicationDirPath();
        appendUniqueExistingDir(roots, appDir);
        appendUniqueExistingDir(roots, appDir + QStringLiteral("/.."));
        appendUniqueExistingDir(roots, appDir + QStringLiteral("/../lib/navit"));
    }
    return roots;
}

QStringList qmlImportPaths() {
    QStringList paths;
    paths.append(QStringLiteral("qrc:/"));

    if (QCoreApplication::instance()) {
        const QString appDir = QCoreApplication::applicationDirPath();
        appendUniqueExistingDir(paths, appDir);
        appendUniqueExistingDir(paths, appDir + QStringLiteral("/navit"));
        appendUniqueExistingDir(paths, appDir + QStringLiteral("/navit/graphics"));
        appendUniqueExistingDir(paths, appDir + QStringLiteral("/../navit"));
        appendUniqueExistingDir(paths, appDir + QStringLiteral("/../navit/graphics"));
    }
    appendUniqueExistingDir(paths, QStringLiteral("navit"));
    appendUniqueExistingDir(paths, QStringLiteral("navit/graphics"));
    return paths;
}

QStringList findPlugins(const QString &path) {
    const QString expanded = QDir::fromNativeSeparators(expandVariables(path));
    if (expanded.isEmpty()) return {};

    const QStringList roots = pluginSearchRoots();
    static const QRegularExpression plugin_name(QStringLiteral("^([a-z]+)_(\\w+)$"));
    if (const QRegularExpressionMatch match = plugin_name.match(expanded); match.hasMatch()) {
        const QString category = match.captured(1), type = match.captured(2);
        for (const QString &root : roots) {
            for (const QString &parent : {QStringLiteral("./"), QStringLiteral("navit/")}) {
                for (const QString &folder :
                     {QString(), category + QLatin1Char('/'), category + QLatin1Char('/') + type + QLatin1Char('/')}) {
                    for (const QString &prefix : libraryPrefixes()) {
                        for (const QString &suffix : librarySuffixes()) {
                            const QFileInfo file(QDir(root), parent + folder + prefix + expanded + suffix);
                            if (file.isFile()) return {QDir::cleanPath(file.absoluteFilePath())};
                        }
                    }
                }
            }
        }
        return {};
    }

    QStringList ret;
    if (QDir::isAbsolutePath(expanded)) {
        const QString root = QFileInfo(expanded.section(QLatin1Char('/'), 0, 0) + QLatin1Char('/')).absoluteFilePath();
        appendMatchingLibraries(ret, QDir(root), expanded.split(QLatin1Char('/')).mid(1));
        return ret;
    }
    for (const QString &root : roots) {
        appendMatchingLibraries(ret, QDir(root), expanded.split(QLatin1Char('/')));
        if (!ret.isEmpty()) break;
    }
    return ret;
}

}  // namespace NavitPaths
