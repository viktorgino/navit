#ifndef NAVIT_RUNTIME_PATHS_H
#define NAVIT_RUNTIME_PATHS_H

#include <QString>
#include <QStringList>

namespace NavitPaths {

/**
 * Resolve a configuration/layout file across CWD, NAVIT_* env vars,
 * applicationDirPath() (and parent share/navit), and QStandardPaths.
 */
QString resolveConfigFile(const QString &fileName);

/**
 * Return deduplicated existing directories to search for relative plugin patterns.
 */
QStringList pluginSearchRoots();

/**
 * Return QML import paths starting with qrc:/ plus existing relative/app-relative dirs.
 */
QStringList qmlImportPaths();

/**
 * Resolve a relative plugin path/glob pattern against CWD or pluginSearchRoots().
 */
QString resolvePluginPattern(const QString &pattern);

}  // namespace NavitPaths

#endif  // NAVIT_RUNTIME_PATHS_H
