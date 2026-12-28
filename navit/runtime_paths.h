#pragma once

#include <QString>
#include <QStringList>

namespace NavitPaths {

/**
 * Prepare the environment of the program, before anything else of Navit is used.
 *
 * - The locale is the one of the user, but numbers are always read and written like in the locale "C".
 * - NAVIT_PREFIX is where Navit is: the current folder if that is one of a build (it has a file "Makefile" or
 *   "THIS_IS_THE_NAVIT_WORKING_DIR"), otherwise the folder above the "bin" of the program, or the one that the build
 *   was configured for.
 * - NAVIT_LIBDIR, NAVIT_SHAREDIR, NAVIT_LOCALEDIR, NAVIT_USER_DATADIR, NAVIT_LIBPREFIX, NAVIT_MAPS_DIR and
 *   NAVIT_VOICES_DIR get their default values, which depend on NAVIT_PREFIX and on the folder of the user: HOME, or
 *   QDir::homePath() if that isn't set.
 *
 * A variable that is set already is never changed. Only LC_NUMERIC is always set to "C".
 *
 * @param program The path of the program as it was started, the first argument of main()
 */
void initEnvironment(const QString &program);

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

/**
 * Replace variables ("$NAVIT_SHAREDIR/...", "${HOME}"), a leading "~" and the wildcards "*" and "?" in a path.
 *
 * Spaces and quotes don't have a special meaning. The path of an existing file or folder stays as it is, so that it is
 * possible to do this more than once.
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
