#pragma once

/* The factory is part of the test, not a library */
#define QT_STATICPLUGIN
#include <QObject>
#include <QtPlugin>

#include "NavitMapPlugin.h"
#include "recording_map.h"

/** Maps of the type "recording" are binfile maps, and `log` has what is read from them */
class RecordingMapFactory : public QObject, public NavitMapFactory {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID NavitMapFactory_iid FILE "testMapPlugin.json")
    Q_INTERFACES(NavitMapFactory)

   public:
    static inline const std::shared_ptr<RecordingMap::Log> log = std::make_shared<RecordingMap::Log>();
    /** Called by the thread that opens a map */
    static inline std::function<void()> beforeOpen = [] {};

    MapOpenResult open(const MapOptions &options) override {
        beforeOpen();
        const Map map = Map::open({"binfile", options.path});
        if (!map) return {nullptr, "There is no such binfile map"};
        return {std::make_unique<RecordingMap>(map, log), {}};
    }
};
