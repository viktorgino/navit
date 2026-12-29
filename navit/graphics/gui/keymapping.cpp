#include "keymapping.h"

#include <optional>
#include <utility>

#include <QMetaEnum>
#include <QStringList>

#include "core/logging.h"

using enum KeyAction;

/** The names in navit.json */
static constexpr std::pair<const char *, KeyAction> action_names[] = {
    {"none", None},     {"turnLeft", TurnLeft}, {"turnRight", TurnRight}, {"press", Press},
    {"up", Up},         {"down", Down},         {"left", Left},           {"right", Right},
    {"back", Back},     {"menu", Menu},         {"search", Search},       {"place", Place},
    {"zoomIn", ZoomIn}, {"zoomOut", ZoomOut},   {"pageUp", PageUp},       {"pageDown", PageDown},
};

/** The keys of a keyboard, and the ones of cars and remote controls. The volume belongs to the radio. */
static constexpr std::pair<Qt::Key, KeyAction> usual_keys[] = {
    {Qt::Key_Up, Up},
    {Qt::Key_Down, Down},
    {Qt::Key_Left, Left},
    {Qt::Key_Right, Right},
    {Qt::Key_Return, Press},
    {Qt::Key_Enter, Press},
    {Qt::Key_Select, Press},
    {Qt::Key_Space, Press},
    {Qt::Key_Escape, Back},
    {Qt::Key_Back, Back},
    {Qt::Key_Cancel, Back},
    {Qt::Key_Tab, TurnRight},
    {Qt::Key_Backtab, TurnLeft},
    {Qt::Key_Menu, Menu},
    {Qt::Key_Search, Search},
    {Qt::Key_Info, Place},
    {Qt::Key_Plus, ZoomIn},
    {Qt::Key_Minus, ZoomOut},
    {Qt::Key_ZoomIn, ZoomIn},
    {Qt::Key_ZoomOut, ZoomOut},
    {Qt::Key_PageUp, PageUp},
    {Qt::Key_PageDown, PageDown},
};

static std::optional<KeyAction> find_action(const QString &name) {
    for (const auto &[text, action] : action_names) {
        if (name.compare(QLatin1StringView(text), Qt::CaseInsensitive) == 0) return action;
    }
    return std::nullopt;
}

KeyMapping::KeyMapping(const NavitKeysConfig &config) {
    for (const auto &[key, action] : usual_keys) m_actions[key] = action;

    const QMetaEnum keys = QMetaEnum::fromType<Qt::Key>();
    for (auto i = config.actions.begin(); i != config.actions.end(); ++i) {
        bool is_key = false;
        const int key = keys.keyToValue(("Key_" + i.key()).toUtf8(), &is_key);
        const std::optional<KeyAction> action = find_action(i.value());
        if (!is_key) {
            qCWarning(lcGui) << "keys: There is no key with the name" << i.key();
            continue;
        }
        if (!action) {
            QStringList names;
            for (const auto &[text, other] : action_names) names << QLatin1StringView(text);
            qCWarning(lcGui).noquote()
                << QStringLiteral("keys: \"%1\" can't do \"%2\", only: %3").arg(i.key(), i.value(), names.join(", "));
            continue;
        }
        m_actions[key] = *action;
        if (*action != None) m_own_keys << key;
    }

    m_wheel_turns = config.wheel == "turn";
    if (!m_wheel_turns && config.wheel != "auto")
        qCWarning(lcGui) << "keys: wheel has to be auto or turn, not" << config.wheel << "- using auto";
}
