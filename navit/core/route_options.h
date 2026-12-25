#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>

#include <QFlags>
#include <QMetaType>
#include <QString>

#include "core/item_type.h"
#include "navit_core_export.h"

/**
 * @brief A kind of streets that some drivers don't like
 *
 * A street can be of several kinds. A map may not know all of them, there are no streets of this kind then.
 */
enum class RoadKind {
    Toll = 1 << 0, /**< Isn't used for ferries, although nearly all of them cost money */
    Motorway = 1 << 1,
    Ferry = 1 << 2,
    Unpaved = 1 << 3,
    Seasonal = 1 << 4, /**< Is closed in a part of the year */
};
Q_DECLARE_FLAGS(RoadKinds, RoadKind)
Q_DECLARE_OPERATORS_FOR_FLAGS(RoadKinds)

inline constexpr std::array all_road_kinds{
    RoadKind::Toll, RoadKind::Motorway, RoadKind::Ferry, RoadKind::Unpaved, RoadKind::Seasonal};

/** @param flags The flags (AF_...) of the street */
NAVIT_CORE_EXPORT RoadKinds road_kinds(ItemType type, int flags);

/** @brief The length of the streets of each kind in meters */
class RoadKindLengths {
   public:
    int operator[](RoadKind kind) const { return m_meters[index(kind)]; }
    void add(RoadKinds kinds, int meters) {
        for (std::size_t i = 0; i < all_road_kinds.size(); ++i) {
            if (kinds.testFlag(all_road_kinds[i])) m_meters[i] += meters;
        }
    }
    /** What is left of a route when the vehicle has passed a part of it */
    RoadKindLengths without(const RoadKindLengths &passed) const {
        RoadKindLengths ret;
        for (std::size_t i = 0; i < all_road_kinds.size(); ++i)
            ret.m_meters[i] = std::max(m_meters[i] - passed.m_meters[i], 0);
        return ret;
    }
    /** The kinds that aren't 0 */
    RoadKinds kinds() const {
        RoadKinds ret;
        for (std::size_t i = 0; i < all_road_kinds.size(); ++i) ret.setFlag(all_road_kinds[i], m_meters[i] > 0);
        return ret;
    }
    bool operator==(const RoadKindLengths &) const = default;

   private:
    std::array<int, all_road_kinds.size()> m_meters{};

    static constexpr std::size_t index(RoadKind kind) {
        std::size_t ret = 0;
        while (all_road_kinds[ret] != kind) ++ret;
        return ret;
    }
};

/**
 * @brief What the driver wants of a route, whatever the vehicle is
 *
 * What the VehicleProfile forbids is never used, these are only wishes: a street that is to be avoided is very
 * expensive, so that it is used if there is no other way, or if the other way is very much longer.
 */
struct NAVIT_CORE_EXPORT RouteOptions {
    RoadKinds avoid;

    bool operator==(const RouteOptions &) const = default;

    /** How many times longer the driver wants to drive instead of using a street, at least 1 */
    int costFactor(ItemType type, int flags) const;
    /** The same for a street that is only of this kind. The largest one counts for a street of several kinds. */
    int costFactor(RoadKind kind) const;

    /**
     * @brief Read the names from the configuration: "tolls", "motorways", "ferries", "unpaved" and "seasonal"
     *
     * @param avoid A list that is separated by commas
     * @param unknown Gets the first name that doesn't exist. The other ones are used.
     */
    static RouteOptions fromNames(const QString &avoid, QString *unknown = nullptr);
    /** The names as they are read by fromNames() */
    QString names() const;
};

Q_DECLARE_METATYPE(RouteOptions)
