#include "entriesmodel.h"

#include <algorithm>
#include <utility>

#include <QVariantList>
#include <QVariantMap>

using namespace Qt::StringLiterals;

int EntriesModel::rowCount(const QModelIndex &parent) const { return parent.isValid() ? 0 : count(); }

QHash<int, QByteArray> EntriesModel::roleNames() const {
    return {
        {KindRole, "kind"},       {KeyRole, "key"},
        {RegionRole, "region"},   {DepthRole, "depth"},
        {NameRole, "name"},       {DetailRole, "detail"},
        {ProblemRole, "problem"}, {AdviceRole, "advice"},
        {MoreRole, "more"},       {ProgressRole, "progress"},
        {OpenRole, "open"},       {CanOpenRole, "canOpen"},
        {ActionRole, "action"},   {MoreActionsRole, "moreActions"},
        {ActiveRole, "active"},
    };
}

QVariant EntriesModel::data(const QModelIndex &index, int role) const {
    if (!checkIndex(index, CheckIndexOption::IndexIsValid)) return {};
    static const char *const kinds[] = {"heading", "group", "region", "file", "switch", "message"};
    const Row &row = m_rows[index.row()];
    const auto to_map = [](const Action &action) {
        return QVariantMap{{u"action"_s, action.action}, {u"text"_s, action.text}};
    };
    switch (role) {
        case KindRole:
            return QString::fromLatin1(kinds[static_cast<int>(row.kind)]);
        case KeyRole:
            return row.key;
        case RegionRole:
            return row.region;
        case DepthRole:
            return row.depth;
        case NameRole:
            return row.name;
        case DetailRole:
            return row.detail;
        case ProblemRole:
            return row.problem;
        case AdviceRole:
            return row.advice;
        case MoreRole:
            return row.more;
        case ProgressRole:
            return row.progress;
        case OpenRole:
            return row.is_open;
        case CanOpenRole:
            return row.can_open;
        case ActionRole:
            return to_map(row.action);
        case MoreActionsRole: {
            QVariantList ret;
            for (const Action &action : row.more_actions) ret << to_map(action);
            return ret;
        }
        case ActiveRole:
            return row.is_active;
        default:
            return {};
    }
}

void EntriesModel::toggle(int row) {
    if (row < 0 || row >= count() || !m_rows[row].can_open) return;
    const QString key = m_rows[row].key;
    if (!m_open.remove(key)) m_open.insert(key);
    update(true);
}

int EntriesModel::rowOf(const QString &key) const {
    const auto found = std::ranges::find(m_rows, key, &Row::key);
    return found == m_rows.end() ? -1 : static_cast<int>(found - m_rows.begin());
}

void EntriesModel::setRows(std::vector<Row> rows, bool is_toggled) {
    const int last_count = count();
    bool has_moved = false;

    QSet<QString> keys;
    for (const Row &row : rows) keys.insert(row.key);
    for (int last = count() - 1; last >= 0; last--) {
        if (keys.contains(m_rows[last].key)) continue;
        int first = last;
        while (first > 0 && !keys.contains(m_rows[first - 1].key)) first--;
        beginRemoveRows({}, first, last);
        m_rows.erase(m_rows.begin() + first, m_rows.begin() + last + 1);
        endRemoveRows();
        has_moved = true;
        last = first;
    }

    keys.clear();
    for (const Row &row : m_rows) keys.insert(row.key);
    const int size = static_cast<int>(rows.size());
    for (int i = 0; i < size; i++) {
        if (!keys.contains(rows[i].key)) {
            int end = i + 1;
            while (end < size && !keys.contains(rows[end].key)) end++;
            beginInsertRows({}, i, end - 1);
            m_rows.insert(m_rows.begin() + i, rows.begin() + i, rows.begin() + end);
            endInsertRows();
            has_moved = true;
            i = end - 1;
            continue;
        }
        if (m_rows[i].key != rows[i].key) {
            /* only if a region has got another name */
            const int from = rowOf(rows[i].key);
            beginMoveRows({}, from, from, {}, i);
            std::rotate(m_rows.begin() + i, m_rows.begin() + from, m_rows.begin() + from + 1);
            endMoveRows();
            has_moved = true;
        }
        if (m_rows[i] == rows[i]) continue;
        m_rows[i] = std::move(rows[i]);
        emit dataChanged(index(i), index(i));
    }

    if (count() != last_count) emit countChanged();
    if (has_moved && !is_toggled) emit entriesMoved();
}

void EntriesModel::setRow(int index, Row row) {
    if (row == m_rows[index]) return;
    m_rows[index] = std::move(row);
    emit dataChanged(this->index(index), this->index(index));
}

QString EntriesModel::joined(const QStringList &parts) {
    QStringList ret = parts;
    ret.removeAll(QString());
    return ret.join(u" · "_s);
}
