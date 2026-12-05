// Copyright (c) 2011-2022 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qt/overviewpage.h>
#include <qt/forms/ui_overviewpage.h>

#include <qt/bitcoinoilunits.h>
#include <qt/clientmodel.h>
#include <qt/guiconstants.h>
#include <qt/guiutil.h>
#include <qt/optionsmodel.h>
#include <qt/platformstyle.h>
#include <qt/transactionfilterproxy.h>
#include <qt/transactionoverviewwidget.h>
#include <qt/transactiontablemodel.h>
#include <qt/walletmodel.h>

#include <chainparams.h>

#include <QAbstractItemDelegate>
#include <QApplication>
#include <QDateTime>
#include <QLabel>
#include <QMessageBox>
#include <QPainter>
#include <QSettings>
#include <QTimer>
#include <QStatusTipEvent>

#include <algorithm>
#include <map>

#define DECORATION_SIZE 54
#define NUM_ITEMS 5

Q_DECLARE_METATYPE(interfaces::WalletBalances)

class TxViewDelegate : public QAbstractItemDelegate
{
    Q_OBJECT
public:
    explicit TxViewDelegate(const PlatformStyle* _platformStyle, QObject* parent = nullptr)
        : QAbstractItemDelegate(parent), platformStyle(_platformStyle)
    {
        connect(this, &TxViewDelegate::width_changed, this, &TxViewDelegate::sizeHintChanged);
    }

    inline void paint(QPainter *painter, const QStyleOptionViewItem &option,
                      const QModelIndex &index ) const override
    {
        painter->save();

        QIcon icon = qvariant_cast<QIcon>(index.data(TransactionTableModel::RawDecorationRole));
        QRect mainRect = option.rect;
        QRect decorationRect(mainRect.topLeft(), QSize(DECORATION_SIZE, DECORATION_SIZE));
        int xspace = DECORATION_SIZE + 8;
        int ypad = 6;
        int halfheight = (mainRect.height() - 2*ypad)/2;
        QRect amountRect(mainRect.left() + xspace, mainRect.top()+ypad, mainRect.width() - xspace, halfheight);
        QRect addressRect(mainRect.left() + xspace, mainRect.top()+ypad+halfheight, mainRect.width() - xspace, halfheight);
        icon = platformStyle->SingleColorIcon(icon);
        icon.paint(painter, decorationRect);

        QDateTime date = index.data(TransactionTableModel::DateRole).toDateTime();
        QString address = index.data(Qt::DisplayRole).toString();
        qint64 amount = index.data(TransactionTableModel::AmountRole).toLongLong();
        bool confirmed = index.data(TransactionTableModel::ConfirmedRole).toBool();
        QVariant value = index.data(Qt::ForegroundRole);
        QColor foreground = option.palette.color(QPalette::Text);
        if(value.canConvert<QBrush>())
        {
            QBrush brush = qvariant_cast<QBrush>(value);
            foreground = brush.color();
        }

        if (index.data(TransactionTableModel::WatchonlyRole).toBool()) {
            QIcon iconWatchonly = qvariant_cast<QIcon>(index.data(TransactionTableModel::WatchonlyDecorationRole));
            QRect watchonlyRect(addressRect.left(), addressRect.top(), 16, addressRect.height());
            iconWatchonly = platformStyle->TextColorIcon(iconWatchonly);
            iconWatchonly.paint(painter, watchonlyRect);
            addressRect.setLeft(addressRect.left() + watchonlyRect.width() + 5);
        }

        painter->setPen(foreground);
        QRect boundingRect;
        // Post-quantum addresses are long: keep both ends readable instead of cutting the tail off.
        const QString elided_address = painter->fontMetrics().elidedText(address, Qt::ElideMiddle, addressRect.width());
        painter->drawText(addressRect, Qt::AlignLeft | Qt::AlignVCenter, elided_address, &boundingRect);

        if(amount < 0)
        {
            foreground = COLOR_NEGATIVE;
        }
        else if(!confirmed)
        {
            foreground = COLOR_UNCONFIRMED;
        }
        else
        {
            foreground = option.palette.color(QPalette::Text);
        }
        painter->setPen(foreground);
        QString amountText = BitcoinOilUnits::formatWithUnit(unit, amount, true, BitcoinOilUnits::SeparatorStyle::ALWAYS);
        if(!confirmed)
        {
            amountText = QString("[") + amountText + QString("]");
        }

        QRect amount_bounding_rect;
        painter->drawText(amountRect, Qt::AlignRight | Qt::AlignVCenter, amountText, &amount_bounding_rect);

        painter->setPen(option.palette.color(QPalette::Text));
        QRect date_bounding_rect;
        painter->drawText(amountRect, Qt::AlignLeft | Qt::AlignVCenter, GUIUtil::dateTimeStr(date), &date_bounding_rect);

        // 0.4*date_bounding_rect.width() is used to visually distinguish a date from an amount.
        const int minimum_width = 1.4 * date_bounding_rect.width() + amount_bounding_rect.width();
        const auto search = m_minimum_width.find(index.row());
        if (search == m_minimum_width.end() || search->second != minimum_width) {
            m_minimum_width[index.row()] = minimum_width;
            Q_EMIT width_changed(index);
        }

        painter->restore();
    }

    inline QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        const auto search = m_minimum_width.find(index.row());
        const int minimum_text_width = search == m_minimum_width.end() ? 0 : search->second;
        return {DECORATION_SIZE + 8 + minimum_text_width, DECORATION_SIZE};
    }

    BitcoinOilUnit unit{BitcoinOilUnit::BTCO};

Q_SIGNALS:
    //! An intermediate signal for emitting from the `paint() const` member function.
    void width_changed(const QModelIndex& index) const;

private:
    const PlatformStyle* platformStyle;
    mutable std::map<int, int> m_minimum_width;
};

#include <qt/overviewpage.moc>

OverviewPage::OverviewPage(const PlatformStyle *platformStyle, QWidget *parent) :
    QWidget(parent),
    ui(new Ui::OverviewPage),
    m_platform_style{platformStyle},
    txdelegate(new TxViewDelegate(platformStyle, this))
{
    ui->setupUi(this);

    // use a SingleColorIcon for the "out of sync warning" icon
    QIcon icon = m_platform_style->SingleColorIcon(QStringLiteral(":/icons/warning"));
    ui->labelTransactionsStatus->setIcon(icon);
    ui->labelWalletStatus->setIcon(icon);

    // Recent transactions
    ui->listTransactions->setItemDelegate(txdelegate);
    ui->listTransactions->setIconSize(QSize(DECORATION_SIZE, DECORATION_SIZE));
    ui->listTransactions->setMinimumHeight(NUM_ITEMS * (DECORATION_SIZE + 2));
    ui->listTransactions->setAttribute(Qt::WA_MacShowFocusRect, false);

    connect(ui->listTransactions, &TransactionOverviewWidget::clicked, this, &OverviewPage::handleTransactionClicked);

    // start with displaying the "out of sync" warnings
    showOutOfSyncWarning(true);
    connect(ui->labelWalletStatus, &QPushButton::clicked, this, &OverviewPage::outOfSyncWarningClicked);
    connect(ui->labelTransactionsStatus, &QPushButton::clicked, this, &OverviewPage::outOfSyncWarningClicked);

    // BTCOIL-PQ-001: post-quantum upgrade notice, under the balances. Hidden unless the wallet holds
    // classical coins while the upgrade is active. Ported from the Shibacoin post-quantum work.
    m_pq_notice = new QLabel(this);
    m_pq_notice->setWordWrap(true);
    m_pq_notice->setTextFormat(Qt::RichText);
    m_pq_notice->setTextInteractionFlags(Qt::TextBrowserInteraction);
    m_pq_notice->setStyleSheet("QLabel { padding: 6px; border: 1px solid #cc8800; border-radius: 4px; }");
    m_pq_notice->setVisible(false);
    ui->verticalLayout_4->addWidget(m_pq_notice);
    connect(m_pq_notice, &QLabel::linkActivated, this, [this](const QString& link) {
        if (link == "migrate") {
            Q_EMIT migrateClicked();
        } else {
            showPQExplanation(link == "frozen");
        }
    });
}

void OverviewPage::updatePQNotice()
{
    if (!walletModel || walletModel->wallet().privateKeysDisabled()) {
        m_pq_notice->setVisible(false);
        return;
    }
    const BitcoinOilUnit unit = walletModel->getOptionsModel()->getDisplayUnit();
    const auto amount = [&](CAmount value) {
        return BitcoinOilUnits::formatWithPrivacy(unit, value, BitcoinOilUnits::SeparatorStyle::ALWAYS, m_privacy);
    };
    QString text;
    if (m_balances.frozen_balance > 0) {
        text = tr("<b>Frozen: %1</b><br>Coins in classical addresses, frozen by the post-quantum upgrade. They are not part of the balances above. <a href=\"frozen\">What does this mean?</a>").arg(amount(m_balances.frozen_balance));
    } else if (m_balances.classical_balance > 0 && m_balances.pq_ec_off_height >= 0) {
        const qint64 secs = qint64{m_balances.pq_blocks_left} * Params().GetConsensus().nPowTargetSpacing;
        text = tr("<b>Action needed: %1 will be frozen at block %2</b><br>These coins are in classical addresses. %n block(s) are left (about %3) to move them to a post-quantum address. <a href=\"migrate\">Migrate now</a> &nbsp; <a href=\"why\">Why?</a>", "", m_balances.pq_blocks_left)
                   .arg(amount(m_balances.classical_balance)).arg(m_balances.pq_ec_off_height).arg(GUIUtil::formatNiceTimeOffset(secs));
    } else if (m_balances.classical_balance > 0) {
        text = tr("<b>%1 is in classical addresses</b><br>These coins are not protected against quantum computers. <a href=\"migrate\">Move them to a post-quantum address</a> &nbsp; <a href=\"why\">Why?</a>").arg(amount(m_balances.classical_balance));
    }
    if (!text.isEmpty() && m_balances.frozen_balance == 0 && m_balances.classical_immature_balance > 0) {
        text += "<br>" + tr("%1 of this is newly mined and can be moved only once it matures.").arg(amount(m_balances.classical_immature_balance));
    }
    m_pq_notice->setText(text);
    m_pq_notice->setVisible(!text.isEmpty());

    // Say it once, unprompted, the first time this wallet is seen with frozen coins.
    if (m_balances.frozen_balance > 0) {
        QSettings settings;
        const QString key = "fFrozenCoinsNoticeShown/" + walletModel->getWalletName();
        if (!settings.value(key, false).toBool()) {
            settings.setValue(key, true);
            QTimer::singleShot(0, this, [this] { showPQExplanation(true); });
        }
    }
}

void OverviewPage::showPQExplanation(bool frozen)
{
    if (!walletModel) return;
    const BitcoinOilUnit unit = walletModel->getOptionsModel()->getDisplayUnit();
    QString title, text;
    if (frozen) {
        // Say what is known and nothing more: there is no promise that these coins can ever be spent again.
        title = tr("Frozen coins");
        text = tr("<p>Wallet: %1</p>").arg(walletModel->getDisplayName().toHtmlEscaped()) +
               tr("<p><b>Frozen: %1</b></p>"
                  "<p>These coins are held in classical (pre-quantum) addresses. The window to move them to post-quantum addresses closed at block %2, and since then the network no longer accepts classical signatures.</p>"
                  "<p>This protects them: a quantum computer could forge a classical signature and steal the coins, and the network cannot tell the owner from a thief.</p>"
                  "<p>Your coins have not been destroyed or moved. They remain at your addresses and this wallet still holds their keys, but under the current network rules they cannot be spent. <b>Keep your wallet file and its backups safe.</b></p>")
                   .arg(BitcoinOilUnits::formatWithUnit(unit, m_balances.frozen_balance, false, BitcoinOilUnits::SeparatorStyle::ALWAYS))
                   .arg(m_balances.pq_ec_off_height);
    } else {
        title = tr("Move your coins to post-quantum addresses");
        text = tr("<p><b>%1 of this wallet is in classical (pre-quantum) addresses.</b></p>"
                  "<p>A quantum computer could one day forge the signatures that protect classical addresses and steal the coins in them. Post-quantum addresses use signatures that do not have this weakness.</p>")
                   .arg(BitcoinOilUnits::formatWithUnit(unit, m_balances.classical_balance, false, BitcoinOilUnits::SeparatorStyle::ALWAYS));
        if (m_balances.pq_ec_off_height >= 0) {
            text += tr("<p>From block %1 the network will no longer accept classical signatures. Coins that are still in classical addresses at that point are <b>frozen</b>: they stay at their addresses but cannot be spent.</p>").arg(m_balances.pq_ec_off_height);
        }
        text += tr("<p>\"Migrate now\" prepares a payment of your classical coins to a new post-quantum address of this wallet. You pay only the network fee.</p>"
                   "<p>Post-quantum keys are not covered by the wallet seed or by older backups: <b>make a new backup of the wallet file afterwards</b> (File &gt; Backup Wallet).</p>");
    }
    QMessageBox box(frozen ? QMessageBox::Warning : QMessageBox::Information, title, text, QMessageBox::Ok, this);
    box.setTextFormat(Qt::RichText);
    box.exec();
}

void OverviewPage::handleTransactionClicked(const QModelIndex &index)
{
    if(filter)
        Q_EMIT transactionClicked(filter->mapToSource(index));
}

void OverviewPage::setPrivacy(bool privacy)
{
    m_privacy = privacy;
    clientModel->getOptionsModel()->setOption(OptionsModel::OptionID::MaskValues, privacy);
    const auto& balances = walletModel->getCachedBalance();
    if (balances.balance != -1) {
        setBalance(balances);
    }

    ui->listTransactions->setVisible(!m_privacy);

    const QString status_tip = m_privacy ? tr("Privacy mode activated for the Overview tab. To unmask the values, uncheck Settings->Mask values.") : "";
    setStatusTip(status_tip);
    QStatusTipEvent event(status_tip);
    QApplication::sendEvent(this, &event);
}

OverviewPage::~OverviewPage()
{
    delete ui;
}

void OverviewPage::setBalance(const interfaces::WalletBalances& balances)
{
    BitcoinOilUnit unit = walletModel->getOptionsModel()->getDisplayUnit();
    if (walletModel->wallet().isLegacy()) {
        if (walletModel->wallet().privateKeysDisabled()) {
            ui->labelBalance->setText(BitcoinOilUnits::formatWithPrivacy(unit, balances.watch_only_balance, BitcoinOilUnits::SeparatorStyle::ALWAYS, m_privacy));
            ui->labelUnconfirmed->setText(BitcoinOilUnits::formatWithPrivacy(unit, balances.unconfirmed_watch_only_balance, BitcoinOilUnits::SeparatorStyle::ALWAYS, m_privacy));
            ui->labelImmature->setText(BitcoinOilUnits::formatWithPrivacy(unit, balances.immature_watch_only_balance, BitcoinOilUnits::SeparatorStyle::ALWAYS, m_privacy));
            ui->labelTotal->setText(BitcoinOilUnits::formatWithPrivacy(unit, balances.watch_only_balance + balances.unconfirmed_watch_only_balance + balances.immature_watch_only_balance, BitcoinOilUnits::SeparatorStyle::ALWAYS, m_privacy));
        } else {
            ui->labelBalance->setText(BitcoinOilUnits::formatWithPrivacy(unit, balances.balance, BitcoinOilUnits::SeparatorStyle::ALWAYS, m_privacy));
            ui->labelUnconfirmed->setText(BitcoinOilUnits::formatWithPrivacy(unit, balances.unconfirmed_balance, BitcoinOilUnits::SeparatorStyle::ALWAYS, m_privacy));
            ui->labelImmature->setText(BitcoinOilUnits::formatWithPrivacy(unit, balances.immature_balance, BitcoinOilUnits::SeparatorStyle::ALWAYS, m_privacy));
            ui->labelTotal->setText(BitcoinOilUnits::formatWithPrivacy(unit, balances.balance + balances.unconfirmed_balance + balances.immature_balance, BitcoinOilUnits::SeparatorStyle::ALWAYS, m_privacy));
            ui->labelWatchAvailable->setText(BitcoinOilUnits::formatWithPrivacy(unit, balances.watch_only_balance, BitcoinOilUnits::SeparatorStyle::ALWAYS, m_privacy));
            ui->labelWatchPending->setText(BitcoinOilUnits::formatWithPrivacy(unit, balances.unconfirmed_watch_only_balance, BitcoinOilUnits::SeparatorStyle::ALWAYS, m_privacy));
            ui->labelWatchImmature->setText(BitcoinOilUnits::formatWithPrivacy(unit, balances.immature_watch_only_balance, BitcoinOilUnits::SeparatorStyle::ALWAYS, m_privacy));
            ui->labelWatchTotal->setText(BitcoinOilUnits::formatWithPrivacy(unit, balances.watch_only_balance + balances.unconfirmed_watch_only_balance + balances.immature_watch_only_balance, BitcoinOilUnits::SeparatorStyle::ALWAYS, m_privacy));
        }
    } else {
        ui->labelBalance->setText(BitcoinOilUnits::formatWithPrivacy(unit, balances.balance, BitcoinOilUnits::SeparatorStyle::ALWAYS, m_privacy));
        ui->labelUnconfirmed->setText(BitcoinOilUnits::formatWithPrivacy(unit, balances.unconfirmed_balance, BitcoinOilUnits::SeparatorStyle::ALWAYS, m_privacy));
        ui->labelImmature->setText(BitcoinOilUnits::formatWithPrivacy(unit, balances.immature_balance, BitcoinOilUnits::SeparatorStyle::ALWAYS, m_privacy));
        ui->labelTotal->setText(BitcoinOilUnits::formatWithPrivacy(unit, balances.balance + balances.unconfirmed_balance + balances.immature_balance, BitcoinOilUnits::SeparatorStyle::ALWAYS, m_privacy));
    }
    // only show immature (newly mined) balance if it's non-zero, so as not to complicate things
    // for the non-mining users
    bool showImmature = balances.immature_balance != 0;
    bool showWatchOnlyImmature = balances.immature_watch_only_balance != 0;

    // for symmetry reasons also show immature label when the watch-only one is shown
    ui->labelImmature->setVisible(showImmature || showWatchOnlyImmature);
    ui->labelImmatureText->setVisible(showImmature || showWatchOnlyImmature);
    ui->labelWatchImmature->setVisible(!walletModel->wallet().privateKeysDisabled() && showWatchOnlyImmature); // show watch-only immature balance

    m_balances = balances;
    updatePQNotice();
}

// show/hide watch-only labels
void OverviewPage::updateWatchOnlyLabels(bool showWatchOnly)
{
    ui->labelSpendable->setVisible(showWatchOnly);      // show spendable label (only when watch-only is active)
    ui->labelWatchonly->setVisible(showWatchOnly);      // show watch-only label
    ui->lineWatchBalance->setVisible(showWatchOnly);    // show watch-only balance separator line
    ui->labelWatchAvailable->setVisible(showWatchOnly); // show watch-only available balance
    ui->labelWatchPending->setVisible(showWatchOnly);   // show watch-only pending balance
    ui->labelWatchTotal->setVisible(showWatchOnly);     // show watch-only total balance

    if (!showWatchOnly)
        ui->labelWatchImmature->hide();
}

void OverviewPage::setClientModel(ClientModel *model)
{
    this->clientModel = model;
    if (model) {
        // Show warning, for example if this is a prerelease version
        connect(model, &ClientModel::alertsChanged, this, &OverviewPage::updateAlerts);
        updateAlerts(model->getStatusBarWarnings());

        connect(model->getOptionsModel(), &OptionsModel::useEmbeddedMonospacedFontChanged, this, &OverviewPage::setMonospacedFont);
        setMonospacedFont(model->getOptionsModel()->getUseEmbeddedMonospacedFont());
    }
}

void OverviewPage::setWalletModel(WalletModel *model)
{
    this->walletModel = model;
    if(model && model->getOptionsModel())
    {
        // Set up transaction list
        filter.reset(new TransactionFilterProxy());
        filter->setSourceModel(model->getTransactionTableModel());
        filter->setDynamicSortFilter(true);
        filter->setSortRole(Qt::EditRole);
        filter->setShowInactive(false);
        filter->sort(TransactionTableModel::Date, Qt::DescendingOrder);

        ui->listTransactions->setModel(filter.get());
        ui->listTransactions->setModelColumn(TransactionTableModel::ToAddress);

        connect(filter.get(), &TransactionFilterProxy::rowsInserted, this, &OverviewPage::LimitTransactionRows);
        connect(filter.get(), &TransactionFilterProxy::rowsRemoved, this, &OverviewPage::LimitTransactionRows);
        connect(filter.get(), &TransactionFilterProxy::rowsMoved, this, &OverviewPage::LimitTransactionRows);
        LimitTransactionRows();
        // Keep up to date with wallet
        setBalance(model->getCachedBalance());
        connect(model, &WalletModel::balanceChanged, this, &OverviewPage::setBalance);

        connect(model->getOptionsModel(), &OptionsModel::displayUnitChanged, this, &OverviewPage::updateDisplayUnit);

        interfaces::Wallet& wallet = model->wallet();
        updateWatchOnlyLabels(wallet.haveWatchOnly() && !wallet.privateKeysDisabled());
        connect(model, &WalletModel::notifyWatchonlyChanged, [this](bool showWatchOnly) {
            updateWatchOnlyLabels(showWatchOnly && !walletModel->wallet().privateKeysDisabled());
        });
    }

    // update the display unit, to not use the default ("BTCO")
    updateDisplayUnit();
}

void OverviewPage::changeEvent(QEvent* e)
{
    if (e->type() == QEvent::PaletteChange) {
        QIcon icon = m_platform_style->SingleColorIcon(QStringLiteral(":/icons/warning"));
        ui->labelTransactionsStatus->setIcon(icon);
        ui->labelWalletStatus->setIcon(icon);
    }

    QWidget::changeEvent(e);
}

// Only show most recent NUM_ITEMS rows
void OverviewPage::LimitTransactionRows()
{
    if (filter && ui->listTransactions && ui->listTransactions->model() && filter.get() == ui->listTransactions->model()) {
        for (int i = 0; i < filter->rowCount(); ++i) {
            ui->listTransactions->setRowHidden(i, i >= NUM_ITEMS);
        }
    }
}

void OverviewPage::updateDisplayUnit()
{
    if (walletModel && walletModel->getOptionsModel()) {
        const auto& balances = walletModel->getCachedBalance();
        if (balances.balance != -1) {
            setBalance(balances);
        }

        // Update txdelegate->unit with the current unit
        txdelegate->unit = walletModel->getOptionsModel()->getDisplayUnit();

        ui->listTransactions->update();
    }
}

void OverviewPage::updateAlerts(const QString &warnings)
{
    this->ui->labelAlerts->setVisible(!warnings.isEmpty());
    this->ui->labelAlerts->setText(warnings);
}

void OverviewPage::showOutOfSyncWarning(bool fShow)
{
    ui->labelWalletStatus->setVisible(fShow);
    ui->labelTransactionsStatus->setVisible(fShow);
}

void OverviewPage::setMonospacedFont(bool use_embedded_font)
{
    QFont f = GUIUtil::fixedPitchFont(use_embedded_font);
    f.setWeight(QFont::Bold);
    ui->labelBalance->setFont(f);
    ui->labelUnconfirmed->setFont(f);
    ui->labelImmature->setFont(f);
    ui->labelTotal->setFont(f);
    ui->labelWatchAvailable->setFont(f);
    ui->labelWatchPending->setFont(f);
    ui->labelWatchImmature->setFont(f);
    ui->labelWatchTotal->setFont(f);
}
