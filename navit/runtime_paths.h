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
 * Find all configuration files like "navit_layout_*.json" in the folders of resolveConfigFile().
 *
 * @return Absolute paths. The files with the settings of the user are before the ones that are part of Navit.
 */
QStringList findConfigFiles(const QString &pattern);

/**
 * Return deduplicated existing directories to search for relative plugin patterns.
 */
QStringList pluginSearchRoots();

/**
 * Return QML import paths starting with qrc:/ plus existing relative/app-relative dirs.
 */
QStringList qmlImportPaths();

/** Get a path from the C code: it is encoded in UTF-8 (like the configuration) or in the encoding of the system */
QString decode(const char *path);

/** Encode a path for the C code, in the encoding of the system if that has all characters and in UTF-8 otherwise */
QByteArray encode(const QString &path);

/**
 * Replace variables ("$NAVIT_SHAREDIR/...", "${HOME}"), a leading "~" and the wildcards "*" and "?" in a path.
 *
 * Spaces and quotes don't have a special meaning.
 *
 * @return The existing files and folders that match, only the path without the variables if there is none
 */
QStringList expand(const QString &path);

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
