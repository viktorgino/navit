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

#include <cstdio>

#include <QCommandLineParser>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QWindow>

#include "config_loader.h"
#include "core/link_registration.h"
#include "core/logging.h"
#include "core/running_instance.h"
#include "core/translations.h"
#include "navit.h"
#include "runtime_paths.h"

namespace {

void print(const QString &text) {
    std::fputs((text + '\n').toLocal8Bit().constData(), stdout);
    std::fflush(stdout);
}

/** @param wants Whether Navit should open links from now on, or not any more */
int registerLinks(bool wants) {
#ifdef Q_OS_WIN
    QSettings classes(QLatin1String(LinkRegistration::registry), QSettings::NativeFormat);
    const QSettings all_users(QStringLiteral("HKEY_LOCAL_MACHINE\\Software\\Classes"), QSettings::NativeFormat);
    LinkRegistration registration(classes, QCoreApplication::applicationFilePath(), &all_users);
    print((wants ? registration.add() : registration.remove()).join('\n'));
    return classes.status() == QSettings::NoError ? 0 : 1;
#else
    Q_UNUSED(wants)
    print(Translations::translate("This is only needed on Windows, other systems use the desktop file of Navit."));
    return 1;
#endif
}

/** The user has opened something with Navit, and may have forgotten that it runs behind the other windows */
void showWindow(const QQmlApplicationEngine &engine) {
    for (QObject *object : engine.rootObjects()) {
        auto *window = qobject_cast<QWindow *>(object);
        if (!window) continue;
        window->setWindowStates(window->windowStates() & ~Qt::WindowMinimized);
        window->raise();
        window->requestActivate();
    }
}

/** @param request A link or a file to open, usually empty */
int run(QGuiApplication &app, const QString &request) {
    NavitConfig navitConfig;
    QString configError;
    const QString configPath = NavitPaths::resolveConfigFile(QStringLiteral("navit.json"));
    RunningInstance instance(RunningInstance::nameFor(configPath, qEnvironmentVariable("NAVIT_USER_DATADIR")));
    if (!request.isEmpty() && RunningInstance::send(instance.name(), request)) return 0;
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

    if (!request.isEmpty()) navit.getOpenRequests().add(request);
    QObject::connect(&instance, &RunningInstance::opened, &app, [&](const QString &text) {
        showWindow(engine);
        navit.getOpenRequests().add(text);
    });
    // The first one gets the links if Navit was started more than once
    instance.listen();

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
    Translations::loadForUser();

    QCommandLineParser parser;
    parser.setApplicationDescription(Translations::translate("A navigation program that works without the internet"));
    const QCommandLineOption help = parser.addHelpOption();
    const QCommandLineOption add(
        QStringLiteral("register-links"),
        Translations::translate("Let Navit open links to places and files with tracks, only on Windows"));
    const QCommandLineOption remove(QStringLiteral("unregister-links"), Translations::translate("Take that back"));
    parser.addOptions({add, remove});
    parser.addPositionalArgument(
        QStringLiteral("link"),
        Translations::translate("A link to a place (geo:, or of a website with a map), or a GPX, KML or KMZ file"),
        QStringLiteral("[link]"));
    // Navit has always ignored what it doesn't know
    if (!parser.parse(app.arguments())) qCWarning(lcCore).noquote() << parser.errorText();
    if (parser.isSet(help)) {
        print(parser.helpText());
        return 0;
    }
    if (parser.isSet(add) || parser.isSet(remove)) return registerLinks(parser.isSet(add));

    const int ret = run(app, OpenRequests::fromArgument(parser.positionalArguments().value(0)));
    qCDebug(lcCore) << "Finished with : " << ret;
    return ret;
}
