#include "placeicons.h"

#include <algorithm>
#include <array>

#include <QLatin1StringView>

QUrl icon_asset(const char *name) {
    return QUrl(QStringLiteral("qrc:/NavitGUI/assets/%1.svg").arg(QLatin1StringView(name)));
}

QUrl icon_of_tag(const QString &tag) {
    struct Icon {
        QLatin1StringView tag;
        const char *file;
    };
    static constexpr std::array icons = {
        Icon{QLatin1StringView("aeroway=aerodrome"), "osmic/transport/airport-14"},
        Icon{QLatin1StringView("amenity=atm"), "osmic/money/atm-14"},
        Icon{QLatin1StringView("amenity=bank"), "osmic/money/bank-14"},
        Icon{QLatin1StringView("amenity=bar"), "osmic/eat-drink/bar-14"},
        Icon{QLatin1StringView("amenity=bus_station"), "osmic/transport/bus-station-14"},
        Icon{QLatin1StringView("amenity=cafe"), "osmic/eat-drink/cafe-14"},
        Icon{QLatin1StringView("amenity=car_rental"), "osmic/transport/rental-car-14"},
        Icon{QLatin1StringView("amenity=charging_station"), "osmic/transport/charging-station-14"},
        Icon{QLatin1StringView("amenity=cinema"), "osmic/amenity/cinema-14"},
        Icon{QLatin1StringView("amenity=clinic"), "osmic/health/hospital-14"},
        Icon{QLatin1StringView("amenity=dentist"), "osmic/health/dentist-14"},
        Icon{QLatin1StringView("amenity=doctors"), "osmic/health/doctor-14"},
        Icon{QLatin1StringView("amenity=fast_food"), "osmic/eat-drink/fast-food-14"},
        Icon{QLatin1StringView("amenity=ferry_terminal"), "osmic/transport/ferry-14"},
        Icon{QLatin1StringView("amenity=fire_station"), "osmic/emergency/fire-station-14"},
        Icon{QLatin1StringView("amenity=food_court"), "osmic/eat-drink/restaurant-14"},
        Icon{QLatin1StringView("amenity=fuel"), "osmic/transport/fuel-14"},
        Icon{QLatin1StringView("amenity=grave_yard"), "osmic/amenity/cemetery-14"},
        Icon{QLatin1StringView("amenity=hospital"), "osmic/health/hospital-14"},
        Icon{QLatin1StringView("amenity=ice_cream"), "osmic/shop/ice-cream-14"},
        Icon{QLatin1StringView("amenity=library"), "osmic/amenity/library-14"},
        Icon{QLatin1StringView("amenity=nightclub"), "osmic/amenity/nightclub-14"},
        Icon{QLatin1StringView("amenity=parking"), "osmic/transport/parking-car-14"},
        Icon{QLatin1StringView("amenity=pharmacy"), "osmic/health/pharmacy-14"},
        Icon{QLatin1StringView("amenity=place_of_worship"), "osmic/religious/place-of-worship-14"},
        Icon{QLatin1StringView("amenity=police"), "osmic/emergency/police-14"},
        Icon{QLatin1StringView("amenity=post_office"), "osmic/amenity/post-office-14"},
        Icon{QLatin1StringView("amenity=pub"), "osmic/eat-drink/pub-14"},
        Icon{QLatin1StringView("amenity=recycling"), "osmic/amenity/recycling-14"},
        Icon{QLatin1StringView("amenity=restaurant"), "osmic/eat-drink/restaurant-14"},
        Icon{QLatin1StringView("amenity=taxi"), "osmic/transport/taxi-14"},
        Icon{QLatin1StringView("amenity=theatre"), "osmic/tourism/theatre-14"},
        Icon{QLatin1StringView("amenity=toilets"), "osmic/amenity/toilets-14"},
        Icon{QLatin1StringView("amenity=townhall"), "osmic/administration/town-hall-14"},
        Icon{QLatin1StringView("amenity=veterinary"), "osmic/health/veterinary-14"},
        Icon{QLatin1StringView("highway=motorway_junction"), "osmic/amenity/exit-14"},
        Icon{QLatin1StringView("historic=archaeological_site"), "osmic/tourism/archaeological-site-14"},
        Icon{QLatin1StringView("historic=castle"), "osmic/tourism/castle-palace-14"},
        Icon{QLatin1StringView("historic=memorial"), "osmic/tourism/memorial-14"},
        Icon{QLatin1StringView("historic=monument"), "osmic/tourism/monument-14"},
        Icon{QLatin1StringView("landuse=cemetery"), "osmic/amenity/cemetery-14"},
        Icon{QLatin1StringView("leisure=playground"), "osmic/amenity/playground-14"},
        Icon{QLatin1StringView("leisure=swimming_pool"), "osmic/sports/swimming-14"},
        Icon{QLatin1StringView("natural=peak"), "osmic/nature/peak-14"},
        Icon{QLatin1StringView("railway=halt"), "osmic/transport/railway-halt-14"},
        Icon{QLatin1StringView("railway=station"), "osmic/transport/railway-station-14"},
        Icon{QLatin1StringView("shop=bakery"), "osmic/shop/bakery-14"},
        Icon{QLatin1StringView("shop=beauty"), "osmic/shop/beauty-14"},
        Icon{QLatin1StringView("shop=bicycle"), "osmic/shop/bicycle-14"},
        Icon{QLatin1StringView("shop=books"), "osmic/shop/books-14"},
        Icon{QLatin1StringView("shop=butcher"), "osmic/shop/butcher-14"},
        Icon{QLatin1StringView("shop=car"), "osmic/shop/car-14"},
        Icon{QLatin1StringView("shop=car_repair"), "osmic/shop/repair-car-14"},
        Icon{QLatin1StringView("shop=chemist"), "osmic/shop/chemist-14"},
        Icon{QLatin1StringView("shop=clothes"), "osmic/shop/clothes-14"},
        Icon{QLatin1StringView("shop=coffee"), "osmic/eat-drink/cafe-14"},
        Icon{QLatin1StringView("shop=convenience"), "osmic/shop/convenience-14"},
        Icon{QLatin1StringView("shop=department_store"), "osmic/shop/supermarket-14"},
        Icon{QLatin1StringView("shop=doityourself"), "osmic/shop/doityourself-14"},
        Icon{QLatin1StringView("shop=florist"), "osmic/shop/florist-14"},
        Icon{QLatin1StringView("shop=furniture"), "osmic/shop/furniture-14"},
        Icon{QLatin1StringView("shop=garden_centre"), "osmic/shop/garden-centre-14"},
        Icon{QLatin1StringView("shop=gift"), "osmic/shop/gift-14"},
        Icon{QLatin1StringView("shop=hairdresser"), "osmic/shop/hairdresser-14"},
        Icon{QLatin1StringView("shop=laundry"), "osmic/shop/laundry-14"},
        Icon{QLatin1StringView("shop=mall"), "osmic/shop/supermarket-14"},
        Icon{QLatin1StringView("shop=optician"), "osmic/shop/optician-14"},
        Icon{QLatin1StringView("shop=shoes"), "osmic/shop/shoes-14"},
        Icon{QLatin1StringView("shop=supermarket"), "osmic/shop/supermarket-14"},
        Icon{QLatin1StringView("tourism=attraction"), "osmic/tourism/monument-14"},
        Icon{QLatin1StringView("tourism=camp_site"), "osmic/outdoor/camping-14"},
        Icon{QLatin1StringView("tourism=caravan_site"), "osmic/outdoor/caravan-14"},
        Icon{QLatin1StringView("tourism=guest_house"), "osmic/accommodation/hostel-14"},
        Icon{QLatin1StringView("tourism=hostel"), "osmic/accommodation/hostel-14"},
        Icon{QLatin1StringView("tourism=hotel"), "osmic/accommodation/hotel-14"},
        Icon{QLatin1StringView("tourism=information"), "osmic/tourism/information-14"},
        Icon{QLatin1StringView("tourism=motel"), "osmic/accommodation/motel-14"},
        Icon{QLatin1StringView("tourism=museum"), "osmic/tourism/museum-14"},
        Icon{QLatin1StringView("tourism=viewpoint"), "osmic/tourism/viewpoint-14"},
    };
    const auto found = std::ranges::find(icons, tag, &Icon::tag);
    return icon_asset(found == icons.end() ? "ionicons/md-pin" : found->file);
}
