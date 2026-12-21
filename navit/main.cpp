/**
 * Navit, a modular navigation system.
 * Copyright (C) 2005-2008 Navit Team
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * version 2 as published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA  02110-1301, USA.
 */

#include <QGuiApplication>
#include <QQmlApplicationEngine>

#include "config_loader.h"
#include "core/logging.h"
#include "file.h"
#include "navit.h"
#include "navit_nls.h"
#include "runtime_paths.h"

namespace {

/** The cache of the files of the maps exists as long as this does */
class FileCache {
   public:
    FileCache() { file_init(); }
    ~FileCache() { file_deinit(); }
    FileCache(const FileCache &) = delete;
    FileCache &operator=(const FileCache &) = delete;
};

int run(QGuiApplication &app) {
    NavitConfig navitConfig;
    QString configError;
    const QString configPath = NavitPaths::resolveConfigFile(QStringLiteral("navit.json"));
    if (!ConfigLoader::loadNavit(configPath, navitConfig, &configError)) {
        qCCritical(lcCore) << "Failed to load" << configPath << ":" << configError;
        return -1;
    }

    // The engine has to be destroyed first, the QML objects use Navit
    Navit navit(navitConfig);
    QQmlApplicationEngine engine;

    for (const QString &importPath : NavitPaths::qmlImportPaths()) {
        engine.addImportPath(importPath);
    }

    qCDebug(lcCore) << "Loading QML";
    engine.load(QUrl(QStringLiteral("qrc:/mainWindow.qml")));
    if (engine.rootObjects().isEmpty()) return -1;

    const int ret = app.exec();
    navit.shutdown();
    return ret;
}

}  // namespace

int main(int argc, char **argv) {
    QGuiApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("Navit"));
    app.setOrganizationName(QStringLiteral("navit"));
    app.setOrganizationDomain(QStringLiteral("navit-project.org"));

    NavitLogging::init();
    NavitPaths::initEnvironment(QString::fromLocal8Bit(argv[0]));
    navit_nls_main_init();

    const FileCache files;
    const int ret = run(app);
    qCDebug(lcCore) << "Finished with : " << ret;
    return ret;
}
