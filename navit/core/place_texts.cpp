#include "core/place_texts.h"

#include <algorithm>
#include <array>
#include <span>

#include <QLatin1StringView>
#include <QStringList>

#include "core/shown_text.h"
#include "core/translations.h"

using Translations::translate;

namespace {

/** Marks a text that is translated later, for xgettext */
constexpr const char *_n(const char *text) { return text; }

struct Kind {
    QLatin1StringView tag;
    const char *title;
};
/* The most common ones in the maps, and all that belong to a category. The title of the others would be a word that
 * only OpenStreetMap knows. */
constexpr std::array kinds = {
    Kind{QLatin1StringView("place=city"), _n("City")},
    Kind{QLatin1StringView("place=town"), _n("Town")},
    Kind{QLatin1StringView("place=village"), _n("Village")},
    Kind{QLatin1StringView("place=hamlet"), _n("Hamlet")},
    Kind{QLatin1StringView("place=suburb"), _n("Suburb")},
    Kind{QLatin1StringView("place=quarter"), _n("Suburb")},
    Kind{QLatin1StringView("place=neighbourhood"), _n("Neighbourhood")},
    Kind{QLatin1StringView("place=locality"), _n("Locality")},
    Kind{QLatin1StringView("place=farm"), _n("Farm")},
    Kind{QLatin1StringView("place=isolated_dwelling"), _n("Farm")},
    Kind{QLatin1StringView("place=island"), _n("Island")},
    Kind{QLatin1StringView("place=islet"), _n("Island")},
    Kind{QLatin1StringView("place=square"), _n("Square")},
    Kind{QLatin1StringView("place=county"), _n("County")},
    Kind{QLatin1StringView("aeroway=aerodrome"), _n("Airport")},
    Kind{QLatin1StringView("amenity=atm"), _n("Cash machine")},
    Kind{QLatin1StringView("amenity=bank"), _n("Bank")},
    Kind{QLatin1StringView("amenity=bar"), _n("Bar")},
    Kind{QLatin1StringView("amenity=bicycle_parking"), _n("Bicycle parking")},
    Kind{QLatin1StringView("amenity=bicycle_rental"), _n("Bicycle rental")},
    Kind{QLatin1StringView("amenity=biergarten"), _n("Beer garden")},
    Kind{QLatin1StringView("amenity=bus_station"), _n("Bus station")},
    Kind{QLatin1StringView("amenity=cafe"), _n("Café")},
    Kind{QLatin1StringView("amenity=car_rental"), _n("Car rental")},
    Kind{QLatin1StringView("amenity=car_sharing"), _n("Car sharing")},
    Kind{QLatin1StringView("amenity=car_wash"), _n("Car wash")},
    Kind{QLatin1StringView("amenity=charging_station"), _n("Charging station")},
    Kind{QLatin1StringView("amenity=cinema"), _n("Cinema")},
    Kind{QLatin1StringView("amenity=clinic"), _n("Clinic")},
    Kind{QLatin1StringView("amenity=college"), _n("College")},
    Kind{QLatin1StringView("amenity=community_centre"), _n("Community centre")},
    Kind{QLatin1StringView("amenity=courthouse"), _n("Courthouse")},
    Kind{QLatin1StringView("amenity=dentist"), _n("Dentist")},
    Kind{QLatin1StringView("amenity=doctors"), _n("Doctor")},
    Kind{QLatin1StringView("amenity=drinking_water"), _n("Drinking water")},
    Kind{QLatin1StringView("amenity=fast_food"), _n("Fast food")},
    Kind{QLatin1StringView("amenity=ferry_terminal"), _n("Ferry terminal")},
    Kind{QLatin1StringView("amenity=fire_station"), _n("Fire station")},
    Kind{QLatin1StringView("amenity=food_court"), _n("Food court")},
    Kind{QLatin1StringView("amenity=fountain"), _n("Fountain")},
    Kind{QLatin1StringView("amenity=fuel"), _n("Petrol station")},
    Kind{QLatin1StringView("amenity=grave_yard"), _n("Cemetery")},
    Kind{QLatin1StringView("landuse=cemetery"), _n("Cemetery")},
    Kind{QLatin1StringView("amenity=hospital"), _n("Hospital")},
    Kind{QLatin1StringView("amenity=ice_cream"), _n("Ice cream")},
    Kind{QLatin1StringView("amenity=kindergarten"), _n("Kindergarten")},
    Kind{QLatin1StringView("amenity=library"), _n("Library")},
    Kind{QLatin1StringView("amenity=nightclub"), _n("Nightclub")},
    Kind{QLatin1StringView("amenity=parking"), _n("Car park")},
    Kind{QLatin1StringView("amenity=pharmacy"), _n("Pharmacy")},
    Kind{QLatin1StringView("amenity=place_of_worship"), _n("Place of worship")},
    Kind{QLatin1StringView("amenity=police"), _n("Police")},
    Kind{QLatin1StringView("amenity=post_box"), _n("Post box")},
    Kind{QLatin1StringView("amenity=post_office"), _n("Post office")},
    Kind{QLatin1StringView("amenity=prison"), _n("Prison")},
    Kind{QLatin1StringView("amenity=pub"), _n("Pub")},
    Kind{QLatin1StringView("amenity=recycling"), _n("Recycling")},
    Kind{QLatin1StringView("amenity=restaurant"), _n("Restaurant")},
    Kind{QLatin1StringView("amenity=school"), _n("School")},
    Kind{QLatin1StringView("amenity=shelter"), _n("Shelter")},
    Kind{QLatin1StringView("amenity=taxi"), _n("Taxi")},
    Kind{QLatin1StringView("amenity=telephone"), _n("Telephone")},
    Kind{QLatin1StringView("amenity=theatre"), _n("Theatre")},
    Kind{QLatin1StringView("amenity=toilets"), _n("Toilets")},
    Kind{QLatin1StringView("amenity=townhall"), _n("Town hall")},
    Kind{QLatin1StringView("amenity=university"), _n("University")},
    Kind{QLatin1StringView("amenity=veterinary"), _n("Vet")},
    Kind{QLatin1StringView("highway=bus_stop"), _n("Bus stop")},
    Kind{QLatin1StringView("highway=motorway_junction"), _n("Junction")},
    Kind{QLatin1StringView("highway=rest_area"), _n("Rest area")},
    Kind{QLatin1StringView("highway=services"), _n("Service area")},
    Kind{QLatin1StringView("historic=archaeological_site"), _n("Archaeological site")},
    Kind{QLatin1StringView("historic=castle"), _n("Castle")},
    Kind{QLatin1StringView("historic=memorial"), _n("Memorial")},
    Kind{QLatin1StringView("historic=monument"), _n("Monument")},
    Kind{QLatin1StringView("historic=ruins"), _n("Ruins")},
    Kind{QLatin1StringView("junction=yes"), _n("Junction")},
    Kind{QLatin1StringView("leisure=fitness_centre"), _n("Gym")},
    Kind{QLatin1StringView("leisure=garden"), _n("Garden")},
    Kind{QLatin1StringView("leisure=golf_course"), _n("Golf course")},
    Kind{QLatin1StringView("leisure=marina"), _n("Marina")},
    Kind{QLatin1StringView("leisure=nature_reserve"), _n("Nature reserve")},
    Kind{QLatin1StringView("leisure=park"), _n("Park")},
    Kind{QLatin1StringView("leisure=pitch"), _n("Sports field")},
    Kind{QLatin1StringView("leisure=playground"), _n("Playground")},
    Kind{QLatin1StringView("leisure=sports_centre"), _n("Sports centre")},
    Kind{QLatin1StringView("leisure=stadium"), _n("Stadium")},
    Kind{QLatin1StringView("leisure=swimming_pool"), _n("Swimming pool")},
    Kind{QLatin1StringView("man_made=bridge"), _n("Bridge")},
    Kind{QLatin1StringView("man_made=tunnel"), _n("Tunnel")},
    Kind{QLatin1StringView("natural=bay"), _n("Bay")},
    Kind{QLatin1StringView("natural=beach"), _n("Beach")},
    Kind{QLatin1StringView("natural=cape"), _n("Headland")},
    Kind{QLatin1StringView("natural=cave_entrance"), _n("Cave")},
    Kind{QLatin1StringView("natural=peak"), _n("Mountain")},
    Kind{QLatin1StringView("natural=water"), _n("Lake")},
    Kind{QLatin1StringView("railway=halt"), _n("Train station")},
    Kind{QLatin1StringView("railway=station"), _n("Train station")},
    Kind{QLatin1StringView("railway=tram_stop"), _n("Tram stop")},
    Kind{QLatin1StringView("shop=bakery"), _n("Bakery")},
    Kind{QLatin1StringView("shop=beauty"), _n("Beauty salon")},
    Kind{QLatin1StringView("shop=bicycle"), _n("Bicycle shop")},
    Kind{QLatin1StringView("shop=books"), _n("Bookshop")},
    Kind{QLatin1StringView("shop=butcher"), _n("Butcher")},
    Kind{QLatin1StringView("shop=car"), _n("Car dealer")},
    Kind{QLatin1StringView("shop=car_repair"), _n("Car repair")},
    Kind{QLatin1StringView("shop=charity"), _n("Charity shop")},
    Kind{QLatin1StringView("shop=chemist"), _n("Chemist")},
    Kind{QLatin1StringView("shop=clothes"), _n("Clothes")},
    Kind{QLatin1StringView("shop=coffee"), _n("Café")},
    Kind{QLatin1StringView("shop=convenience"), _n("Convenience store")},
    Kind{QLatin1StringView("shop=department_store"), _n("Department store")},
    Kind{QLatin1StringView("shop=doityourself"), _n("DIY store")},
    Kind{QLatin1StringView("shop=florist"), _n("Florist")},
    Kind{QLatin1StringView("shop=furniture"), _n("Furniture")},
    Kind{QLatin1StringView("shop=garden_centre"), _n("Garden centre")},
    Kind{QLatin1StringView("shop=hairdresser"), _n("Hairdresser")},
    Kind{QLatin1StringView("shop=kiosk"), _n("Kiosk")},
    Kind{QLatin1StringView("shop=laundry"), _n("Laundry")},
    Kind{QLatin1StringView("shop=mall"), _n("Shopping centre")},
    Kind{QLatin1StringView("shop=optician"), _n("Optician")},
    Kind{QLatin1StringView("shop=shoes"), _n("Shoes")},
    Kind{QLatin1StringView("shop=supermarket"), _n("Supermarket")},
    Kind{QLatin1StringView("sport=climbing"), _n("Climbing")},
    Kind{QLatin1StringView("sport=soccer"), _n("Football")},
    Kind{QLatin1StringView("sport=tennis"), _n("Tennis")},
    Kind{QLatin1StringView("tourism=apartment"), _n("Holiday home")},
    Kind{QLatin1StringView("tourism=attraction"), _n("Attraction")},
    Kind{QLatin1StringView("tourism=camp_site"), _n("Campsite")},
    Kind{QLatin1StringView("tourism=caravan_site"), _n("Caravan site")},
    Kind{QLatin1StringView("tourism=chalet"), _n("Holiday home")},
    Kind{QLatin1StringView("tourism=gallery"), _n("Gallery")},
    Kind{QLatin1StringView("tourism=guest_house"), _n("Guest house")},
    Kind{QLatin1StringView("tourism=hostel"), _n("Hostel")},
    Kind{QLatin1StringView("tourism=hotel"), _n("Hotel")},
    Kind{QLatin1StringView("tourism=information"), _n("Tourist information")},
    Kind{QLatin1StringView("tourism=motel"), _n("Motel")},
    Kind{QLatin1StringView("tourism=museum"), _n("Museum")},
    Kind{QLatin1StringView("tourism=picnic_site"), _n("Picnic site")},
    Kind{QLatin1StringView("tourism=theme_park"), _n("Theme park")},
    Kind{QLatin1StringView("tourism=viewpoint"), _n("Viewpoint")},
    Kind{QLatin1StringView("tourism=zoo"), _n("Zoo")},
};

struct Category {
    QLatin1StringView id;
    const char *title;
    QLatin1StringView tag;
};
/* The ones of search/common.json, testPlaceTexts.cpp compares them */
constexpr std::array categories = {
    Category{QLatin1StringView("fuel"), _n("Petrol stations"), QLatin1StringView("amenity=fuel")},
    Category{QLatin1StringView("charging"), _n("Charging stations"), QLatin1StringView("amenity=charging_station")},
    Category{QLatin1StringView("services"), _n("Service areas"), QLatin1StringView("highway=services")},
    Category{QLatin1StringView("parking"), _n("Car parks"), QLatin1StringView("amenity=parking")},
    Category{QLatin1StringView("food"), _n("Places to eat"), QLatin1StringView("amenity=restaurant")},
    Category{QLatin1StringView("hotel"), _n("Hotels"), QLatin1StringView("tourism=hotel")},
    Category{QLatin1StringView("hospital"), _n("Hospitals"), QLatin1StringView("amenity=hospital")},
    Category{QLatin1StringView("toilets"), _n("Toilets"), QLatin1StringView("amenity=toilets")},
    Category{QLatin1StringView("pharmacy"), _n("Pharmacies"), QLatin1StringView("amenity=pharmacy")},
    Category{QLatin1StringView("supermarket"), _n("Supermarkets"), QLatin1StringView("shop=supermarket")},
    Category{QLatin1StringView("cash_machine"), _n("Cash machines"), QLatin1StringView("amenity=atm")},
    Category{QLatin1StringView("restaurant"), _n("Restaurants"), QLatin1StringView("amenity=restaurant")},
    Category{QLatin1StringView("fast_food"), _n("Fast food"), QLatin1StringView("amenity=fast_food")},
    Category{QLatin1StringView("cafe"), _n("Cafés"), QLatin1StringView("amenity=cafe")},
    Category{QLatin1StringView("pub"), _n("Pubs"), QLatin1StringView("amenity=pub")},
    Category{QLatin1StringView("guest_house"), _n("Guest houses"), QLatin1StringView("tourism=guest_house")},
    Category{QLatin1StringView("hostel"), _n("Hostels"), QLatin1StringView("tourism=hostel")},
    Category{QLatin1StringView("camping"), _n("Campsites"), QLatin1StringView("tourism=camp_site")},
    Category{QLatin1StringView("caravan"), _n("Caravan sites"), QLatin1StringView("tourism=caravan_site")},
    Category{QLatin1StringView("convenience"), _n("Convenience stores"), QLatin1StringView("shop=convenience")},
    Category{QLatin1StringView("bakery"), _n("Bakeries"), QLatin1StringView("shop=bakery")},
    Category{QLatin1StringView("doctor"), _n("Doctors"), QLatin1StringView("amenity=doctors")},
    Category{QLatin1StringView("dentist"), _n("Dentists"), QLatin1StringView("amenity=dentist")},
    Category{QLatin1StringView("vet"), _n("Vets"), QLatin1StringView("amenity=veterinary")},
    Category{QLatin1StringView("police"), _n("Police stations"), QLatin1StringView("amenity=police")},
    Category{QLatin1StringView("bank"), _n("Banks"), QLatin1StringView("amenity=bank")},
    Category{QLatin1StringView("post_office"), _n("Post offices"), QLatin1StringView("amenity=post_office")},
    Category{QLatin1StringView("car_repair"), _n("Car repairs"), QLatin1StringView("shop=car_repair")},
    Category{QLatin1StringView("car_wash"), _n("Car washes"), QLatin1StringView("amenity=car_wash")},
    Category{QLatin1StringView("car_rental"), _n("Car rentals"), QLatin1StringView("amenity=car_rental")},
    Category{QLatin1StringView("train_station"), _n("Train stations"), QLatin1StringView("railway=station")},
    Category{QLatin1StringView("bus_station"), _n("Bus stations"), QLatin1StringView("amenity=bus_station")},
    Category{QLatin1StringView("castle"), _n("Castles"), QLatin1StringView("historic=castle")},
    Category{QLatin1StringView("museum"), _n("Museums"), QLatin1StringView("tourism=museum")},
    Category{QLatin1StringView("beach"), _n("Beaches"), QLatin1StringView("natural=beach")},
    Category{QLatin1StringView("playground"), _n("Playgrounds"), QLatin1StringView("leisure=playground")},
    Category{QLatin1StringView("library"), _n("Libraries"), QLatin1StringView("amenity=library")},
    Category{QLatin1StringView("cinema"), _n("Cinemas"), QLatin1StringView("amenity=cinema")},
    Category{
        QLatin1StringView("tourist_information"), _n("Tourist information"), QLatin1StringView("tourism=information")},
};

const Category *find_category(const QString &id) {
    const auto found = std::ranges::find(categories, id, &Category::id);
    return found == categories.end() ? nullptr : &*found;
}

/** The same as in all addresses */
QString street_text(const QString &street, const QString &house_number, bool is_near = false) {
    Address ret;
    ret.street = street;
    ret.house_number = house_number;
    ret.near_street = is_near;
    return ret.toString();
}

const QString separator = QStringLiteral(" \u00b7 ");

QString join(QStringList parts, const QString &separator) {
    parts.removeAll(QString());
    return parts.join(separator);
}

}  // namespace

QString kind_title(const QString &tag) {
    const auto found = std::ranges::find(kinds, tag, &Kind::tag);
    if (found != kinds.end()) return translate(found->title);
    if (tag.startsWith(QLatin1StringView("shop="))) return translate("Shop");
    if (tag.startsWith(QLatin1StringView("office="))) return translate("Office");
    return {};
}

namespace {

struct Type {
    enum item_type type;
    const char *tag;
};

QString find_tag(std::span<const Type> types, ItemType type) {
    const auto found = std::ranges::find(types, static_cast<enum item_type>(type), &Type::type);
    return found == types.end() ? QString() : QString::fromLatin1(found->tag);
}

}  // namespace

QString tag_of_type(ItemType type) {
    static constexpr std::array types = {
        Type{type_poi_airport, "aeroway=aerodrome"},
        Type{type_poi_archaeological_site, "historic=archaeological_site"},
        Type{type_poi_atm, "amenity=atm"},
        Type{type_poi_attraction, "tourism=attraction"},
        Type{type_poi_bank, "amenity=bank"},
        Type{type_poi_bar, "amenity=bar"},
        Type{type_poi_burgerking, "amenity=fast_food"},
        Type{type_poi_bus_station, "amenity=bus_station"},
        Type{type_poi_cafe, "amenity=cafe"},
        Type{type_poi_camp_rv, "tourism=camp_site"},
        Type{type_poi_camping, "tourism=camp_site"},
        Type{type_poi_car_parking, "amenity=parking"},
        Type{type_poi_car_rent, "amenity=car_rental"},
        Type{type_poi_castle, "historic=castle"},
        Type{type_poi_cemetery, "landuse=cemetery"},
        Type{type_poi_charging_station, "amenity=charging_station"},
        Type{type_poi_cinema, "amenity=cinema"},
        Type{type_poi_dining, "amenity=restaurant"},
        Type{type_poi_fastfood, "amenity=fast_food"},
        Type{type_poi_firebrigade, "amenity=fire_station"},
        Type{type_poi_fuel, "amenity=fuel"},
        Type{type_poi_guesthouse, "tourism=guest_house"},
        Type{type_poi_hairdresser, "shop=hairdresser"},
        Type{type_poi_hospital, "amenity=hospital"},
        Type{type_poi_hostel, "tourism=hostel"},
        Type{type_poi_hotel, "tourism=hotel"},
        Type{type_poi_information, "tourism=information"},
        Type{type_poi_kfc, "amenity=fast_food"},
        Type{type_poi_library, "amenity=library"},
        Type{type_poi_mall, "shop=mall"},
        Type{type_poi_mcdonalds, "amenity=fast_food"},
        Type{type_poi_memorial, "historic=memorial"},
        Type{type_poi_monument, "historic=monument"},
        Type{type_poi_motel, "tourism=motel"},
        Type{type_poi_museum_history, "tourism=museum"},
        Type{type_poi_nightclub, "amenity=nightclub"},
        Type{type_poi_peak, "natural=peak"},
        Type{type_poi_pharmacy, "amenity=pharmacy"},
        Type{type_poi_playground, "leisure=playground"},
        Type{type_poi_police, "amenity=police"},
        Type{type_poi_post_office, "amenity=post_office"},
        Type{type_poi_pub, "amenity=pub"},
        Type{type_poi_rail_halt, "railway=halt"},
        Type{type_poi_rail_station, "railway=station"},
        Type{type_poi_recycling, "amenity=recycling"},
        Type{type_poi_repair_service, "shop=car_repair"},
        Type{type_poi_restaurant, "amenity=restaurant"},
        Type{type_poi_restroom, "amenity=toilets"},
        Type{type_poi_shop_apparel, "shop=clothes"},
        Type{type_poi_shop_baker, "shop=bakery"},
        Type{type_poi_shop_bicycle, "shop=bicycle"},
        Type{type_poi_shop_butcher, "shop=butcher"},
        Type{type_poi_shop_department, "shop=department_store"},
        Type{type_poi_shop_florist, "shop=florist"},
        Type{type_poi_shop_furniture, "shop=furniture"},
        Type{type_poi_shop_grocery, "shop=convenience"},
        Type{type_poi_shop_handg, "shop=doityourself"},
        Type{type_poi_shop_optician, "shop=optician"},
        Type{type_poi_shop_shoes, "shop=shoes"},
        Type{type_poi_shopping, "shop=supermarket"},
        Type{type_poi_swimming, "leisure=swimming_pool"},
        Type{type_poi_taxi, "amenity=taxi"},
        Type{type_poi_theater, "amenity=theatre"},
        Type{type_poi_toilets, "amenity=toilets"},
        Type{type_poi_townhall, "amenity=townhall"},
        Type{type_poi_viewpoint, "tourism=viewpoint"},
        Type{type_poi_wienerwald, "amenity=fast_food"},
        Type{type_poi_worship, "amenity=place_of_worship"},
    };
    return find_tag(types, type);
}

QString tag_of_symbol(ItemType type) {
    static constexpr std::array types = {
        Type{type_poi_bay, "natural=bay"},
        Type{type_poi_bicycle_parking, "amenity=bicycle_parking"},
        Type{type_poi_bicycle_rental, "amenity=bicycle_rental"},
        Type{type_poi_biergarten, "amenity=biergarten"},
        Type{type_poi_bus_stop, "highway=bus_stop"},
        Type{type_poi_car_dealer_parts, "shop=car"},
        Type{type_poi_car_sharing, "amenity=car_sharing"},
        Type{type_poi_car_wash, "amenity=car_wash"},
        Type{type_poi_cave, "natural=cave_entrance"},
        Type{type_poi_church, "amenity=place_of_worship"},
        Type{type_poi_climbing, "sport=climbing"},
        Type{type_poi_fountain, "amenity=fountain"},
        Type{type_poi_golf, "leisure=golf_course"},
        Type{type_poi_justice, "amenity=courthouse"},
        Type{type_poi_kindergarten, "amenity=kindergarten"},
        Type{type_poi_marine, "leisure=marina"},
        Type{type_poi_picnic, "tourism=picnic_site"},
        Type{type_poi_post_box, "amenity=post_box"},
        Type{type_poi_potable_water, "amenity=drinking_water"},
        Type{type_poi_prison, "amenity=prison"},
        Type{type_poi_rail_tram_stop, "railway=tram_stop"},
        Type{type_poi_resort, "tourism=theme_park"},
        Type{type_poi_ruins, "historic=ruins"},
        Type{type_poi_school, "amenity=school"},
        Type{type_poi_school_college, "amenity=college"},
        Type{type_poi_school_university, "amenity=university"},
        Type{type_poi_shelter, "amenity=shelter"},
        Type{type_poi_shop_drugstore, "shop=chemist"},
        Type{type_poi_shop_kiosk, "shop=kiosk"},
        Type{type_poi_soccer, "sport=soccer"},
        Type{type_poi_sport, "leisure=sports_centre"},
        Type{type_poi_stadium, "leisure=stadium"},
        Type{type_poi_telephone, "amenity=telephone"},
        Type{type_poi_tennis, "sport=tennis"},
        Type{type_poi_zoo, "tourism=zoo"},
    };
    const QString tag = tag_of_type(type);
    return tag.isEmpty() ? find_tag(types, type) : tag;
}

QString category_title(const QString &id) {
    const Category *category = find_category(id);
    return category ? translate(category->title) : QString();
}

QString category_title(const PlaceResults::Category &category, bool is_around_map) {
    QStringList titles;
    for (const QString &id : category.ids) titles += category_title(id);
    const QString title = join(titles, QStringLiteral(" / "));
    if (title.isEmpty()) return {};
    if (category.place.isEmpty())
        return (is_around_map ? translate("%1 near the map center") : translate("%1 nearby")).arg(title);
    return translate("%1 near %2").arg(title, ShownText::isolated(category.place.simplified()));
}

QString category_tag(const QString &id) {
    const Category *category = find_category(id);
    return category ? QString(category->tag) : QString();
}

QString position_text(const GeoCoord &position) {
    return QStringLiteral("%1, %2").arg(position.lat, 0, 'f', 5).arg(position.lng, 0, 'f', 5);
}

/* There has to be a letter in the name, so that a number of a house and the first half of a position aren't names */
std::pair<QString, QString> split_label(const QString &label) {
    const auto letter = std::ranges::find_if(label, [](QChar c) { return c.isLetter(); });
    const qsizetype comma = label.indexOf(QLatin1Char(','), letter - label.begin());
    if (comma < 0) return {label.trimmed(), {}};
    return {label.left(comma).trimmed(), label.mid(comma + 1).trimmed()};
}

QString place_name(const FoundPlace &place) {
    QString ret = place.name;
    if (place.kind == FoundPlace::Kind::House)
        ret = street_text(place.name, place.address.house_number);
    else if (place.kind == FoundPlace::Kind::Coordinates && ret.isEmpty())
        ret = translate("Place at %1").arg(position_text(place.position));
    else if (place.kind == FoundPlace::Kind::Saved)
        ret = split_label(place.name).first;
    ret = ret.simplified();
    if (ret.isEmpty()) ret = kind_title(place.tag);
    return ret.isEmpty() ? translate("Place") : ret;
}

QString link_notice(const FoundPlace &place) {
    return place.from_route ? translate("Only the destination of the route") : QString();
}

QString place_kind(const FoundPlace &place) {
    if (place.kind == FoundPlace::Kind::Saved) return {};
    if (place.kind == FoundPlace::Kind::Coordinates) return link_notice(place);
    QStringList parts;
    if (!place.missing_number.isEmpty())
        parts += translate("No number %1").arg(ShownText::isolated(place.missing_number));
    if (place.approximate) parts += translate("Approximate");
    parts += place.other_name;
    /* everybody can see that something is a street, a postcode or a house */
    if (place.kind == FoundPlace::Kind::Town || place.kind == FoundPlace::Kind::Poi) {
        if (const QString kind = kind_title(place.tag); kind != place_name(place)) parts += kind;
    }
    return ShownText::joined(parts, separator).simplified();
}

QString place_where(const FoundPlace &place) {
    if (place.kind == FoundPlace::Kind::Saved) return split_label(place.name).second.simplified();
    /* it is the name otherwise */
    if (place.kind == FoundPlace::Kind::Coordinates)
        return place.name.isEmpty() ? QString() : position_text(place.position);
    QString street;
    if (place.kind == FoundPlace::Kind::Poi) {
        const Address &address = place.address;
        street = street_text(address.street, address.house_number, address.near_street);
    }
    /* a county often has the name of its town */
    const QString context = place.context == place.other_name ? QString() : place.context;
    return ShownText::joined({street, context}, QStringLiteral(", ")).simplified();
}

QString place_detail(const FoundPlace &place) {
    return ShownText::joined({place_kind(place), place_where(place)}, separator);
}

QString place_label(const FoundPlace &place) {
    QString where;
    switch (place.kind) {
        case FoundPlace::Kind::Saved:
            return place.name; /* the same place has the same label in all lists */
        case FoundPlace::Kind::Coordinates:
            return place.name.isEmpty() ? position_text(place.position) : place.name;
        case FoundPlace::Kind::Street:
        case FoundPlace::Kind::House: {
            Address address = place.address;
            address.street = place.name;
            return address.toString().simplified();
        }
        case FoundPlace::Kind::Poi:
            where = place.address.toString();
            break;
        case FoundPlace::Kind::Town:
        case FoundPlace::Kind::Postcode:
            where = place.context;
            break;
    }
    return join({place_name(place), where}, QStringLiteral(", ")).simplified();
}
