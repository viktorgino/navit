#include "keynavigator.h"

#include <algorithm>
#include <array>
#include <cmath>

#include <QGuiApplication>
#include <QMouseEvent>
#include <QStyleHints>
#include <QWheelEvent>

/** In milliseconds. What has appeared by itself doesn't get a press that was meant for something else, see the
 * MouseAreas with the name "settling" for touches. */
static constexpr int settling_time = 400;
/** In milliseconds. What appears later than this after a press isn't what the user is waiting for. */
static constexpr int own_action_time = 1500;
/** In milliseconds, how often the items are searched again while something changes */
static constexpr int check_interval = 100;
/** In milliseconds. A button can be disabled for a moment, the frame stays there for this time. */
static constexpr int lost_time = 250;

static bool is_text_field(const QQuickItem *item) { return item && item->inherits("QQuickTextInput"); }
static bool is_list(const QQuickItem *item) { return item && item->inherits("QQuickFlickable"); }

static bool is_settling(const QElapsedTimer &since) { return since.isValid() && since.elapsed() < settling_time; }

/**
 * What an item says about itself: "primary" is what most people want, "leaves" only leaves a page (see
 * ThemeButton.qml), and "deliberate" is only for somebody who turns to it himself
 */
static bool has_flag(const QQuickItem *item, const char *name) {
    return item->parentItem() && item->parentItem()->property(name).toBool();
}

static bool is_inside(const QQuickItem *item, const QObject *parent) {
    for (; item; item = item->parentItem()) {
        if (item == parent) return true;
    }
    return false;
}

/** @return The part of an item that isn't cut off by others, in the window */
static QRectF visible_rect(const QQuickItem *item) {
    QRectF ret = item->mapRectToScene(QRectF(QPointF(), item->size()));
    for (const QQuickItem *parent = item; parent; parent = parent->parentItem()) {
        if (parent->clip()) ret &= parent->mapRectToScene(QRectF(QPointF(), parent->size()));
    }
    return item->window() ? ret & QRectF(QPointF(), item->window()->size()) : ret;
}

/** In the order in which they are drawn */
static QList<QQuickItem *> drawn_children(const QQuickItem *item) {
    QList<QQuickItem *> ret = item->childItems();
    std::ranges::stable_sort(ret, {}, &QQuickItem::z);
    return ret;
}

/** @return Whether an item is drawn after another one */
static bool is_above(QQuickItem *item, QQuickItem *other) {
    const auto path = [](QQuickItem *from) {
        QList<QQuickItem *> ret;
        for (; from; from = from->parentItem()) ret.prepend(from);
        return ret;
    };
    const QList<QQuickItem *> first = path(item), second = path(other);
    for (qsizetype i = 0; i < first.size() && i < second.size(); i++) {
        if (first[i] == second[i]) continue;
        if (i == 0) return false; /* another window */
        const QList<QQuickItem *> children = drawn_children(first[i - 1]);
        return children.indexOf(first[i]) > children.indexOf(second[i]);
    }
    return first.size() > second.size();
}

static QList<KeyScope *> &scopes() {
    static QList<KeyScope *> ret;
    return ret;
}

KeyScope::KeyScope(QObject *parent) : QObject(parent) { scopes() << this; }

KeyScope::~KeyScope() { scopes().removeOne(this); }

const QList<KeyScope *> &KeyScope::all() { return scopes(); }

bool KeyScope::isOpen() const { return m_active && area() && area()->isVisible() && area()->isEnabled(); }

KeyNavigator::KeyNavigator(QObject *parent) : QObject(parent) {
    m_hold.setSingleShot(true);
    connect(&m_hold, &QTimer::timeout, this, [this] {
        /* a question can have appeared since then */
        if (topContext()) return;
        m_used.start();
        emit placeRequested();
    });
    m_check.setSingleShot(true);
    m_check.setInterval(check_interval);
    connect(&m_check, &QTimer::timeout, this, [this] {
        if (m_is_used) update();
    });
}

void KeyNavigator::setNavit(NavitController *navit) {
    if (m_navit == navit) return;
    m_navit = navit;
    m_mapping = KeyMapping(navit ? navit->getNavit().getKeys() : NavitKeysConfig());
    emit navitChanged();
}

void KeyNavigator::setWindow(QQuickWindow *window) {
    if (m_window == window) return;
    if (m_window) {
        m_window->removeEventFilter(this);
        disconnect(m_window, nullptr, this, nullptr);
    }
    m_window = window;
    if (window) {
        window->installEventFilter(this);
        connect(window, &QQuickWindow::afterAnimating, this, &KeyNavigator::follow);
    }
    emit windowChanged();
}

void KeyNavigator::setUsed(bool used) {
    if (used == m_is_used) return;
    m_is_used = used;
    if (used) m_is_mouse_moved = false;
    showFrame();
    emit usedChanged();
}

void KeyNavigator::setPanning(bool panning) {
    if (panning == m_is_panning) return;
    m_is_panning = panning;
    emit panningChanged();
}

/** The field that gets the letters now */
QQuickItem *KeyNavigator::textField() const {
    QQuickItem *item = m_window ? m_window->activeFocusItem() : nullptr;
    return is_text_field(item) && item->isEnabled() && item->isVisible() ? item : nullptr;
}

/** @return The topmost KeyScope or the item of a popup, null if there is only the map */
QObject *KeyNavigator::topContext() const {
    if (!m_window) return nullptr;
    for (const QQuickItem *overlay : m_window->contentItem()->childItems()) {
        if (!overlay->isVisible() || !overlay->inherits("QQuickOverlay")) continue;
        const QList<QQuickItem *> popups = drawn_children(overlay);
        for (auto popup = popups.rbegin(); popup != popups.rend(); ++popup) {
            if ((*popup)->isVisible() && (*popup)->inherits("QQuickPopupItem")) return *popup;
        }
    }
    KeyScope *ret = nullptr;
    for (KeyScope *scope : KeyScope::all()) {
        if (!scope->isOpen() || scope->area()->window() != m_window) continue;
        if (!ret || is_above(scope->area(), ret->area())) ret = scope;
    }
    return ret;
}

/**
 * Find everything that a finger could touch now
 *
 * The covers that swallow touches for a moment are ignored here, but not by the press that follows: that is a touch.
 */
void KeyNavigator::scan() {
    m_targets.clear();
    if (!m_window) return;
    visit(m_window->contentItem(), QRectF(QPointF(), m_window->size()), nullptr, nullptr);
    /* a list can only have the focus if there is nothing else in it */
    std::erase_if(m_targets, [this](const Target &target) {
        if (target.isCovered) return true;
        if (target.item != target.list) return false;
        if (target.item == m_item) return false;
        const bool can_move = canScroll(target.list, 1) || canScroll(target.list, -1);
        return !can_move || std::ranges::any_of(m_targets, [&](const Target &other) {
            return other.list == target.list && other.item != target.item && !other.isCovered;
        });
    });
    sortTargets();
}

/** What was found before is below this */
void KeyNavigator::cover(const QRectF &rect) {
    for (Target &target : m_targets) {
        if (!rect.contains(target.point)) continue;
        /* there can be a button on a row */
        const QPointF points[] = {
            target.rect.center(),
            {target.rect.x() + target.rect.width() / 5, target.rect.center().y()},
            {target.rect.x() + target.rect.width() * 4 / 5, target.rect.center().y()}};
        const auto *free = std::ranges::find_if_not(points, [&](const QPointF &point) { return rect.contains(point); });
        if (free == std::end(points))
            target.isCovered = true;
        else
            target.point = *free;
    }
}

void KeyNavigator::visit(QQuickItem *item, const QRectF &clip, QObject *context, QQuickItem *list) {
    if (!item->isVisible() || !item->isEnabled() || item->opacity() < 0.01) return;
    const QRectF all = item->mapRectToScene(QRectF(QPointF(), item->size()));
    const QRectF inside = item->clip() ? clip & all : clip;
    if (item->inherits("QQuickPopupItem")) {
        context = item;
    }
    else {
        for (KeyScope *scope : KeyScope::all()) {
            if (scope->area() == item && scope->isOpen()) context = scope;
        }
    }

    const QList<QQuickItem *> children = drawn_children(item);
    const auto first = std::ranges::find_if(children, [](const QQuickItem *child) { return child->z() >= 0; });
    for (auto child = children.begin(); child != first; ++child) visit(*child, inside, context, list);

    const QRectF rect = all & inside;
    const auto add = [&] {
        /* Nobody sees the rest of it. In a list it is scrolled as soon as it has the focus. */
        const bool is_enough = list
                                   ? rect.width() > 2 && rect.height() > 2
                                   : rect.width() * rect.height() > 0.6 * all.width() * all.height() && !rect.isEmpty();
        cover(rect);
        if (is_enough) m_targets.push_back({item, list, context, rect, rect.center(), false});
    };
    if (item->inherits("QQuickMouseArea")) {
        /* see Blocker.qml */
        const QVariant momentary = item->property("momentary");
        if (momentary.isValid()) {
            if (!momentary.toBool()) cover(rect);
        }
        else if (item->property("acceptedButtons").toInt() & Qt::LeftButton) {
            add();
        }
    }
    else if (item->inherits("QQuickAbstractButton") || is_text_field(item) || item->property("isKey").toBool()) {
        add();
    }
    else if (item->inherits("QQuickMultiPointTouchArea") || item->inherits("QQuickOverlay")) {
        cover(rect);
    }
    else if (is_list(item) && item->property("interactive").toBool()) {
        list = item;
        add();
    }

    for (auto child = first; child != children.end(); ++child) visit(*child, inside, context, list);
}

/**
 * First what belongs to the topmost scope, and then the rest. Both in the direction in which one reads, and then
 * downwards. The keys of KeyPad.qml are always from the left to the right.
 */
void KeyNavigator::sortTargets() {
    const QObject *top = topContext();
    const auto rest = std::ranges::stable_partition(m_targets, [&](const Target &it) { return it.context == top; });
    const bool is_right_to_left = QGuiApplication::layoutDirection() == Qt::RightToLeft;
    const auto is_before = [&](const Target &a, const Target &b) {
        if (is_right_to_left && !a.item->property("isKey").toBool()) return a.rect.right() > b.rect.right();
        return a.rect.left() < b.rect.left();
    };
    const auto sort = [&](auto begin, auto end) {
        std::stable_sort(begin, end, [](const Target &a, const Target &b) { return a.rect.top() < b.rect.top(); });
        while (begin != end) {
            const double middle = begin->rect.center().y();
            const auto next = std::find_if(begin, end, [&](const Target &it) { return it.rect.top() >= middle; });
            std::stable_sort(begin, next, is_before);
            begin = next;
        }
    };
    sort(m_targets.begin(), rest.begin());
    sort(rest.begin(), m_targets.end());
}

const KeyNavigator::Target *KeyNavigator::find(const QQuickItem *item) const {
    const auto it = std::ranges::find(m_targets, item, &Target::item);
    return item && it != m_targets.end() ? &*it : nullptr;
}

QList<QQuickItem *> KeyNavigator::reachable() {
    scan();
    QList<QQuickItem *> ret;
    for (const Target &target : m_targets) ret << target.item;
    return ret;
}

/** Look at what is there now, and find another item if the last one is gone */
void KeyNavigator::update() {
    m_check.stop();
    m_checked.start();
    QObject *context = topContext();
    const auto *scope = qobject_cast<const KeyScope *>(context);
    const QVariant page = scope ? scope->page() : QVariant();
    /* the menu begins at its first entry again */
    std::erase_if(m_places, [](const Place &place) {
        const auto *owner = qobject_cast<const KeyScope *>(place.context);
        return !owner || (place.page.canConvert<QObject *>() && !place.page_item) ||
               (!owner->isOpen() && !owner->remembers());
    });
    if (context != m_context || page != m_page) {
        const bool is_expected = m_used.isValid() && m_used.elapsed() < own_action_time;
        if (context && !is_expected) m_opened.start();
        m_context = context;
        m_page = page;
        m_page_item = page.value<QObject *>();
        m_item = nullptr;
        m_is_provisional = false;
        m_lost.invalidate();
        m_returned.invalidate();
        if (context) {
            setPanning(false);
            scan();
            if (!recall()) focusFirst();
        }
    }
    else if (context) {
        scan();
        if (const Target *target = find(m_item)) {
            m_lost.invalidate();
            m_rect = target->rect;
            if (m_is_provisional) focusFirst();
        }
        else if (m_returned.isValid()) {
            returnToPlace();
        }
        else if (m_is_provisional || (!m_item && m_rect.isNull())) {
            focusFirst(); /* there was nothing yet that the user has chosen */
        }
        else if (!m_lost.isValid()) {
            m_lost.start();
            m_check.start();
        }
        else if (m_lost.elapsed() < lost_time) {
            m_check.start();
        }
        else {
            /* the next press can still be meant for the last one */
            m_replaced.start();
            focusNearest();
        }
    }
    showFrame();
}

/** With each picture. Nothing happens here as long as nothing changes. */
void KeyNavigator::follow() {
    if (!m_is_used) return;
    showFrame();
    if (m_checked.isValid() && m_checked.elapsed() < check_interval) {
        if (!m_check.isActive()) m_check.start();
    }
    else {
        update();
    }
}

void KeyNavigator::showFrame() {
    QRectF frame;
    double radius = 0;
    if (m_is_used && m_context && m_item && m_item->isVisible()) {
        frame = visible_rect(m_item);
        radius = m_item->property("radius").toDouble();
        const QQuickItem *parent = m_item->parentItem();
        if (parent && parent->size() == m_item->size())
            radius = std::max(radius, parent->property("radius").toDouble());
    }
    if (frame == m_frame && radius == m_radius) return;
    m_frame = frame;
    m_radius = radius;
    emit frameChanged();
}

void KeyNavigator::remember() {
    if (!m_is_used || !qobject_cast<KeyScope *>(m_context)) return;
    const auto place = std::ranges::find_if(
        m_places, [this](const Place &it) { return it.context == m_context && it.page == m_page; });
    Place &ret = place == m_places.end() ? m_places.emplace_back() : *place;
    ret.context = m_context;
    ret.page = m_page;
    ret.page_item = m_page_item;
    ret.item = m_item;
    ret.rect = m_rect;
}

/** @return Whether the page was already there, and has something with the focus again */
bool KeyNavigator::recall() {
    const auto place = std::ranges::find_if(
        m_places, [this](const Place &it) { return it.context == m_context && it.page == m_page; });
    if (place == m_places.end()) return false;
    m_rect = place->rect;
    m_last_item = place->item;
    m_returned.start();
    returnToPlace();
    return true;
}

/** The page can still be on its way */
void KeyNavigator::returnToPlace() {
    if (const Target *target = find(m_last_item)) {
        focus(*target);
    }
    else if (m_last_item && m_returned.elapsed() < own_action_time / 2) {
        m_check.start();
    }
    else {
        m_replaced.start();
        focusNearest();
        m_returned.invalidate();
    }
}

/** The first useful item of the page: what most people want to do here, or the first one that doesn't leave it again */
void KeyNavigator::focusFirst() {
    const auto *scope = qobject_cast<const KeyScope *>(m_context);
    const QObject *page = m_page_item;
    const Target *best = nullptr;
    int best_rank = -1;
    for (const Target &target : m_targets) {
        if (target.context != m_context) continue;
        int rank = has_flag(target.item, "leaves") ? 1 : 2;
        if (!page || is_inside(target.item, page)) rank += 2;
        if (is_text_field(target.item)) rank = std::max(rank, 3);
        if (has_flag(target.item, "primary")) rank = 5;
        if (scope && target.item == scope->first()) rank = 6;
        if (has_flag(target.item, "deliberate")) rank = 0;
        if (rank <= best_rank) continue;
        best_rank = rank;
        best = &target;
    }
    /* the results of a search can come later, and a drawer can still be on its way */
    m_is_provisional = best_rank < (scope && scope->first() ? 6 : 4);
    if (best && best->item != m_item) focus(*best, m_is_provisional);
    if (!best) m_rect = QRectF();
}

void KeyNavigator::focusNearest() {
    const Target *best = nullptr;
    double best_distance = INFINITY;
    for (const Target &target : m_targets) {
        /* the user stays in the same drawer, and in the same column */
        const QPointF way = target.rect.center() - m_rect.center();
        const double distance = std::hypot(way.x() * 0.5, way.y()) + (target.context == m_context ? 0 : 1e6) +
                                (has_flag(target.item, "deliberate") ? 1e5 : 0);
        if (distance >= best_distance) continue;
        best_distance = distance;
        best = &target;
    }
    m_lost.invalidate();
    if (best)
        focus(*best);
    else
        m_item = nullptr;
}

/** Give an item the focus, all of it gets visible */
void KeyNavigator::focus(const Target &target, bool is_provisional) {
    QQuickItem *item = target.item;
    QQuickItem *list = target.list;
    m_item = item;
    m_rect = target.rect;
    m_is_provisional = is_provisional;
    m_lost.invalidate();
    m_returned.invalidate();
    if (list && list != item) {
        const QRectF inside = item->mapRectToItem(list, QRectF(QPointF(), item->size()));
        /* a part of the next one is visible, so that everybody sees that there is more */
        const double peek = std::min(inside.height() * 0.4, std::max(0., list->height() - inside.height()) / 2);
        if (inside.top() < peek && inside.height() <= list->height())
            scroll(list, inside.top() - peek);
        else if (inside.bottom() > list->height() - peek && inside.height() <= list->height())
            scroll(list, inside.bottom() - list->height() + peek);
        /* the list may not need the item any more */
        if (m_item) m_rect = visible_rect(m_item);
    }
    if (!is_provisional) remember();
    showFrame();
}

/** @param direction -1 for up, 1 for down */
bool KeyNavigator::canScroll(const QQuickItem *list, int direction) {
    return list && list->property("interactive").toBool() &&
           list->property("contentHeight").toDouble() > list->height() + 1 &&
           !list->property(direction > 0 ? "atYEnd" : "atYBeginning").toBool();
}

/** @return Whether the list has moved. More rows are loaded if it has some. */
bool KeyNavigator::scroll(QQuickItem *list, double distance) {
    QMetaObject::invokeMethod(list, "cancelFlick");
    const double before = list->property("contentY").toDouble(), origin = list->property("originY").toDouble();
    const double end = origin + std::max(0., list->property("contentHeight").toDouble() - list->height());
    const double wanted = std::clamp(before + distance, std::min(origin, end), std::max(origin, end));
    if (std::abs(wanted - before) < 0.5) return false;
    list->setProperty("contentY", wanted);
    return true;
}

/**
 * Scroll a list until something else in it can have the focus
 *
 * There can be more texts in it than fit on the screen, so it stops before one of them was never visible. The list
 * itself has the focus then.
 *
 * @return false if it is at its end
 */
bool KeyNavigator::reveal(QQuickItem *list, int direction) {
    const bool from_item = m_item && m_item != list;
    const auto middle = [list](const QQuickItem *item) {
        return list->property("contentY").toDouble() +
               item->mapRectToItem(list, QRectF(QPointF(), item->size())).center().y();
    };
    const double from =
        from_item ? middle(m_item) : list->property("contentY").toDouble() + (direction > 0 ? list->height() : 0);
    const double step = std::max(8., std::min(list->height() / 4, from_item ? m_rect.height() : INFINITY));
    double moved = 0;
    const QPointer<QQuickItem> guard(list);
    while (moved < list->height() * 0.6 && scroll(list, direction * step)) {
        moved += step;
        scan();
        if (!guard) return false;
        const Target *best = nullptr;
        for (const Target &target : m_targets) {
            if (target.list != list || target.item == list) continue;
            const double distance = (middle(target.item) - from) * direction;
            if (distance < 2) continue;
            const double best_distance = best ? (middle(best->item) - from) * direction : INFINITY;
            /* the last one in a row if the knob is turned to the left */
            if (distance < best_distance || (direction < 0 && distance == best_distance)) best = &target;
        }
        if (!best) continue;
        focus(*best);
        return true;
    }
    if (moved == 0) return false;
    focus({list, list, m_context, visible_rect(list), {}, false});
    return true;
}

/** One step of the knob */
void KeyNavigator::turn(int direction) {
    const auto current = std::ranges::find(m_targets, m_item.data(), &Target::item);
    QQuickItem *list = current != m_targets.end() ? current->list : is_list(m_item) ? m_item.data() : nullptr;
    qsizetype next;
    if (current != m_targets.end()) {
        next = current - m_targets.begin() + direction;
        /* everything that is in the list itself, it can have some buttons again */
        while (m_item == list && next >= 0 && next < qsizetype(m_targets.size()) && m_targets[next].list == list)
            next += direction;
    }
    else {
        /* it is gone, so this is the one that is there now or the one before it */
        const auto after = std::ranges::find_if(m_targets, [this](const Target &target) {
            return target.context == m_context && target.rect.center().y() >= m_rect.center().y();
        });
        next = std::max<qsizetype>(0, after - m_targets.begin() - (direction < 0 || after == m_targets.end() ? 1 : 0));
    }
    const bool is_there = next >= 0 && next < qsizetype(m_targets.size());
    if (list && !(is_there && m_targets[next].list == list) && canScroll(list, direction) && reveal(list, direction))
        return;
    if (is_there) focus(m_targets[next]);
}

/** Somebody who turns quickly wants to be further down in a long list */
void KeyNavigator::turnFast(int direction, bool repeated) {
    const bool is_quick = m_turned.isValid() && m_turned.elapsed() < 80;
    m_fast = is_quick || repeated ? m_fast + 1 : 0;
    m_turned.start();
    turn(direction);
    const Target *target = find(m_item);
    const QQuickItem *list = target ? target->list : nullptr;
    if (!list || list->property("contentHeight").toDouble() < list->height() * 4) return;
    for (int i = 0; i < std::min((m_fast - 4) / 4, 4); i++) {
        scan();
        const Target *now = find(m_item);
        if (!now || now->list != list || (!canScroll(list, direction))) return;
        turn(direction);
    }
}

/** @return Whether there is something in this direction */
bool KeyNavigator::move(KeyAction direction) {
    const bool is_vertical = direction == KeyAction::Up || direction == KeyAction::Down;
    const int sign = direction == KeyAction::Down || direction == KeyAction::Right ? 1 : -1;
    const Target *current = find(m_item);
    QQuickItem *list = current ? current->list : nullptr;
    const auto closest = [&](QQuickItem *only) {
        const Target *best = nullptr;
        double best_distance = INFINITY;
        for (const Target &target : m_targets) {
            if (target.item == m_item || (only && target.list != only)) continue;
            const QRectF &to = target.rect;
            const auto span = [](const QRectF &rect, bool vertical) {
                return vertical ? std::pair(rect.top(), rect.bottom()) : std::pair(rect.left(), rect.right());
            };
            const auto [begin, end] = span(to, is_vertical);
            const auto [from_begin, from_end] = span(m_rect, is_vertical);
            const double way = sign * ((begin + end) - (from_begin + from_end)) / 2;
            if (way < 4) continue;
            const auto [side_begin, side_end] = span(to, !is_vertical);
            const auto [from_side_begin, from_side_end] = span(m_rect, !is_vertical);
            const double beside = std::max({0., side_begin - from_side_end, from_side_begin - side_end});
            /* what is to the right is in the same row, the ones above and below can touch it */
            const double shared = std::min(side_end, from_side_end) - std::max(side_begin, from_side_begin);
            if (!is_vertical && shared < 0.3 * std::min(side_end - side_begin, from_side_end - from_side_begin))
                continue;
            const double gap = std::max(0., sign > 0 ? begin - from_end : from_begin - end);
            const double shift = std::abs((side_begin + side_end) - (from_side_begin + from_side_end)) / 2;
            const double distance = gap + 3 * beside + shift / 4 + (target.context == m_context ? 0 : 50);
            if (distance >= best_distance) continue;
            best_distance = distance;
            best = &target;
        }
        return best;
    };
    if (is_vertical && list && list != m_item) {
        if (const Target *inside = closest(list)) {
            focus(*inside);
            return true;
        }
    }
    if (is_vertical && list && canScroll(list, sign) && reveal(list, sign)) return true;
    if (const Target *other = closest(nullptr)) {
        focus(*other);
        return true;
    }
    return false;
}

void KeyNavigator::turnPage(int direction) {
    const Target *current = find(m_item);
    QQuickItem *list = current ? current->list : nullptr;
    if (!list) {
        const auto first = std::ranges::find_if(
            m_targets, [this](const Target &target) { return target.list && target.context == m_context; });
        if (first == m_targets.end()) return;
        list = first->list;
        m_rect = first->rect;
    }
    if (!scroll(list, direction * list->height() * 0.9)) {
        /* the last one of the list, or the first one */
        m_rect = visible_rect(list);
        direction > 0 ? m_rect.setTop(m_rect.bottom()) : m_rect.setBottom(m_rect.top());
    }
    scan();
    std::erase_if(m_targets, [&](const Target &target) { return target.list != list; });
    focusNearest();
}

void KeyNavigator::sendMouse(QEvent::Type type, const QPointF &point, Qt::MouseButton button) {
    if (!m_window) return;
    const Qt::MouseButtons buttons = type == QEvent::MouseButtonPress ? button : Qt::NoButton;
    /* not marked as synthesized, MultiPointTouchArea ignores that */
    QMouseEvent event(type, point, point, m_window->mapToGlobal(point), button, buttons, Qt::NoModifier);
    QCoreApplication::sendEvent(m_window, &event);
}

/** A press is the same as one with a finger, so a long one opens the menu of a row */
void KeyNavigator::press() {
    if (m_pressed || m_is_map_pressed) return;
    if (!m_context) {
        m_is_map_pressed = true;
        m_hold.start(QGuiApplication::styleHints()->mousePressAndHoldInterval());
        return;
    }
    if (is_settling(m_opened) || is_settling(m_replaced)) return;
    const Target *target = find(m_item);
    if (!target || target->item == target->list) return;
    m_pressed = target->point;
    sendMouse(QEvent::MouseButtonPress, target->point, Qt::LeftButton);
}

void KeyNavigator::release() {
    m_pressed_key = 0;
    if (m_is_map_pressed) {
        m_is_map_pressed = false;
        if (!m_hold.isActive()) return;
        m_hold.stop();
        m_used.start();
        /* a question can have appeared since then */
        if (!topContext()) emit mapPressed();
        return;
    }
    if (!m_pressed) return;
    const QPointF point = *m_pressed;
    m_pressed.reset();
    const QPointer<QQuickItem> item = m_item;
    sendMouse(QEvent::MouseButtonRelease, point, Qt::LeftButton);
    m_used.start();
    /* the letters are for the end of the text, and not for where the frame was touched */
    if (is_text_field(item)) item->setProperty("cursorPosition", item->property("length"));
    if (m_is_used) update();
}

void KeyNavigator::back() {
    setPanning(false);
    if (m_context && m_context->inherits("QQuickPopupItem")) {
        if (QObject *popup = m_context->parent(); popup && popup->inherits("QQuickPopup"))
            QMetaObject::invokeMethod(popup, "close");
    }
    else if (const auto *scope = qobject_cast<const KeyScope *>(m_context)) {
        emit const_cast<KeyScope *>(scope)->backRequested();
    }
    else {
        emit backRequested();
    }
    update();
}

void KeyNavigator::runOnMap(KeyAction action, bool repeated) {
    using enum KeyAction;
    switch (action) {
        case TurnRight:
        case PageUp:
            emit zoomRequested(1);
            break;
        case TurnLeft:
        case PageDown:
            emit zoomRequested(-1);
            break;
        case Up:
        case Down:
        case Left:
        case Right:
            /* a key that is held repeats faster than anybody can look */
            if (repeated && m_moved.isValid() && m_moved.elapsed() < 90) break;
            m_moved.start();
            emit panRequested(int(action == Right) - int(action == Left), int(action == Down) - int(action == Up));
            setPanning(true);
            break;
        default:
            break;
    }
}

void KeyNavigator::run(KeyAction action, bool repeated) {
    using enum KeyAction;
    const bool was_used = m_is_used;
    QQuickItem *field = was_used ? nullptr : textField();
    const QObject *context = m_context;
    const QVariant page = m_page;
    if (!was_used) m_lost.invalidate();
    if (m_is_typing) emit typingEnded();
    m_is_typing = false;
    setUsed(true);
    update();
    emit keyUsed();
    switch (action) {
        case Back:
            /* Nobody has read a question that has just appeared. Without a frame nothing is known about that. */
            if (repeated || (was_used && m_context && is_settling(m_opened))) return;
            m_used.start();
            back();
            return;
        case Menu:
            if (repeated) return;
            m_used.start();
            if (const Target *target = find(m_item);
                target && m_context && (target->item->property("acceptedButtons").toInt() & Qt::RightButton)) {
                sendMouse(QEvent::MouseButtonPress, target->point, Qt::RightButton);
                sendMouse(QEvent::MouseButtonRelease, target->point, Qt::RightButton);
            }
            else {
                emit menuRequested();
            }
            return;
        case Search:
            if (repeated) return;
            m_used.start();
            emit searchRequested();
            return;
        case Place:
            if (repeated || m_context) return;
            m_used.start();
            emit placeRequested();
            return;
        case ZoomIn:
        case ZoomOut:
            emit zoomRequested(action == ZoomIn ? 1 : -1);
            return;
        case Press:
            if (repeated) return;
            break;
        default:
            break;
    }
    if (!m_context) {
        if (action == Press)
            press();
        else
            runOnMap(action, repeated);
        return;
    }
    if (!was_used) {
        /* the first key only shows where the focus is, unless somebody has just typed */
        const Target *target = context == m_context && page == m_page ? find(field) : nullptr;
        if (!target) return;
        focus(*target);
        scan();
    }
    const auto *scope = qobject_cast<const KeyScope *>(m_context);
    if (action != Press) m_replaced.invalidate(); /* the user chooses the next one himself */
    switch (action) {
        case Press:
            press();
            break;
        case TurnLeft:
        case TurnRight:
            turnFast(action == TurnRight ? 1 : -1, repeated);
            break;
        case PageUp:
        case PageDown:
            turnPage(action == PageDown ? 1 : -1);
            break;
        default:
            if (!move(action) && scope && scope->movesMap()) runOnMap(action, repeated);
    }
}

/** @return Whether nobody else gets the key */
bool KeyNavigator::pressKey(QKeyEvent *event) {
    if (event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) return false;
    const KeyAction action = m_mapping.action(event->key());
    const QString text = event->text();
    const bool is_own = m_mapping.isOwn(event->key());
    if (textField()) {
        const QQuickItem *item = current();
        /* the space is also a press, and a knob can be a keyboard that sends some letters */
        const bool is_press = action == KeyAction::Press && item && !is_text_field(item);
        const bool is_text = !text.isEmpty() && text.front().isPrint() && !is_own && !is_press;
        const bool is_editing =
            QList{Qt::Key_Backspace, Qt::Key_Delete, Qt::Key_Home, Qt::Key_End}.contains(event->key()) &&
            !(is_own && m_is_used);
        /* these are for the field as long as somebody types */
        const bool is_for_field =
            !m_is_used && QList{Qt::Key_Return, Qt::Key_Enter, Qt::Key_Left, Qt::Key_Right}.contains(event->key());
        if (is_text || is_editing || is_for_field) {
            setUsed(false);
            m_is_typing = true;
            return false;
        }
    }
    else if (!is_own && !text.isEmpty() && text.front().isLetterOrNumber()) {
        /* a keyboard was connected, or somebody looks for something without touching the field before */
        m_used.start();
        update();
        if (!m_context) {
            emit typed();
        }
        else {
            for (const Target &target : m_targets) {
                if (target.context != m_context || !is_text_field(target.item)) continue;
                const QPointF point = target.point;
                sendMouse(QEvent::MouseButtonPress, point, Qt::LeftButton);
                sendMouse(QEvent::MouseButtonRelease, point, Qt::LeftButton);
                break;
            }
        }
        QQuickItem *field = textField();
        if (!field) return false;
        field->setProperty("cursorPosition", field->property("length"));
        setUsed(false);
        m_is_typing = true;
        return false;
    }
    if (action == KeyAction::None) return false;
    if (action == KeyAction::Press && !event->isAutoRepeat()) m_pressed_key = event->key();
    run(action, event->isAutoRepeat());
    return true;
}

bool KeyNavigator::eventFilter(QObject *watched, QEvent *event) {
    /* the own ones, and the ones of OnScreenKeyboard */
    if (!event->spontaneous()) return QObject::eventFilter(watched, event);
    switch (event->type()) {
        case QEvent::KeyPress:
            return pressKey(static_cast<QKeyEvent *>(event));
        case QEvent::KeyRelease: {
            const auto *key = static_cast<const QKeyEvent *>(event);
            if (key->key() != m_pressed_key || m_pressed_key == 0) break;
            if (!key->isAutoRepeat()) release();
            return true;
        }
        case QEvent::FocusOut:
            m_hold.stop();
            release();
            break;
        case QEvent::MouseMove:
            m_is_mouse_moved = true;
            break;
        case QEvent::TouchBegin:
        case QEvent::MouseButtonPress:
            setUsed(false);
            setPanning(false);
            m_is_typing = false;
            break;
        case QEvent::Wheel: {
            const auto *wheel = static_cast<const QWheelEvent *>(event);
            const bool is_knob = m_mapping.wheelTurns() || (m_is_used && m_context && !m_is_mouse_moved);
            if (!is_knob) break;
            m_wheel += wheel->angleDelta().y() != 0 ? wheel->angleDelta().y() : wheel->angleDelta().x();
            for (; std::abs(m_wheel) >= 120; m_wheel -= m_wheel > 0 ? 120 : -120)
                run(m_wheel < 0 ? KeyAction::TurnRight : KeyAction::TurnLeft, false);
            return true;
        }
        default:
            break;
    }
    return QObject::eventFilter(watched, event);
}
