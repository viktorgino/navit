#pragma once

#include <QString>

class BookmarksStore;

/**
 * @brief Add the places that older versions have saved in bookmark.txt, destination.txt and center.txt
 *
 * The folders of the bookmarks are lost. The files aren't changed. Needs the plugin map_textfile.
 */
void import_old_bookmarks(BookmarksStore &store, const QString &folder);
