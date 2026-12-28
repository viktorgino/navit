#pragma once

#include <QStringList>
#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <vector>

#include "renderer3d/label_overlay_controller.h"

/**
 * @brief Looks at the labels of each picture like somebody who drives: nothing may overlap, and nothing may flicker
 *
 * The time is the one of the test.
 */
class LabelWatcher {
   public:
    /** Something that comes back sooner has flickered, in seconds */
    static constexpr double pause = 1;

    /** Names of parks and the like. Each tile has them at another place, they must not jump from one to the other. */
    QStringList areas;

    /** Has to be called for each picture */
    void look(const LabelOverlayController &labels, double now) {
        const MapCamera &camera = labels.camera()->camera();
        std::vector<Label> current;
        const StreetLabels &streets = labels.streets();
        checkLives(streets, now);
        for (const StreetLabels::Shown &shown : streets.shown()) {
            if (shown.opacity <= 0) continue;
            current.push_back({"street " + shown.line->text(), shown.coordinate, shown.placed.boxes});
            if (shown.text && shown.placed.text.direction().x() < -0.18)
                report(now, shown.line->text() + " is upside down");
            if (shown.placed.text.sharpest > max_shown_bend) report(now, shown.line->text() + " bends too much");
        }
        street_count += static_cast<int>(current.size());
        for (int row = 0; row < labels.count(); row++) {
            const auto value = [&](int role) { return labels.data(labels.index(row), role); };
            const QPointF position(
                value(LabelOverlayController::XRole).toDouble(), value(LabelOverlayController::YRole).toDouble());
            const std::optional<QPointF> coordinate = camera.screenToGround(position);
            if (!coordinate) continue;
            const QString text = value(LabelOverlayController::TextRole).toString();
            const QString icon = value(LabelOverlayController::IconRole).toString();
            /* what is outside of the screen can come back with the map, but nobody sees whether it overlaps */
            std::vector<TurnedBox> box;
            if (labels.boxOf(row).intersects(QRectF(QPointF(0, 0), camera.viewport)))
                box.push_back(TurnedBox::from(labels.boxOf(row)));
            if (!icon.isEmpty()) current.push_back({"icon " + icon, *coordinate, box, row});
            if (!text.isEmpty()) current.push_back({"text " + text, *coordinate, box, row});
        }
        checkSpace(current, now);
        checkTime(camera, current, now);
        pictures++;
        most = std::max(most, streets.count() + labels.count());
    }

    QStringList errors;
    int pictures = 0;
    int street_count = 0; /**< In all pictures together */
    int most = 0;
    int ended = 0; /**< Names and numbers along the streets that have appeared and disappeared again */
    int brief = 0; /**< The ones of them that were there for less than a second */

   private:
    struct Label {
        QString key;
        QPointF coordinate;
        std::vector<TurnedBox> boxes;
        int row = -1;
    };
    struct Gone {
        QString key;
        QPointF coordinate;
        double time;
    };
    std::vector<Label> m_last;
    std::vector<Gone> m_gone;
    std::map<int, double> m_since; /**< When a street got its name, negative if it was there at the beginning */

    void report(double now, const QString &text) { errors << QString("%1 s: %2").arg(now, 0, 'f', 3).arg(text); }

    void checkLives(const StreetLabels &streets, double now) {
        std::map<int, double> current;
        for (const StreetLabels::Shown &shown : streets.shown()) {
            const auto it = m_since.find(shown.id);
            if (!shown.leaving) current[shown.id] = it != m_since.end() ? it->second : pictures ? now : -1;
        }
        for (const auto &[id, since] : m_since) {
            if (since < 0 || current.contains(id)) continue;
            ended++;
            brief += now - since < 1;
        }
        m_since = std::move(current);
    }

    void checkSpace(const std::vector<Label> &labels, double now) {
        for (std::size_t i = 0; i < labels.size(); i++) {
            for (std::size_t j = i + 1; j < labels.size(); j++) {
                if (labels[i].row >= 0 && labels[i].row == labels[j].row) continue;
                const bool overlap = std::ranges::any_of(labels[i].boxes, [&](const TurnedBox &a) {
                    return std::ranges::any_of(
                        labels[j].boxes, [&](const TurnedBox &b) { return a.grown(-0.05).intersects(b.grown(-0.05)); });
                });
                if (overlap) report(now, labels[i].key + " is above " + labels[j].key);
            }
        }
    }

    void checkTime(const MapCamera &camera, const std::vector<Label> &labels, double now) {
        /* in the pixels in the middle of the view */
        const auto distance = [&](QPointF a, QPointF b) {
            return std::hypot(a.x() - b.x(), a.y() - b.y()) / camera.resolution();
        };
        const auto find = [&](const std::vector<Label> &list, const Label &wanted, double tolerance) {
            return std::ranges::any_of(list, [&](const Label &label) {
                return label.key == wanted.key && distance(label.coordinate, wanted.coordinate) <= tolerance;
            });
        };
        for (const Label &label : m_last) {
            if (!find(labels, label, 40)) m_gone.push_back({label.key, label.coordinate, now});
        }
        std::erase_if(m_gone, [&](const Gone &gone) { return now - gone.time >= pause; });
        for (const Label &label : labels) {
            if (find(m_last, label, 40)) continue;
            for (const Gone &gone : m_gone) {
                /* there can be two car parks side by side, but only one street with the name */
                const bool is_area = label.row >= 0 && areas.contains(label.key.sliced(5));
                const double tolerance = is_area ? 1e9 : label.key.startsWith("icon ") ? 6 : 100;
                if (gone.key != label.key || distance(gone.coordinate, label.coordinate) > tolerance) continue;
                report(now, QString("%1 is back after %2 s").arg(label.key).arg(now - gone.time, 0, 'f', 2));
            }
        }
        m_last = labels;
    }
};
