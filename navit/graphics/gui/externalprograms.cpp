#include "externalprograms.h"

#include <algorithm>

#include <QFile>
#include <QGuiApplication>
#include <QSettings>
#include <QStandardPaths>
#include <QStringList>

bool ExternalPrograms::canShow() {
    static const QStringList without_windows = {"eglfs",     "linuxfb",  "minimal",      "minimalegl",
                                                "offscreen", "directfb", "vkkhrdisplay", "vnc"};
    return !without_windows.contains(QGuiApplication::platformName());
}

bool ExternalPrograms::exist(const QString &scheme) {
#if defined(Q_OS_ANDROID) || defined(Q_OS_DARWIN)
    Q_UNUSED(scheme)
    return true;
#elif defined(Q_OS_WIN)
    /* what the user has chosen, otherwise the program that has registered itself for everybody */
    const QSettings chosen(
        "HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\Shell\\Associations\\UrlAssociations\\" + scheme +
            "\\UserChoice",
        QSettings::NativeFormat);
    const QSettings command("HKEY_CLASSES_ROOT\\" + scheme + "\\shell\\open\\command", QSettings::NativeFormat);
    return !chosen.value("ProgId").toString().isEmpty() || !command.value(".").toString().isEmpty();
#else
    /* the files of the "Association between MIME types and applications" of freedesktop.org */
    QStringList files = QStandardPaths::locateAll(QStandardPaths::GenericConfigLocation, "mimeapps.list");
    for (const char *name : {"mimeapps.list", "mimeinfo.cache"})
        files += QStandardPaths::locateAll(QStandardPaths::ApplicationsLocation, name);
    const QByteArray key = "x-scheme-handler/" + scheme.toUtf8() + '=';
    return std::ranges::any_of(files, [&](const QString &name) {
        QFile file(name);
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) return false;
        while (!file.atEnd()) {
            const QByteArray line = file.readLine(10'000).trimmed();
            if (line.startsWith(key) && line.size() > key.size()) return true;
        }
        return false;
    });
#endif
}
