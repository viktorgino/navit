#pragma once

#include <QDir>
#include <QFontDatabase>
#include <QGuiApplication>

/**
 * @brief Make sure that there are letters
 *
 * The platforms of Qt without a screen don't look for the fonts of the system, or only at a few places. Call this
 * after the application is created.
 *
 * @return Whether there is a font with Latin letters
 */
inline bool load_test_fonts() {
#ifdef Q_OS_WIN
    if (!QFontDatabase::families().isEmpty()) return true;
#endif
    const QDir fonts(NAVIT_TEST_CONFIG_DIR "/../fonts");
    for (const char *name : {"LiberationSans-Regular.ttf", "LiberationSans-Bold.ttf"}) {
        if (QFontDatabase::addApplicationFont(fonts.filePath(name)) < 0) return false;
    }
    QGuiApplication::setFont(QFont("Liberation Sans"));
    return true;
}
