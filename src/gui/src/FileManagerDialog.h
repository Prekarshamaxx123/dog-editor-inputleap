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
#include <QDialog>
#include <QFile>
#include <QFileIconProvider>
#include <QList>
#include <QPair>
#include <QString>
#include <QTcpSocket>
#include <QUdpSocket>
#include <memory>

namespace Ui {
class FileManagerDialog;
}

class FileManagerDialog : public QDialog
{
    Q_OBJECT

public:
    struct PeerInfo {
        QString displayName;
        QString host;
        quint16 port;
    };

    explicit FileManagerDialog(quint16 localServerPort, class FileShareServer* localServer, QWidget* parent = nullptr);
    ~FileManagerDialog() override;

    void setKnownPeerHints(const QStringList& hostHints);

public slots:
    void refreshDevices();

private slots:
    void onDeviceSelectionChanged(int index);
    void onDirectConnectClicked();
    void onUdpReadyRead();

    void onLocalUpClicked();
    void onLocalHomeClicked();
    void onLocalRefreshClicked();
    void onLocalPathEntered();
    void onLocalItemDoubleClicked(int row, int column);
    void onLocalSelectionChanged();

    void onRemoteUpClicked();
    void onRemoteHomeClicked();
    void onRemoteRefreshClicked();
    void onRemotePathEntered();
    void onRemoteItemDoubleClicked(int row, int column);
    void onRemoteSelectionChanged();

    void onUploadClicked();
    void onDownloadClicked();
    void onCancelClicked();

    void onSocketConnected();
    void onSocketDisconnected();
    void onSocketReadyRead();
    void onSocketBytesWritten(qint64 bytes);
    void onSocketError();

private:
    enum class TransferMode {
        None,
        Uploading,
        Downloading
    };

    void setupIconsAndTables();
    void sendUdpProbes();
    void probePeerViaTcp(const QString& host, quint16 port);
    void loadLocalDirectory(const QString& path);
    void requestRemoteDirectory(const QString& path);
    void connectToPeer(const PeerInfo& peer);
    void disconnectFromPeer();
    void addOrSelectPeer(const QString& displayName, const QString& host, quint16 port, bool selectIt);
    bool isLocalAddress(const QString& host) const;
    void handleRemoteMessage(quint8 type, const QByteArray& payload);
    void sendNextUploadChunk();
    void finishTransfer(bool ok, const QString& statusMessage);
    void updateTransferButtons();

    std::unique_ptr<Ui::FileManagerDialog> ui_;
    quint16 localServerPort_;
    class FileShareServer* localServer_ = nullptr;
    QStringList knownHostHints_;
    QList<PeerInfo> peers_;

    QUdpSocket udpSocket_;
    QTcpSocket tcpSocket_;
    QByteArray readBuffer_;

    QFileIconProvider iconProvider_;
    QString localCurrentPath_;
    QString remoteCurrentPath_;
    bool remoteConnected_ = false;
    QString connectedPeerLabel_;

    TransferMode transferMode_ = TransferMode::None;
    QFile transferFile_;
    qint64 transferTotalBytes_ = 0;
    qint64 transferDoneBytes_ = 0;
    QString activeTransferName_;
    bool suppressComboSignal_ = false;
};
