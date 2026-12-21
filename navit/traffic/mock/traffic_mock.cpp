#include "traffic_mock.h"

#include <chrono>
#include <algorithm>
#include <cmath>
#include <optional>
#include <string>

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QTimer>

#include "core/coordinates.h"
#include "core/logging.h"
#include "runtime_paths.h"

namespace {

std::chrono::milliseconds to_milliseconds(double seconds) {
    return std::chrono::milliseconds(std::llround(std::max(seconds, 0.0) * 1000));
}

/** @return Nothing and a message in `error` if the event isn't valid */
std::optional<TrafficMock::Event> parse_event(const QJsonObject &json, QString *error) {
    using Direction = TrafficLocation::Direction;

    TrafficMock::Event ret;
    TrafficEvent &event = ret.event;
    event.id = json["id"].toString();
    if (event.id.isEmpty()) {
        *error = QStringLiteral("it has no id");
        return std::nullopt;
    }

    for (const QJsonValue &value : json["line"].toArray()) {
        const std::string text = value.toString().toStdString();
        const std::optional<ParsedCoordinate> coordinate = parse_coordinate(text);
        if (!coordinate) {
            *error = QStringLiteral("%1 is not a coordinate").arg(QString::fromStdString(text));
            return std::nullopt;
        }
        event.location.line.push_back(coordinate->geo);
    }
    if (event.location.line.empty()) {
        *error = QStringLiteral("it has no line");
        return std::nullopt;
    }

    static const QMap<QString, Direction> directions{
        {"forward", Direction::Forward}, {"backward", Direction::Backward}, {"both", Direction::Both}};
    const QString direction = json["direction"].toString("forward");
    if (!directions.contains(direction)) {
        *error = QStringLiteral("unknown direction %1").arg(direction);
        return std::nullopt;
    }
    event.location.direction = directions[direction];

    static const QMap<QString, TrafficSeverity> severities{
        {"unknown", TrafficSeverity::Unknown},
        {"minor", TrafficSeverity::Minor},
        {"moderate", TrafficSeverity::Moderate},
        {"major", TrafficSeverity::Major},
        {"severe", TrafficSeverity::Severe}};
    const QString severity = json["severity"].toString("unknown");
    if (!severities.contains(severity)) {
        *error = QStringLiteral("unknown severity %1").arg(severity);
        return std::nullopt;
    }
    event.severity = severities[severity];

    event.delaySeconds = json["delay"].toInt();
    event.maxspeed = json["maxspeed"].toInt();
    event.closed = json["closed"].toBool();
    event.description = json["description"].toString();
    ret.startAfter = json["start_after"].toDouble();
    ret.expiresIn = json["expires_in"].toDouble();
    return ret;
}

}  // namespace

std::unique_ptr<NavitTrafficProvider> TrafficMockFactory::create(const QString &data) {
    QFile file(NavitPaths::resolveConfigFile(data));
    if (data.isEmpty() || !file.open(QIODevice::ReadOnly)) {
        qCWarning(lcTraffic) << "Can't open the file with traffic events" << data << ":" << file.errorString();
        return nullptr;
    }
    QJsonParseError json_error;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &json_error);
    if (!document.isObject()) {
        qCWarning(lcTraffic) << "Can't read" << file.fileName() << ":" << json_error.errorString();
        return nullptr;
    }

    std::vector<TrafficMock::Event> events;
    const QJsonArray list = document["events"].toArray();
    for (const QJsonValue &value : list) {
        QString error;
        if (std::optional<TrafficMock::Event> event = parse_event(value.toObject(), &error))
            events.push_back(std::move(*event));
        else
            qCWarning(lcTraffic) << "Skipping an event of" << file.fileName() << ":" << error;
    }
    return std::make_unique<TrafficMock>(std::move(events));
}

bool TrafficMock::start(Deliver deliver) {
    m_timers = std::make_unique<QObject>();
    for (const Event &event : m_events) {
        QTimer::singleShot(to_milliseconds(event.startAfter), m_timers.get(), [event, deliver] {
            TrafficUpdate update{.events = {event.event}, .cancelled = {}};
            if (event.expiresIn > 0)
                update.events.front().expiry =
                    QDateTime::currentDateTimeUtc().addDuration(to_milliseconds(event.expiresIn));
            deliver(std::move(update));
        });
    }
    return true;
}
