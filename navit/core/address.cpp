#include "core/address.h"

#include <cmath>
#include <limits>

#include <QStringList>

#include "core/geometry.h"

/* in meters */
static constexpr double max_house_number_distance = 15;
static constexpr double max_street_distance = 100;
static constexpr double max_near_street_distance = 500;
static constexpr double max_town_distance = 1000;

QString Address::toString() const {
    QStringList parts;
    if (!street.isEmpty()) {
        if (near_street)
            parts << QString("Near %1").arg(street);
        else
            parts << (house_number.isEmpty() ? street : QString("%1 %2").arg(street, house_number));
    }
    if (!district.isEmpty()) parts << district;
    if (!town.isEmpty() && town != district) parts << town;
    return parts.join(", ");
}

CoordRect area_around(Point2i center, enum projection pro, double distance) {
    /* the scale of the border that is closer to the pole, so that nothing is missing */
    int radius = std::ceil(distance);
    if (pro == projection_mg)
        radius = std::ceil(distance * mercator_scale(std::abs(static_cast<double>(center.y)) + distance * 1.5));
    return {center.x - radius, center.y - radius, center.x + radius, center.y + radius};
}

namespace {
/** Keeps the text that is closest to the place */
struct Closest {
    QString text;
    double distance = std::numeric_limits<double>::max();

    bool improves(double other, double max) const { return other < distance && other <= max; }
    void set(const QString &other, double other_distance) {
        if (other.isEmpty()) return;
        text = other;
        distance = other_distance;
    }
};
}  // namespace

Address find_address(
    const std::vector<Map> &maps, Point2i place, enum projection pro, const std::atomic<bool> *canceled) {
    Closest house, street, district, town;
    QString street_of_house;

    MapCursor cursor(maps, {.area = area_around(place, pro, max_town_distance), .pro = pro}, canceled);
    while (MapItem *item = cursor.next()) {
        const ItemType type = item->type();
        if (type == type_house_number) {
            const std::optional<Point2i> c = item->position();
            if (!c) continue;
            const double distance = map_distance(pro, place, *c);
            if (!house.improves(distance, max_house_number_distance)) continue;
            /* it isn't useful without the name of the street */
            const QString name = item->text(attr_street_name);
            if (name.isEmpty()) continue;
            QString number = item->text(attr_house_number);
            if (number.isEmpty()) number = item->text(attr_label);
            if (number.isEmpty()) continue;
            house.set(number, distance);
            street_of_house = name;
        }
        else if (type.isStreet()) {
            const std::optional<ClosestPoint> closest = closest_point(item->coords(), place);
            if (!closest) continue;
            const double distance = map_distance(pro, place, closest->point);
            if (street.improves(distance, max_near_street_distance)) street.set(item->text(attr_label), distance);
        }
        else if (type.isTown()) {
            const std::optional<Point2i> c = item->position();
            if (!c) continue;
            Closest &closest = type.isDistrict() ? district : town;
            const double distance = map_distance(pro, place, *c);
            if (closest.improves(distance, max_town_distance)) closest.set(item->text(attr_label), distance);
        }
    }

    Address ret;
    ret.house_number = house.text;
    ret.street = house.text.isEmpty() ? street.text : street_of_house;
    ret.near_street = house.text.isEmpty() && street.distance > max_street_distance;
    ret.district = district.text;
    ret.town = town.text;
    return ret;
}
