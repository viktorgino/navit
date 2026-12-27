#pragma once

#include <QCoreApplication>
#include <QMetaMethod>
#include <QTest>

/**
 * @brief Run a test that is split into parts, for main()
 *
 * With "--part 2/4" as the first arguments it runs a quarter of the functions, so that several can run at the same
 * time. They are counted from the class itself, so that a new one can't be left out or run twice. A function must not
 * need anything that another one has done.
 */
inline int run_test_part(QObject &test) {
    QStringList arguments = QCoreApplication::arguments();
    if (arguments.value(1) == "--part") {
        const QStringList numbers = arguments.value(2).split('/');
        const int part = numbers.value(0).toInt(), parts = numbers.value(1).toInt();
        if (part < 1 || part > parts) qFatal("--part needs something like 2/4");
        arguments.remove(1, 2);
        const QMetaObject &meta = *test.metaObject();
        int count = 0;
        for (int i = meta.methodOffset(); i < meta.methodCount(); i++) {
            const QMetaMethod method = meta.method(i);
            const QByteArray name = method.name();
            /* the same as in Qt, a function with parameters or a result only helps the others */
            const bool is_test = method.access() == QMetaMethod::Private && method.parameterCount() == 0 &&
                                 method.returnType() == QMetaType::Void && !name.endsWith("_data") &&
                                 !QByteArrayList{"init", "initTestCase", "cleanup", "cleanupTestCase"}.contains(name);
            if (is_test && count++ % parts == part - 1) arguments += name;
        }
        /* it would run all of them without a name */
        if (parts > count) qFatal("There are only %d functions", count);
    }
    return QTest::qExec(&test, arguments);
}
