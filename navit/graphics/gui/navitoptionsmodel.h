#pragma once

#include <algorithm>

#include <QAbstractListModel>
#include <QPointer>
#include <QtQml/qqmlregistration.h>

#include "navitcontroller.h"

/**
 * @brief The base of the models for menus with options that can be active
 *
 * They always show the current state of the core. "action" is what MenuDrawer.qml does with an entry, like in its other
 * menus.
 */
class NavitOptionsModel : public QAbstractListModel {
    Q_OBJECT
    QML_ANONYMOUS
    Q_PROPERTY(NavitController *navit READ navit WRITE setNavit NOTIFY navitChanged)
    /** Whether exactly one of the options is active */
    Q_PROPERTY(bool exclusive READ isExclusive CONSTANT)
    /** How many of the options are active */
    Q_PROPERTY(int activeCount READ activeCount NOTIFY activeCountChanged)

   public:
    enum OptionRoles { NameRole = Qt::UserRole + 1, ActionRole, ImageUrlRole, ActiveRole };

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QHash<int, QByteArray> roleNames() const override;
    QVariant data(const QModelIndex &index, int role) const override;

    NavitController *navit() const { return m_navit; }
    void setNavit(NavitController *navit);
    bool isExclusive() const { return m_exclusive; }
    int activeCount() const { return static_cast<int>(std::ranges::count(m_options, true, &Option::active)); }

    /** Use this option, or change whether it is active if they aren't exclusive */
    Q_INVOKABLE void select(int row);

   signals:
    void navitChanged();
    void activeCountChanged();

   protected:
    struct Option {
        QString name;
        bool active = false;
        bool operator==(const Option &) const = default;
    };

    NavitOptionsModel(bool exclusive, QObject *parent) : QAbstractListModel(parent), m_exclusive(exclusive) {}

    /** Call update() each time the options change */
    virtual void connectSignals(const NavitSignals &signal) = 0;
    virtual QList<Option> read(NavitInterface &navit) = 0;
    virtual void apply(NavitInterface &navit, int row, const Option &option) = 0;
    void update();

   private:
    const bool m_exclusive;
    QPointer<NavitController> m_navit;
    QList<Option> m_options;
};

class NavitLayoutsModel : public NavitOptionsModel {
    Q_OBJECT
    QML_ELEMENT

   public:
    explicit NavitLayoutsModel(QObject *parent = nullptr) : NavitOptionsModel(true, parent) {}

    /**
     * @brief Put the active layout, its pair for day or night and the ones that were used before at the top
     *
     * A driver only sees the first ones, see GlanceList.qml. Call this before the list is shown: it isn't done when
     * another layout is used, because the entries would move under a finger at sunset.
     */
    Q_INVOKABLE void sort();

   protected:
    void connectSignals(const NavitSignals &signal) override;
    QList<Option> read(NavitInterface &navit) override;
    void apply(NavitInterface &navit, int row, const Option &option) override;

   private:
    QStringList m_used;  /**< The last one is the first */
    QStringList m_order; /**< All of them as they are shown */

    QStringList order(NavitInterface &navit) const;
};

/** @brief The layers of the current layout */
class NavitLayersModel : public NavitOptionsModel {
    Q_OBJECT
    QML_ELEMENT

   public:
    explicit NavitLayersModel(QObject *parent = nullptr) : NavitOptionsModel(false, parent) {}

   protected:
    void connectSignals(const NavitSignals &signal) override;
    QList<Option> read(NavitInterface &navit) override;
    void apply(NavitInterface &navit, int row, const Option &option) override;
};

class NavitMapsModel : public NavitOptionsModel {
    Q_OBJECT
    QML_ELEMENT

   public:
    explicit NavitMapsModel(QObject *parent = nullptr) : NavitOptionsModel(false, parent) {}

   protected:
    void connectSignals(const NavitSignals &signal) override;
    QList<Option> read(NavitInterface &navit) override;
    void apply(NavitInterface &navit, int row, const Option &option) override;

   private:
    MapCollection m_maps;
};

class NavitVehicleProfilesModel : public NavitOptionsModel {
    Q_OBJECT
    QML_ELEMENT

   public:
    explicit NavitVehicleProfilesModel(QObject *parent = nullptr) : NavitOptionsModel(true, parent) {}

   protected:
    void connectSignals(const NavitSignals &signal) override;
    QList<Option> read(NavitInterface &navit) override;
    void apply(NavitInterface &navit, int row, const Option &option) override;
};

/**
 * @brief The kinds of streets that a route should avoid. They are in the order of #all_road_kinds.
 *
 * What none of the maps knows isn't there, see PackageRouting::knownKinds(). It is still an option of the driver, for
 * the next map.
 */
class NavitRouteOptionsModel : public NavitOptionsModel {
    Q_OBJECT
    QML_ELEMENT

   public:
    explicit NavitRouteOptionsModel(QObject *parent = nullptr) : NavitOptionsModel(false, parent) {}

   protected:
    void connectSignals(const NavitSignals &signal) override;
    QList<Option> read(NavitInterface &navit) override;
    void apply(NavitInterface &navit, int row, const Option &option) override;

   private:
    QList<RoadKind> m_kinds; /**< Of the rows */

    static QString name(RoadKind kind);
};

/** @brief Where the position comes from */
class NavitVehiclesModel : public NavitOptionsModel {
    Q_OBJECT
    QML_ELEMENT

   public:
    explicit NavitVehiclesModel(QObject *parent = nullptr) : NavitOptionsModel(true, parent) {}

   protected:
    void connectSignals(const NavitSignals &signal) override;
    QList<Option> read(NavitInterface &navit) override;
    void apply(NavitInterface &navit, int row, const Option &option) override;
};
