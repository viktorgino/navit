#pragma once

#include <optional>

#include <QObject>

#include "navit_core_export.h"

/** @brief Whether a download may cost the user something */
class NAVIT_CORE_EXPORT NetworkWatcher : public QObject {
    Q_OBJECT

   public:
    using QObject::QObject;

    /** @brief Begin to watch, by the thread it belongs to. isCostly() is known then, or never. */
    virtual void start() {}
    /** @return Whether the device uses mobile data now, or a network with a limit. Nothing if the system doesn't tell
     * what kind of network it is. */
    std::optional<bool> isCostly() const { return m_is_costly; }

   signals:
    void changed();

   protected:
    void setCostly(std::optional<bool> is_costly);

   private:
    std::optional<bool> m_is_costly;
};

/** @brief Asks the system. Not every one tells it, Windows only if Qt was built with MSVC. */
class NAVIT_CORE_EXPORT SystemNetwork : public NetworkWatcher {
    Q_OBJECT

   public:
    using NetworkWatcher::NetworkWatcher;
    void start() override;

   private:
    void read();
};
