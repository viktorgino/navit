#pragma once

#include <QtPlugin>

struct attr;
struct callback_list;
struct map_methods;
struct map_priv;

/** Implemented by the plugins that read maps, see PluginRegistry */
class NavitMapFactory {
   public:
    virtual ~NavitMapFactory() = default;
    /**
     * @brief Open a map
     *
     * @param meth Receives the functions of the map, see map.h
     * @param attrs Attributes of the map, attr_data is its location
     * @param cbl Callbacks to call when the map changes
     * @return The private data of the map, `nullptr` if it can't be opened
     */
    virtual struct map_priv *create(struct map_methods *meth, struct attr **attrs, struct callback_list *cbl) = 0;
};
#define NavitMapFactory_iid "navit.NavitMapFactory"
Q_DECLARE_INTERFACE(NavitMapFactory, NavitMapFactory_iid)
