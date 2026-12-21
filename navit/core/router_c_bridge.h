#pragma once

#include <QObject>

#include "core/router.h"

extern "C" {
#include "callback.h"
#include "map.h"
#include "route.h"
}

/**
 * @brief Lightweight C adapter exposing a C++ Router to legacy navigation.c until Chunk 6.4
 *
 * Not added to any mapset and never used for map rendering.
 */
struct route {
    Router *router = nullptr;
    struct callback_list *cbl = nullptr;
    struct map *route_map = nullptr;
    struct map *graph_map = nullptr;
    QMetaObject::Connection statusConn;

    explicit route(Router *r);
    ~route();
};
