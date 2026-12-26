#include "core/unpacker.h"

#include <memory>

#include <QCryptographicHash>
#include <QFile>

#include <zstd.h>

#include "core/disk_files.h"
#include "core/logging.h"

/** What the format of the packages allows, see docs/package.rst */
static constexpr int longest_window = 27;
/** Small enough to stop quickly */
static constexpr qint64 block_size = 1024 * 1024;
/** Otherwise the system keeps hundreds of MB to write, and everything else on the disk has to wait for them at the end
 */
static constexpr qint64 flush_size = 64 * 1024 * 1024;

namespace {

class Unpacker {
   public:
    Unpacker(const UnpackRequest &request, const UnpackWatcher &watcher) : m_request(request), m_watcher(watcher) {}

    UnpackResult run() {
        m_packed.setFileName(m_request.packed);
        if (!m_packed.open(QIODevice::ReadOnly | QIODevice::Unbuffered)) return UnpackResult::CantRead;
        /* the old file can have a second name in the folder of another map, so it must not be changed */
        if (!DiskFiles::remove(m_request.file)) return UnpackResult::CantWrite;
        m_file.setFileName(m_request.file);
        if (!m_file.open(QIODevice::WriteOnly | QIODevice::Unbuffered)) return UnpackResult::CantWrite;
        UnpackResult ret = unpack();
        if (ret == UnpackResult::Done && !DiskFiles::sync(m_file)) ret = UnpackResult::CantWrite;
        m_file.close();
        if (ret != UnpackResult::Done) DiskFiles::remove(m_request.file);
        return ret;
    }

   private:
    struct Free {
        void operator()(ZSTD_DCtx *context) const { ZSTD_freeDCtx(context); }
    };

    const UnpackRequest &m_request;
    const UnpackWatcher &m_watcher;
    QFile m_packed, m_file;
    QCryptographicHash m_hash{QCryptographicHash::Sha256};
    qint64 m_written = 0, m_flushed = 0;

    UnpackResult damaged(const char *reason) const {
        qCWarning(lcCore) << "Can't unpack" << m_request.packed << reason << "at" << m_written;
        return UnpackResult::Damaged;
    }

    UnpackResult unpack() {
        const std::unique_ptr<ZSTD_DCtx, Free> context(ZSTD_createDCtx());
        if (!context || ZSTD_isError(ZSTD_DCtx_setParameter(context.get(), ZSTD_d_windowLogMax, longest_window)))
            return damaged("no memory");
        QByteArray packed(block_size, Qt::Uninitialized), plain(block_size, Qt::Uninitialized);
        std::size_t left = 1; /* 0 at the end of the frame */
        for (;;) {
            const qint64 count = m_packed.read(packed.data(), packed.size());
            if (count < 0) return UnpackResult::CantRead;
            if (count == 0) break;
            ZSTD_inBuffer in{packed.constData(), static_cast<std::size_t>(count), 0};
            /* also without new data if there wasn't enough room for the result */
            for (bool is_full = false; in.pos < in.size || is_full;) {
                if (m_watcher.stop && *m_watcher.stop) return UnpackResult::Stopped;
                if (left == 0) return damaged("something is behind the end");
                ZSTD_outBuffer out{plain.data(), static_cast<std::size_t>(plain.size()), 0};
                left = ZSTD_decompressStream(context.get(), &out, &in);
                if (ZSTD_isError(left)) return damaged(ZSTD_getErrorName(left));
                is_full = left != 0 && out.pos == out.size;
                const UnpackResult result = write(plain.constData(), static_cast<qint64>(out.pos));
                if (result != UnpackResult::Done) return result;
            }
        }
        if (left != 0) return damaged("the end is missing");
        if (m_written != m_request.size) return damaged("too short");
        if (m_hash.result() != QByteArray::fromHex(m_request.sha256)) return damaged("wrong hash");
        return UnpackResult::Done;
    }

    UnpackResult write(const char *data, qint64 count) {
        if (count == 0) return UnpackResult::Done;
        if (count > m_request.size - m_written) return damaged("too long");
        const bool may_write = !m_watcher.before_write || m_watcher.before_write();
        if (!may_write || m_file.write(data, count) != count) return UnpackResult::CantWrite;
        m_hash.addData(QByteArrayView(data, count));
        m_written += count;
        if (m_written - m_flushed >= flush_size) {
            if (!DiskFiles::sync(m_file)) return UnpackResult::CantWrite;
            m_flushed = m_written;
        }
        if (m_watcher.progress) m_watcher.progress(m_written);
        return UnpackResult::Done;
    }
};

}  // namespace

UnpackResult unpack_file(const UnpackRequest &request, const UnpackWatcher &watcher) {
    return Unpacker(request, watcher).run();
}
