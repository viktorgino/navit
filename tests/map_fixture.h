#pragma once

#include <glib.h>
#include <QFile>
#include <QFileInfo>
#include <QList>
#include <QString>
#include <QTest>
#include <initializer_list>
#include <memory>

#include "core/plugin_registry.h"

extern "C" {
#include "attr.h"
#include "file.h"
#include "item.h"
#include "map.h"
#include "mapset.h"
}

/** Maps for the tests, see data/README.md */
namespace MapFixture {

struct MapDeleter {
    void operator()(struct map *map) const { map_destroy(map); }
};
struct MapsetDeleter {
    void operator()(struct mapset *mapset) const { mapset_destroy(mapset); }
};
using MapPtr = std::unique_ptr<struct map, MapDeleter>;
using MapsetPtr = std::unique_ptr<struct mapset, MapsetDeleter>;

/** Has to be called once, before maps are opened */
inline bool init() {
    file_init();
    return PluginRegistry::instance().add("map_binfile") && PluginRegistry::instance().add("map_textfile");
}

/** @param path Relative to the folder data if it isn't absolute */
inline MapPtr open(const char *type, const QString &path) {
    QByteArray type_text = type;
    QByteArray data_text = (QFileInfo(path).isAbsolute() ? path : NAVIT_TEST_DATA_DIR "/" + path).toUtf8();
    struct attr type_attr{}, data_attr{};
    type_attr.type = attr_type;
    type_attr.u.str = type_text.data();
    data_attr.type = attr_data;
    data_attr.u.str = data_text.data();
    struct attr *attrs[] = {&type_attr, &data_attr, nullptr};
    return MapPtr(map_new(nullptr, attrs));
}

inline MapsetPtr mapset(std::initializer_list<struct map *> maps) {
    struct attr *attrs[] = {nullptr};
    MapsetPtr ret(mapset_new(nullptr, attrs));
    for (struct map *map : maps) {
        struct attr attr{};
        attr.type = attr_map;
        attr.u.map = map;
        mapset_add_attr(ret.get(), &attr);
    }
    return ret;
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
