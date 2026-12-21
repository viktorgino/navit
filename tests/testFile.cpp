#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

#include <atomic>
#include <cstring>
#include <memory>
#include <thread>
#include <vector>

#include <zlib.h>

#include "attr.h"
#include "file.h"
#include "zipfile.h"

#include <glib.h>

#ifdef Q_OS_WIN
#include <windows.h>
#include <winioctl.h>
#endif

using File = std::unique_ptr<struct file, decltype(&file_destroy)>;

/** The access to the files of the maps */
class TestFile : public QObject {
    Q_OBJECT

    QTemporaryDir m_dir;

    QByteArray path(const char *name) const { return m_dir.filePath(QString::fromUtf8(name)).toUtf8(); }

    QByteArray write(const char *name, const QByteArray &content) const {
        QFile file(QString::fromUtf8(path(name)));
        if (!file.open(QFile::WriteOnly) || file.write(content) != content.size()) qFatal("can't write the file");
        return path(name);
    }

    static File open(const QByteArray &name, struct attr **options = nullptr) {
        return File(file_create(name, options), file_destroy);
    }

    /** Read data and free it */
    static QByteArray read(const File &file, long long offset, int size) {
        unsigned char *data = file_data_read(file.get(), offset, size);
        if (!data) return QByteArray();
        const QByteArray ret(reinterpret_cast<const char *>(data), size);
        file_data_free(file.get(), data);
        return ret;
    }

    static QByteArray deflated(const QByteArray &data) {
        QByteArray ret(data.size() + 100, '\0');
        z_stream stream{};
        deflateInit2(&stream, 9, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY);
        stream.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(data.constData()));
        stream.avail_in = data.size();
        stream.next_out = reinterpret_cast<Bytef *>(ret.data());
        stream.avail_out = ret.size();
        deflate(&stream, Z_FINISH);
        ret.resize(stream.total_out);
        deflateEnd(&stream);
        return ret;
    }

   private slots:
    void initTestCase() { file_init(); }
    void cleanupTestCase() { file_deinit(); }

    void init() {
        QVERIFY(m_dir.isValid());
        file_set_cache_size(1 << 20);
    }

    void reads_data() {
        QTest::addColumn<bool>("cache");
        QTest::addColumn<bool>("map");
        QTest::newRow("cache") << true << false;
        QTest::newRow("no cache") << false << false;
        QTest::newRow("mapped") << true << true;
    }

    void reads() {
        QFETCH(bool, cache);
        QFETCH(bool, map);
        struct attr cache_attr;
        cache_attr.type = attr_cache;
        cache_attr.u.num = cache;
        struct attr *options[] = {&cache_attr, nullptr};
        const File file = open(write("read", "0123456789"), options);
        QVERIFY(file);
        QCOMPARE(file_size(file.get()), 10);
        QVERIFY(QByteArray(file->name).endsWith("/read"));
        QVERIFY(!map || file_mmap(file.get()));
        QCOMPARE(read(file, 0, 10), "0123456789");
        QCOMPARE(read(file, 3, 2), "34");
        QCOMPARE(read(file, 3, 2), "34");
        QCOMPARE(read(file, 8, 5), QByteArray()); /* there isn't enough */
        QCOMPARE(read(file, 100, 1), QByteArray());
        QCOMPARE(read(file, -1, 1), QByteArray());

        unsigned char *data = file_data_read(file.get(), 0, 4);
        data[0] = 'x';
        file_data_remove(file.get(), data);
        if (!map) QCOMPARE(read(file, 0, 4), "0123");
    }

    void missingFiles() {
        QVERIFY(!open(path("missing")));
        QVERIFY(!open(m_dir.path().toUtf8()));
        struct attr url;
        url.type = attr_url;
        url.u.str = const_cast<char *>("http://localhost/map.bin");
        struct attr *options[] = {&url, nullptr};
        QTest::ignoreMessage(QtWarningMsg, "Downloading isn't supported: http://localhost/map.bin");
        QVERIFY(!open("", options));
    }

    /** The old functions could only use names that the code page of Windows has */
    void unicodeNames() {
        const QByteArray name = write("Zürich 東京 Москва.bin", "map");
        const File file = open(name);
        QVERIFY(file);
        QCOMPARE(read(file, 0, 3), "map");
        QVERIFY(file_exists(name));
        QVERIFY(file_is_reg(name));
    }

    void cacheIsShared() {
        const File file = open(write("shared", QByteArray(100, 'a')));
        const File same = open(path("shared"));
        unsigned char *first = file_data_read(file.get(), 10, 20);
        unsigned char *second = file_data_read(same.get(), 10, 20);
        QCOMPARE(first, second);
        file_data_free(file.get(), first);
        /* it's still in use, so it has to remain valid */
        for (int i = 0; i < 100; i++) read(file, i, 1);
        file_set_cache_size(0);
        QCOMPARE(second[19], 'a');
        file_data_free(same.get(), second);
    }

    /** Data of the old file was used if a map was replaced */
    void changedFileIsRead() {
        const QByteArray name = write("changed", "old content");
        QCOMPARE(read(open(name), 0, 3), "old");
        write("changed", "new content!");
        QCOMPARE(read(open(name), 0, 3), "new");
    }

    void writes() {
        struct attr readwrite, create;
        readwrite.type = attr_readwrite;
        create.type = attr_create;
        readwrite.u.num = create.u.num = 1;
        struct attr *write_only[] = {&readwrite, nullptr};
        struct attr *create_too[] = {&readwrite, &create, nullptr};
        QVERIFY(!open(path("written"), write_only));
        QVERIFY(!file_exists(path("written")));
        {
            const File file = open(path("written"), create_too);
            QVERIFY(file);
            QVERIFY(file_data_write(file.get(), 0, 5, "hello"));
            QCOMPARE(file_size(file.get()), 5);
            QCOMPARE(read(file, 0, 5), "hello");
            QVERIFY(file_data_write(file.get(), 0, 5, "HELLO"));
            QCOMPARE(read(file, 0, 5), "HELLO");
            QVERIFY(file_data_write(file.get(), 5, 6, " world"));
            QCOMPARE(read(file, 0, 11), "HELLO world");
        }
        QCOMPARE(read(open(path("written"), write_only), 0, 11), "HELLO world");
        const File read_only = open(path("written"));
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("device not open for writing|ReadOnly device"));
        QVERIFY(!file_data_write(read_only.get(), 0, 1, "x"));

        unsigned char *content;
        int size;
        QVERIFY(file_get_contents(path("written"), &content, &size));
        QCOMPARE(QByteArray(reinterpret_cast<char *>(content), size), "HELLO world");
        g_free(content);
        QVERIFY(!file_get_contents(path("missing"), &content, &size));
    }

    void uncompresses() {
        QByteArray plain;
        for (int i = 0; i < 5000; i++) plain += QByteArray::number(i);
        const QByteArray compressed = deflated(plain);
        QVERIFY(compressed.size() < plain.size());
        const File file = open(write("compressed", "head" + compressed + plain));
        const auto read_method = [&](long long offset, int size, int plain_size, int method) {
            unsigned char *data = file_data_read_method(file.get(), offset, size, plain_size, method);
            if (!data) return QByteArray();
            const QByteArray ret(reinterpret_cast<char *>(data), plain_size);
            file_data_free(file.get(), data);
            return ret;
        };
        QCOMPARE(read_method(4, compressed.size(), plain.size(), ZIP_COMPRESSION_DEFLATE), plain);
        QCOMPARE(read_method(4, compressed.size(), plain.size(), ZIP_COMPRESSION_DEFLATE), plain);
        QCOMPARE(read_method(4 + compressed.size(), plain.size(), plain.size(), ZIP_COMPRESSION_STORED), plain);
        /* compressed data must not be confused with the same part that was read without uncompressing it */
        QCOMPARE(read(file, 4, compressed.size()), compressed);
        QTest::ignoreMessage(QtCriticalMsg, "uncompress failed");
        QVERIFY(read_method(0, compressed.size(), plain.size(), ZIP_COMPRESSION_DEFLATE).isNull());
        QVERIFY(read_method(4, 1 << 20, plain.size(), ZIP_COMPRESSION_DEFLATE).isNull());
    }

    /** The changes of the byte order must not be written to the map */
    void mappedDataIsPrivate() {
        const QByteArray name = write("private", "0123456789");
        {
            const File file = open(name);
            QVERIFY(file_mmap(file.get()));
            unsigned char *data = file_data_read(file.get(), 2, 2);
            QCOMPARE(data, file->begin + 2);
            data[0] = 'x';
            file_data_free(file.get(), data);
            QCOMPARE(read(file, 0, 4), "01x3");
        }
        QCOMPARE(read(open(name), 0, 4), "0123");
    }

    /** Offsets that need more than 32 bits. The file is sparse, it doesn't use that much space */
    void largeFile() {
        constexpr long long far_offset = 5LL << 30;
        const QByteArray name = path("large");
        {
            QFile file(QString::fromUtf8(name));
            QVERIFY(file.open(QFile::WriteOnly));
#ifdef Q_OS_WIN
            file.close();
            const HANDLE handle = CreateFileW(
                reinterpret_cast<const wchar_t *>(file.fileName().utf16()), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0,
                nullptr);
            DWORD returned;
            const bool sparse = DeviceIoControl(handle, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &returned, nullptr);
            CloseHandle(handle);
            if (!sparse) QSKIP("The file system doesn't have sparse files");
            QVERIFY(file.open(QFile::ReadWrite));
#endif
            if (!file.resize(far_offset + 100)) QSKIP("Not enough space");
            QVERIFY(file.seek(100));
            QCOMPARE(file.write("near"), 4);
            QVERIFY(file.seek(far_offset));
            QCOMPARE(file.write("far"), 3);
        }
        const File file = open(name);
        QVERIFY(file);
        QCOMPARE(file_size(file.get()), far_offset + 100);
        QCOMPARE(read(file, 100, 4), "near");
        QCOMPARE(read(file, far_offset, 3), "far");
        /* the same offset in the low 32 bits */
        QCOMPARE(read(file, far_offset & 0xffffffff, 3), QByteArray(3, '\0'));
        if (sizeof(void *) < 8) return;
        QVERIFY(file_mmap(file.get()));
        QCOMPARE(file->end - file->begin, far_offset + 100);
        QCOMPARE(read(file, 100, 4), "near");
        QCOMPARE(read(file, far_offset, 3), "far");
        QCOMPARE(read(file, far_offset + 99, 2), QByteArray());
    }

    void versions() {
        const QByteArray name = write("version", "1");
        const File file = open(name);
        const int version = file_version(file.get(), 2);
        QCOMPARE(file_version(file.get(), 2), version);
        QFile changed(QString::fromUtf8(name));
        QVERIFY(changed.open(QFile::ReadWrite | QFile::Append));
        changed.write("2");
        changed.flush();
        QVERIFY(changed.setFileTime(QDateTime::currentDateTime().addSecs(100), QFileDevice::FileModificationTime));
        changed.close();
        QCOMPARE(file_version(file.get(), 2), version + 1);
        QCOMPARE(file_version(file.get(), 3), version + 1);
        QCOMPARE(file_size(file.get()), 2);
        QCOMPARE(read(file, 0, 2), "12");
    }

    void folders() {
        const QByteArray nested = path("a/b/c");
        QVERIFY(file_mkdir(nested, 0));
        QCOMPARE(file_mkdir(nested, 2), 0);
        QVERIFY(file_is_dir(path("a/b")));
        QVERIFY(!file_exists(nested));
        QCOMPARE(file_mkdir(nested, 1), 0);
        QVERIFY(file_is_dir(nested));
        QCOMPARE(file_mkdir(nested, 0), 0);
        QVERIFY(!file_is_reg(nested));
        QVERIFY(!file_exists(nullptr));
    }

    void wordexp() {
        write("x1.map", "");
        write("x2.map", "");
        const QByteArray pattern = path("x?.map");
        struct file_wordexp *found = file_wordexp_new(pattern);
        QCOMPARE(file_wordexp_get_count(found), 2);
        QCOMPARE(QByteArray(file_wordexp_get_array(found)[1]), path("x2.map"));
        QVERIFY(!file_wordexp_get_array(found)[2]);
        file_wordexp_destroy(found);
    }

    /** Several threads read the same file with a cache that is much too small */
    void threads() {
        QByteArray content;
        for (int i = 0; i < 20000; i++) content += char(i * 7 % 251);
        const QByteArray compressed = deflated(content);
        const File file = open(write("threads", content + compressed));
        file_set_cache_size(30000);
        std::atomic<int> errors = 0;
        std::vector<std::thread> threads;
        for (int thread = 0; thread < 4; thread++) {
            threads.emplace_back([&, thread] {
                for (int i = 0; i < 5000; i++) {
                    const int offset = (i * 37 + thread * 11) % 19000;
                    if (read(file, offset, 1000) != content.mid(offset, 1000)) errors++;
                    if (i % 50) continue;
                    unsigned char *data = file_data_read_method(
                        file.get(), content.size(), compressed.size(), content.size(), ZIP_COMPRESSION_DEFLATE);
                    if (!data || memcmp(data, content.constData(), content.size())) errors++;
                    file_data_free(file.get(), data);
                }
            });
        }
        for (std::thread &thread : threads) thread.join();
        QCOMPARE(errors.load(), 0);
    }
};

QTEST_GUILESS_MAIN(TestFile)
#include "testFile.moc"
