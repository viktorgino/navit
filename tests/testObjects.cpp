#include <QTest>

extern "C" {
#include "attr.h"
#include "callback.h"
#include "item.h"
#include "navit_object.h"
#include "roadprofile.h"
#include "vehicleprofile.h"
}

/** What the callbacks of a test have done */
struct Calls {
    QStringList names;
    struct callback_list *list;
    struct callback *other;
};

static void note(Calls *calls, const char *name) { calls->names << name; }

static void remove_other(Calls *calls, const char *name) {
    calls->names << name;
    if (calls->other) callback_list_remove_destroy(calls->list, calls->other);
    calls->other = nullptr;
}

static void add_another(Calls *calls, const char *name) {
    calls->names << name;
    callback_list_add(calls->list, callback_new_2(callback_cast(note), calls, "new"));
}

static void call_again(Calls *calls, const char *name) {
    calls->names << name;
    if (calls->names.count(name) == 1) callback_list_call_0(calls->list);
}

static void destroy_list(Calls *calls, const char *name) {
    calls->names << name;
    callback_list_destroy(calls->list);
}

/** The attributes, callbacks and objects of the C code */
class TestObjects : public QObject {
    Q_OBJECT

    static struct callback *add(Calls &calls, void (*function)(Calls *, const char *), const char *name) {
        struct callback *ret = callback_new_2(callback_cast(function), &calls, name);
        callback_list_add(calls.list, ret);
        return ret;
    }

    static struct attr object_attr(enum attr_type type, void *object) {
        struct attr ret{};
        ret.type = type;
        ret.u.data = object;
        return ret;
    }

   private slots:
    // ---- callbacks, the last one that was added is called first

    void callbacksRemoveOthers() {
        for (const char *removed : {"first", "second", "third"}) {
            Calls calls{{}, callback_list_new(), nullptr};
            struct callback *third = add(calls, note, "third");
            struct callback *second = add(calls, remove_other, "second");
            struct callback *first = add(calls, note, "first");
            calls.other = removed == QString("first") ? first : removed == QString("second") ? second : third;
            callback_list_call_0(calls.list);
            QStringList expected{"first", "second", "third"};
            if (removed == QString("third")) expected.removeLast();
            QCOMPARE(calls.names, expected);

            calls.names.clear();
            callback_list_call_0(calls.list);
            expected = {"first", "second", "third"};
            expected.removeAll(removed);
            QCOMPARE(calls.names, expected);
            callback_list_destroy(calls.list);
        }
    }

    void callbacksAddOthers() {
        Calls calls{{}, callback_list_new(), nullptr};
        add(calls, add_another, "adds");
        callback_list_call_0(calls.list);
        QCOMPARE(calls.names, QStringList{"adds"});
        callback_list_call_0(calls.list);
        QCOMPARE(calls.names, (QStringList{"adds", "new", "adds"}));
        callback_list_destroy(calls.list);
    }

    void callbacksDestroyTheirList() {
        Calls calls{{}, callback_list_new(), nullptr};
        add(calls, note, "not called");
        add(calls, destroy_list, "destroys");
        add(calls, call_again, "calls again");
        callback_list_call_0(calls.list);
        QCOMPARE(calls.names, (QStringList{"calls again", "calls again", "destroys"}));
        callback_list_destroy(nullptr);
    }

    // ---- attributes

    void ranges_data() {
        QTest::addColumn<QString>("name");
        for (const char *name : {"order", "sequence_range", "angle_range", "speed_range"}) QTest::newRow(name) << name;
    }

    /** They are part of the attribute, not in a memory block of their own */
    void ranges() {
        QFETCH(const QString, name);
        struct attr *attr = attr_new_from_text(name.toUtf8(), "3-17");
        QVERIFY(attr);
        struct attr *copy = attr_dup(attr);
        attr_free(attr);
        QCOMPARE(copy->u.range.min, 3);
        QCOMPARE(copy->u.range.max, 17);
        QCOMPARE(attr_data_size(copy), int(sizeof(struct range)));
        QCOMPARE(attr_data_get(copy), static_cast<void *>(&copy->u.range));
        attr_free(copy);
    }

    void emptyItemTypes() {
        for (const char *text : {"", ",", "no_such_type"}) {
            struct attr *attr = attr_new_from_text("item_types", text);
            QVERIFY(attr);
            QVERIFY(attr->u.item_types);
            QCOMPARE(attr->u.item_types[0], type_none);
            QCOMPARE(attr_data_size(attr), int(sizeof(enum item_type)));
            attr_free(attr);
        }
        struct attr *attr = attr_new_from_text("item_types", "poi_fuel,town_label");
        QCOMPARE(attr->u.item_types[0], type_poi_fuel);
        QCOMPARE(attr->u.item_types[1], type_town_label);
        QCOMPARE(attr->u.item_types[2], type_none);
        attr_free(attr);
    }

    void setsTheSameObjectAgain() {
        struct attr *none[] = {nullptr};
        struct roadprofile *profile = roadprofile_new(nullptr, none);
        struct attr attr = object_attr(attr_roadprofile, profile);
        struct attr **attrs = attr_generic_set_attr(nullptr, &attr);
        QCOMPARE(profile->refcount, 2);
        /* only the list keeps it from now on */
        roadprofile_func.unref(reinterpret_cast<struct navit_object *>(profile));
        attrs = attr_generic_set_attr(attrs, &attr);
        QCOMPARE(attrs[0]->u.data, static_cast<void *>(profile));
        QCOMPARE(profile->refcount, 1);
        attr_list_free(attrs);
    }

    // ---- vehicle profiles

    void vehicleProfileReleasesObjects() {
        struct attr *types = attr_new_from_text("item_types", "street_1_city,street_2_city");
        struct attr *road_attrs[] = {types, nullptr};
        struct roadprofile *road = roadprofile_new(nullptr, road_attrs);
        struct attr *none[] = {nullptr};
        auto *option = static_cast<struct navit_object *>(profile_option_func.create(nullptr, none));

        struct attr *name = attr_new_from_text("name", "car");
        struct attr *attrs[] = {name, nullptr};
        struct vehicleprofile *profile = vehicleprofile_new(nullptr, attrs);
        struct attr attr = object_attr(attr_roadprofile, road);
        vehicleprofile_add_attr(profile, &attr);
        attr = object_attr(attr_profile_option, option);
        vehicleprofile_add_attr(profile, &attr);
        QCOMPARE(road->refcount, 4); /* this test, the attribute and the two types of streets */
        QCOMPARE(option->refcount, 2);
        QCOMPARE(vehicleprofile_get_roadprofile(profile, type_street_1_city), road);

        vehicleprofile_func.unref(reinterpret_cast<struct navit_object *>(profile));
        QCOMPARE(road->refcount, 1);
        QCOMPARE(option->refcount, 1);

        /* this doesn't call the profile anymore */
        struct attr *active = attr_new_from_text("active", "1");
        profile_option_func.set_attr(option, active);
        profile_option_func.unref(option);
        roadprofile_func.unref(reinterpret_cast<struct navit_object *>(road));
        for (struct attr *used : {types, name, active}) attr_free(used);
    }
};

QTEST_GUILESS_MAIN(TestObjects)
#include "testObjects.moc"
