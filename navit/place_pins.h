#pragma once

#include <optional>
#include <unordered_map>

#include <QColor>
#include <QHash>
#include <QImage>
#include <QString>
#include <QStringList>

#include "core/item_type.h"

class Layout;

/**
 * @file
 * @brief The pins for places on the map: a white picture on a round spot, whose colour says what kind of place it is
 *
 * There is one table for all layouts and renderers, and for the lists and buttons of the interface:
 * icons/places/places.json. It is part of the program, together with the pictures. A layout only says from which zoom
 * level a kind of place is shown, and can change the colours.
 */

/** The colours of the groups (`food`, `shop` and so on), of the `ring` around the pins and of the `picture` on them */
using PinColors = QHash<QString, QColor>;

/** @brief Everything that is needed to draw a pin */
struct PlacePin {
    /** For Qt Quick, see url() */
    static constexpr const char *image_provider = "pins";
    /** Where the pictures are. They have a single colour, which isn't used. */
    static constexpr const char *pictures = ":/places";

    QString picture; /**< Name of the file without its ending, empty for a pin without a picture */
    QColor color;
    QColor ring;
    QColor foreground; /**< Of the picture */
    bool is_small = false;

    bool operator==(const PlacePin &) const = default;

    /** The diameter with the ring, always an even number. The middle would be between two pixels otherwise.
     * @param icon_size The one of the layout, which is the spot without the ring */
    static int size(int icon_size, bool is_small);
    int size(int icon_size) const { return size(icon_size, is_small); }

    /** @return The source for an Image of Qt Quick. The pin is made with the `sourceSize`, in pixels of the screen. */
    QString url() const;
    /** @param id The last part of url()
     * @return Nothing if it isn't from there */
    static std::optional<PlacePin> fromId(const QString &id);

    /**
     * @brief Get the pin as an image, which is only drawn once for each size. Can be called from any thread.
     *
     * If the picture is damaged there is a warning, and the pin is there without it.
     */
    QImage image(int pixels) const;
    /** @brief Draw it every time, and with the pictures of another folder */
    QImage draw(int pixels, const QString &folder = QString::fromLatin1(pictures)) const;
};

/** Which kind of place is shown if there isn't enough space for all of them, the first one is preferred */
enum class PlaceRank {
    Important, /**< A landmark, or something that drivers need */
    Usual,
    Minor, /**< Like a bench */
};

/** @brief The table of the kinds of places. Nothing changes it after it was loaded, so several threads can use it. */
class PlaceIcons {
   public:
    struct Icon {
        QString picture;
        QString group;         /**< For the colour, see PinColors */
        bool is_small = false; /**< Something at the road, there can be ten of them at a single crossing */
        PlaceRank rank = PlaceRank::Usual;
    };

    /** The one of the program */
    static const PlaceIcons &instance();
    /** What can't be used is logged. These kinds of places, or all of them, get a pin without a picture. */
    static PlaceIcons load(const QString &file);

    /**
     * @brief Get the picture for a kind of place
     *
     * @param kind The name of a type of item_def.h, or a tag of OpenStreetMap like `shop=bakery`: the search knows more
     * kinds than the map, which only has the types. A tag that isn't in the table has the picture of its class
     * (`shop=*`), or the one for any place.
     * @return `nullptr` if it has none on purpose. An unknown type has an empty picture.
     */
    const Icon *find(const QString &kind) const;
    /**
     * @brief Get the picture for a place in a list, there is always one
     *
     * It is the one that the map has for the type, so that a place looks the same everywhere.
     *
     * @param tag Used if the map has no picture for the type. Can be empty.
     */
    const Icon &find(ItemType type, const QString &tag) const;
    PlaceRank rank(ItemType type) const {
        const auto found = m_ranks.find(type);
        return found != m_ranks.end() ? found->second : PlaceRank::Usual;
    }
    QStringList kinds() const { return m_icons.keys(); }
    QStringList withoutPicture() const { return m_without; }

    /** The ones for a layout: these of the day or of the night, as it fits to its background, with its own changes */
    PinColors colors(Layout &layout) const;
    /** @return Nothing if this kind of place has no pin on purpose */
    std::optional<PlacePin> pin(ItemType type, const PinColors &colors) const;
    static PlacePin pin(const Icon &icon, const PinColors &colors);

   private:
    QHash<QString, Icon> m_icons;
    QStringList m_without;
    std::unordered_map<int, PlaceRank> m_ranks; /**< The ones that aren't usual, by the type */
    PinColors m_day, m_night;
};
