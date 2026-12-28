#pragma once

#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlApplicationEngine>
#include <QTemporaryDir>
#include <functional>
#include <memory>

#include "config_loader.h"
#include "navit.h"
#include "runtime_paths.h"

/**
 * @brief An instance of Navit with one map, for tests that show it
 *
 * There can only be one event thread per process, so that all tests of a program share it.
 */
class NavitFixture {
   public:
    /** What else is different from the default navit.json, has to be set before start() */
    std::function<void(QJsonObject &config)> changeConfig = [](QJsonObject &) {};

    /**
     * @brief Start Navit
     *
     * @param map_type "textfile", "binfile", "pmtiles" or "package"
     * @param map The path of the map, an absolute one
     * @return Why it isn't possible, empty if it is
     */
    QString start(const QString &map_type, const QString &map) {
        if (!m_dir.isValid()) return m_dir.errorString();
        /* Direct3D has to draw at once instead of waiting for the screen, which may be off or locked */
        qputenv("QT_D3D_NO_VBLANK_THREAD", "1");
        qputenv("QT_D3D_MAX_FRAME_LATENCY", "0");
        qputenv("NAVIT_USER_DATADIR", m_dir.path().toLocal8Bit());
        qputenv("NAVIT_MAPS_DIR", m_dir.filePath("maps").toLocal8Bit()); /* not the ones of the developer */
        qputenv("NAVIT_VOICES_DIR", m_dir.filePath("voices").toLocal8Bit());
        qputenv("NAVIT_DRIVES", "none"); /* the same for his drives */
        for (const QString &name : QDir(NAVIT_TEST_CONFIG_DIR).entryList({"*.json"})) {
            if (!QFile::copy(QString(NAVIT_TEST_CONFIG_DIR "/") + name, m_dir.filePath(name)))
                return name + " can't be copied";
        }
        if (!writeConfig(map_type, map)) return "The configuration can't be written";
        QDir::setCurrent(m_dir.path());
        NavitPaths::initEnvironment(QCoreApplication::applicationFilePath());
        QString error;
        if (!ConfigLoader::loadNavit("navit.json", m_config, &error)) return error;
        m_navit = std::make_unique<Navit>(m_config);
        m_engine = std::make_unique<QQmlApplicationEngine>();
        for (const QString &path : NavitPaths::qmlImportPaths()) m_engine->addImportPath(path);
        return {};
    }

    /** Start Navit with a map for map_textfile */
    QString start(const QByteArray &map) {
        if (!m_dir.isValid()) return m_dir.errorString();
        QFile file(m_dir.filePath("map.txt"));
        if (!file.open(QIODevice::WriteOnly) || file.write(map) != map.size()) return file.errorString();
        file.close();
        return start("textfile", file.fileName());
    }

    /** Has to be called while there is still an application */
    void stop() {
        m_engine.reset();
        if (m_navit) m_navit->shutdown();
        m_navit.reset();
        QDir::setCurrent(QDir::tempPath());
    }

    Navit &navit() const { return *m_navit; }
    /** Only one engine can use the object Navit */
    QQmlApplicationEngine &engine() const { return *m_engine; }

   private:
    QTemporaryDir m_dir;
    NavitConfig m_config;
    std::unique_ptr<Navit> m_navit;
    std::unique_ptr<QQmlApplicationEngine> m_engine;

    bool writeConfig(const QString &map_type, const QString &map) const {
        QFile file(m_dir.filePath("navit.json"));
        if (!file.open(QIODevice::ReadOnly)) return false;
        QJsonObject config = QJsonDocument::fromJson(file.readAll()).object();
        file.close();
        config["speech"] = QJsonObject{{"enabled", false}, {"type", "null"}}; /* is slow without an audio device */
        config["center"] = "5130 N 0000 E";
        config["performance"] = QJsonObject{{"preset", "high"}}; /* the same on each computer */
        config["plugins"] = QJsonArray{
            QJsonObject{{"path", "graphics_qt"}, {"active", true}},
            QJsonObject{{"path", map_type == "package" ? "map_pmtiles" : "map_" + map_type}, {"active", true}},
        };
        config["mapsets"] = QJsonArray{
            QJsonObject{{"maps", QJsonArray{QJsonObject{{"type", map_type}, {"data", map}}}}},
        };
        changeConfig(config);
        if (!file.open(QIODevice::WriteOnly)) return false;
        return file.write(QJsonDocument(config).toJson()) > 0;
    }
};
