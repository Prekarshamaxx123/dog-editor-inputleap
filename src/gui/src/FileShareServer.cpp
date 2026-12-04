/*
 * InputLeap -- mouse and keyboard sharing utility
 * Copyright (C) 2026 dog-editor-inputleap contributors
 *
 * This package is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * found in the file LICENSE that should have accompanied this file.
 */

#include "FileShareServer.h"
#include "FileShareProtocol.h"

#include <QDir>
#include <QFileInfo>
#include <QDateTime>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtEndian>

FileShareSession::FileShareSession(QTcpSocket* socket, FileShareServer* server, QObject* parent)
    : QObject(parent)
    , socket_(socket)
    , server_(server)
{
    socket_->setParent(this);
    connect(socket_, &QTcpSocket::readyRead, this, &FileShareSession::onReadyRead);
    connect(socket_, &QTcpSocket::bytesWritten, this, &FileShareSession::onBytesWritten);
    connect(socket_, &QTcpSocket::disconnected, this, &FileShareSession::onDisconnected);
}

FileShareSession::~FileShareSession()
{
    cleanupTransfer(true);
}

void FileShareSession::onDisconnected()
{
    cleanupTransfer(true);
    deleteLater();
}

void FileShareSession::cleanupTransfer(bool removePartialUpload)
{
    if (uploadActive_) {
        const QString path = uploadFile_.fileName();
        uploadFile_.close();
        if (removePartialUpload && !path.isEmpty()) {
            QFile::remove(path);
        }
        uploadActive_ = false;
    }
    if (downloadActive_) {
        downloadFile_.close();
        downloadActive_ = false;
        downloadRemaining_ = 0;
    }
}

void FileShareSession::onReadyRead()
{
    readBuffer_.append(socket_->readAll());

    while (readBuffer_.size() >= 4) {
        const quint32 payloadLen = qFromBigEndian<quint32>(
            reinterpret_cast<const uchar*>(readBuffer_.constData()));
        if (payloadLen == 0 || payloadLen > 64 * 1024 * 1024) {
            socket_->disconnectFromHost();
            return;
        }
        if (readBuffer_.size() < static_cast<int>(4 + payloadLen)) {
            break;
        }

        const quint8 type = static_cast<quint8>(readBuffer_[4]);
        const QByteArray payload = readBuffer_.mid(5, static_cast<int>(payloadLen) - 1);
        readBuffer_.remove(0, static_cast<int>(4 + payloadLen));

        handleMessage(type, payload);
    }
}

void FileShareSession::handleMessage(quint8 type, const QByteArray& payload)
{
    using fileshare::MsgType;
    const MsgType msgType = static_cast<MsgType>(type);

    switch (msgType) {
    case MsgType::Ping: {
        QJsonObject obj;
        obj["screenName"] = server_ ? server_->screenName() : QString();
        obj["tcpPort"] = server_ ? static_cast<int>(server_->tcpPort()) : fileshare::DEFAULT_TCP_PORT;
        socket_->write(fileshare::packMessage(
            MsgType::Pong, QJsonDocument(obj).toJson(QJsonDocument::Compact)));
        break;
    }

    case MsgType::RegisterPeer: {
        const QJsonObject req = QJsonDocument::fromJson(payload).object();
        const QString name = req["screenName"].toString();
        const quint16 port = static_cast<quint16>(req["tcpPort"].toInt(fileshare::DEFAULT_TCP_PORT));
        const QString peerIp = QHostAddress(socket_->peerAddress().toIPv4Address()).toString();
        if (server_ && !peerIp.isEmpty() && peerIp != QLatin1String("0.0.0.0")) {
            server_->registerPeer(name, peerIp, port);
        }
        QJsonObject obj;
        obj["ok"] = true;
        socket_->write(fileshare::packMessage(
            MsgType::Pong, QJsonDocument(obj).toJson(QJsonDocument::Compact)));
        break;
    }

    case MsgType::GetPeers: {
        QJsonObject resp;
        resp["screenName"] = server_ ? server_->screenName() : QString();
        resp["tcpPort"] = server_ ? static_cast<int>(server_->tcpPort()) : fileshare::DEFAULT_TCP_PORT;
        QJsonArray arr;
        if (server_) {
            const auto peers = server_->registeredPeers();
            for (const auto& p : peers) {
                QJsonObject o;
                o["screenName"] = p.screenName;
                o["host"] = p.host;
                o["port"] = static_cast<int>(p.port);
                arr.append(o);
            }
        }
        resp["peers"] = arr;
        socket_->write(fileshare::packMessage(
            MsgType::PeersResp, QJsonDocument(resp).toJson(QJsonDocument::Compact)));
        break;
    }

    case MsgType::ListReq: {
        const QString reqPath = QString::fromUtf8(payload);
        const QJsonObject resp = fileshare::buildDirectoryListing(reqPath);
        socket_->write(fileshare::packMessage(
            MsgType::ListResp, QJsonDocument(resp).toJson(QJsonDocument::Compact)));
        break;
    }

    case MsgType::UploadStart: {
        cleanupTransfer(true);
        const QJsonObject req = QJsonDocument::fromJson(payload).object();
        const QString remotePath = req["remotePath"].toString();

        QJsonObject resp;
        if (remotePath.isEmpty()) {
            resp["ok"] = false;
            resp["error"] = QStringLiteral("Empty destination path");
            socket_->write(fileshare::packMessage(
                MsgType::UploadReady, QJsonDocument(resp).toJson(QJsonDocument::Compact)));
            return;
        }

        QFileInfo fi(remotePath);
        QDir().mkpath(fi.absolutePath());
        uploadFile_.setFileName(remotePath);
        if (!uploadFile_.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            resp["ok"] = false;
            resp["error"] = QString("Cannot open file for writing: %1").arg(uploadFile_.errorString());
            socket_->write(fileshare::packMessage(
                MsgType::UploadReady, QJsonDocument(resp).toJson(QJsonDocument::Compact)));
            return;
        }

        uploadActive_ = true;
        resp["ok"] = true;
        resp["error"] = QString();
        socket_->write(fileshare::packMessage(
            MsgType::UploadReady, QJsonDocument(resp).toJson(QJsonDocument::Compact)));
        break;
    }

    case MsgType::FileChunk: {
        if (uploadActive_ && uploadFile_.isOpen()) {
            if (uploadFile_.write(payload) != payload.size()) {
                QJsonObject resp;
                resp["ok"] = false;
                resp["error"] = QString("Write error: %1").arg(uploadFile_.errorString());
                cleanupTransfer(true);
                socket_->write(fileshare::packMessage(
                    MsgType::TransferDone, QJsonDocument(resp).toJson(QJsonDocument::Compact)));
            }
        }
        break;
    }

    case MsgType::UploadEnd: {
        QJsonObject resp;
        if (uploadActive_) {
            uploadFile_.flush();
            uploadFile_.close();
            uploadActive_ = false;
            resp["ok"] = true;
            resp["error"] = QString();
        } else {
            resp["ok"] = false;
            resp["error"] = QStringLiteral("No active upload");
        }
        socket_->write(fileshare::packMessage(
            MsgType::TransferDone, QJsonDocument(resp).toJson(QJsonDocument::Compact)));
        break;
    }

    case MsgType::DownloadReq: {
        cleanupTransfer(true);
        const QJsonObject req = QJsonDocument::fromJson(payload).object();
        const QString remotePath = req["remotePath"].toString();
        QFileInfo fi(remotePath);

        QJsonObject resp;
        if (!fi.exists() || !fi.isFile()) {
            resp["ok"] = false;
            resp["error"] = QString("File not found: %1").arg(remotePath);
            socket_->write(fileshare::packMessage(
                MsgType::DownloadStart, QJsonDocument(resp).toJson(QJsonDocument::Compact)));
            return;
        }

        downloadFile_.setFileName(remotePath);
        if (!downloadFile_.open(QIODevice::ReadOnly)) {
            resp["ok"] = false;
            resp["error"] = QString("Cannot open file: %1").arg(downloadFile_.errorString());
            socket_->write(fileshare::packMessage(
                MsgType::DownloadStart, QJsonDocument(resp).toJson(QJsonDocument::Compact)));
            return;
        }

        downloadActive_ = true;
        downloadRemaining_ = downloadFile_.size();
        resp["ok"] = true;
        resp["error"] = QString();
        resp["name"] = fi.fileName();
        resp["size"] = downloadRemaining_;
        socket_->write(fileshare::packMessage(
            MsgType::DownloadStart, QJsonDocument(resp).toJson(QJsonDocument::Compact)));

        sendNextDownloadChunk();
        break;
    }

    case MsgType::Cancel: {
        cleanupTransfer(true);
        break;
    }

    default:
        break;
    }
}

void FileShareSession::onBytesWritten(qint64 /*bytes*/)
{
    if (downloadActive_) {
        sendNextDownloadChunk();
    }
}

void FileShareSession::sendNextDownloadChunk()
{
    using fileshare::MsgType;
    while (downloadActive_ && socket_->bytesToWrite() < 256 * 1024) {
        if (downloadRemaining_ <= 0) {
            downloadFile_.close();
            downloadActive_ = false;
            QJsonObject done;
            done["ok"] = true;
            done["error"] = QString();
            socket_->write(fileshare::packMessage(
                MsgType::TransferDone, QJsonDocument(done).toJson(QJsonDocument::Compact)));
            return;
        }

        const QByteArray chunk = downloadFile_.read(fileshare::CHUNK_SIZE);
        if (chunk.isEmpty()) {
            downloadFile_.close();
            downloadActive_ = false;
            QJsonObject done;
            done["ok"] = false;
            done["error"] = QStringLiteral("Unexpected read error");
            socket_->write(fileshare::packMessage(
                MsgType::TransferDone, QJsonDocument(done).toJson(QJsonDocument::Compact)));
            return;
        }

        downloadRemaining_ -= chunk.size();
        socket_->write(fileshare::packMessage(MsgType::FileChunk, chunk));
    }
}

FileShareServer::FileShareServer(QObject* parent)
    : QObject(parent)
{
    connect(&tcpServer_, &QTcpServer::newConnection, this, &FileShareServer::onNewConnection);
    connect(&udpSocket_, &QUdpSocket::readyRead, this, &FileShareServer::onUdpReadyRead);
}

FileShareServer::~FileShareServer()
{
    stop();
}

bool FileShareServer::start(const QString& screenName)
{
    screenName_ = screenName;

    if (!tcpServer_.isListening()) {
        bool bound = false;
        for (quint16 offset = 0; offset <= 10; ++offset) {
            if (tcpServer_.listen(QHostAddress::AnyIPv4, fileshare::DEFAULT_TCP_PORT + offset)) {
                bound = true;
                break;
            }
        }
        if (!bound) {
            tcpServer_.listen(QHostAddress::AnyIPv4, 0);
        }
    }

    if (udpSocket_.state() != QAbstractSocket::BoundState) {
        udpSocket_.bind(QHostAddress::AnyIPv4, fileshare::DEFAULT_UDP_PORT,
                        QUdpSocket::ShareAddress | QUdpSocket::ReuseAddressHint);
    }

    return tcpServer_.isListening();
}

void FileShareServer::stop()
{
    if (tcpServer_.isListening()) {
        tcpServer_.close();
    }
    if (udpSocket_.state() == QAbstractSocket::BoundState) {
        udpSocket_.close();
    }
    registeredPeers_.clear();
}

void FileShareServer::setScreenName(const QString& screenName)
{
    screenName_ = screenName;
}

void FileShareServer::registerPeer(const QString& screenName, const QString& host, quint16 port)
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    for (auto& p : registeredPeers_) {
        if (p.host == host && p.port == port) {
            if (!screenName.isEmpty()) {
                p.screenName = screenName;
            }
            p.lastSeenMs = now;
            return;
        }
    }
    registeredPeers_.append(RegisteredPeer{screenName, host, port, now});
}

QList<FileShareServer::RegisteredPeer> FileShareServer::registeredPeers() const
{
    const qint64 cutoff = QDateTime::currentMSecsSinceEpoch() - 3600 * 1000; // 1 hour
    QList<RegisteredPeer> result;
    for (const auto& p : registeredPeers_) {
        if (p.lastSeenMs >= cutoff) {
            result.append(p);
        }
    }
    return result;
}

void FileShareServer::onNewConnection()
{
    while (tcpServer_.hasPendingConnections()) {
        QTcpSocket* client = tcpServer_.nextPendingConnection();
        if (client) {
            new FileShareSession(client, this, this);
        }
    }
}

void FileShareServer::onUdpReadyRead()
{
    while (udpSocket_.hasPendingDatagrams()) {
        QByteArray datagram;
        datagram.resize(static_cast<int>(udpSocket_.pendingDatagramSize()));
        QHostAddress senderAddr;
        quint16 senderPort = 0;
        udpSocket_.readDatagram(datagram.data(), datagram.size(), &senderAddr, &senderPort);

        const QString msg = QString::fromUtf8(datagram);
        if (msg.startsWith(QLatin1String(fileshare::DISCOVER_PREFIX))) {
            const QString reply = QString("%1%2|%3")
                                      .arg(QLatin1String(fileshare::HERE_PREFIX),
                                           screenName_,
                                           QString::number(tcpServer_.serverPort()));
            udpSocket_.writeDatagram(reply.toUtf8(), senderAddr, senderPort);
        }
    }
}
