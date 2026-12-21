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
 * Find the libraries of plugins.
 *
 * @param path Either the name of a plugin like "map_binfile", which is searched for in pluginSearchRoots() and in the
 *             folders for its category. The names of the libraries of all platforms are known ("libmap_binfile.so",
 *             "map_binfile.dll", ...). Or the path of a library, which can contain variables ("$NAVIT_LIBDIR/...") and
 *             wildcards. The extension can be omitted. A relative path is searched for in pluginSearchRoots().
 * @return Existing files, empty if there is none
 */
QStringList findPlugins(const QString &path);

}  // namespace NavitPaths

#endif  // NAVIT_RUNTIME_PATHS_H
