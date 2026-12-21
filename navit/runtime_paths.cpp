#include "runtime_paths.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QLibrary>
#include <QRegularExpression>
#include <QStandardPaths>

#include <clocale>

#include "core/logging.h"

namespace {

/** Set an environment variable, unless it is set already */
void setDefault(const char *name, const QString &value) {
    if (!qEnvironmentVariableIsSet(name)) qputenv(name, value.toLocal8Bit());
}

void appendUniqueExistingDir(QStringList &out, const QString &path) {
    if (path.isEmpty()) return;
    QFileInfo info(path);
    if (!info.exists() || !info.isDir()) return;
    const QString canonical = QDir::cleanPath(info.absoluteFilePath());
    if (!out.contains(canonical)) out.append(canonical);
}

/** Existing folders with configuration files. What is in the first ones is preferred. */
QStringList configDirs() {
    QStringList dirs;
    appendUniqueExistingDir(dirs, QDir::currentPath());
    appendUniqueExistingDir(dirs, qEnvironmentVariable("NAVIT_USER_DATADIR"));
    appendUniqueExistingDir(dirs, qEnvironmentVariable("NAVIT_SHAREDIR"));
    if (QCoreApplication::instance()) {
        const QString appDir = QCoreApplication::applicationDirPath();
        for (const char *dir : {"", "/..", "/../share/navit", "/share/navit"})
            appendUniqueExistingDir(dirs, appDir + QLatin1String(dir));
    }
    for (const auto location : {QStandardPaths::AppConfigLocation, QStandardPaths::AppDataLocation}) {
        for (const QString &dir : QStandardPaths::standardLocations(location)) appendUniqueExistingDir(dirs, dir);
    }
    return dirs;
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

/**
 * Replace a leading "~" and variables
 *
 * @param[out] missing Whether a variable isn't set, nothing is inserted for it
 */
QString expandVariables(const QString &path, bool *missing = nullptr) {
    static const QRegularExpression variable(QStringLiteral("\\$(?:\\{(\\w+)\\}|(\\w+))"));
    QString ret;
    qsizetype position = 0;
    if (path == QLatin1String("~") || path.startsWith(QLatin1String("~/"))) {
        ret = QDir::homePath();
        position = 1;
    }
    for (auto matches = variable.globalMatch(path); matches.hasNext();) {
        const QRegularExpressionMatch match = matches.next();
        const QString value = qEnvironmentVariable((match.captured(1) + match.captured(2)).toLatin1().constData());
        if (value.isEmpty() && missing) *missing = true;
        ret += QStringView(path).mid(position, match.capturedStart() - position);
        ret += value;
        position = match.capturedEnd();
    }
    ret += QStringView(path).mid(position);
    return ret;
}

bool hasWildcard(const QString &path) { return path.contains(QLatin1Char('*')) || path.contains(QLatin1Char('?')); }

/** Get the files and folders that match a path, each part of it can contain wildcards */
void appendMatchingFiles(QStringList &out, const QString &parent, const QStringList &path) {
    const QString &part = path.first();
    if (path.size() > 1) {
        const QStringList rest = path.mid(1);
        if (!hasWildcard(part)) return appendMatchingFiles(out, parent + part + QLatin1Char('/'), rest);
        for (const QString &name :
             QDir(parent.isEmpty() ? QStringLiteral(".") : parent).entryList({part}, QDir::Dirs | QDir::NoDotAndDotDot))
            appendMatchingFiles(out, parent + name + QLatin1Char('/'), rest);
        return;
    }
    if (!hasWildcard(part)) {
        if (QFileInfo::exists(parent + part)) out.append(parent + part);
        return;
    }
    for (const QString &name : QDir(parent.isEmpty() ? QStringLiteral(".") : parent)
                                   .entryList({part}, QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot))
        out.append(parent + name);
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

void initEnvironment(const QString &program) {
    qputenv("LC_NUMERIC", "C");
    std::setlocale(LC_ALL, "");
    std::setlocale(LC_NUMERIC, "C");

    const bool build_folder = QFileInfo::exists(QStringLiteral("THIS_IS_THE_NAVIT_WORKING_DIR")) ||
                              QFileInfo::exists(QStringLiteral("Makefile"));
    if (build_folder) {
        qCInfo(lcCore, "Running from source directory");
        setDefault("NAVIT_PREFIX", QDir::toNativeSeparators(QDir::currentPath()));
    }
    else if (!qEnvironmentVariableIsSet("NAVIT_PREFIX")) {
        /* the program is installed as <prefix>/bin/navit, the prefix can be another one than at the build */
        const QLatin1StringView installed("/bin/navit");
        QString prefix = QStringLiteral(PREFIX);
        if (program.size() > installed.size() && program.endsWith(installed)) {
            prefix = program.chopped(installed.size());
            if (prefix != QStringLiteral(PREFIX))
                qCInfo(lcCore, "setting NAVIT_PREFIX to '%s'", qUtf8Printable(prefix));
        }
        setDefault("NAVIT_PREFIX", prefix);
    }

    const QString prefix = qEnvironmentVariable("NAVIT_PREFIX");
    /* Not QDir::homePath(): without HOME, which is usual on Windows, the data of the user is in the current folder */
    const QString home = qEnvironmentVariable("HOME", QStringLiteral("./"));
    if (build_folder) {
        setDefault("NAVIT_LIBDIR", prefix);
        setDefault("NAVIT_SHAREDIR", prefix);
        setDefault("NAVIT_LOCALEDIR", prefix + QStringLiteral("/../locale"));
        setDefault("NAVIT_USER_DATADIR", prefix);
        setDefault("NAVIT_LIBPREFIX", QStringLiteral("*/.libs/"));
    }
    else {
        setDefault("NAVIT_LIBDIR", prefix + QStringLiteral("/navit/"));
        setDefault("NAVIT_SHAREDIR", prefix + QStringLiteral("/"));
        setDefault("NAVIT_LOCALEDIR", prefix + QStringLiteral("/"));
        setDefault("NAVIT_USER_DATADIR", home + QStringLiteral("/.navit"));
    }
    setDefault("NAVIT_MAPS_DIR", home + QStringLiteral("/.navit/maps"));

    for (const char *name :
         {"NAVIT_LIBDIR", "NAVIT_SHAREDIR", "NAVIT_LOCALEDIR", "NAVIT_USER_DATADIR", "NAVIT_LOGFILE", "NAVIT_LIBPREFIX",
          "NAVIT_MAPS_DIR"})
        qCInfo(lcCore, "%s: %s", name, qUtf8Printable(qEnvironmentVariable(name)));
}

QString resolveConfigFile(const QString &fileName) {
    if (fileName.isEmpty()) return fileName;

    if (QFileInfo::exists(fileName)) return QFileInfo(fileName).absoluteFilePath();
    for (const QString &dir : configDirs()) {
        const QFileInfo candidate(QDir(dir), fileName);
        if (candidate.exists()) return candidate.absoluteFilePath();
    }
    return fileName;
}

QStringList findConfigFiles(const QString &pattern) {
    QStringList ret;
    for (const QString &dir : configDirs()) {
        for (const QFileInfo &file : QDir(dir).entryInfoList({pattern}, QDir::Files, QDir::Name))
            ret.append(file.absoluteFilePath());
    }
    return ret;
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

QString decode(const char *path) {
    const QByteArrayView bytes(path);
    return bytes.isValidUtf8() ? QString::fromUtf8(bytes) : QString::fromLocal8Bit(bytes);
}

QByteArray encode(const QString &path) {
    QByteArray local = path.toLocal8Bit();
    return QString::fromLocal8Bit(local) == path ? local : path.toUtf8();
}

QStringList expand(const QString &path) {
    const QString expanded = expandVariables(path);
    if (!hasWildcard(expanded)) return {expanded};
    QStringList ret;
    appendMatchingFiles(ret, QString(), QDir::fromNativeSeparators(expanded).split(QLatin1Char('/')));
    return ret.isEmpty() ? QStringList{expanded} : ret;
}

QStringList findPlugins(const QString &path) {
    bool missing_variable = false;
    const QString expanded = QDir::fromNativeSeparators(expandVariables(path, &missing_variable));
    if (expanded.isEmpty() || missing_variable) return {};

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
