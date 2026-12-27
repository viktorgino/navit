#include <QFile>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTest>

#include <atomic>
#include <chrono>
#include <memory>
#include <span>
#include <thread>
#include <vector>

#include <zlib.h>

#include "config.h"
#include "core/cached_file.h"
#include "core/mapped_file.h"
#include "core/read_failures.h"
#include "sparse_file.h"
#include "unreadable_file.h"

#ifdef HAVE_LZMA
#include <lzma.h>
#endif

/** The access to the files of the maps */
class TestFile : public QObject {
    Q_OBJECT

    QTemporaryDir m_dir;

    QString path(const QString &name) const { return m_dir.filePath(name); }

    QString write(const QString &name, const QByteArray &content) const {
        QFile file(path(name));
        if (!file.open(QFile::WriteOnly) || file.write(content) != content.size()) qFatal("can't write the file");
        return path(name);
    }

    static QByteArray bytes(const CachedFile::Data &data, int size) {
        return data ? QByteArray(reinterpret_cast<const char *>(data.bytes()), size) : QByteArray();
    }
    static QByteArray read(const CachedFile &file, qint64 offset, int size) {
        return bytes(file.read(offset, size), size);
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
    void init() {
        QVERIFY(m_dir.isValid());
        FileCache::instance()->setCapacity(1 << 20);
    }

    void reads_data() {
        QTest::addColumn<bool>("map");
        QTest::newRow("cache") << false;
        QTest::newRow("mapped") << true;
    }

    void reads() {
        QFETCH(bool, map);
        const auto file = CachedFile::open(write("read", "0123456789"));
        QVERIFY(file);
        QCOMPARE(file->size(), 10);
        QVERIFY(!map || file->map());
        QCOMPARE(read(*file, 0, 10), "0123456789");
        QCOMPARE(read(*file, 3, 2), "34");
        QCOMPARE(read(*file, 3, 2), "34");
        QVERIFY(file->read(10, 0));
        QVERIFY(!file->read(8, 5)); /* there isn't enough */
        QVERIFY(!file->read(100, 1));
        QVERIFY(!file->read(-1, 1));
        QVERIFY(!file->read(1, -1));
    }

    void missingFiles() {
        QVERIFY(!CachedFile::open(path("missing")));
        QVERIFY(!CachedFile::open(m_dir.path()));
    }

    /** The old functions could only use names that the code page of Windows has */
    void unicodeNames() {
        const auto file = CachedFile::open(write(QStringLiteral("Zürich 東京 Москва.bin"), "map"));
        QVERIFY(file);
        QCOMPARE(read(*file, 0, 3), "map");
    }

    void cacheIsShared() {
        const auto file = CachedFile::open(write("shared", QByteArray(100, 'a')));
        const auto same = CachedFile::open(path("shared"));
        CachedFile::Data first = file->read(10, 20);
        CachedFile::Data second = same->read(10, 20);
        QCOMPARE(first.bytes(), second.bytes());
        first = {};
        QVERIFY(!first);
        /* it's still in use, so it has to remain valid */
        for (int i = 0; i < 100; i++) read(*file, i, 1);
        FileCache::instance()->setCapacity(0);
        const CachedFile::Data moved = std::move(second);
        QCOMPARE(bytes(moved, 20), QByteArray(20, 'a'));
    }

    /** Data of the old file was used if a map was replaced */
    void changedFileIsRead() {
        const QString name = write("changed", "old content");
        QCOMPARE(read(*CachedFile::open(name), 0, 3), "old");
        write("changed", "new content!");
        QCOMPARE(read(*CachedFile::open(name), 0, 3), "new");
    }

    void uncompresses() {
        QByteArray plain;
        for (int i = 0; i < 5000; i++) plain += QByteArray::number(i);
        const QByteArray compressed = deflated(plain);
        const int size = static_cast<int>(compressed.size()), plain_size = static_cast<int>(plain.size());
        QVERIFY(size < plain_size);
        const auto file = CachedFile::open(write("compressed", "head" + compressed + plain));
        for (int i = 0; i < 2; i++)
            QCOMPARE(bytes(file->read(4, size, plain_size, CachedFile::deflate), plain_size), plain);
        QCOMPARE(bytes(file->read(4 + size, plain_size, plain_size, CachedFile::stored), plain_size), plain);
        /* compressed data must not be confused with the same part that was read without uncompressing it */
        QCOMPARE(read(*file, 4, size), compressed);
        QVERIFY(!file->read(4, 1 << 20, plain_size, CachedFile::deflate));

        QTest::ignoreMessage(QtCriticalMsg, "uncompress failed");
        QVERIFY(!file->read(0, size, plain_size, CachedFile::deflate));
        /* new: another size must not get the data that is in the cache, it would be read behind its end */
        QTest::ignoreMessage(QtCriticalMsg, "uncompress failed");
        QVERIFY(!file->read(4, size, plain_size + 1, CachedFile::deflate));
        QTest::ignoreMessage(QtCriticalMsg, QRegularExpression("isn't the uncompressed size"));
        QVERIFY(!file->read(4, 10, 20, CachedFile::stored));
        QTest::ignoreMessage(QtCriticalMsg, "unsupported compression method 99");
        QVERIFY(!file->read(4, 10, 10, 99));
    }

    void uncompressesLzma() {
#ifdef HAVE_LZMA
        const QByteArray plain("The data of a map that is compressed with LZMA, LZMA, LZMA");
        QByteArray compressed(plain.size() + 128, '\0');
        std::size_t size = 0;
        QCOMPARE(
            lzma_easy_buffer_encode(
                LZMA_PRESET_DEFAULT, LZMA_CHECK_CRC64, nullptr, reinterpret_cast<const uint8_t *>(plain.constData()),
                static_cast<std::size_t>(plain.size()), reinterpret_cast<uint8_t *>(compressed.data()), &size,
                static_cast<std::size_t>(compressed.size())),
            LZMA_OK);
        const auto file = CachedFile::open(write("lzma", compressed.first(static_cast<qsizetype>(size))));
        const int plain_size = static_cast<int>(plain.size());
        QCOMPARE(bytes(file->read(0, static_cast<int>(size), plain_size, CachedFile::lzma), plain_size), plain);
        QTest::ignoreMessage(QtCriticalMsg, "lzma uncompress failed");
        QVERIFY(!file->read(0, static_cast<int>(size), plain_size + 1, CachedFile::lzma));
#else
        QSKIP("Navit is built without LZMA");
#endif
    }

    /** Offsets that need more than 32 bits. The file is sparse, it doesn't use that much space */
    void largeFile() {
        constexpr long long far_offset = 5LL << 30;
        const QString name = path("large");
        if (!make_sparse_file(name, far_offset + 100)) QSKIP("The file system doesn't have sparse files, or no space");
        {
            QFile file(name);
            QVERIFY(file.open(QFile::ReadWrite));
            QVERIFY(file.seek(100));
            QCOMPARE(file.write("near"), 4);
            QVERIFY(file.seek(far_offset));
            QCOMPARE(file.write("far"), 3);
        }
        const auto file = CachedFile::open(name);
        QVERIFY(file);
        QCOMPARE(file->size(), far_offset + 100);
        QCOMPARE(read(*file, 100, 4), "near");
        QCOMPARE(read(*file, far_offset, 3), "far");
        /* the same offset in the low 32 bits */
        QCOMPARE(read(*file, far_offset & 0xffffffff, 3), QByteArray(3, '\0'));
        if (sizeof(void *) < 8) return;
        QVERIFY(file->map());
        QCOMPARE(read(*file, 100, 4), "near");
        QCOMPARE(read(*file, far_offset, 3), "far");
        QVERIFY(!file->read(far_offset + 99, 2));
    }

    void makesSomethingOfAPart() {
        const auto file = CachedFile::open(write("made", "0123456789"));
        int made = 0;
        const auto twice = [&](std::span<const unsigned char> part) {
            made++;
            CachedFile::Made ret{std::make_unique<unsigned char[]>(2 * part.size()), 2 * part.size()};
            for (std::size_t i = 0; i < ret.size; i++) ret.bytes[i] = part[i / 2];
            return ret;
        };
        const auto text = [&](qint64 offset, int size, int kind, const CachedFile::Maker &maker) {
            const CachedFile::Data data = file->make(offset, size, kind, maker);
            return bytes(data, static_cast<int>(data.size()));
        };
        for (int i = 0; i < 2; i++) QCOMPARE(text(3, 3, 0, twice), "334455");
        QCOMPARE(made, 1);
        /* the same part can be used for something else, and is still there */
        const auto nothing = [&](std::span<const unsigned char>) {
            made++;
            return CachedFile::Made{std::make_unique<unsigned char[]>(1), 0};
        };
        for (int i = 0; i < 2; i++) {
            const CachedFile::Data data = file->make(3, 3, 1, nothing);
            QVERIFY(data);
            QCOMPARE(data.size(), std::size_t(0));
        }
        QCOMPARE(made, 2);
        QCOMPARE(read(*file, 3, 3), "345");
        QCOMPARE(text(3, 3, 0, twice), "334455");
        QCOMPARE(made, 2);
        /* a part that isn't there or is damaged */
        QVERIFY(!file->make(8, 5, 0, twice));
        QVERIFY(!file->make(-1, 1, 0, twice));
        QCOMPARE(made, 2);
        for (int i = 0; i < 2; i++) {
            const auto damaged = [&](std::span<const unsigned char>) {
                made++;
                return CachedFile::Made();
            };
            QVERIFY(!file->make(0, 1, 0, damaged));
        }
        QCOMPARE(made, 4);
        /* it counts for the capacity of the cache */
        FileCache::instance()->setCapacity(3);
        QCOMPARE(text(3, 3, 0, twice), "334455");
        QCOMPARE(made, 5);
    }

    /** Nobody does the work of another thread again */
    void threadsMakeSomethingOnce() {
        const auto file = CachedFile::open(write("made once", QByteArray(1000, 'x')));
        std::atomic<int> made = 0, errors = 0;
        std::vector<std::thread> threads;
        for (int thread = 0; thread < 4; thread++) {
            threads.emplace_back([&] {
                for (int i = 0; i < 100; i++) {
                    const CachedFile::Data data = file->make(i, 10, 0, [&](std::span<const unsigned char> part) {
                        made++;
                        std::this_thread::sleep_for(std::chrono::microseconds(100));
                        CachedFile::Made ret{std::make_unique<unsigned char[]>(1), 1};
                        ret.bytes[0] = static_cast<unsigned char>(part[0] + i);
                        return ret;
                    });
                    if (data.size() != 1 || data.bytes()[0] != 'x' + i) errors++;
                }
            });
        }
        for (std::thread &thread : threads) thread.join();
        QCOMPARE(errors.load(), 0);
        QCOMPARE(made.load(), 100);
    }

    /** Several threads read the same file with a cache that is much too small */
    void threads() {
        QByteArray content;
        for (int i = 0; i < 20000; i++) content += char(i * 7 % 251);
        const QByteArray compressed = deflated(content);
        const auto file = CachedFile::open(write("threads", content + compressed));
        const int size = static_cast<int>(compressed.size()), plain_size = static_cast<int>(content.size());
        FileCache::instance()->setCapacity(30000);
        std::atomic<int> errors = 0;
        std::vector<std::thread> threads;
        for (int thread = 0; thread < 4; thread++) {
            threads.emplace_back([&, thread] {
                for (int i = 0; i < 5000; i++) {
                    const int offset = (i * 37 + thread * 11) % 19000;
                    if (read(*file, offset, 1000) != content.mid(offset, 1000)) errors++;
                    if (i % 50) continue;
                    if (bytes(file->read(plain_size, size, plain_size, CachedFile::deflate), plain_size) != content)
                        errors++;
                }
            });
        }
        for (std::thread &thread : threads) thread.join();
        QCOMPARE(errors.load(), 0);
    }

    void mapsFiles() {
        QString error;
        QVERIFY(!MappedFile::open(path("missing"), &error));
        QVERIFY(!error.isEmpty());
        error.clear();
        QVERIFY(!MappedFile::open(write("empty", {}), &error));
        QVERIFY(!error.isEmpty());

        for (const int size : {1, 4096, 100'000}) {
            const QByteArray content = numbers(size);
            const auto file = MappedFile::open(write(QString("mapped%1").arg(size), content), &error);
            QVERIFY2(file, qPrintable(error));
            QCOMPARE(QByteArray(QByteArrayView(file->data())), content);
            QVERIFY(!file->hasFailed());
        }
        /* they are closed, so these places are free again */
        for (int i = 0; i < 1000; i++) QVERIFY(MappedFile::open(path("mapped4096")));
        QCOMPARE(MappedFile::failures(), QStringList());
    }

    /** The disk is pulled out while several threads read. Without MappedFile, the program is over. */
    void survivesWithoutTheDisk() {
        const QByteArray content = numbers(3'000'000);
        const QString name = write("vanishes", content);
        for (int round = 0; round < 20; round++) {
            write("vanishes", content);
            const auto file = MappedFile::open(name);
            const auto other = MappedFile::open(write("stays", content));
            QVERIFY(file && other);
            std::atomic<int> errors = 0, started = 0;
            std::vector<std::thread> threads;
            for (int thread = 0; thread < 4; thread++) {
                threads.emplace_back([&, thread] {
                    started++;
                    for (std::size_t i = static_cast<std::size_t>(thread) * 1000; !file->hasFailed();
                         i = (i + 4099) % file->data().size()) {
                        const auto byte = static_cast<char>(file->data()[i]);
                        /* zero, but never something else, and then it is known */
                        if (byte != content[static_cast<qsizetype>(i)] && (byte || !file->hasFailed())) errors++;
                    }
                });
            }
            while (started < 4) std::this_thread::yield();
            QVERIFY(makeUnreadable(name) > 0);
            for (std::thread &thread : threads) thread.join();
            QCOMPARE(errors.load(), 0);
            QCOMPARE(QByteArray(QByteArrayView(file->data())), QByteArray(content.size(), '\0'));
            QCOMPARE(QByteArray(QByteArrayView(other->data())), content);
            QVERIFY(!other->hasFailed());
        }
    }

    /** It is told until it is closed or opened again, because the content doesn't come back */
    void tellsWhatCanNotBeRead() {
        const QString name = write("told", numbers(10'000));
        auto last = MappedFile::open(name);
        makeUnreadable(name);
        QCOMPARE(static_cast<int>(last->data()[5000]), 0);
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("Can't read .*told.* any more"));
        for (int i = 0; i < 3; i++) QCOMPARE(ReadFailures::take(), QStringList(name));
        write("told", numbers(10'000));
        {
            const auto next = MappedFile::open(name);
            QCOMPARE(QByteArray(QByteArrayView(next->data())), numbers(10'000));
            QCOMPARE(ReadFailures::take(), QStringList());
        }
        QCOMPARE(ReadFailures::take(), QStringList(name));
        last.reset();
        QCOMPARE(ReadFailures::take(), QStringList());
    }

    void readsNothingWithoutTheDisk() {
        const QString name = write("cached", numbers(10'000));
        const auto file = CachedFile::open(name);
        QVERIFY(file->map());
        QCOMPARE(read(*file, 5000, 100), numbers(10'000).mid(5000, 100));
        makeUnreadable(name);
        file->read(5000, 100); /* who has it already finds zeros */
        for (int i = 0; i < 2; i++) read(*file, 5000, 100);
        QVERIFY(!file->read(5000, 100));
        QVERIFY(!file->read(0, 1));
    }

#ifdef Q_OS_WIN
    /** The real error of Windows, but it is only told, because a disk can't be pulled out by a test */
    void understandsTheErrorOfADisk() {
        const auto file = MappedFile::open(write("error", numbers(10'000)));
        const std::byte *place = file->data().data() + 5000;
        const ULONG_PTR details[] = {EXCEPTION_READ_FAULT, reinterpret_cast<ULONG_PTR>(place), 0xC000000E};
        RaiseException(static_cast<DWORD>(EXCEPTION_IN_PAGE_ERROR), 0, 3, details);
        QVERIFY(file->hasFailed());
        QCOMPARE(static_cast<int>(*place), 0);
    }
#endif

   private:
    /** Never zero */
    static QByteArray numbers(int size) {
        QByteArray ret(size, '\0');
        for (int i = 0; i < size; i++) ret[i] = static_cast<char>(i % 251 + 1);
        return ret;
    }
};

QTEST_GUILESS_MAIN(TestFile)
#include "testFile.moc"
