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
#include <QFile>
#include <QObject>
#include <QString>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUdpSocket>

class FileShareServer;

class FileShareSession : public QObject
{
    Q_OBJECT

public:
    explicit FileShareSession(QTcpSocket* socket, FileShareServer* server, QObject* parent = nullptr);
    ~FileShareSession() override;

private slots:
    void onReadyRead();
    void onBytesWritten(qint64 bytes);
    void onDisconnected();

private:
    void handleMessage(quint8 type, const QByteArray& payload);
    void sendNextDownloadChunk();
    void cleanupTransfer(bool removePartialUpload);

    QTcpSocket* socket_;
    FileShareServer* server_;
    QByteArray readBuffer_;

    // Active upload state (receiving file from remote)
    QFile uploadFile_;
    bool uploadActive_ = false;

    // Active download state (sending file to remote)
    QFile downloadFile_;
    bool downloadActive_ = false;
    qint64 downloadRemaining_ = 0;
};

class FileShareServer : public QObject
{
    Q_OBJECT

public:
    struct RegisteredPeer {
        QString screenName;
        QString host;
        quint16 port;
        qint64 lastSeenMs;
    };

    explicit FileShareServer(QObject* parent = nullptr);
    ~FileShareServer() override;

    bool start(const QString& screenName);
    void stop();
    void setScreenName(const QString& screenName);
    QString screenName() const { return screenName_; }
    quint16 tcpPort() const { return tcpServer_.serverPort(); }
    bool isListening() const { return tcpServer_.isListening(); }

    void registerPeer(const QString& screenName, const QString& host, quint16 port);
    QList<RegisteredPeer> registeredPeers() const;

private slots:
    void onNewConnection();
    void onUdpReadyRead();

private:
    QTcpServer tcpServer_;
    QUdpSocket udpSocket_;
    QString screenName_;
    QList<RegisteredPeer> registeredPeers_;
};
