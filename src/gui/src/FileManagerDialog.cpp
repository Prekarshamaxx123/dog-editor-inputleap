/*
 * InputLeap -- mouse and keyboard sharing utility
 * Copyright (C) 2026 dog-editor-inputleap contributors
 *
 * This package is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * found in the file LICENSE that should have accompanied this file.
 */

#include "FileManagerDialog.h"
#include "ui_FileManagerDialog.h"
#include "FileShareProtocol.h"
#include "FileShareServer.h"

#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QHeaderView>
#include <QHostAddress>
#include <QHostInfo>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QMimeDatabase>
#include <QNetworkInterface>
#include <QStyle>
#include <QTableWidgetItem>
#include <QTimer>
#include <QtEndian>

namespace {
constexpr int COL_NAME = 0;
constexpr int COL_SIZE = 1;
constexpr int COL_TYPE = 2;
constexpr int COL_MODIFIED = 3;

constexpr int ROLE_IS_DIR = Qt::UserRole;
constexpr int ROLE_FULL_PATH = Qt::UserRole + 1;
constexpr int ROLE_RAW_SIZE = Qt::UserRole + 2;
} // namespace

FileManagerDialog::FileManagerDialog(quint16 localServerPort, FileShareServer* localServer, QWidget* parent)
    : QDialog(parent, Qt::Window)
    , ui_(std::make_unique<Ui::FileManagerDialog>())
    , localServerPort_(localServerPort)
    , localServer_(localServer)
{
    ui_->setupUi(this);
    setupIconsAndTables();

    connect(ui_->m_pButtonRefreshDevices, &QPushButton::clicked, this, &FileManagerDialog::refreshDevices);
    connect(ui_->m_pButtonDirectConnect, &QPushButton::clicked, this, &FileManagerDialog::onDirectConnectClicked);
    connect(ui_->m_pComboDevices, QOverload<int>::of(&QComboBox::activated),
            this, &FileManagerDialog::onDeviceSelectionChanged);

    connect(ui_->m_pButtonLocalUp, &QPushButton::clicked, this, &FileManagerDialog::onLocalUpClicked);
    connect(ui_->m_pButtonLocalHome, &QPushButton::clicked, this, &FileManagerDialog::onLocalHomeClicked);
    connect(ui_->m_pButtonLocalRefresh, &QPushButton::clicked, this, &FileManagerDialog::onLocalRefreshClicked);
    connect(ui_->m_pEditLocalPath, &QLineEdit::returnPressed, this, &FileManagerDialog::onLocalPathEntered);
    connect(ui_->m_pTableLocal, &QTableWidget::cellDoubleClicked, this, &FileManagerDialog::onLocalItemDoubleClicked);
    connect(ui_->m_pTableLocal, &QTableWidget::itemSelectionChanged, this, &FileManagerDialog::onLocalSelectionChanged);

    connect(ui_->m_pButtonRemoteUp, &QPushButton::clicked, this, &FileManagerDialog::onRemoteUpClicked);
    connect(ui_->m_pButtonRemoteHome, &QPushButton::clicked, this, &FileManagerDialog::onRemoteHomeClicked);
    connect(ui_->m_pButtonRemoteRefresh, &QPushButton::clicked, this, &FileManagerDialog::onRemoteRefreshClicked);
    connect(ui_->m_pEditRemotePath, &QLineEdit::returnPressed, this, &FileManagerDialog::onRemotePathEntered);
    connect(ui_->m_pTableRemote, &QTableWidget::cellDoubleClicked, this, &FileManagerDialog::onRemoteItemDoubleClicked);
    connect(ui_->m_pTableRemote, &QTableWidget::itemSelectionChanged, this, &FileManagerDialog::onRemoteSelectionChanged);

    connect(ui_->m_pButtonUpload, &QPushButton::clicked, this, &FileManagerDialog::onUploadClicked);
    connect(ui_->m_pButtonDownload, &QPushButton::clicked, this, &FileManagerDialog::onDownloadClicked);
    connect(ui_->m_pButtonCancel, &QPushButton::clicked, this, &FileManagerDialog::onCancelClicked);
    connect(ui_->m_pButtonClose, &QPushButton::clicked, this, &QDialog::close);

    connect(&udpSocket_, &QUdpSocket::readyRead, this, &FileManagerDialog::onUdpReadyRead);
    udpSocket_.bind(QHostAddress::AnyIPv4, 0);

    connect(&tcpSocket_, &QTcpSocket::connected, this, &FileManagerDialog::onSocketConnected);
    connect(&tcpSocket_, &QTcpSocket::disconnected, this, &FileManagerDialog::onSocketDisconnected);
    connect(&tcpSocket_, &QTcpSocket::readyRead, this, &FileManagerDialog::onSocketReadyRead);
    connect(&tcpSocket_, &QTcpSocket::bytesWritten, this, &FileManagerDialog::onSocketBytesWritten);
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
    connect(&tcpSocket_, &QAbstractSocket::errorOccurred, this, &FileManagerDialog::onSocketError);
#else
    connect(&tcpSocket_, QOverload<QAbstractSocket::SocketError>::of(&QAbstractSocket::error),
            this, &FileManagerDialog::onSocketError);
#endif

    loadLocalDirectory(QDir::homePath());
    refreshDevices();
}

FileManagerDialog::~FileManagerDialog()
{
    if (transferMode_ != TransferMode::None) {
        onCancelClicked();
    }
    disconnectFromPeer();
}

void FileManagerDialog::setupIconsAndTables()
{
    QStyle* style = QApplication::style();
    ui_->m_pButtonRefreshDevices->setIcon(style->standardIcon(QStyle::SP_BrowserReload));
    ui_->m_pButtonDirectConnect->setIcon(style->standardIcon(QStyle::SP_ComputerIcon));

    ui_->m_pButtonLocalUp->setIcon(style->standardIcon(QStyle::SP_ArrowUp));
    ui_->m_pButtonLocalHome->setIcon(style->standardIcon(QStyle::SP_DirHomeIcon));
    ui_->m_pButtonLocalRefresh->setIcon(style->standardIcon(QStyle::SP_BrowserReload));

    ui_->m_pButtonRemoteUp->setIcon(style->standardIcon(QStyle::SP_ArrowUp));
    ui_->m_pButtonRemoteHome->setIcon(style->standardIcon(QStyle::SP_DirHomeIcon));
    ui_->m_pButtonRemoteRefresh->setIcon(style->standardIcon(QStyle::SP_BrowserReload));

    ui_->m_pButtonUpload->setIcon(style->standardIcon(QStyle::SP_ArrowRight));
    ui_->m_pButtonDownload->setIcon(style->standardIcon(QStyle::SP_ArrowLeft));
    ui_->m_pButtonCancel->setIcon(style->standardIcon(QStyle::SP_DialogCancelButton));
    ui_->m_pButtonClose->setIcon(style->standardIcon(QStyle::SP_DialogCloseButton));

    auto configureTable = [](QTableWidget* table) {
        table->verticalHeader()->setVisible(true);
        table->verticalHeader()->setDefaultSectionSize(24);
        table->horizontalHeader()->setStretchLastSection(true);
        table->setColumnWidth(COL_NAME, 160);
        table->setColumnWidth(COL_SIZE, 80);
        table->setColumnWidth(COL_TYPE, 100);
        table->setAlternatingRowColors(false);
    };

    configureTable(ui_->m_pTableLocal);
    configureTable(ui_->m_pTableRemote);
}

void FileManagerDialog::setKnownPeerHints(const QStringList& hostHints)
{
    knownHostHints_ = hostHints;
}

bool FileManagerDialog::isLocalAddress(const QString& host) const
{
    const QHostAddress addr(host);
    if (addr.isLoopback()) {
        return true;
    }
    const QList<QHostAddress> locals = QNetworkInterface::allAddresses();
    for (const QHostAddress& local : locals) {
        if (local == addr) {
            return true;
        }
    }
    return false;
}

void FileManagerDialog::refreshDevices()
{
    const int curIdx = ui_->m_pComboDevices->currentIndex();
    const QString prevKey = (curIdx >= 1 && (curIdx - 1) < peers_.size())
                                ? QString("%1:%2")
                                      .arg(peers_[curIdx - 1].host)
                                      .arg(peers_[curIdx - 1].port)
                                : QString();

    suppressComboSignal_ = true;
    ui_->m_pComboDevices->clear();
    ui_->m_pComboDevices->addItem(tr("-- Select Device --"));
    peers_.clear();
    suppressComboSignal_ = false;

    if (!prevKey.isEmpty() && remoteConnected_ && !connectedPeerLabel_.isEmpty()) {
        const QStringList parts = prevKey.split(':');
        if (parts.size() == 2) {
            suppressComboSignal_ = true;
            peers_.append(PeerInfo{connectedPeerLabel_, parts[0], static_cast<quint16>(parts[1].toUShort())});
            ui_->m_pComboDevices->addItem(connectedPeerLabel_);
            ui_->m_pComboDevices->setCurrentIndex(1);
            suppressComboSignal_ = false;
        }
    }

    // 1. Add peers registered on our local FileShareServer (e.g. up to 10+ connected clients)
    if (localServer_) {
        const auto regPeers = localServer_->registeredPeers();
        for (const auto& rp : regPeers) {
            if (isLocalAddress(rp.host)) {
                continue;
            }
            const QString label = rp.screenName.isEmpty()
                                      ? QString("%1:%2").arg(rp.host).arg(rp.port)
                                      : QString("%1 (%2:%3)").arg(rp.screenName, rp.host).arg(rp.port);
            addOrSelectPeer(label, rp.host, rp.port, false);
        }
    }

    // 2. Send UDP LAN broadcast probes (immediately and once more after 350ms)
    sendUdpProbes();
    QTimer::singleShot(350, this, [this]() { sendUdpProbes(); });

    // 3. Direct TCP probe + GetPeers for known InputLeap server/client hints (works even when UDP broadcast is blocked)
    for (const QString& hint : knownHostHints_) {
        const QString trimmed = hint.trimmed();
        if (trimmed.isEmpty()) {
            continue;
        }
        QHostAddress addr(trimmed);
        if (!addr.isNull()) {
            probePeerViaTcp(addr.toString(), fileshare::DEFAULT_TCP_PORT);
        } else {
            QHostInfo::lookupHost(trimmed, this, [this](const QHostInfo& info) {
                for (const QHostAddress& a : info.addresses()) {
                    if (a.protocol() == QAbstractSocket::IPv4Protocol) {
                        probePeerViaTcp(a.toString(), fileshare::DEFAULT_TCP_PORT);
                        break;
                    }
                }
            });
        }
    }
}

void FileManagerDialog::sendUdpProbes()
{
    const QByteArray probe = QByteArray(fileshare::DISCOVER_PREFIX) + "probe";

    const QList<QNetworkInterface> ifaces = QNetworkInterface::allInterfaces();
    for (const QNetworkInterface& iface : ifaces) {
        if (!(iface.flags() & QNetworkInterface::IsUp) ||
            (iface.flags() & QNetworkInterface::IsLoopBack)) {
            continue;
        }
        for (const QNetworkAddressEntry& entry : iface.addressEntries()) {
            if (entry.ip().protocol() == QAbstractSocket::IPv4Protocol && !entry.broadcast().isNull()) {
                udpSocket_.writeDatagram(probe, entry.broadcast(), fileshare::DEFAULT_UDP_PORT);
            }
        }
    }
    udpSocket_.writeDatagram(probe, QHostAddress::Broadcast, fileshare::DEFAULT_UDP_PORT);

    for (const QString& hint : knownHostHints_) {
        const QString trimmed = hint.trimmed();
        if (!trimmed.isEmpty()) {
            QHostAddress addr(trimmed);
            if (!addr.isNull()) {
                udpSocket_.writeDatagram(probe, addr, fileshare::DEFAULT_UDP_PORT);
            }
        }
    }
}

void FileManagerDialog::probePeerViaTcp(const QString& host, quint16 port)
{
    if (isLocalAddress(host) && port == localServerPort_) {
        return;
    }

    auto* probeSock = new QTcpSocket(this);
    auto* buf = new QByteArray();

    QTimer::singleShot(2500, probeSock, [probeSock, buf]() {
        probeSock->abort();
        probeSock->deleteLater();
        delete buf;
    });

    connect(probeSock, &QTcpSocket::connected, this, [this, probeSock]() {
        if (localServer_) {
            QJsonObject reg;
            reg["screenName"] = localServer_->screenName();
            reg["tcpPort"] = static_cast<int>(localServer_->tcpPort());
            probeSock->write(fileshare::packMessage(
                fileshare::MsgType::RegisterPeer, QJsonDocument(reg).toJson(QJsonDocument::Compact)));
        }
        probeSock->write(fileshare::packMessage(fileshare::MsgType::GetPeers));
    });

    connect(probeSock, &QTcpSocket::readyRead, this, [this, probeSock, buf, host, port]() {
        buf->append(probeSock->readAll());
        while (buf->size() >= 4) {
            const quint32 payloadLen = qFromBigEndian<quint32>(
                reinterpret_cast<const uchar*>(buf->constData()));
            if (payloadLen == 0 || payloadLen > 16 * 1024 * 1024) {
                probeSock->abort();
                return;
            }
            if (buf->size() < static_cast<int>(4 + payloadLen)) {
                break;
            }
            const quint8 type = static_cast<quint8>((*buf)[4]);
            const QByteArray payload = buf->mid(5, static_cast<int>(payloadLen) - 1);
            buf->remove(0, static_cast<int>(4 + payloadLen));

            if (static_cast<fileshare::MsgType>(type) == fileshare::MsgType::PeersResp) {
                const QJsonObject resp = QJsonDocument::fromJson(payload).object();
                const QString serverName = resp["screenName"].toString();
                const quint16 serverPort = static_cast<quint16>(resp["tcpPort"].toInt(port));
                const QString serverLabel = serverName.isEmpty()
                                                ? QString("%1:%2").arg(host).arg(serverPort)
                                                : QString("%1 (%2:%3)").arg(serverName, host).arg(serverPort);
                addOrSelectPeer(serverLabel, host, serverPort, false);

                const QJsonArray arr = resp["peers"].toArray();
                for (const QJsonValue& val : arr) {
                    const QJsonObject o = val.toObject();
                    const QString pHost = o["host"].toString();
                    const quint16 pPort = static_cast<quint16>(o["port"].toInt(fileshare::DEFAULT_TCP_PORT));
                    const QString pName = o["screenName"].toString();
                    if (pHost.isEmpty() || isLocalAddress(pHost)) {
                        continue;
                    }
                    const QString pLabel = pName.isEmpty()
                                               ? QString("%1:%2").arg(pHost).arg(pPort)
                                               : QString("%1 (%2:%3)").arg(pName, pHost).arg(pPort);
                    addOrSelectPeer(pLabel, pHost, pPort, false);
                }

                probeSock->disconnectFromHost();
            }
        }
    });

    connect(probeSock, &QTcpSocket::disconnected, probeSock, [probeSock, buf]() {
        probeSock->deleteLater();
        delete buf;
    });

    probeSock->connectToHost(host, port);
}

void FileManagerDialog::onUdpReadyRead()
{
    while (udpSocket_.hasPendingDatagrams()) {
        QByteArray datagram;
        datagram.resize(static_cast<int>(udpSocket_.pendingDatagramSize()));
        QHostAddress senderAddr;
        quint16 senderPort = 0;
        udpSocket_.readDatagram(datagram.data(), datagram.size(), &senderAddr, &senderPort);

        const QString msg = QString::fromUtf8(datagram);
        if (!msg.startsWith(QLatin1String(fileshare::HERE_PREFIX))) {
            continue;
        }

        const QString body = msg.mid(static_cast<int>(strlen(fileshare::HERE_PREFIX)));
        const QStringList parts = body.split('|');
        if (parts.size() < 2) {
            continue;
        }

        const QString screenName = parts[0];
        const quint16 tcpPort = static_cast<quint16>(parts[1].toUShort());
        const QString ip = QHostAddress(senderAddr.toIPv4Address()).toString();

        if (isLocalAddress(ip)) {
            continue;
        }

        const QString label = screenName.isEmpty()
                                  ? QString("%1:%2").arg(ip).arg(tcpPort)
                                  : QString("%1 (%2:%3)").arg(screenName, ip).arg(tcpPort);
        addOrSelectPeer(label, ip, tcpPort, false);
    }
}

void FileManagerDialog::addOrSelectPeer(const QString& displayName, const QString& host, quint16 port, bool selectIt)
{
    int existingIdx = -1;
    for (int i = 0; i < peers_.size(); ++i) {
        if (peers_[i].host == host && peers_[i].port == port) {
            existingIdx = i;
            break;
        }
    }

    suppressComboSignal_ = true;
    if (existingIdx < 0) {
        peers_.append(PeerInfo{displayName, host, port});
        ui_->m_pComboDevices->addItem(displayName);
        existingIdx = peers_.size() - 1;
    } else {
        peers_[existingIdx].displayName = displayName;
        ui_->m_pComboDevices->setItemText(existingIdx + 1, displayName);
    }
    if (selectIt) {
        ui_->m_pComboDevices->setCurrentIndex(existingIdx + 1);
    }
    suppressComboSignal_ = false;

    if (selectIt && existingIdx >= 0) {
        connectToPeer(peers_[existingIdx]);
    }
}

void FileManagerDialog::onDeviceSelectionChanged(int index)
{
    if (suppressComboSignal_) {
        return;
    }
    const int peerIdx = index - 1;
    if (peerIdx < 0 || peerIdx >= peers_.size()) {
        disconnectFromPeer();
        return;
    }
    connectToPeer(peers_[peerIdx]);
}

void FileManagerDialog::onDirectConnectClicked()
{
    bool ok = false;
    const QString input = QInputDialog::getText(
        this,
        tr("Direct Connect"),
        tr("Enter remote device IP (or IP:port):"),
        QLineEdit::Normal,
        QString(),
        &ok);
    if (!ok || input.trimmed().isEmpty()) {
        return;
    }

    QString host = input.trimmed();
    quint16 port = fileshare::DEFAULT_TCP_PORT;
    const int colonIdx = host.lastIndexOf(':');
    if (colonIdx > 0) {
        bool portOk = false;
        const quint16 parsedPort = static_cast<quint16>(host.mid(colonIdx + 1).toUShort(&portOk));
        if (portOk && parsedPort > 0) {
            port = parsedPort;
            host = host.left(colonIdx).trimmed();
        }
    }

    const QString label = QString("%1:%2").arg(host).arg(port);
    addOrSelectPeer(label, host, port, true);
}

void FileManagerDialog::connectToPeer(const PeerInfo& peer)
{
    if (transferMode_ != TransferMode::None) {
        onCancelClicked();
    }
    disconnectFromPeer();

    connectedPeerLabel_ = peer.displayName;
    ui_->m_pLabelDeviceStatus->setText(tr("Connecting to %1...").arg(peer.host));
    tcpSocket_.connectToHost(peer.host, peer.port);
}

void FileManagerDialog::disconnectFromPeer()
{
    remoteConnected_ = false;
    readBuffer_.clear();
    if (tcpSocket_.state() != QAbstractSocket::UnconnectedState) {
        tcpSocket_.abort();
    }
    ui_->m_pTableRemote->setRowCount(0);
    ui_->m_pEditRemotePath->clear();
    remoteCurrentPath_.clear();
    ui_->m_pLabelRemoteSummary->setText(tr("0 files and 0 directories"));
    ui_->m_pLabelDeviceStatus->setText(tr("No remote devices connected"));
    updateTransferButtons();
}

void FileManagerDialog::onSocketConnected()
{
    remoteConnected_ = true;
    ui_->m_pLabelDeviceStatus->setText(tr("Connected: %1").arg(connectedPeerLabel_));
    ui_->m_pLabelTransferStatus->setText(tr("Ready"));
    requestRemoteDirectory(QString());
    updateTransferButtons();
}

void FileManagerDialog::onSocketDisconnected()
{
    if (transferMode_ != TransferMode::None) {
        finishTransfer(false, tr("Disconnected during transfer"));
    }
    remoteConnected_ = false;
    ui_->m_pLabelDeviceStatus->setText(tr("No remote devices connected"));
    updateTransferButtons();
}

void FileManagerDialog::onSocketError()
{
    if (transferMode_ != TransferMode::None) {
        finishTransfer(false, tr("Error: %1").arg(tcpSocket_.errorString()));
    } else {
        ui_->m_pLabelDeviceStatus->setText(tr("Connection failed: %1").arg(tcpSocket_.errorString()));
    }
    remoteConnected_ = false;
    updateTransferButtons();
}

void FileManagerDialog::loadLocalDirectory(const QString& path)
{
    QDir dir(path.isEmpty() ? QDir::homePath() : path);
    if (!dir.exists()) {
        ui_->m_pLabelTransferStatus->setText(tr("Local path not found: %1").arg(path));
        return;
    }

    localCurrentPath_ = dir.absolutePath();
    ui_->m_pEditLocalPath->setText(localCurrentPath_);

    const QFileInfoList entries = dir.entryInfoList(
        QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot,
        QDir::DirsFirst | QDir::IgnoreCase | QDir::Name);

    ui_->m_pTableLocal->setRowCount(0);
    ui_->m_pTableLocal->setRowCount(entries.size());

    QMimeDatabase mimeDb;
    int fileCount = 0;
    int dirCount = 0;
    qint64 totalSize = 0;

    for (int row = 0; row < entries.size(); ++row) {
        const QFileInfo& fi = entries[row];
        const bool isDir = fi.isDir();
        if (isDir) {
            ++dirCount;
        } else {
            ++fileCount;
            totalSize += fi.size();
        }

        auto* nameItem = new QTableWidgetItem(
            iconProvider_.icon(isDir ? QFileIconProvider::Folder : QFileIconProvider::File),
            fi.fileName());
        nameItem->setData(ROLE_IS_DIR, isDir);
        nameItem->setData(ROLE_FULL_PATH, fi.absoluteFilePath());
        nameItem->setData(ROLE_RAW_SIZE, isDir ? 0 : fi.size());

        auto* sizeItem = new QTableWidgetItem(isDir ? QString() : fileshare::formatSize(fi.size()));
        sizeItem->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);

        QString typeStr;
        if (isDir) {
            typeStr = tr("File folder");
        } else {
            typeStr = mimeDb.mimeTypeForFile(fi, QMimeDatabase::MatchExtension).comment();
            if (typeStr.isEmpty()) {
                typeStr = tr("File");
            }
        }
        auto* typeItem = new QTableWidgetItem(typeStr);
        auto* modItem = new QTableWidgetItem(fi.lastModified().toString(QStringLiteral("yyyy-MM-dd HH:mm")));

        ui_->m_pTableLocal->setItem(row, COL_NAME, nameItem);
        ui_->m_pTableLocal->setItem(row, COL_SIZE, sizeItem);
        ui_->m_pTableLocal->setItem(row, COL_TYPE, typeItem);
        ui_->m_pTableLocal->setItem(row, COL_MODIFIED, modItem);
    }

    ui_->m_pLabelLocalSummary->setText(
        tr("%1 files and %2 directories. Total size: %3")
            .arg(fileCount)
            .arg(dirCount)
            .arg(fileshare::formatSize(totalSize)));
    updateTransferButtons();
}

void FileManagerDialog::requestRemoteDirectory(const QString& path)
{
    if (!remoteConnected_ || tcpSocket_.state() != QAbstractSocket::ConnectedState) {
        return;
    }
    tcpSocket_.write(fileshare::packMessage(fileshare::MsgType::ListReq, path.toUtf8()));
}

void FileManagerDialog::onLocalUpClicked()
{
    QDir dir(localCurrentPath_);
    if (dir.cdUp()) {
        loadLocalDirectory(dir.absolutePath());
    }
}

void FileManagerDialog::onLocalHomeClicked()
{
    loadLocalDirectory(QDir::homePath());
}

void FileManagerDialog::onLocalRefreshClicked()
{
    loadLocalDirectory(localCurrentPath_);
}

void FileManagerDialog::onLocalPathEntered()
{
    loadLocalDirectory(ui_->m_pEditLocalPath->text().trimmed());
}

void FileManagerDialog::onLocalItemDoubleClicked(int row, int /*column*/)
{
    QTableWidgetItem* item = ui_->m_pTableLocal->item(row, COL_NAME);
    if (!item) {
        return;
    }
    if (item->data(ROLE_IS_DIR).toBool()) {
        loadLocalDirectory(item->data(ROLE_FULL_PATH).toString());
    }
}

void FileManagerDialog::onLocalSelectionChanged()
{
    updateTransferButtons();
}

void FileManagerDialog::onRemoteUpClicked()
{
    if (!remoteConnected_ || remoteCurrentPath_.isEmpty()) {
        return;
    }
    QString path = remoteCurrentPath_;
    while (path.endsWith('/') && path.size() > 1) {
        path.chop(1);
    }
    const int slash = path.lastIndexOf('/');
    const int backslash = path.lastIndexOf('\\');
    const int sep = qMax(slash, backslash);
    if (sep > 0) {
        requestRemoteDirectory(path.left(sep));
    } else if (sep == 0) {
        requestRemoteDirectory(QStringLiteral("/"));
    }
}

void FileManagerDialog::onRemoteHomeClicked()
{
    requestRemoteDirectory(QString());
}

void FileManagerDialog::onRemoteRefreshClicked()
{
    requestRemoteDirectory(remoteCurrentPath_);
}

void FileManagerDialog::onRemotePathEntered()
{
    requestRemoteDirectory(ui_->m_pEditRemotePath->text().trimmed());
}

void FileManagerDialog::onRemoteItemDoubleClicked(int row, int /*column*/)
{
    QTableWidgetItem* item = ui_->m_pTableRemote->item(row, COL_NAME);
    if (!item) {
        return;
    }
    if (item->data(ROLE_IS_DIR).toBool()) {
        requestRemoteDirectory(item->data(ROLE_FULL_PATH).toString());
    }
}

void FileManagerDialog::onRemoteSelectionChanged()
{
    updateTransferButtons();
}

void FileManagerDialog::updateTransferButtons()
{
    const bool busy = (transferMode_ != TransferMode::None);

    bool localFileSelected = false;
    const auto localSelected = ui_->m_pTableLocal->selectedItems();
    if (!localSelected.isEmpty()) {
        QTableWidgetItem* nameItem = ui_->m_pTableLocal->item(localSelected.first()->row(), COL_NAME);
        if (nameItem && !nameItem->data(ROLE_IS_DIR).toBool()) {
            localFileSelected = true;
        }
    }

    bool remoteFileSelected = false;
    const auto remoteSelected = ui_->m_pTableRemote->selectedItems();
    if (!remoteSelected.isEmpty()) {
        QTableWidgetItem* nameItem = ui_->m_pTableRemote->item(remoteSelected.first()->row(), COL_NAME);
        if (nameItem && !nameItem->data(ROLE_IS_DIR).toBool()) {
            remoteFileSelected = true;
        }
    }

    ui_->m_pButtonUpload->setEnabled(remoteConnected_ && !busy && localFileSelected);
    ui_->m_pButtonDownload->setEnabled(remoteConnected_ && !busy && remoteFileSelected);
    ui_->m_pButtonCancel->setEnabled(busy);
}

void FileManagerDialog::onUploadClicked()
{
    if (!remoteConnected_ || transferMode_ != TransferMode::None) {
        return;
    }
    const auto selected = ui_->m_pTableLocal->selectedItems();
    if (selected.isEmpty()) {
        return;
    }
    QTableWidgetItem* nameItem = ui_->m_pTableLocal->item(selected.first()->row(), COL_NAME);
    if (!nameItem || nameItem->data(ROLE_IS_DIR).toBool()) {
        return;
    }

    const QString localPath = nameItem->data(ROLE_FULL_PATH).toString();
    const QString fileName = nameItem->text();

    transferFile_.setFileName(localPath);
    if (!transferFile_.open(QIODevice::ReadOnly)) {
        QMessageBox::warning(this, tr("Upload Error"),
                             tr("Cannot open local file: %1").arg(transferFile_.errorString()));
        return;
    }

    QString remoteDest = remoteCurrentPath_;
    if (!remoteDest.endsWith('/') && !remoteDest.endsWith('\\')) {
        remoteDest += '/';
    }
    remoteDest += fileName;

    transferMode_ = TransferMode::Uploading;
    transferTotalBytes_ = transferFile_.size();
    transferDoneBytes_ = 0;
    activeTransferName_ = fileName;

    ui_->m_pProgressBar->setValue(0);
    ui_->m_pLabelTransferStatus->setText(tr("Uploading %1...").arg(fileName));
    updateTransferButtons();

    QJsonObject req;
    req["remotePath"] = remoteDest;
    req["size"] = transferTotalBytes_;
    tcpSocket_.write(fileshare::packMessage(
        fileshare::MsgType::UploadStart, QJsonDocument(req).toJson(QJsonDocument::Compact)));
}

void FileManagerDialog::onDownloadClicked()
{
    if (!remoteConnected_ || transferMode_ != TransferMode::None) {
        return;
    }
    const auto selected = ui_->m_pTableRemote->selectedItems();
    if (selected.isEmpty()) {
        return;
    }
    QTableWidgetItem* nameItem = ui_->m_pTableRemote->item(selected.first()->row(), COL_NAME);
    if (!nameItem || nameItem->data(ROLE_IS_DIR).toBool()) {
        return;
    }

    const QString remotePath = nameItem->data(ROLE_FULL_PATH).toString();
    const QString fileName = nameItem->text();
    const QString localDest = QDir(localCurrentPath_).filePath(fileName);

    transferFile_.setFileName(localDest);
    if (!transferFile_.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        QMessageBox::warning(this, tr("Download Error"),
                             tr("Cannot open local file for writing: %1").arg(transferFile_.errorString()));
        return;
    }

    transferMode_ = TransferMode::Downloading;
    transferTotalBytes_ = nameItem->data(ROLE_RAW_SIZE).toLongLong();
    transferDoneBytes_ = 0;
    activeTransferName_ = fileName;

    ui_->m_pProgressBar->setValue(0);
    ui_->m_pLabelTransferStatus->setText(tr("Downloading %1...").arg(fileName));
    updateTransferButtons();

    QJsonObject req;
    req["remotePath"] = remotePath;
    tcpSocket_.write(fileshare::packMessage(
        fileshare::MsgType::DownloadReq, QJsonDocument(req).toJson(QJsonDocument::Compact)));
}

void FileManagerDialog::onCancelClicked()
{
    if (transferMode_ == TransferMode::None) {
        return;
    }
    if (tcpSocket_.state() == QAbstractSocket::ConnectedState) {
        tcpSocket_.write(fileshare::packMessage(fileshare::MsgType::Cancel));
    }
    finishTransfer(false, tr("Transfer cancelled"));
}

void FileManagerDialog::onSocketReadyRead()
{
    readBuffer_.append(tcpSocket_.readAll());

    while (readBuffer_.size() >= 4) {
        const quint32 payloadLen = qFromBigEndian<quint32>(
            reinterpret_cast<const uchar*>(readBuffer_.constData()));
        if (payloadLen == 0 || payloadLen > 64 * 1024 * 1024) {
            disconnectFromPeer();
            return;
        }
        if (readBuffer_.size() < static_cast<int>(4 + payloadLen)) {
            break;
        }

        const quint8 type = static_cast<quint8>(readBuffer_[4]);
        const QByteArray payload = readBuffer_.mid(5, static_cast<int>(payloadLen) - 1);
        readBuffer_.remove(0, static_cast<int>(4 + payloadLen));

        handleRemoteMessage(type, payload);
    }
}

void FileManagerDialog::handleRemoteMessage(quint8 type, const QByteArray& payload)
{
    using fileshare::MsgType;
    const MsgType msgType = static_cast<MsgType>(type);

    switch (msgType) {
    case MsgType::ListResp: {
        const QJsonObject resp = QJsonDocument::fromJson(payload).object();
        if (!resp["ok"].toBool()) {
            ui_->m_pLabelTransferStatus->setText(resp["error"].toString());
            return;
        }

        remoteCurrentPath_ = resp["path"].toString();
        ui_->m_pEditRemotePath->setText(remoteCurrentPath_);

        const QJsonArray entries = resp["entries"].toArray();
        ui_->m_pTableRemote->setRowCount(0);
        ui_->m_pTableRemote->setRowCount(entries.size());

        int fileCount = 0;
        int dirCount = 0;
        qint64 totalSize = 0;

        for (int row = 0; row < entries.size(); ++row) {
            const QJsonObject obj = entries[row].toObject();
            const QString name = obj["name"].toString();
            const bool isDir = obj["isDir"].toBool();
            const qint64 size = static_cast<qint64>(obj["size"].toDouble());
            const QString fileType = obj["type"].toString();
            const QString modified = obj["modified"].toString();

            if (isDir) {
                ++dirCount;
            } else {
                ++fileCount;
                totalSize += size;
            }

            QString fullRemotePath = remoteCurrentPath_;
            if (!fullRemotePath.endsWith('/') && !fullRemotePath.endsWith('\\')) {
                fullRemotePath += '/';
            }
            fullRemotePath += name;

            auto* nameItem = new QTableWidgetItem(
                iconProvider_.icon(isDir ? QFileIconProvider::Folder : QFileIconProvider::File),
                name);
            nameItem->setData(ROLE_IS_DIR, isDir);
            nameItem->setData(ROLE_FULL_PATH, fullRemotePath);
            nameItem->setData(ROLE_RAW_SIZE, size);

            auto* sizeItem = new QTableWidgetItem(isDir ? QString() : fileshare::formatSize(size));
            sizeItem->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);

            auto* typeItem = new QTableWidgetItem(fileType);
            auto* modItem = new QTableWidgetItem(modified);

            ui_->m_pTableRemote->setItem(row, COL_NAME, nameItem);
            ui_->m_pTableRemote->setItem(row, COL_SIZE, sizeItem);
            ui_->m_pTableRemote->setItem(row, COL_TYPE, typeItem);
            ui_->m_pTableRemote->setItem(row, COL_MODIFIED, modItem);
        }

        ui_->m_pLabelRemoteSummary->setText(
            tr("%1 files and %2 directories. Total size: %3")
                .arg(fileCount)
                .arg(dirCount)
                .arg(fileshare::formatSize(totalSize)));
        updateTransferButtons();
        break;
    }

    case MsgType::UploadReady: {
        if (transferMode_ != TransferMode::Uploading) {
            return;
        }
        const QJsonObject resp = QJsonDocument::fromJson(payload).object();
        if (!resp["ok"].toBool()) {
            finishTransfer(false, tr("Upload failed: %1").arg(resp["error"].toString()));
            return;
        }
        sendNextUploadChunk();
        break;
    }

    case MsgType::DownloadStart: {
        if (transferMode_ != TransferMode::Downloading) {
            return;
        }
        const QJsonObject resp = QJsonDocument::fromJson(payload).object();
        if (!resp["ok"].toBool()) {
            finishTransfer(false, tr("Download failed: %1").arg(resp["error"].toString()));
            return;
        }
        transferTotalBytes_ = static_cast<qint64>(resp["size"].toDouble());
        transferDoneBytes_ = 0;
        break;
    }

    case MsgType::FileChunk: {
        if (transferMode_ != TransferMode::Downloading || !transferFile_.isOpen()) {
            return;
        }
        if (transferFile_.write(payload) != payload.size()) {
            onCancelClicked();
            ui_->m_pLabelTransferStatus->setText(tr("Write error: %1").arg(transferFile_.errorString()));
            return;
        }
        transferDoneBytes_ += payload.size();
        const int pct = (transferTotalBytes_ > 0)
                            ? static_cast<int>((transferDoneBytes_ * 100) / transferTotalBytes_)
                            : 100;
        ui_->m_pProgressBar->setValue(qBound(0, pct, 100));
        break;
    }

    case MsgType::TransferDone: {
        if (transferMode_ == TransferMode::None) {
            return;
        }
        const QJsonObject resp = QJsonDocument::fromJson(payload).object();
        const bool ok = resp["ok"].toBool();
        const TransferMode finishedMode = transferMode_;
        if (ok) {
            finishTransfer(true, tr("Completed: %1").arg(activeTransferName_));
            if (finishedMode == TransferMode::Uploading) {
                requestRemoteDirectory(remoteCurrentPath_);
            } else if (finishedMode == TransferMode::Downloading) {
                loadLocalDirectory(localCurrentPath_);
            }
        } else {
            finishTransfer(false, tr("Transfer failed: %1").arg(resp["error"].toString()));
        }
        break;
    }

    default:
        break;
    }
}

void FileManagerDialog::onSocketBytesWritten(qint64 /*bytes*/)
{
    if (transferMode_ == TransferMode::Uploading) {
        sendNextUploadChunk();
    }
}

void FileManagerDialog::sendNextUploadChunk()
{
    while (transferMode_ == TransferMode::Uploading && tcpSocket_.bytesToWrite() < 256 * 1024) {
        if (transferFile_.atEnd()) {
            tcpSocket_.write(fileshare::packMessage(fileshare::MsgType::UploadEnd));
            return;
        }

        const QByteArray chunk = transferFile_.read(fileshare::CHUNK_SIZE);
        if (chunk.isEmpty()) {
            if (!transferFile_.atEnd()) {
                finishTransfer(false, tr("Read error during upload"));
                return;
            }
            tcpSocket_.write(fileshare::packMessage(fileshare::MsgType::UploadEnd));
            return;
        }

        tcpSocket_.write(fileshare::packMessage(fileshare::MsgType::FileChunk, chunk));
        transferDoneBytes_ += chunk.size();

        const int pct = (transferTotalBytes_ > 0)
                            ? static_cast<int>((transferDoneBytes_ * 100) / transferTotalBytes_)
                            : 100;
        ui_->m_pProgressBar->setValue(qBound(0, pct, 100));
    }
}

void FileManagerDialog::finishTransfer(bool ok, const QString& statusMessage)
{
    const bool wasDownloading = (transferMode_ == TransferMode::Downloading);
    const QString filePath = transferFile_.fileName();
    if (transferFile_.isOpen()) {
        transferFile_.close();
    }
    if (!ok && wasDownloading && !filePath.isEmpty()) {
        QFile::remove(filePath);
    }

    transferMode_ = TransferMode::None;
    transferTotalBytes_ = 0;
    transferDoneBytes_ = 0;
    activeTransferName_.clear();

    ui_->m_pProgressBar->setValue(ok ? 100 : 0);
    ui_->m_pLabelTransferStatus->setText(statusMessage);
    updateTransferButtons();
}
