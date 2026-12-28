#pragma once

#include <vector>

#include <QAbstractListModel>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QtQml/qqmlregistration.h>

/**
 * @brief The rows of a page where something can be installed, see EntryList.qml
 *
 * It can be a tree, but the rows are a flat list with a `depth`, because a view of Qt Quick can only show that. A group
 * has its entries below it while it is open.
 *
 * A row never becomes another one. What is new is inserted, and only the content of a row changes while something is
 * loaded. So a view stays where it is, and a finger that is on its way finds the button that it was meant for.
 *
 * What can be done with a row are its `actions`. Who has the model knows what they mean.
 */
class EntriesModel : public QAbstractListModel {
    Q_OBJECT
    QML_ANONYMOUS
    Q_PROPERTY(int count READ count NOTIFY countChanged)

   public:
    enum Roles {
        KindRole = Qt::UserRole + 1, /**< `heading`, `group`, `region`, `file`, `switch` or `message` */
        KeyRole,                     /**< Different for each row, and always the same for it */
        RegionRole,                  /**< What the actions are for, like the id of a region or the path of a `file` */
        DepthRole,
        NameRole,
        DetailRole,
        ProblemRole,  /**< What is wrong. Empty if nothing is. */
        AdviceRole,   /**< What to do about the problem */
        MoreRole,     /**< What is only shown while the row is open */
        ProgressRole, /**< From 0 to 1, or -1 if there is none */
        OpenRole,
        CanOpenRole,
        ActionRole,      /**< The most important thing to do with it, a map with `action` and `text`. Can be empty. */
        MoreActionsRole, /**< A list of them. For a region only while the row is open. */
        ActiveRole,      /**< Of a `switch`. Its `action` changes that. */
    };

    using QAbstractListModel::QAbstractListModel;

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QHash<int, QByteArray> roleNames() const override;
    QVariant data(const QModelIndex &index, int role) const override;
    int count() const { return static_cast<int>(m_rows.size()); }

    /** Open or close a group, or the details of an entry */
    Q_INVOKABLE void toggle(int row);
    /** @return -1 if there is no such row */
    int rowOf(const QString &key) const;

   signals:
    void countChanged();
    /** Rows were added, removed or moved without a toggle() */
    void entriesMoved();

   protected:
    enum class Kind { Heading, Group, Region, File, Switch, Message };
    struct Action {
        QString action, text;
        bool operator==(const Action &) const = default;
    };
    struct Row {
        Kind kind = Kind::Message;
        QString key = {}, region = {};
        int depth = 0;
        QString note = {}; /**< Goes before the rest of the #detail */
        QString name = {}, detail = {}, problem = {}, advice = {}, more = {};
        double progress = -1;
        bool is_open = false, can_open = false, is_active = false;
        Action action = {};
        std::vector<Action> more_actions = {};
        bool operator==(const Row &) const = default;
    };

    const std::vector<Row> &rows() const { return m_rows; }
    /** Whether the user has opened the row with this key. It doesn't have to be there now. */
    bool isOpen(const QString &key) const { return m_open.contains(key); }

    /** @brief Make the rows() again and give them to setRows()
     * @param is_toggled By a tap on a row, the user expects it */
    virtual void update(bool is_toggled) = 0;
    /** @brief Change the rows into the new ones, and leave alone what stays the same */
    void setRows(std::vector<Row> rows, bool is_toggled);
    /** @brief Change only one row, its key stays */
    void setRow(int index, Row row);

    /** @return The parts that aren't empty, in one line */
    static QString joined(const QStringList &parts);

   private:
    std::vector<Row> m_rows;
    QSet<QString> m_open; /**< The keys of rows, also of ones that aren't there now */
};
