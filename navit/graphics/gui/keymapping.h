#pragma once

#include <QHash>
#include <QSet>
#include <QString>

#include "config_loader_navit.h"

/** What can be done with a key or a knob, see KeyNavigator */
enum class KeyAction {
    None,
    TurnLeft,
    TurnRight,
    Press,
    Up,
    Down,
    Left,
    Right,
    Back,
    Menu,
    Search,
    Place,
    ZoomIn,
    ZoomOut,
    PageUp,
    PageDown,
};

/** The keys that Navit uses, from the defaults and "keys" of navit.json */
class KeyMapping {
   public:
    /** What is wrong is ignored, with one line in the log for each entry */
    explicit KeyMapping(const NavitKeysConfig &config = {});

    /** @param key One of Qt::Key */
    KeyAction action(int key) const { return m_actions.value(key, KeyAction::None); }
    /** Whether navit.json has an action for it. Such a key is never typed, also if it is one with a letter. */
    bool isOwn(int key) const { return m_own_keys.contains(key); }
    /** The wheel of a mouse always turns, and not only while keys are used */
    bool wheelTurns() const { return m_wheel_turns; }

   private:
    QHash<int, KeyAction> m_actions;
    QSet<int> m_own_keys;
    bool m_wheel_turns = false;
};
