#include "runtime_paths.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>

#include <glib.h>

extern "C" {
#include "file.h"
}

namespace {

void appendUniqueExistingDir(QStringList &out, const QString &path) {
    if (path.isEmpty()) return;
    QFileInfo info(path);
    if (!info.exists() || !info.isDir()) return;
    const QString canonical = QDir::cleanPath(info.absoluteFilePath());
    if (!out.contains(canonical)) out.append(canonical);
}

bool patternMatchesExistingFile(const QString &pattern) {
    if (pattern.isEmpty()) return false;
    QByteArray bytes = pattern.toLocal8Bit();
    struct file_wordexp *we = file_wordexp_new(bytes.constData());
    if (!we) return false;
    const int count = file_wordexp_get_count(we);
    char **array = file_wordexp_get_array(we);
    const bool matched = count > 0 && (count != 1 || file_exists(array[0]));
    file_wordexp_destroy(we);
    return matched;
}

bool isRelativePattern(const QString &pattern) {
    if (pattern.isEmpty()) return false;
    if (pattern.startsWith(QLatin1Char('$')) || pattern.startsWith(QLatin1Char('~'))) return false;
    return QDir::isRelativePath(pattern);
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

QString resolvePluginPattern(const QString &pattern) {
    if (!isRelativePattern(pattern)) return pattern;
    if (patternMatchesExistingFile(pattern)) return pattern;

    const QString cwd = QDir::cleanPath(QDir::currentPath());
    const QStringList roots = pluginSearchRoots();
    for (const QString &root : roots) {
        if (root == cwd) continue;
        const QString candidate = QDir(root).filePath(pattern);
        if (patternMatchesExistingFile(candidate)) return candidate;
    }
    return pattern;
}

}  // namespace NavitPaths
