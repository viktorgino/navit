#pragma once

#include <QFile>
#include <QFileInfo>
#include <QList>
#include <QString>
#include <QTest>

#include "core/map_set.h"
#include "core/plugin_registry.h"

extern "C" {
#include "file.h"
}

/** Maps for the tests, see data/README.md */
namespace MapFixture {

/** Has to be called once, before maps are opened */
inline bool init() {
    file_init();
    return PluginRegistry::instance().add("map_binfile") && PluginRegistry::instance().add("map_textfile");
}

/** @param path Relative to the folder data if it isn't absolute */
inline Map open(const char *type, const QString &path) {
    return Map::open({type, QFileInfo(path).isAbsolute() ? path : NAVIT_TEST_DATA_DIR "/" + path});
}

/**
 * @brief Compare lines with a file in the folder data
 *
 * Set NAVIT_UPDATE_GOLDEN to write the files instead, only if a change of the behaviour is intended.
 */
inline void compareWithGolden(const QList<QByteArray> &lines, const char *name) {
    QFile file(QString(NAVIT_TEST_DATA_DIR "/%1").arg(name));
    const QByteArray text = lines.join('\n') + '\n';
    if (qEnvironmentVariableIsSet("NAVIT_UPDATE_GOLDEN")) {
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(text), text.size());
        return;
    }
    QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.fileName()));
    const QList<QByteArray> expected = file.readAll().replace("\r\n", "\n").split('\n');
    const QList<QByteArray> actual = text.split('\n');
    for (qsizetype i = 0; i < std::min(actual.size(), expected.size()); i++) QCOMPARE(actual[i], expected[i]);
    QCOMPARE(actual.size(), expected.size());
}

}  // namespace MapFixture
