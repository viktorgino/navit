#include "label_selection.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <unordered_set>
#include <utility>

#include <QFontMetricsF>
#include <QGuiApplication>
#include <QHash>
#include <QMutex>

#include "core/coordinates.h"
#include "tile_selection.h"

/** Distance between two labels of the same street in pixels, if they are labels like all others */
static constexpr double repeat_distance = 260;

/** The same for names and numbers along the street. The ones that are there already may get closer when the map is
 * zoomed out, down to #shown_part of it. */
static constexpr double name_distance = 420, number_distance = 340, shown_part = 0.5;

/** Pins are chosen so many pixels outside of the screen already */
static constexpr double edge = 40;

/** So many pins get their space before the names of the streets, in a large town there are more */
static constexpr std::size_t max_early_pins = 20;

/** The space on the screen for each name or number in square pixels. More of them would only be confusing. */
static constexpr double name_area = 17000, number_area = 40000;

/** Half of the width of a road in pixels, with a gap to the number of another one */
static constexpr double road_margin = 7;

static double distance_of(QPointF a, QPointF b) { return std::hypot(a.x() - b.x(), a.y() - b.y()); }

template <class Function>
static bool for_cells(const QRectF &box, const Function &function) {
    constexpr double cell = 64;
    for (int x = std::floor(box.left() / cell); x <= std::floor(box.right() / cell); x++) {
        for (int y = std::floor(box.top() / cell); y <= std::floor(box.bottom() / cell); y++) {
            if (!function(y * 4096 + x)) return false;
        }
    }
    return true;
}

bool LabelSpace::isFree(const TurnedBox &box, const QRectF &bounds) const {
    return for_cells(bounds, [&](int cell) {
        const auto it = m_cells.find(cell);
        return it == m_cells.end() || std::ranges::none_of(it->second, [&](const Taken &other) {
                   return other.bounds.intersects(bounds) && other.box.intersects(box);
               });
    });
}

bool LabelSpace::areFree(std::span<const TurnedBox> boxes) const {
    return std::ranges::all_of(boxes, [&](const TurnedBox &box) { return isFree(box); });
}

void LabelSpace::take(const TurnedBox &box, const QRectF &bounds) {
    for_cells(bounds, [&](int cell) {
        m_cells[cell].push_back({box, bounds});
        return true;
    });
}

bool LabelSource::Tile::isHidden(QPointF coordinate) const {
    return !above.empty() && std::ranges::any_of(above, [&](const TileKey &key) {
        return key.contains(TileKey::at(coordinate, TileKey::max_lod));
    });
}

std::vector<const TileLabel *> LabelSource::labels() const {
    std::vector<const TileLabel *> ret;
    for (const Tile &tile : tiles) {
        for (const TileLabel &label : tile.data->labels) {
            if (!tile.isHidden(label.coordinate)) ret.push_back(&label);
        }
    }
    return ret;
}

std::vector<StreetLine> LabelSource::streets() const {
    std::vector<StreetLine> ret;
    for (const Tile &tile : tiles) {
        for (const StreetLine &street : tile.data->streets) {
            if (tile.above.empty()) {
                ret.push_back(street);
                continue;
            }
            /* only the parts that can be seen, the line isn't cut exactly where the other tile begins */
            bool is_open = false;
            for (std::size_t i = 0; i + 1 < street.points.size(); i++) {
                const bool is_visible = !tile.isHidden((street.points[i] + street.points[i + 1]) / 2);
                if (is_visible && !is_open) {
                    ret.push_back(street);
                    ret.back().points = {street.points[i]};
                }
                if (is_visible) ret.back().points.push_back(street.points[i + 1]);
                is_open = is_visible;
            }
        }
    }
    return ret;
}

double LabelSource::tolerance() const {
    double ret = 0;
    for (const Tile &tile : tiles) ret = std::max(ret, tile.data->key.resolution() * 2);
    return ret;
}

std::shared_ptr<const StreetNetwork> StreetNetwork::create(
    std::vector<StreetLine> streets, double tolerance, const RoadShields &shields) {
    auto ret = std::make_shared<StreetNetwork>();
    for (StreetLine &street : join_streets(std::move(streets), tolerance)) {
        NamedLine line;
        line.line = MeasuredLine(std::exchange(street.points, {}));
        line.street = std::move(street);
        const LinePoints &points = line.line.points();
        const auto [left, right] = std::ranges::minmax(points, {}, [](QPointF p) { return p.x(); });
        const auto [bottom, top] = std::ranges::minmax(points, {}, [](QPointF p) { return p.y(); });
        line.bounds = QRectF(QPointF(left.x(), bottom.y()), QPointF(right.x(), top.y()));
        if (line.street.name.isEmpty()) {
            const GeoCoord place = geo_from_mercator(line.line.at(line.line.length() / 2));
            line.shields = shields.find(
                line.street.numbers, line.street.networks, line.street.road, QPointF(place.lng, place.lat));
            if (line.shields.empty()) continue;
        }
        ret->lines.push_back(std::move(line));
    }
    /* long ones first, there is more space for their names */
    std::ranges::stable_sort(ret->lines, [](const NamedLine &a, const NamedLine &b) {
        return std::pair(a.street.priority, -a.line.length()) < std::pair(b.street.priority, -b.line.length());
    });
    return ret;
}

std::shared_ptr<const GlyphField> LabelShapes::shape(ShieldStyle::Shape shape, QSize size, bool top) {
    const quint64 key = quint64(shape) << 40 | quint64(top) << 36 | quint64(size.width()) << 16 | size.height();
    std::shared_ptr<const GlyphField> &field = m_shapes[key];
    if (!field) field = GlyphField::create(shield_path(shape, size, top));
    return field;
}

std::shared_ptr<const ShieldGroup> LabelShapes::shields(const std::vector<RoadShield> &shields) {
    auto ret = std::make_shared<ShieldGroup>();
    constexpr double scale = ShieldGroup::text_size / GlyphField::em, outside = ShieldGroup::border + ShieldGroup::edge;
    for (const RoadShield &shield : shields) {
        std::shared_ptr<const GlyphText> text = m_shaper.shape(shield.text, true);
        QSizeF size = shield_size(shield.style.shape, QSizeF(text->width, GlyphField::em * 0.95));
        /* so that not every number needs a shape of its own */
        constexpr int step = 6;
        const QSize rounded(static_cast<int>(std::ceil(size.width() / step)) * step, qRound(size.height()));
        ShieldGroup::Shield &added = ret->shields.emplace_back();
        added.text = std::move(text);
        added.shape = shape(shield.style.shape, rounded, false);
        if (shield.style.top.isValid()) added.top = shape(shield.style.shape, rounded, true);
        added.style = shield.style;
        added.size = QSizeF(rounded) * scale;
        ret->size.rwidth() += added.size.width() + 2 * outside + (ret->shields.size() > 1 ? ShieldGroup::gap : 0);
        ret->size.setHeight(std::max(ret->size.height(), added.size.height() + 2 * outside));
    }
    return ret;
}

QSizeF label_text_size(const QString &text, int pixels) {
    static QMutex mutex;
    static QHash<std::pair<QString, int>, QSizeF> cache;
    const std::pair key(text, pixels);
    QMutexLocker locker(&mutex);
    if (const auto it = cache.constFind(key); it != cache.constEnd()) return *it;
    if (cache.size() > 20000) cache.clear();
    locker.unlock();

    QFont font = QGuiApplication::font();
    font.setPixelSize(std::max(pixels, 1));
    const QFontMetricsF metrics(font);
    QSizeF size(0, 0);
    for (const QString &line : text.split('\n')) {
        size.setWidth(std::max(size.width(), metrics.horizontalAdvance(line)));
        size.rheight() += metrics.height();
    }
    locker.relock();
    return cache[key] = size;
}

QRectF label_box(const TileLabel &label, bool only_icon) {
    const QSizeF text = label.text.isEmpty() || only_icon ? QSizeF(0, 0) : label_text_size(label.text, label.textSize);
    const double marker = label.icon.isEmpty() ? label.radius : label.iconSize / 2.0;
    if (marker <= 0) return QRectF(-text.width() / 2, -text.height() / 2, text.width(), text.height());

    /* the text is on the right of the icon */
    QRectF box(-marker, -marker, marker * 2, marker * 2);
    if (!text.isEmpty()) box |= QRectF(marker + 2, -text.height() / 2, text.width(), text.height());
    return box;
}

bool is_hidden_label(
    const std::vector<LabelRequest::Hidden> &hidden, const TileLabel &label, bool only_text, double resolution,
    double now) {
    return std::ranges::any_of(hidden, [&](const LabelRequest::Hidden &h) {
        if (h.until <= now) return false;
        /* a pin whose name has disappeared is still there, and it can have a neighbour with the same name */
        if (h.onlyText && !only_text && !label.icon.isEmpty()) return false;
        /* the same pin can be without its name in a tile with another zoom level */
        if (!only_text && !h.icon.isEmpty() && h.icon == label.icon &&
            is_same_place(h.coordinate, label.coordinate, resolution * 2 * same_place))
            return true;
        if (h.text != label.text) return false;
        if (label.text.isEmpty()) return is_same_place(h.coordinate, label.coordinate, resolution * same_place);
        return h.isArea || is_area_name(label) ||
               is_same_place(h.coordinate, label.coordinate, resolution * near_place);
    });
}

bool is_area_name(const TileLabel &label) { return label.line && !label.along; }

bool is_same_place(QPointF a, QPointF b, double tolerance) {
    return std::abs(a.x() - b.x()) <= tolerance && std::abs(a.y() - b.y()) <= tolerance;
}

std::optional<MapCamera> camera_ahead(const MapCamera &before, const MapCamera &now, double seconds) {
    if (seconds <= 0 || before == now || before.viewport != now.viewport) return std::nullopt;
    const QPointF way = now.center - before.center;
    const double pixels = std::hypot(way.x(), way.y()) / now.resolution();
    if (pixels > std::hypot(now.viewport.width(), now.viewport.height())) return std::nullopt;
    const double later = ahead_time / seconds;
    const double most = 0.35 * std::min(now.viewport.width(), now.viewport.height());
    MapCamera ret = now;
    ret.center += way * std::min(later, pixels > 0 ? most / pixels : 0);
    ret.yaw += std::clamp(std::remainder(now.yaw - before.yaw, 360) * later, -30.0, 30.0);
    ret.zoom += std::clamp((now.zoom - before.zoom) * later, -0.4, 0.4);
    return ret;
}

double max_street_depth(const MapCamera &camera) { return camera.distance() * 2.2; }

std::vector<const TileLabel *> sort_labels(const LabelRequest &request) {
    QMultiHash<QString, QPointF> shown;
    for (const LabelRequest::Shown &label : request.labels) shown.insert(label.text, label.coordinate);
    const double tolerance = request.camera.resolution() * same_place;

    std::vector<std::pair<int, const TileLabel *>> entries;
    for (const TileLabel *label : request.source.labels()) {
        if (request.network && label->along) continue;
        const auto [begin, end] = shown.equal_range(label->text);
        const bool is_shown =
            std::any_of(begin, end, [&](QPointF place) { return is_same_place(place, label->coordinate, tolerance); });
        entries.emplace_back(label->priority - (is_shown ? TileLabel::shown_bonus : 0), label);
    }
    std::ranges::stable_sort(
        entries, {}, [](const auto &entry) { return std::pair(entry.first, -entry.second->size_class); });
    std::vector<const TileLabel *> ret(entries.size());
    std::ranges::transform(entries, ret.begin(), [](const auto &entry) { return entry.second; });
    return ret;
}

namespace {

/** Places on a line that are in view, with their distances on the screen */
class VisibleLine {
   public:
    struct Point {
        double position; /**< On the line */
        double pixels;   /**< From the start of the visible part */
        double depth;
        QPointF screen;
    };

    /** @return The visible parts of a line */
    static std::vector<VisibleLine> of(
        const GroundProjection &projection, const QRectF &screen, double max_depth, const MeasuredLine &line) {
        std::vector<VisibleLine> ret;
        bool is_open = false;
        const LinePoints &points = line.points();
        double depth = projection.depth(points[0]);
        for (std::size_t i = 0; i + 1 < points.size(); i++) {
            const double start_depth = std::exchange(depth, projection.depth(points[i + 1]));
            const std::optional<std::array<Point, 2>> part =
                cut(projection, screen, max_depth, line, i, start_depth, depth);
            if (!part) {
                is_open = false;
                continue;
            }
            const auto &[from, to] = *part;
            if (!is_open || from.position > line.lengthAt(i) + 1e-9) {
                ret.emplace_back();
                ret.back().m_points.push_back(from);
            }
            std::vector<Point> &visible = ret.back().m_points;
            visible.push_back(to);
            visible.back().pixels = visible[visible.size() - 2].pixels + distance_of(from.screen, to.screen);
            is_open = to.position >= line.lengthAt(i + 1) - 1e-9;
        }
        return ret;
    }

    const std::vector<Point> &points() const { return m_points; }
    double pixels() const { return m_points.back().pixels; }
    /** Get the point with a distance from the start on the screen */
    Point at(double pixels) const {
        auto next = std::ranges::upper_bound(m_points, pixels, {}, &Point::pixels);
        next = std::clamp(next, m_points.begin() + 1, m_points.end() - 1);
        const Point &a = *(next - 1), &b = *next;
        const double length = b.pixels - a.pixels;
        const double s = length > 0 ? std::clamp((pixels - a.pixels) / length, 0.0, 1.0) : 0;
        /* what is further away is smaller on the screen */
        const double t = s * a.depth / (b.depth + s * (a.depth - b.depth));
        return {
            std::lerp(a.position, b.position, t), pixels, std::lerp(a.depth, b.depth, t),
            a.screen + (b.screen - a.screen) * s};
    }

   private:
    std::vector<Point> m_points;

    static std::optional<std::array<Point, 2>> cut(
        const GroundProjection &projection, const QRectF &screen, double max_depth, const MeasuredLine &line,
        std::size_t i, double depth_a, double depth_b) {
        const double min_depth = projection.nearestDepth() * 1.01;
        double from = 0, to = 1;
        /* the depth changes evenly along the line */
        const auto limit = [&](double a, double b, double low, double high) {
            if (a == b) return a >= low && a <= high;
            const double first = (low - a) / (b - a), second = (high - a) / (b - a);
            from = std::max(from, std::min(first, second));
            to = std::min(to, std::max(first, second));
            return from < to;
        };
        if (!limit(depth_a, depth_b, min_depth, max_depth)) return std::nullopt;
        const QPointF a = line.points()[i], way = line.points()[i + 1] - a;
        const std::optional<QPointF> p = projection.toScreen(a + way * from), q = projection.toScreen(a + way * to);
        if (!p || !q) return std::nullopt;
        const double depth_p = std::lerp(depth_a, depth_b, from), depth_q = std::lerp(depth_a, depth_b, to);
        const double start = from, end = to;
        from = 0, to = 1;
        if (!limit(p->x(), q->x(), screen.left(), screen.right()) ||
            !limit(p->y(), q->y(), screen.top(), screen.bottom()))
            return std::nullopt;
        const auto point = [&](double s) {
            const double t = s * depth_p / (depth_q + s * (depth_p - depth_q));
            return Point{
                std::lerp(line.lengthAt(i), line.lengthAt(i + 1), std::lerp(start, end, t)), 0,
                std::lerp(depth_p, depth_q, t), *p + (*q - *p) * s};
        };
        return std::array{point(from), point(to)};
    }
};

/** The labels of one request */
class Selector {
   public:
    Selector(const LabelRequest &request, LabelShapes *shapes)
        : m_request(request),
          m_shapes(shapes),
          m_projection(request.camera),
          m_screen(QPointF(0, 0), request.camera.viewport),
          m_around(m_screen) {
        /* It is decided before they can be seen which pins get the space. They would push each other away on the
         * screen otherwise. */
        if (request.network) m_around.adjust(-edge, -edge, edge, edge);
        if (!request.ahead) return;
        /* something can also be under the vehicle only for a moment on its way */
        for (const double part : {0.33, 0.67, 1.0}) {
            MapCamera camera = request.camera;
            camera.center += (request.ahead->center - camera.center) * part;
            camera.yaw = std::lerp(camera.yaw, request.ahead->yaw, part);
            camera.zoom = std::lerp(camera.zoom, request.ahead->zoom, part);
            m_ahead.emplace_back(camera);
        }
    }

    LabelChoice run(const std::vector<const TileLabel *> &labels) {
        m_choice.source = m_request.source;
        m_choice.network = m_request.network;
        if (m_request.network) findLost(labels);
        for (const QRectF &obstacle : m_request.obstacles) m_space.take(obstacle);
        const std::size_t max_count = std::max(m_request.maxLabels, 0);
        const auto count = [&] { return m_choice.labels.size(); };
        /* labels would pile up at the horizon */
        const double max_depth = m_request.camera.distance() * 2.5, max_town_depth = m_request.camera.distance() * 4;
        const auto position_of = [&](const TileLabel &label) {
            std::optional<QPointF> position = m_projection.toScreen(label.coordinate);
            if (!position || !m_around.contains(*position) ||
                m_projection.depth(label.coordinate) > (is_town(label) ? max_town_depth : max_depth))
                position.reset();
            return position;
        };
        const auto box_at = [](const TileLabel &label, QPointF position, bool only_icon) {
            return label_box(label, only_icon).translated(position).adjusted(-3, -2, 3, 2);
        };
        const auto is_pin = [](const TileLabel &label) { return label.poi && !label.icon.isEmpty(); };

        const auto keep_pins = [&](std::size_t first, bool is_early) {
            std::size_t early_count = 0; /* on the screen */
            for (std::size_t i = first;
                 i < labels.size() && early_count < max_early_pins && count() + m_kept.size() < max_count; i++) {
                const TileLabel &label = *labels[i];
                if (!is_pin(label) || label.rank != PlaceRank::Important) continue;
                /* there are so many car parks that they would take all of the space */
                if (is_early ? label.type == type_poi_car_parking : label.name.isEmpty()) continue;
                const std::optional<QPointF> position = position_of(label);
                if (!position || isHidden(label, false) || !isLasting(label, *position)) continue;
                const QRectF box = box_at(label, *position, true);
                if (!fits(box)) continue;
                m_kept.emplace(&label, box);
                early_count += is_early && m_screen.contains(*position);
            }
        };
        bool has_early = false, has_all = false;

        for (std::size_t i = 0; i < labels.size() && count() < max_count; i++) {
            const TileLabel &label = *labels[i];
            const std::optional<QPointF> position = position_of(label);
            const auto lose = [&] {
                if (const LabelRequest::Shown *shown = findShown(label)) m_lost_labels.push_back(shown);
            };
            if (!position) {
                lose();
                continue;
            }
            /* The name of a street often fits somewhere else, a petrol station is only here. The other important pins
             * with a name only come before the names of other places. */
            if (!is_town(label) && !std::exchange(has_early, true)) {
                keep_pins(i, true);
                addStreets();
            }
            if (is_pin(label) && !std::exchange(has_all, true)) keep_pins(i, false);
            const bool was_kept = m_kept.erase(&label) > 0;
            if (!was_kept && count() + m_kept.size() >= max_count) continue;
            if (isHidden(label, false) || (!is_town(label) && !isLasting(label, *position))) continue;

            if (label.line) {
                const auto it = m_names.constFind(label.text);
                if (it != m_names.constEnd() && std::ranges::any_of(*it, [&](const QPointF &other) {
                        return distance_of(other, *position) < repeat_distance;
                    }))
                    continue;
            }
            const auto is_possible = [&](const QRectF &box) {
                return is_town(label) ? m_space.isFree(box) : fits(box);
            };
            bool only_icon = is_pin(label) && !label.text.isEmpty() && isHidden(label, true);
            QRectF box = box_at(label, *position, only_icon);
            if (only_icon && label.rank == PlaceRank::Minor) continue;
            if (!is_possible(box)) {
                if (only_icon || !is_pin(label) || label.text.isEmpty() || label.rank == PlaceRank::Minor) {
                    lose();
                    continue;
                }
                only_icon = true;
                box = box_at(label, *position, true);
                if (!is_possible(box)) {
                    lose();
                    continue;
                }
            }
            m_space.take(box);
            if (label.line) m_names[label.text].append(*position);
            m_choice.labels.push_back({.label = &label, .onlyIcon = only_icon, .rank = m_rank++});
        }
        if (!has_early) addStreets();
        return std::move(m_choice);
    }

   private:
    const LabelRequest &m_request;
    LabelShapes *m_shapes;
    GroundProjection m_projection;
    std::vector<GroundProjection> m_ahead; /**< Where the camera will be, if it moves */
    QRectF m_screen;
    QRectF m_around; /**< For everything that isn't along the streets */
    LabelSpace m_space;
    /** The pins of important places that wait for their turn. Only the names of towns can still hide them. */
    std::unordered_map<const TileLabel *, QRectF> m_kept;
    QHash<QString, QList<QPointF>> m_names; /**< Where the names and numbers of streets are, there can be several */
    QMultiHash<QString, const LabelRequest::Shown *> m_shown; /**< By their texts */
    std::vector<const LabelRequest::Shown *> m_lost_labels;   /**< They disappear now */
    std::vector<const LabelRequest::ShownStreet *> m_lost;    /**< The same for the streets */
    struct RoadPart {
        TurnedBox box;
        QRectF bounds;
        const NamedLine *line;
    };
    /** The roads on the screen, by their cells. The names of streets are only in it if something needs them. */
    std::unordered_map<int, std::vector<RoadPart>> m_numbered_roads, m_all_roads;
    bool m_has_roads = false;
    int m_rank = 0;
    LabelChoice m_choice;

    static bool is_town(const TileLabel &label) { return label.priority < 200; }

    bool fits(const QRectF &box) const {
        return m_space.isFree(box) &&
               std::ranges::none_of(m_kept, [&](const auto &other) { return other.second.intersects(box); });
    }
    bool fits(std::span<const TurnedBox> boxes, double margin) const {
        return std::ranges::all_of(boxes, [&](const TurnedBox &box) {
            const TurnedBox grown = box.grown(margin);
            const QRectF bounds = grown.bounds();
            return m_space.isFree(grown) && std::ranges::none_of(m_kept, [&](const auto &other) {
                       return other.second.intersects(bounds) && TurnedBox::from(other.second).intersects(grown);
                   });
        });
    }

    /** The entry of a label that is shown already, `nullptr` if it isn't */
    const LabelRequest::Shown *findShown(const TileLabel &label) const {
        const auto [begin, end] = m_shown.equal_range(label.text);
        const auto it = std::find_if(begin, end, [&](const LabelRequest::Shown *shown) {
            return is_same_place(shown->coordinate, label.coordinate, m_request.camera.resolution() * same_place);
        });
        return it == end ? nullptr : *it;
    }

    /** Find out what is shown, but isn't on the map any more */
    void findLost(const std::vector<const TileLabel *> &labels) {
        for (const LabelRequest::Shown &shown : m_request.labels) m_shown.insert(shown.text, &shown);
        std::unordered_set<const LabelRequest::Shown *> found;
        for (const TileLabel *label : labels) {
            if (const LabelRequest::Shown *shown = findShown(*label)) found.insert(shown);
        }
        for (const LabelRequest::Shown &shown : m_request.labels) {
            if (!found.contains(&shown)) m_lost_labels.push_back(&shown);
        }
    }

    /** Whether a label has just disappeared, or only its text */
    bool isHidden(const TileLabel &label, bool only_text) {
        /* what is there stays, also if it was another one with the same name that has disappeared */
        const LabelRequest::Shown *there = findShown(label);
        if (there && !(only_text && there->onlyIcon)) return false;
        bool ret = is_hidden_label(m_request.hidden, label, only_text, m_request.camera.resolution(), m_request.now);
        /* Its name disappears now from a place near by. This would look like a jump. */
        if (!ret && !label.text.isEmpty())
            ret = std::ranges::any_of(m_lost_labels, [&](const LabelRequest::Shown *shown) {
                return shown->text == label.text &&
                       (shown->isArea || is_area_name(label) ||
                        is_same_place(shown->coordinate, label.coordinate, m_request.camera.resolution() * near_place));
            });
        m_choice.isWaiting |= ret;
        return ret;
    }

    /** The same for a street, whose name may also not come back near by */
    bool isHidden(const NamedLine &line, QPointF position) {
        const auto is_near = [&](const QString &text, QPointF coordinate) {
            if (text != line.text()) return false;
            const std::optional<QPointF> other = m_projection.toScreen(coordinate);
            return other && distance_of(*other, position) < name_distance / 2;
        };
        const bool ret = std::ranges::any_of(
                             m_request.hidden,
                             [&](const LabelRequest::Hidden &hidden) {
                                 return hidden.until > m_request.now && is_near(hidden.text, hidden.coordinate);
                             }) ||
                         std::ranges::any_of(m_lost, [&](const LabelRequest::ShownStreet *shown) {
                             return is_near(shown->line->text(), shown->coordinate);
                         });
        m_choice.isWaiting |= ret;
        return ret;
    }

    /** Whether something new stays for a while. The map would be restless if it left the screen at once, or if the
     * vehicle drove over it. */
    bool isLasting(std::span<const TurnedBox> boxes, QPointF position, QPointF coordinate, const QRectF &area) {
        const bool ret = std::ranges::all_of(m_ahead, [&](const GroundProjection &projection) {
            const std::optional<QPointF> later = projection.toScreen(coordinate);
            if (!later || !area.contains(*later)) return false;
            return std::ranges::none_of(boxes, [&](const TurnedBox &box) {
                const QRectF bounds = box.bounds().translated(*later - position);
                return std::ranges::any_of(
                    m_request.obstacles, [&](const QRectF &obstacle) { return obstacle.intersects(bounds); });
            });
        });
        m_choice.isWaiting |= !ret;
        return ret;
    }
    bool isLasting(const TileLabel &label, QPointF position) {
        if (m_ahead.empty() || findShown(label)) return true;
        return isLasting(
            std::array{TurnedBox::from(label_box(label, true).translated(position))}, position, label.coordinate,
            m_around);
    }

    /** Names and numbers are at different places, although the name of a road can be like a number */
    static QList<QString> repeatKeys(const NamedLine &line) {
        if (!line.isRoadNumber()) return {line.text()};
        QList<QString> ret;
        for (const RoadShield &shield : line.shields) ret << QLatin1Char('\n') + shield.text;
        return ret;
    }
    /** Whether all that is written there is already near by */
    bool isRepeated(const NamedLine &line, QPointF position, double distance) const {
        return std::ranges::all_of(repeatKeys(line), [&](const QString &key) {
            const auto it = m_names.constFind(key);
            return it != m_names.constEnd() &&
                   std::ranges::any_of(*it, [&](QPointF other) { return distance_of(other, position) < distance; });
        });
    }

    /** Find out where the roads are that something new could be taken for a part of */
    void findRoads() {
        if (std::exchange(m_has_roads, true)) return;
        for (const NamedLine &line : m_request.network->lines) {
            if (line.street.road == RoadClass::Unknown) continue;
            for (const VisibleLine &part :
                 VisibleLine::of(m_projection, m_screen, max_street_depth(m_request.camera), line.line)) {
                const std::vector<VisibleLine::Point> &points = part.points();
                for (std::size_t i = 0; i + 1 < points.size(); i++) {
                    const QPointF way = points[i + 1].screen - points[i].screen;
                    const double length = std::hypot(way.x(), way.y());
                    if (length <= 0) continue;
                    const TurnedBox box{
                        .middle = points[i].screen + way / 2,
                        .direction = way / length,
                        .halfWidth = length / 2,
                        .halfHeight = road_margin};
                    const RoadPart road{.box = box, .bounds = box.bounds(), .line = &line};
                    for_cells(road.bounds, [&](int cell) {
                        m_all_roads[cell].push_back(road);
                        if (line.isRoadNumber()) m_numbered_roads[cell].push_back(road);
                        return true;
                    });
                }
            }
        }
    }

    /**
     * Whether something new would be read as a part of another road: a number that is as close to another road with a
     * number as to its own one, or the name of a river where a bridge goes over it.
     */
    bool isOnOtherRoad(const NamedLine &line, std::span<const TurnedBox> boxes) {
        if (!line.isRoadNumber() && line.street.road != RoadClass::Unknown) return false;
        findRoads();
        /* a part of the same road can have one more number */
        const auto is_other = [&](const NamedLine &road) {
            return std::ranges::none_of(line.shields, [&](const RoadShield &shield) {
                return std::ranges::any_of(
                    road.shields, [&](const RoadShield &other) { return other.text == shield.text; });
            });
        };
        const auto &roads = line.isRoadNumber() ? m_numbered_roads : m_all_roads;
        return std::ranges::any_of(boxes, [&](const TurnedBox &box) {
            const QRectF bounds = box.bounds();
            return !for_cells(bounds, [&](int cell) {
                const auto it = roads.find(cell);
                return it == roads.end() || std::ranges::none_of(it->second, [&](const RoadPart &road) {
                           return road.bounds.intersects(bounds) && road.box.intersects(box) && is_other(*road.line);
                       });
            });
        });
    }

    struct Entry {
        double priority;
        int shown; /**< The index of what is there already, -1 for something new */
        const NamedLine *line;
    };
    struct Limits {
        int names, numbers;
        int &of(const NamedLine &line) { return line.isRoadNumber() ? numbers : names; }
    };

    void addStreets() {
        if (!m_request.network || !m_shapes) return;
        const double area = m_screen.width() * m_screen.height();
        Limits limits{static_cast<int>(area / name_area), static_cast<int>(area / number_area)};

        const std::vector<NamedLine> &lines = m_request.network->lines;
        QMultiHash<QString, const NamedLine *> by_name;
        if (!m_request.streets.empty()) {
            for (const NamedLine &line : lines) by_name.insert(line.text(), &line);
        }
        std::vector<Entry> entries;
        entries.reserve(lines.size() + m_request.streets.size());
        for (std::size_t i = 0; i < m_request.streets.size(); i++) {
            const LabelRequest::ShownStreet &shown = m_request.streets[i];
            if (const NamedLine *line = findLine(shown, by_name))
                entries.push_back({line->street.priority - double(TileLabel::shown_bonus), static_cast<int>(i), line});
            else
                m_lost.push_back(&shown);
        }
        const std::array<QPointF, 4> ground = m_request.camera.visibleGround();
        QRectF visible(ground[0], ground[0]);
        for (const QPointF &p : ground)
            visible = QRectF(
                QPointF(std::min(visible.left(), p.x()), std::min(visible.top(), p.y())),
                QPointF(std::max(visible.right(), p.x()), std::max(visible.bottom(), p.y())));
        for (const NamedLine &line : lines) {
            /* without intersects(), which is false for lines that go exactly to the east or north */
            const QRectF &b = line.bounds;
            if (b.left() <= visible.right() && b.right() >= visible.left() && b.top() <= visible.bottom() &&
                b.bottom() >= visible.top())
                entries.push_back({double(line.street.priority), -1, &line});
        }
        std::ranges::stable_sort(entries, {}, &Entry::priority);
        for (const Entry &entry : entries) {
            if (limits.names <= 0 && limits.numbers <= 0) break;
            const bool is_full = limits.of(*entry.line) <= 0;
            if (entry.shown < 0) {
                if (!is_full) addStreet(*entry.line, limits);
            }
            else if (is_full || !keepStreet(m_request.streets[entry.shown], *entry.line, limits)) {
                m_lost.push_back(&m_request.streets[entry.shown]);
            }
        }
    }

    /** The line of something that is shown in the current tiles, `nullptr` if it isn't there any more */
    const NamedLine *findLine(
        const LabelRequest::ShownStreet &shown, const QMultiHash<QString, const NamedLine *> &by_name) const {
        const NamedLine *best = nullptr;
        /* the same street is a bit different in tiles with another zoom level */
        const double scale = std::max(m_projection.depth(shown.coordinate) / m_request.camera.distance(), 0.5);
        double best_distance = 8 * m_request.camera.resolution() * scale;
        const auto [begin, end] = by_name.equal_range(shown.line->text());
        for (auto it = begin; it != end; ++it) {
            if (!(*it)->street.isSameStreet(shown.line->street)) continue;
            const double distance = (*it)->line.nearest(shown.coordinate).distance;
            if (distance > best_distance) continue;
            best = *it;
            best_distance = distance;
        }
        return best;
    }

    void take(
        const NamedLine &line, const PlacedStreet &placed, int id, double position, bool backwards,
        std::shared_ptr<const GlyphText> text, std::shared_ptr<const ShieldGroup> shields) {
        for (const TurnedBox &box : placed.boxes) m_space.take(box);
        for (const QString &key : repeatKeys(line)) m_names[key].append(placed.middle);
        m_choice.streets.push_back(
            {.id = id,
             .line = &line,
             .position = position,
             .backwards = backwards,
             .text = std::move(text),
             .shields = std::move(shields),
             .rank = m_rank++});
    }

    /** @return Whether it can stay */
    bool keepStreet(const LabelRequest::ShownStreet &shown, const NamedLine &line, Limits &limits) {
        std::shared_ptr<const GlyphText> text = line.isRoadNumber() ? nullptr : m_shapes->name(line.street.name);
        std::shared_ptr<const ShieldGroup> shields = line.isRoadNumber() ? m_shapes->shields(line.shields) : nullptr;
        double position = line.line.nearest(shown.coordinate).position;
        /* the line can have another direction now */
        bool backwards = shown.backwards;
        const auto ahead = [](const NamedLine &l, double p) {
            const LinePoints &points = l.line.points();
            const std::size_t i = l.line.pointBefore(p);
            return points[i + 1] - points[i];
        };
        const QPointF before = ahead(*shown.line, shown.line->line.nearest(shown.coordinate).position),
                      after = ahead(line, position);
        if (QPointF::dotProduct(before, after) < 0) backwards = !backwards;
        const std::optional<PlacedStreet> placed =
            place_street(m_projection, line, position, backwards, text.get(), shields.get(), max_shown_bend);
        if (!placed || m_projection.depth(line.line.at(position)) > max_street_depth(m_request.camera) * 1.1)
            return false;
        const double distance = (line.isRoadNumber() ? number_distance : name_distance) * shown_part;
        if (!fits(placed->boxes, 1) || isRepeated(line, placed->middle, distance)) return false;
        limits.of(line)--;
        take(line, *placed, shown.id, position, backwards, std::move(text), std::move(shields));
        return true;
    }

    void addStreet(const NamedLine &line, Limits &limits) {
        std::vector<VisibleLine> parts = VisibleLine::of(
            m_projection, m_screen.adjusted(6, 6, -6, -6), max_street_depth(m_request.camera), line.line);
        if (parts.empty()) return;
        std::shared_ptr<const GlyphText> text;
        std::shared_ptr<const ShieldGroup> shields;
        double width;
        if (line.isRoadNumber()) {
            shields = m_shapes->shields(line.shields);
            /* the road has to be longer than what covers it, but it can be short at the border of the screen */
            width = shields->size.width() * 1.3;
        }
        else {
            /* the letters are only made if they fit somewhere, a name is never shorter than this */
            const double estimate = line.street.name.size() * line.street.textSize * 0.25;
            if (std::ranges::none_of(parts, [&](const VisibleLine &part) { return part.pixels() > estimate; })) return;
            text = m_shapes->name(line.street.name);
            width = text->width * GlyphText::scale(line.street.textSize) + line.street.textSize;
        }

        struct Candidate {
            double cost, position;
            bool backwards;
            PlacedStreet placed;
        };
        std::vector<Candidate> candidates;
        for (const VisibleLine &part : parts) {
            const double space = part.pixels() - width;
            if (space < 0) continue;
            constexpr int max_steps = 24;
            const double step = std::max(line.isRoadNumber() ? 40. : 32., space / max_steps);
            const int steps = static_cast<int>(space / 2 / step);
            for (int i = -steps; i <= steps; i++) {
                const VisibleLine::Point point = part.at(part.pixels() / 2 + i * step);
                const double distance = line.isRoadNumber() ? number_distance : name_distance;
                if (isRepeated(line, point.screen, distance) || isHidden(line, point.screen)) continue;
                Candidate candidate{.cost = std::abs(i) * step * 0.1, .position = point.position, .backwards = false};
                std::optional<PlacedStreet> placed = place_street(
                    m_projection, line, candidate.position, false, text.get(), shields.get(), max_new_bend);
                if (!placed) continue;
                if (text) {
                    const QPointF direction = placed->text.direction();
                    /* never upside down, and from below to above if it is upright */
                    if (direction.x() < -0.05 || (direction.x() < 0.05 && direction.y() > 0)) {
                        candidate.backwards = true;
                        placed = place_street(
                            m_projection, line, candidate.position, true, text.get(), nullptr, max_new_bend);
                        if (!placed) continue;
                    }
                    if (placed->text.bend > 100 || placed->text.corner > max_new_corner) continue;
                    candidate.cost += placed->text.bend + placed->text.sharpest * 2;
                }
                const bool is_inside = std::ranges::all_of(
                    placed->boxes, [&](const TurnedBox &box) { return m_screen.contains(box.bounds()); });
                if (!is_inside || !isLasting(placed->boxes, placed->middle, line.line.at(candidate.position), m_screen))
                    continue;
                candidate.placed = std::move(*placed);
                candidates.push_back(std::move(candidate));
            }
        }
        std::ranges::stable_sort(candidates, {}, &Candidate::cost);
        for (const Candidate &candidate : candidates) {
            if (limits.of(line) <= 0) return;
            const double distance = line.isRoadNumber() ? number_distance : name_distance;
            if (isRepeated(line, candidate.placed.middle, distance) || !fits(candidate.placed.boxes, 5) ||
                isOnOtherRoad(line, candidate.placed.boxes))
                continue;
            limits.of(line)--;
            take(line, candidate.placed, 0, candidate.position, candidate.backwards, text, shields);
        }
    }
};

/** Get the position that is so many pixels further along a line, negative ones go back */
double moved_position(const GroundProjection &projection, const MeasuredLine &line, double position, double pixels) {
    const int side = pixels < 0 ? -1 : 1;
    double left = std::abs(pixels);
    QPointF last = line.at(position);
    std::optional<QPointF> last_screen = projection.toScreen(last);
    const LinePoints &points = line.points();
    std::size_t i = line.pointBefore(position) + (side > 0 ? 1 : 0);
    while (last_screen) {
        const std::optional<QPointF> screen = projection.toScreen(points[i]);
        if (!screen) break;
        const double length = distance_of(*screen, *last_screen);
        if (length >= left && length > 0) {
            const double s = left / length, a = projection.depth(last), b = projection.depth(points[i]);
            return std::lerp(position, line.lengthAt(i), s * a / (b + s * (a - b)));
        }
        left -= length;
        position = line.lengthAt(i);
        last = points[i];
        last_screen = screen;
        if (side < 0 ? i == 0 : i + 1 == points.size()) break;
        i += side;
    }
    return position;
}

}  // namespace

LabelChoice select_labels(
    const LabelRequest &request, const std::vector<const TileLabel *> &labels, LabelShapes *shapes) {
    return Selector(request, shapes).run(labels);
}

std::optional<PlacedStreet> place_street(
    const GroundProjection &projection, const NamedLine &line, double &position, bool backwards, const GlyphText *text,
    const ShieldGroup *shields, double max_bend) {
    if (line.line.points().size() < 2) return std::nullopt;
    if (shields) {
        const std::optional<QPointF> middle = projection.toScreen(line.line.at(position));
        if (!middle) return std::nullopt;
        const QRectF box(*middle - QPointF(shields->size.width() / 2, shields->size.height() / 2), shields->size);
        return PlacedStreet{.text = {}, .middle = *middle, .boxes = {TurnedBox::from(box)}};
    }
    if (!text) return std::nullopt;
    const double size = line.street.textSize;
    std::optional<PlacedText> placed = place_text(projection, line.line, position, *text, size, backwards, max_bend);
    if (!placed) {
        /* move it if only one of the ends is too close */
        const double half = text->width * GlyphText::scale(size) / 2 + 2;
        const double first = moved_position(projection, line.line, 0, half);
        const double last = moved_position(projection, line.line, line.line.length(), -half);
        if (first > last) return std::nullopt;
        const double moved = std::clamp(position, first, last);
        if (moved == position) return std::nullopt;
        placed = place_text(projection, line.line, moved, *text, size, backwards, max_bend);
        if (!placed) return std::nullopt;
        position = moved;
    }
    const std::optional<QPointF> middle = projection.toScreen(line.line.at(position));
    if (!middle) return std::nullopt;
    std::vector<TurnedBox> boxes = placed->boxes;
    return PlacedStreet{.text = std::move(*placed), .middle = *middle, .boxes = std::move(boxes)};
}
