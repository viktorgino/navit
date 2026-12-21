#pragma once

#include <QtPlugin>

#include "navit_wrapper.h"

struct attr;
struct callback_list;
struct traffic_methods;
struct traffic_priv;

/** Implemented by the plugins that receive traffic information, see PluginRegistry */
class NavitTrafficFactory {
   public:
    virtual ~NavitTrafficFactory() = default;
    /**
     * @brief Create a source of traffic messages
     *
     * @param meth Receives the functions of the source, see traffic.h
     * @return The private data of the source, `nullptr` on failure
     */
    virtual struct traffic_priv *create(
        NavitHandle navit, struct traffic_methods *meth, struct attr **attrs, struct callback_list *cbl) = 0;
};
#define NavitTrafficFactory_iid "navit.NavitTrafficFactory"
Q_DECLARE_INTERFACE(NavitTrafficFactory, NavitTrafficFactory_iid)
