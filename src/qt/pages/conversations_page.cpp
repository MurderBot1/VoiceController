#include "qt/pages/conversations_page.h"

#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSize>
#include <QStyle>
#include <QVBoxLayout>

#include <algorithm>
#include <ctime>

#include "qt/pages/page_style.h"

namespace vc::qt {
namespace {

QFrame* make_card(const QString& title, QWidget* parent) {
    auto* card = new QFrame(parent);
    card->setObjectName(QStringLiteral("card"));
    auto* lay = new QVBoxLayout(card);
    lay->setContentsMargins(20, 16, 20, 18);
    lay->setSpacing(10);
    auto* t = new QLabel(title, card);
    t->setObjectName(QStringLiteral("cardTitle"));
    lay->addWidget(t);
    return card;
}

QVBoxLayout* card_layout(QFrame* card) { return static_cast<QVBoxLayout*>(card->layout()); }

}  // namespace

ConversationsPage::ConversationsPage(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("conversationsPage"));
    auto* root = new QHBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(18);

    // ---- left: history list
    QFrame* left = make_card(QStringLiteral("History"), this);
    left->setMaximumWidth(430);
    {
        QVBoxLayout* l = card_layout(left);
        list_ = new QListWidget(left);
        list_->setObjectName(QStringLiteral("conversationsList"));
        list_->setSelectionMode(QAbstractItemView::SingleSelection);
        l->addWidget(list_, 1);
        clear_btn_ = new QPushButton(QStringLiteral("Clear history"), left);
        clear_btn_->setObjectName(QStringLiteral("secondary"));
        l->addWidget(clear_btn_);
    }
    root->addWidget(left, 1);

    // ---- right: details
    QFrame* right = make_card(QStringLiteral("Conversation"), this);
    {
        QVBoxLayout* l = card_layout(right);
        meta_ = new QLabel(right);
        meta_->setObjectName(QStringLiteral("convMeta"));
        meta_->setWordWrap(true);
        l->addWidget(meta_);
        detail_ = new QPlainTextEdit(right);
        detail_->setObjectName(QStringLiteral("conversationDetail"));
        detail_->setReadOnly(true);
        l->addWidget(detail_, 1);
        auto* hint = new QLabel(QStringLiteral("Stored only on this computer. The last 200 conversations are kept."),
                                right);
        hint->setObjectName(QStringLiteral("hint"));
        hint->setWordWrap(true);
        l->addWidget(hint);
    }
    root->addWidget(right, 2);

    connect(clear_btn_, &QPushButton::clicked, this, [this] { clear_history(true); });
    connect(list_, &QListWidget::currentRowChanged, this, [this](int row) {
        if (loading_ || row < 0) return;
        select_conversation(row);
    });

    apply_theme();
    reload();
}

void ConversationsPage::apply_theme() {
    style::apply(this);
    for (int i = 0; i < list_->count(); ++i) {
        QWidget* row = list_->itemWidget(list_->item(i));
        if (!row) continue;
        if (auto* dot = row->findChild<QLabel*>(QStringLiteral("convDot"))) {
            style()->unpolish(dot);
            style()->polish(dot);
        }
    }
}

void ConversationsPage::reload() {
    std::string head_before;
    if (!convs_.empty())
        head_before = std::to_string(convs_.front().timestamp) + "|" + convs_.front().transcript;
    convs_ = history::load();
    std::reverse(convs_.begin(), convs_.end());  // newest first
    std::string head_after;
    if (!convs_.empty()) head_after = std::to_string(convs_.front().timestamp) + "|" + convs_.front().transcript;
    if (convs_.empty())
        sel_ = -1;
    else if (head_after != head_before || sel_ < 0 || sel_ >= static_cast<int>(convs_.size()))
        sel_ = 0;  // first load, or a newer conversation arrived: show it
    rebuild_rows();
    loading_ = true;
    list_->setCurrentRow(sel_);
    loading_ = false;
    select_conversation(sel_);
    clear_btn_->setEnabled(!convs_.empty());
}

void ConversationsPage::rebuild_rows() {
    QSignalBlocker blocker(list_);
    list_->clear();
    for (int i = 0; i < static_cast<int>(convs_.size()); ++i) {
        const auto& e = convs_[i];
        auto* item = new QListWidgetItem();
        item->setSizeHint(QSize(0, 54));
        item->setToolTip(QString::fromStdString(e.transcript));
        list_->addItem(item);

        auto* row = new QWidget();
        row->setObjectName(QStringLiteral("convRow"));
        auto* h = new QHBoxLayout(row);
        h->setContentsMargins(8, 4, 8, 4);
        h->setSpacing(10);
        auto* dot = new QLabel(row);
        dot->setObjectName(QStringLiteral("convDot"));
        dot->setProperty("ok", e.ok());
        dot->setFixedSize(10, 10);
        h->addWidget(dot, 0, Qt::AlignVCenter);
        auto* col = new QVBoxLayout();
        col->setContentsMargins(0, 0, 0, 0);
        col->setSpacing(2);
        auto* transcript = new QLabel(QString::fromStdString(e.transcript), row);
        transcript->setObjectName(QStringLiteral("convTranscript"));
        col->addWidget(transcript);
        const QString sub = QStringLiteral("%1   -   %2 step%3")
                                .arg(QString::fromStdString(
                                    history::format_time(e.timestamp, static_cast<long long>(std::time(nullptr)))))
                                .arg(static_cast<int>(e.tools.size()))
                                .arg(e.tools.size() == 1 ? QString() : QStringLiteral("s"));
        auto* sub_label = new QLabel(sub, row);
        sub_label->setObjectName(QStringLiteral("convSub"));
        col->addWidget(sub_label);
        h->addLayout(col, 1);
        list_->setItemWidget(item, row);
    }
}

void ConversationsPage::select_conversation(int index) {
    const bool valid = index >= 0 && index < static_cast<int>(convs_.size());
    sel_ = valid ? index : -1;
    if (list_ && list_->currentRow() != sel_) {
        loading_ = true;
        list_->setCurrentRow(sel_);
        loading_ = false;
    }
    QString text;
    meta_->clear();
    meta_->setProperty("state", QString());
    if (valid) {
        const auto& e = convs_[index];
        std::string t = "You said\n  \"" + e.transcript + "\"\n";
        if (!e.tools.empty()) {
            t += "\nWhat the assistant did\n";
            int n = 1;
            for (const auto& s : e.tools) {
                t += "  " + std::to_string(n++) + ". " + s.summary + "\n";
                if (!s.result.empty()) t += "      -> " + s.result + "\n";
            }
        }
        t += e.ok() ? "\nAnswer\n  " + e.answer + "\n" : "\nError\n  " + e.error + "\n";
        text = QString::fromStdString(t);
        meta_->setText(QStringLiteral("%1   -   %2 s   -   %3%4")
                           .arg(QString::fromStdString(
                               history::format_time(e.timestamp, static_cast<long long>(std::time(nullptr)))))
                           .arg(e.duration_ms / 1000.0, 0, 'f', 1)
                           .arg(QString::fromStdString(e.provider))
                           .arg(e.model.empty() ? QString() : QStringLiteral(" / ") + QString::fromStdString(e.model)));
        meta_->setProperty("state", QString::fromLatin1(e.ok() ? "" : "error"));
    } else {
        text = QStringLiteral("Select a conversation on the left to see the details.");
    }
    detail_->setPlainText(text);
    style()->unpolish(meta_);
    style()->polish(meta_);
}

void ConversationsPage::clear_history(bool confirm) {
    if (confirm) {
        const auto answer = QMessageBox::question(this, QStringLiteral("VoiceController"),
                                                  QStringLiteral("Delete all saved conversations?"),
                                                  QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer != QMessageBox::Yes) return;
    }
    history::clear();
    sel_ = -1;
    reload();
}

std::string ConversationsPage::selected_transcript() const {
    if (sel_ < 0 || sel_ >= static_cast<int>(convs_.size())) return {};
    return convs_[sel_].transcript;
}

QString ConversationsPage::detail_text() const { return detail_->toPlainText(); }

QString ConversationsPage::meta_text() const { return meta_->text(); }

bool ConversationsPage::meta_failed() const { return meta_->property("state").toString() == QStringLiteral("error"); }

}  // namespace vc::qt
