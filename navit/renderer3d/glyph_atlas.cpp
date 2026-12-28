#include "glyph_atlas.h"

#include <algorithm>
#include <utility>

bool GlyphAtlas::add(const std::shared_ptr<const GlyphField> &field) {
    if (field->isEmpty()) return true;
    if (const auto it = m_entries.find(field->id); it != m_entries.end()) {
        it->second.last_picture = m_picture;
        m_rows[it->second.row].last_picture = m_picture;
        return true;
    }
    if (field->width > m_max_size.width() || field->height > m_max_size.height()) return false;
    if (insert(field)) return true;
    if (m_picture >= m_next_pack) {
        /* not again for the next letter, all of them would be sent to the hardware each time */
        m_next_pack = m_picture + 1;
        pack();
        if (insert(field)) return true;
    }
    while (grow()) {
        if (insert(field)) return true;
    }
    /* the next pictures need the same letters, there wouldn't be more space for them */
    m_next_pack = m_picture + 60;
    return false;
}

/** The letters stay where they are, but they have to be copied to the new texture */
bool GlyphAtlas::grow() {
    if (m_size.height() < m_max_size.height())
        m_size.setHeight(std::min(m_size.height() * 2, m_max_size.height()));
    else if (m_size.width() < m_max_size.width())
        m_size.setWidth(std::min(m_size.width() * 2, m_max_size.width()));
    else
        return false;
    m_content.reset();
    return true;
}

QRect GlyphAtlas::place(const GlyphField &field) const {
    const auto it = m_entries.find(field.id);
    return it == m_entries.end() ? QRect() : QRect(it->second.position, QSize(field.width, field.height));
}

GlyphAtlas::Row *GlyphAtlas::findRow(int width, int height) {
    /* similar heights share a row, so that little of it is wasted */
    constexpr int step = 8;
    const int row_height = (height + step - 1) / step * step;
    Row *best = nullptr;
    for (Row &row : m_rows) {
        if (row.height < height || row.used_width + width > m_size.width()) continue;
        if (row.used_width > 0 && row.height > row_height + step) continue;
        if (!best || row.height < best->height) best = &row;
    }
    if (best) return best;

    const int y = m_rows.empty() ? 0 : m_rows.back().y + m_rows.back().height;
    if (y + height <= m_size.height())
        return &m_rows.emplace_back(Row{.y = y, .height = std::min(row_height, m_size.height() - y)});

    /* the row with the letters that nobody has seen for the longest time */
    for (Row &row : m_rows) {
        if (row.height < height || row.last_picture == m_picture) continue;
        if (!best || row.last_picture < best->last_picture) best = &row;
    }
    if (best) clearRow(best - m_rows.data());
    return best;
}

bool GlyphAtlas::insert(const std::shared_ptr<const GlyphField> &field) {
    Row *row = findRow(field->width, field->height);
    if (!row) return false;
    m_entries[field->id] = {
        .field = field,
        .position = {row->used_width, row->y},
        .row = static_cast<std::size_t>(row - m_rows.data()),
        .serial = ++m_last_serial,
        .last_picture = m_picture};
    row->used_width += field->width;
    row->last_picture = m_picture;
    m_content.reset();
    return true;
}

void GlyphAtlas::clearRow(std::size_t row) {
    std::erase_if(m_entries, [&](const auto &entry) { return entry.second.row == row; });
    m_rows[row].used_width = 0;
    m_content.reset();
}

/** Put only the letters of the current picture into the texture again, without gaps */
void GlyphAtlas::pack() {
    std::vector<std::shared_ptr<const GlyphField>> needed;
    for (auto &[id, entry] : std::exchange(m_entries, {})) {
        if (entry.last_picture == m_picture) needed.push_back(std::move(entry.field));
    }
    std::ranges::sort(
        needed, [](const auto &a, const auto &b) { return std::pair(a->height, a->id) > std::pair(b->height, b->id); });
    m_rows.clear();
    m_content.reset();
    for (const std::shared_ptr<const GlyphField> &field : needed) insert(field);
}

std::shared_ptr<const GlyphAtlas::Content> GlyphAtlas::content() const {
    if (m_content) return m_content;
    auto content = std::make_shared<Content>();
    content->size = m_size;
    content->entries.reserve(m_entries.size());
    for (const auto &[id, entry] : m_entries) content->entries.push_back({entry.serial, entry.position, entry.field});
    std::ranges::sort(content->entries, {}, &Content::Entry::serial);
    m_content = std::move(content);
    return m_content;
}
