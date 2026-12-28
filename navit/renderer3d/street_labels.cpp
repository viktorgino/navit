#include "street_labels.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <utility>

/** A name turns around when it is upside down by more than the sine of 10 degrees. It would go back and forth in a
 * street that goes straight up otherwise. */
static constexpr double turn_reserve = 0.174;

/** A name moves by so many pixels at most if its street is shorter in other tiles. It disappears if it had to jump. */
static constexpr double max_step = 10;

void StreetLabels::addTo(LabelRequest &request) const {
    request.streets.clear();
    for (const Shown &shown : m_shown) {
        if (shown.leaving) continue;
        request.streets.push_back(
            {.id = shown.id,
             .network = shown.network,
             .line = shown.line,
             .coordinate = shown.coordinate,
             .backwards = shown.backwards});
    }
    request.hidden = m_hidden;
}

void StreetLabels::hide(const TileLabel &label, bool only_text, double now) {
    m_hidden.push_back(
        {.text = label.text,
         .icon = label.icon,
         .coordinate = label.coordinate,
         .onlyText = only_text,
         .isArea = is_area_name(label),
         .until = now + pause});
}

void StreetLabels::leave(Shown &shown, double now) {
    if (shown.leaving) return;
    shown.leaving = true;
    /* the time begins when it can't be seen any more */
    if (shown.opacity > 0)
        m_hidden.push_back(
            {.text = shown.line->text(),
             .icon = {},
             .coordinate = shown.coordinate,
             .until = now + disappearing + pause});
}

void StreetLabels::clear() {
    m_shown.clear();
    m_hidden.clear();
}

bool StreetLabels::place(const GroundProjection &projection, const MapCamera &camera, Shown &shown) const {
    std::optional<PlacedStreet> placed = place_street(
        projection, *shown.line, shown.position, shown.backwards, shown.text.get(), shown.shields.get(),
        max_shown_bend);
    if (placed && shown.text && placed->text.direction().x() < -turn_reserve) {
        shown.backwards = !shown.backwards;
        placed = place_street(
            projection, *shown.line, shown.position, shown.backwards, shown.text.get(), nullptr, max_shown_bend);
    }
    if (!placed) return false;
    const QPointF coordinate = shown.line->line.at(shown.position);
    if (!shown.placed.boxes.empty()) {
        /* it can move a bit if there isn't enough of the street any more, but it doesn't jump */
        const std::optional<QPointF> before = projection.toScreen(shown.coordinate);
        const QPointF way = placed->middle - before.value_or(placed->middle);
        if (std::hypot(way.x(), way.y()) > max_step) return false;
    }
    shown.coordinate = coordinate;
    if (projection.depth(shown.coordinate) > max_street_depth(camera) * 1.15) return false;
    shown.placed = std::move(*placed);
    /* it is of no use any more once all of it is outside */
    const QRectF screen(QPointF(0, 0), camera.viewport);
    return std::ranges::any_of(
        shown.placed.boxes, [&](const TurnedBox &box) { return box.bounds().intersects(screen); });
}

bool StreetLabels::apply(
    const LabelChoice &choice, const MapCamera &camera, const std::vector<Other> &others,
    const std::vector<QRectF> &obstacles, double now) {
    const GroundProjection projection(camera);
    std::vector<Shown> added;
    std::vector<int> kept;
    for (const LabelChoice::Street &street : choice.streets) {
        Shown *shown = nullptr;
        if (street.id) {
            const auto it = std::ranges::find(m_shown, street.id, &Shown::id);
            /* it has disappeared while this was chosen */
            if (it == m_shown.end() || it->leaving) continue;
            shown = &*it;
            kept.push_back(street.id);
        }
        else {
            shown = &added.emplace_back();
            shown->id = ++m_last_id;
            shown->backwards = street.backwards;
            shown->color = street.line->street.color;
            shown->halo = street.line->street.halo;
        }
        /* the street can be in other tiles now, but the name stays where it is */
        shown->backwards = street.backwards;
        shown->network = choice.network;
        shown->line = street.line;
        shown->position = street.id ? street.line->line.nearest(shown->coordinate).position : street.position;
        shown->text = street.text;
        shown->shields = street.shields;
        shown->rank = street.rank;
    }
    for (Shown &shown : m_shown) {
        if (!std::ranges::count(kept, shown.id)) leave(shown, now);
    }

    /* the camera has moved a bit, there may be no space for the new ones any more */
    LabelSpace space;
    for (const QRectF &obstacle : obstacles) space.take(obstacle);
    for (const Other &other : others) space.take(other.box);
    for (Shown &shown : m_shown) {
        if (!place(projection, camera, shown)) {
            /* it goes now, so that the same name isn't added again near by in this picture */
            leave(shown, now - disappearing);
            shown.opacity = 0;
            continue;
        }
        for (const TurnedBox &box : shown.placed.boxes) space.take(box);
    }
    bool is_complete = true;
    for (Shown &shown : added) {
        if (!place(projection, camera, shown) || !space.areFree(shown.placed.boxes)) {
            is_complete = false;
            continue;
        }
        /* the same name may have disappeared while this was chosen */
        const bool is_hidden = std::ranges::any_of(m_hidden, [&](const LabelRequest::Hidden &hidden) {
            return hidden.until > now && hidden.text == shown.line->text() &&
                   is_same_place(hidden.coordinate, shown.coordinate, camera.resolution() * near_place * 1.5);
        });
        if (is_hidden) {
            is_complete = false;
            continue;
        }
        for (const TurnedBox &box : shown.placed.boxes) space.take(box);
        m_shown.push_back(std::move(shown));
    }
    return is_complete;
}

std::vector<std::size_t> StreetLabels::update(
    const MapCamera &camera, const std::vector<Other> &others, const std::vector<QRectF> &obstacles, double now) {
    const double seconds = std::clamp(now - std::exchange(m_last_time, now), 0.0, 0.1);
    std::erase_if(m_hidden, [&](const LabelRequest::Hidden &hidden) { return hidden.until <= now; });

    const GroundProjection projection(camera);
    std::vector<bool> gone(m_shown.size());
    for (std::size_t i = 0; i < m_shown.size(); i++) {
        Shown &shown = m_shown[i];
        shown.opacity =
            shown.leaving ? shown.opacity - seconds / disappearing : std::min(shown.opacity + seconds / appearing, 1.0);
        gone[i] = shown.opacity <= 0 && shown.leaving;
        if (!gone[i] && !place(projection, camera, shown)) gone[i] = true;
    }

    /* the most important ones keep their places */
    struct Item {
        int rank;
        std::size_t index; /**< The streets are behind the others */
    };
    std::vector<Item> items;
    /* what is outside of the screen isn't in the way, everything behind the camera would be at the same place */
    const QRectF screen(QPointF(0, 0), camera.viewport);
    for (std::size_t i = 0; i < others.size(); i++) {
        if (others[i].box.intersects(screen)) items.push_back({others[i].rank, i});
    }
    for (std::size_t i = 0; i < m_shown.size(); i++) {
        if (gone[i]) continue;
        items.push_back({m_shown[i].leaving ? std::numeric_limits<int>::max() : m_shown[i].rank, others.size() + i});
    }
    std::ranges::stable_sort(items, {}, &Item::rank);
    std::vector<std::size_t> hidden;
    LabelSpace space;
    for (const QRectF &obstacle : obstacles) space.take(obstacle);
    for (const Item &item : items) {
        if (item.index < others.size()) {
            const QRectF &box = others[item.index].box;
            if (space.isFree(box))
                space.take(box);
            else
                hidden.push_back(item.index);
            continue;
        }
        const std::size_t index = item.index - others.size();
        const std::vector<TurnedBox> &boxes = m_shown[index].placed.boxes;
        if (space.areFree(boxes)) {
            for (const TurnedBox &box : boxes) space.take(box);
        }
        else {
            gone[index] = true;
        }
    }
    std::size_t index = 0;
    std::erase_if(m_shown, [&](Shown &shown) {
        if (!gone[index++]) return false;
        leave(shown, now - disappearing);
        return true;
    });
    /* it was in the order of the ranks */
    std::ranges::sort(hidden);
    return hidden;
}

void StreetLabels::beginFade() {
    for (Shown &shown : m_shown) {
        shown.color = shown.line->street.color;
        shown.halo = shown.line->street.halo;
    }
}

bool StreetLabels::isChanging() const {
    return std::ranges::any_of(m_shown, [](const Shown &shown) { return shown.leaving || shown.opacity < 1; });
}

namespace {

/** Collects the rectangles of a picture */
class MeshWriter {
   public:
    explicit MeshWriter(const GlyphAtlas &atlas) : m_atlas(atlas) {}

    /**
     * Add a letter or a shape
     *
     * @param origin Where the origin of the field is, before the rectangle is turned around `middle`
     * @param scale Pixels of the screen for one of the field
     * @param edge How much larger it is drawn, in pixels
     */
    void add(
        const GlyphField &field, QPointF middle, QPointF direction, QPointF origin, double scale, double edge,
        const QColor &color, double opacity) {
        const QRect place = m_atlas.place(field);
        if (place.isEmpty() || opacity <= 0) return;
        /* from the middle of the first pixel to the middle of the last one, so that nothing beside it is seen */
        const QPointF corner = origin + (field.corner + QPointF(0.5, 0.5)) * scale;
        const QSizeF size(QSizeF(field.width - 1, field.height - 1) * scale);
        const QSize texture = m_atlas.size();
        LabelMesh::Vertex vertex{
            .color =
                {quint8(color.red()), quint8(color.green()), quint8(color.blue()),
                 quint8(std::lround(color.alpha() * std::min(opacity, 1.0)))},
            .scale = static_cast<float>(GlyphField::reach * scale),
            .edge = static_cast<float>(edge)};
        for (const auto &[right, below] : {std::pair(0, 0), {1, 0}, {0, 1}, {1, 1}}) {
            const double x = corner.x() + right * size.width(), y = corner.y() + below * size.height();
            vertex.x = static_cast<float>(middle.x() + x * direction.x() - y * direction.y());
            vertex.y = static_cast<float>(middle.y() + x * direction.y() + y * direction.x());
            vertex.u = static_cast<float>((place.x() + 0.5 + right * (place.width() - 1)) / texture.width());
            vertex.v = static_cast<float>((place.y() + 0.5 + below * (place.height() - 1)) / texture.height());
            m_vertices.append(reinterpret_cast<const char *>(&vertex), sizeof(vertex));
        }
        m_count++;
    }

    void append(const MeshWriter &other) {
        m_vertices += other.m_vertices;
        m_count += other.m_count;
    }
    LabelMesh take() { return {.vertices = std::move(m_vertices), .rectangles = m_count, .glyphs = m_atlas.content()}; }

   private:
    const GlyphAtlas &m_atlas;
    QByteArray m_vertices;
    int m_count = 0;
};

QColor mix(const QColor &from, const QColor &to, double part) {
    if (part >= 1 || from == to) return to;
    const auto channel = [&](int a, int b) { return static_cast<int>(std::lround(std::lerp(a, b, part))); };
    return QColor(
        channel(from.red(), to.red()), channel(from.green(), to.green()), channel(from.blue(), to.blue()),
        channel(from.alpha(), to.alpha()));
}

}  // namespace

LabelMesh StreetLabels::mesh(double fade, double night) {
    m_atlas.beginPicture();
    std::vector<const Shown *> complete;
    for (const Shown &shown : m_shown) {
        bool has_all = true;
        const auto add = [&](const std::shared_ptr<const GlyphField> &field) {
            if (field) has_all = has_all && m_atlas.add(field);
        };
        if (shown.text) {
            for (const GlyphText::Glyph &glyph : shown.text->glyphs) add(glyph.field);
        }
        if (shown.shields) {
            for (const ShieldGroup::Shield &shield : shown.shields->shields) {
                add(shield.shape);
                add(shield.top);
                for (const GlyphText::Glyph &glyph : shield.text->glyphs) add(glyph.field);
            }
        }
        /* a name without some of its letters would be wrong */
        if (has_all) complete.push_back(&shown);
    }

    /* the outlines of all letters are below all letters, they reach into the space of the next one */
    MeshWriter below(m_atlas), above(m_atlas);
    const auto dimmed = [&](const QColor &color) {
        return mix(color, mix(color, QColor(0x18, 0x1c, 0x22), 0.28), night);
    };
    for (const Shown *shown : complete) {
        if (shown->text) {
            const GlyphText &text = *shown->text;
            const double size = shown->line->street.textSize, scale = GlyphText::scale(size);
            const QColor color = mix(shown->color, shown->line->street.color, fade),
                         halo = mix(shown->halo, shown->line->street.halo, fade);
            for (const GlyphText::Glyph &glyph : text.glyphs) {
                const PlacedText::Cluster &cluster = shown->placed.text.clusters[glyph.cluster];
                const GlyphText::Cluster &letter = text.clusters[glyph.cluster];
                const QPointF origin(
                    (glyph.x - letter.left - letter.width / 2) * scale, (glyph.y + text.middle) * scale);
                below.add(*glyph.field, cluster.middle, cluster.direction, origin, scale, 1.7, halo, shown->opacity);
                above.add(*glyph.field, cluster.middle, cluster.direction, origin, scale, 0.1, color, shown->opacity);
            }
        }
        if (shown->shields) {
            constexpr double scale = ShieldGroup::text_size / GlyphField::em;
            constexpr double outside = ShieldGroup::border + ShieldGroup::edge;
            const QPointF middle = shown->placed.middle, direction(1, 0);
            double left = -shown->shields->size.width() / 2;
            for (const ShieldGroup::Shield &shield : shown->shields->shields) {
                left += outside;
                const QPointF corner(left, -shield.size.height() / 2);
                const QColor dark = mix(QColor(0x40, 0x46, 0x4e, 0xb0), QColor(0, 0, 0, 0xb0), night);
                below.add(*shield.shape, middle, direction, corner, scale, outside, dark, shown->opacity);
                below.add(
                    *shield.shape, middle, direction, corner, scale, ShieldGroup::border, dimmed(shield.style.border),
                    shown->opacity);
                below.add(
                    *shield.shape, middle, direction, corner, scale, 0, dimmed(shield.style.background),
                    shown->opacity);
                if (shield.top)
                    below.add(
                        *shield.top, middle, direction, corner, scale, 0, dimmed(shield.style.top), shown->opacity);
                const GlyphText &text = *shield.text;
                const QPointF start(
                    left + (shield.size.width() - text.width * scale) / 2,
                    text.middle * scale + shield_text_offset(shield.style.shape) * shield.size.height());
                for (const GlyphText::Glyph &glyph : text.glyphs)
                    above.add(
                        *glyph.field, middle, direction, start + QPointF(glyph.x, glyph.y) * scale, scale, 0.1,
                        dimmed(shield.style.text), shown->opacity);
                left += shield.size.width() + outside + ShieldGroup::gap;
            }
        }
    }
    below.append(above);
    return below.take();
}
