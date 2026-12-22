#pragma once
#include <QString>

#include "config_loader_navit.h"
#include "config_loader_layout.h"
#include "config_loader_profiles.h"

#include "core/item_type.h"
#include "transform.h"
#include "projection.h"

/**
 * @brief Reads the configuration from JSON files
 *
 * Each class of the configuration has its name for the messages, and a function that lists the properties of its JSON
 * object:
 *
 *     static constexpr const char *configName = "Example";
 *     template <class Fields>
 *     void describe(Fields &f) {
 *         f.required("name", name);
 *         f.optional("enabled", enabled);
 *     }
 *
 * A property that is `required` has to be in the file, and both return whether the property was there. The type of
 * the member says how it is read: numbers, texts and colours directly, another class with describe() from an object,
 * and a `std::vector` of such a class from an array. Properties of the file that aren't listed are ignored.
 */
class ConfigLoader {
   public:
    static bool loadNavit(const QString &fileName, NavitConfig &navitConfig, QString *error = nullptr);
    static bool loadLayout(const QString &fileName, Layout &layout, QString *error = nullptr);
    static bool loadVehicleProfiles(
        const QString &fileName, NavitVehicleProfilesConfig &profiles, QString *error = nullptr);
};
