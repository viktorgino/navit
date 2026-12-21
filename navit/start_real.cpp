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

#include <stdio.h>
#include <stdlib.h>
#include <glib.h>
#include "config.h"
#ifdef HAVE_GETOPT_H
#include <getopt.h>
#else
#include <XGetopt.h>
#endif
#include "item.h"
#include "coord.h"
#include "main.h"
#include "route.h"
#include "navigation.h"
#include "track.h"
#include "debug.h"
#include "file.h"
#include "search.h"
#include "start_real.h"
#include "linguistics.h"
#include "navit_nls.h"
#include "atom.h"
#include "geom.h"
#include "traffic.h"

#include <QGuiApplication>
#include <QQmlApplicationEngine>

#include "config_loader.h"
#include "core/logging.h"
#include "plugin_loader.h"
#include "runtime_paths.h"
#include "navit.h"

int navit_enter(int argc, char *const *argv) {
    NavitLogging::init();
    atom_init();
    main_init(argv[0]);
    navit_nls_main_init();

    file_init();

    route_init();
    navigation_init();
    tracking_init();
    search_init();
    linguistics_init();
    geom_init();
    traffic_init();

    return 0;
}

static int run_navit(QGuiApplication &app) {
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

int main(int argc, char **argv) {
    QGuiApplication app(argc, argv);
    app.setApplicationName(QString("Navit"));
    app.setOrganizationName(QString("navit"));
    app.setOrganizationDomain(QString("navit-project.org"));

    navit_enter(argc, argv);
    const int ret = run_navit(app);
    navit_exit();
    qCDebug(lcCore) << "Finished with : " << ret;
    return ret;
}

void navit_exit() {
    /* TODO: Android actually has no event loop, so we can't free all allocated resources here. Have to find better
     * place to free all allocations on program exit. And don't forget to free all the stuff allocated in the code
     * above.
     */
    file_deinit();
    linguistics_free();
}
