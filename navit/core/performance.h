#pragma once

#include <array>
#include <mutex>
#include <optional>

#include <QObject>
#include <QString>
#include <QStringView>

#include "navit_core_export.h"

/** @brief How much Navit asks of a device. "High" is everything that Navit can do. */
enum class PerformancePreset { Low, Medium, High };

NAVIT_CORE_EXPORT QString to_string(PerformancePreset preset);
/** @return Nothing for any other name than the ones in the configuration: "low", "medium" and "high" */
NAVIT_CORE_EXPORT std::optional<PerformancePreset> performance_preset(QStringView name);

/** @brief What costs much time or memory, and how much of it there is */
struct PerformanceValues {
    int map_cache_mb = 24;             /**< See FileCache, for all maps together */
    int tiles = 96;                    /**< See MapTileManager, how many are kept in the memory */
    int tile_memory_mb = 128;          /**< The same for their size */
    int tile_threads = 0;              /**< That build them, 0 if it depends on the number of cores */
    int uploads = 3;                   /**< Tiles for each picture that are given to the graphics hardware */
    int samples = 4;                   /**< For smooth edges, 1 for none */
    int labels = 150;                  /**< Names and symbols on the screen, without the ones along the streets */
    int fade_ms = 400;                 /**< For the change from day to night, 0 to change tile by tile */
    int pictures_per_second = 0;       /**< The most of them, 0 for each one that the screen can show */
    int touch_pictures_per_second = 0; /**< The same while somebody moves the map */
    double smallest_step = 0.1;        /**< In pixels, the map isn't drawn again if it has moved less than this */
    bool buildings = true;             /**< With their height, as long as the user hasn't chosen anything */

    bool operator==(const PerformanceValues &) const = default;
};

NAVIT_CORE_EXPORT PerformanceValues performance_values(PerformancePreset preset);

/**
 * @brief The section "performance" of the configuration
 *
 * A value that is set wins over the one of the preset, whichever that is.
 */
struct NAVIT_CORE_EXPORT NavitPerformanceConfig {
    QString preset = "auto"; /**< "auto", "low", "medium" or "high" */

    /** A number of the configuration. It is only used if it is from #min to #max. */
    struct Number {
        const char *name;
        int PerformanceValues::*value;
        int min, max;
    };
    static constexpr std::array numbers{
        Number{"map_cache_mb", &PerformanceValues::map_cache_mb, 1, 1024},
        Number{"tiles", &PerformanceValues::tiles, 16, 1024},
        Number{"tile_memory_mb", &PerformanceValues::tile_memory_mb, 16, 4096},
        Number{"tile_threads", &PerformanceValues::tile_threads, 0, 16},
        Number{"uploads", &PerformanceValues::uploads, 1, 32},
        Number{"samples", &PerformanceValues::samples, 1, 8},
        Number{"labels", &PerformanceValues::labels, 0, 1000},
        Number{"fade_ms", &PerformanceValues::fade_ms, 0, 2000},
        Number{"pictures_per_second", &PerformanceValues::pictures_per_second, 0, 240},
        Number{"touch_pictures_per_second", &PerformanceValues::touch_pictures_per_second, 0, 240},
    };
    std::array<std::optional<int>, numbers.size()> given; /**< What the file has for the #numbers */
    std::optional<double> smallest_step;                  /**< From 0 to 1 */
    std::optional<bool> buildings;

    /** @return Nothing for "auto", also if there is another name that nobody knows */
    std::optional<PerformancePreset> getPreset() const;
    /** The ones of a preset, with everything that the file has instead. The preset is used for a value that makes no
     * sense. */
    PerformanceValues values(PerformancePreset of) const;
    /** Write a warning for everything that isn't used because it makes no sense */
    void check() const;

    static constexpr const char *configName = "NavitPerformanceConfig";
    template <class Fields>
    void describe(Fields &f) {
        f.optional("preset", preset);
        for (std::size_t i = 0; i < numbers.size(); i++) f.optional(numbers[i].name, given[i]);
        f.optional("smallest_step", smallest_step);
        f.optional("buildings", buildings);
    }
};

/** @brief What Navit knows about the device that it runs on */
struct NAVIT_CORE_EXPORT DeviceInfo {
    int memory_mb = 0; /**< 0 if the system doesn't tell */
    int cores = 0;
    /** What the driver says, for example "V3D 7.1.7.0". Empty until the first picture is drawn. */
    QString graphics;
    bool software = false; /**< There is no graphics hardware, or no driver for it: the processor draws everything */

    /** This device, without the graphics */
    static DeviceInfo detect();
    /** Whether a name of #graphics is a program that draws with the processor */
    static bool isSoftware(const QString &graphics);

    bool operator==(const DeviceInfo &) const = default;
};

/** @brief What "auto" has decided */
struct PresetChoice {
    PerformancePreset preset = PerformancePreset::High;
    QString reason; /**< For the log */

    bool operator==(const PresetChoice &) const = default;
};
NAVIT_CORE_EXPORT PresetChoice choose_preset(const DeviceInfo &device);

/**
 * @brief Decides how much Navit does on this device
 *
 * It depends on the configuration, on what the user wants, and on the device. The graphics hardware is only known after
 * the first picture, so that this can change shortly after the start. All functions can be called by any thread.
 */
class NAVIT_CORE_EXPORT Performance : public QObject {
    Q_OBJECT

   public:
    /** What the user can choose */
    enum class Details {
        Automatic, /**< What the configuration says, which is up to the device if that has nothing else */
        Less,
        More
    };
    Q_ENUM(Details)

    explicit Performance(NavitPerformanceConfig config, DeviceInfo device = DeviceInfo::detect());

    PerformanceValues values() const;
    PerformancePreset preset() const;
    /** What it would be without a choice of the user */
    PerformancePreset automatic() const { return automaticChoice().preset; }
    PresetChoice automaticChoice() const;
    DeviceInfo device() const;

    Details details() const;
    void setDetails(Details details);
    /** @param graphics See DeviceInfo::graphics
     * @param software See DeviceInfo::software, this is also found out from the name */
    void setGraphics(const QString &graphics, bool software);

    /** For the file with what the user wants. Empty for Details::Automatic. */
    static QString toString(Details details);
    static Details fromString(const QString &text);

   signals:
    /** The values(), or what they were chosen from */
    void changed();

   private:
    const NavitPerformanceConfig m_config;
    mutable std::mutex m_mutex; /**< For everything below */
    DeviceInfo m_device;
    Details m_details = Details::Automatic;
    PerformancePreset m_preset = PerformancePreset::High;
    QString m_reason, m_logged_graphics;
    PerformanceValues m_values;

    PresetChoice chooseAutomatic() const;
    void choose();
};
