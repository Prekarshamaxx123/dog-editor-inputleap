/*
 * InputLeap -- mouse and keyboard sharing utility
 * Copyright (C) 2026 dog-editor-inputleap contributors
 *
 * This package is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * found in the file LICENSE that should have accompanied this file.
 */

#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMimeDatabase>
#include <QString>
#include <QtEndian>
#include <QtGlobal>

namespace fileshare {

constexpr quint16 DEFAULT_TCP_PORT = 24802;
constexpr quint16 DEFAULT_UDP_PORT = 24803;
constexpr qint64 CHUNK_SIZE = 65536; // 64 KB

const char DISCOVER_PREFIX[] = "DOG_INPUTLEAP_DISCOVER|";
const char HERE_PREFIX[] = "DOG_INPUTLEAP_HERE|";

enum class MsgType : quint8 {
    ListReq = 1,
    ListResp = 2,
    UploadStart = 3,
    UploadReady = 4,
    FileChunk = 5,
    UploadEnd = 6,
    DownloadReq = 7,
    DownloadStart = 8,
    TransferDone = 9,
    Cancel = 10,
    Ping = 11,
    Pong = 12,
    RegisterPeer = 13,
    GetPeers = 14,
    PeersResp = 15
};

inline QByteArray packMessage(MsgType type, const QByteArray& payload = QByteArray())
{
    const quint32 totalLen = static_cast<quint32>(1 + payload.size());
    QByteArray packet;
    packet.resize(4 + 1 + payload.size());
    qToBigEndian<quint32>(totalLen, reinterpret_cast<uchar*>(packet.data()));
    packet[4] = static_cast<char>(type);
    if (!payload.isEmpty()) {
        memcpy(packet.data() + 5, payload.constData(), static_cast<size_t>(payload.size()));
    }
    return packet;
}

inline QString formatSize(qint64 bytes)
{
    if (bytes < 0) {
        return QString();
    }
    if (bytes < 1024) {
        return QString("%1 B").arg(bytes);
    }
    const double kb = bytes / 1024.0;
    if (kb < 1024.0) {
        return QString("%1 KB").arg(kb, 0, 'f', 1);
    }
    const double mb = kb / 1024.0;
    if (mb < 1024.0) {
        return QString("%1 MB").arg(mb, 0, 'f', 1);
    }
    const double gb = mb / 1024.0;
    return QString("%1 GB").arg(gb, 0, 'f', 2);
}

inline QJsonObject buildDirectoryListing(const QString& requestedPath)
{
    QString targetPath = requestedPath.trimmed();
    if (targetPath.isEmpty()) {
        targetPath = QDir::homePath();
    }

    QDir dir(targetPath);
    QJsonObject resp;
    if (!dir.exists()) {
        resp["ok"] = false;
        resp["error"] = QString("Directory does not exist: %1").arg(targetPath);
        resp["path"] = targetPath;
        resp["entries"] = QJsonArray();
        return resp;
    }

    const QString canonical = dir.absolutePath();
    resp["ok"] = true;
    resp["error"] = QString();
    resp["path"] = canonical;

    const QFileInfoList list = dir.entryInfoList(
        QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot,
        QDir::DirsFirst | QDir::IgnoreCase | QDir::Name);

    QMimeDatabase mimeDb;
    QJsonArray entries;
    for (const QFileInfo& fi : list) {
        QJsonObject obj;
        obj["name"] = fi.fileName();
        obj["isDir"] = fi.isDir();
        obj["size"] = fi.isDir() ? 0 : fi.size();
        if (fi.isDir()) {
            obj["type"] = QStringLiteral("File folder");
        } else {
            const QString comment = mimeDb.mimeTypeForFile(fi, QMimeDatabase::MatchExtension).comment();
            obj["type"] = comment.isEmpty() ? QStringLiteral("File") : comment;
        }
        obj["modified"] = fi.lastModified().toString(QStringLiteral("yyyy-MM-dd HH:mm"));
        entries.append(obj);
    }

    resp["entries"] = entries;
    return resp;
}

} // namespace fileshare
