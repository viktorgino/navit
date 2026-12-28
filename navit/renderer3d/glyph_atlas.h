#pragma once

#include <memory>
#include <unordered_map>
#include <vector>

#include <QPoint>
#include <QRect>
#include <QSize>

#include "glyph_field.h"

/**
 * @brief The places of letters in one texture
 *
 * The letters are in rows, and the row that wasn't used for the longest time is emptied if there is no space for a new
 * one. What is used by the current picture always stays. The texture only gets larger if a single picture needs more
 * letters than it has space for, like a large screen with Chinese names.
 */
class GlyphAtlas {
   public:
    /** Enough for some hundred letters, also for a town with Chinese names. This is one megabyte of memory. */
    static constexpr QSize default_size{1024, 1024};
    /** Four megabytes. All hardware can use a texture with this size. */
    static constexpr QSize default_max_size{2048, 2048};

    /** What is in the texture. It is never changed, so that it can be used by the thread that renders. */
    struct Content {
        struct Entry {
            quint64 serial = 0; /**< Higher than the one of everything that was there before */
            QPoint position;
            std::shared_ptr<const GlyphField> field;
        };
        QSize size;
        std::vector<Entry> entries; /**< With increasing numbers */
    };

    explicit GlyphAtlas(QSize size = default_size, QSize max_size = default_max_size)
        : m_size(size), m_max_size(max_size) {}

    /** The next picture begins, only what is added from now on is needed */
    void beginPicture() { m_picture++; }
    /**
     * @brief Get a place for a letter, if it doesn't have one
     *
     * The ones that were returned before for the same picture may have moved, ask place() for them at the end.
     *
     * @return Whether there is one
     */
    bool add(const std::shared_ptr<const GlyphField> &field);
    /** @return Where a letter is, empty if it isn't there */
    QRect place(const GlyphField &field) const;

    QSize size() const { return m_size; }
    std::size_t count() const { return m_entries.size(); }
    /** The same one as long as nothing has changed */
    std::shared_ptr<const Content> content() const;

   private:
    struct Row {
        int y = 0;
        int height = 0;
        int used_width = 0;
        quint64 last_picture = 0;
    };
    struct Entry {
        std::shared_ptr<const GlyphField> field;
        QPoint position;
        std::size_t row = 0;
        quint64 serial = 0;
        quint64 last_picture = 0;
    };

    QSize m_size, m_max_size;
    std::vector<Row> m_rows;
    std::unordered_map<quint64, Entry> m_entries; /**< By the id of the field */
    quint64 m_picture = 1;
    quint64 m_last_serial = 0;
    quint64 m_next_pack = 0; /**< The picture that can be the next one with pack() */
    mutable std::shared_ptr<const Content> m_content;

    bool insert(const std::shared_ptr<const GlyphField> &field);
    Row *findRow(int width, int height);
    void clearRow(std::size_t row);
    bool grow();
    void pack();
};
