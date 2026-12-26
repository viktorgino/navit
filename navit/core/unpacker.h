#pragma once

#include <atomic>
#include <functional>

#include <QByteArray>
#include <QString>

#include "navit_core_export.h"

enum class UnpackResult {
    Done,
    Stopped,  /**< By the caller */
    Damaged,  /**< It isn't what the caller expects, or needs too much memory */
    CantRead, /**< The disk has a problem with the packed file */
    CantWrite /**< The disk is full, or has a problem */
};

/** @brief A file that was compressed with zstd, and what has to be in it */
struct UnpackRequest {
    QString packed;
    QString file; /**< Where to write it, another one is replaced. It is deleted if this fails. */
    qint64 size = 0;
    QByteArray sha256; /**< Of the result, in hexadecimal */
};

/** @brief Tells how it goes on, by the same thread */
struct UnpackWatcher {
    const std::atomic<bool> *stop = nullptr;
    std::function<void(qint64 written)> progress = {};
    /** For tests: before each part is written, `false` if the disk is full */
    std::function<bool()> before_write = {};
};

/**
 * @brief Unpack a file that may come from somebody who means harm
 *
 * It stops as soon as there is more than expected, so a small file can't fill the disk. The hash is computed while it
 * is written, and everything is on the disk when this returns. One frame of zstd is allowed and nothing behind it.
 *
 * It needs up to 128 MB of memory for files that were made with `--long=27`, others are refused if they need more.
 */
NAVIT_CORE_EXPORT UnpackResult unpack_file(const UnpackRequest &request, const UnpackWatcher &watcher = {});
